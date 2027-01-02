#include <sys/stat.h>
#include "libretro.h"

#include "common.h"
#include "vm/gfx.h"

#include "io/loader.h"
#include "io/stegano.h"
#include "io/cart.h"
#include "vm/machine.h"
#include "vm/input.h"
#include "vm/menu.h"

#include <stdio.h>
#include <cstring>
#include <string>
#include <cstdarg>
#include <cstdlib>
#include <cmath>
#include <algorithm>

#define LIBRETRO_LOG(x, ...) env.logger(retro_log_level::RETRO_LOG_INFO, x # __VA_ARGS__)

namespace r8 = retro8;

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>

// Each byte holds two pixels, low nibble first. Look up 16 pixels at once.
static inline uint8x16_t pixelIndices(const uint8_t* src) {
  const uint8x8_t packed = vld1_u8(src);
  const auto split = vzip_u8(vand_u8(packed, vdup_n_u8(15)), vshr_n_u8(packed, 4));
  return vcombine_u8(split.val[0], split.val[1]);
}

template <size_t bytes>
static void expandPixels(const uint8_t* src, const uint32_t* colours, uint32_t* dst) {
  static_assert(bytes % 8 == 0, "Expected whole groups of 16 pixels");
  const auto table = vld4q_u8(reinterpret_cast<const uint8_t*>(colours));
  for (size_t i = 0; i < bytes; i += 8) {
    const auto indices = pixelIndices(src + i);
    uint8x16x4_t pixels;
    for (int c = 0; c < 4; ++c)
      pixels.val[c] = vqtbl1q_u8(table.val[c], indices);
    vst4q_u8(reinterpret_cast<uint8_t*>(dst + 2 * i), pixels);
  }
}

template <size_t bytes>
static void expandPixels(const uint8_t* src, const uint16_t* colours, uint16_t* dst) {
  static_assert(bytes % 8 == 0, "Expected whole groups of 16 pixels");
  const auto table = vld2q_u8(reinterpret_cast<const uint8_t*>(colours));
  for (size_t i = 0; i < bytes; i += 8) {
    const auto indices = pixelIndices(src + i);
    uint8x16x2_t pixels;
    for (int c = 0; c < 2; ++c)
      pixels.val[c] = vqtbl1q_u8(table.val[c], indices);
    vst2q_u8(reinterpret_cast<uint8_t*>(dst + 2 * i), pixels);
  }
}
#endif

constexpr int SAMPLE_RATE = 44100;
constexpr int SAMPLES_PER_FRAME = SAMPLE_RATE / 60;
constexpr int SOUND_CHANNELS = 2;

r8::Machine *machine;
r8::Menu menu;

r8::input::InputManager input;
template <typename pixel_t>
class Screen {
public:
  ~Screen() {
    delete[] buffer;
    delete[] overlay;
  }

  /* the 16 colours a source line shows, which can differ line to line through 0x5f5f */
  void lineColours(r8::Memory& memory, int y, pixel_t* colours) {
    for (int c = 0; c < 16; ++c) {
      const uint8_t entry = memory.screenEntry(r8::color_t(c), y);
      colours[c] = colorTable.get((entry & 0x0f) | ((entry & 0x80) >> 3));
    }
  }

  bool changed(r8::Memory& memory) {
    const uint8_t* ram = memory.base();
    const uint8_t* screen = reinterpret_cast<const uint8_t*>(memory.displayData());
    if (drawn && !std::memcmp(screen, seen, sizeof(seen)) && !std::memcmp(ram + PALETTES, palettes, sizeof(palettes)) && ram[0x5f2c] == mode)
      return false;
    std::memcpy(seen, screen, sizeof(seen));
    std::memcpy(palettes, ram + PALETTES, sizeof(palettes));
    mode = ram[0x5f2c];
    drawn = true;
    return true;
  }

  void forget() { drawn = false; }

  static void expandLine(const uint8_t* bytes, const pixel_t* colours, pixel_t* pixels) {
#if defined(__aarch64__) && defined(__ARM_NEON)
    expandPixels<64>(bytes, colours, pixels);
#else
    for (int i = 0; i < 64; ++i) {
      pixels[2 * i] = colours[bytes[i] & 15];
      pixels[2 * i + 1] = colours[bytes[i] >> 4];
    }
#endif
  }

  /* 0x5f2c: 1 to 3 stretch the left or top half, 5 to 7 mirror it, 129 to 131 flip, 133 to 135 rotate by 90, 180 and 270 */
  void draw(r8::Memory& memory) {
    auto pointer = buffer;
    const auto* data = memory.displayData();

    if (mode == 0 && memory.base()[0x5f5f] == 0) {
      pixel_t colours[16];
      lineColours(memory, 0, colours);
      const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
#if defined(__aarch64__) && defined(__ARM_NEON)
      expandPixels<r8::gfx::BYTES_PER_SCREEN>(bytes, colours, pointer);
#else
      pixel_t pairs[256][2];
      for (int pair = 0; pair < 256; ++pair) {
        pairs[pair][0] = colours[pair & 0x0f];
        pairs[pair][1] = colours[pair >> 4];
      }
      for (size_t i = 0; i < r8::gfx::BYTES_PER_SCREEN; ++i)
        std::memcpy(pointer + i * 2, pairs[bytes[i]], sizeof(pairs[0]));
#endif
      return;
    }

    // Scanline palettes change colours but leave packed pixels in display order.
    if (mode == 0) {
      const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
      for (int y = 0; y < 128; ++y) {
        pixel_t line[16];
        lineColours(memory, y, line);
        expandLine(bytes, line, pointer);
        bytes += 64;
        pointer += 128;
      }
      return;
    }

    // Decode each source row once, with its own palette, before transforming it.
    const bool stretchY = mode == 2 || mode == 3;
    const bool mirrorY = mode == 6 || mode == 7;
    const bool flipY = mode == 130 || mode == 131 || mode == 134;
    const bool raster = memory.base()[0x5f5f] != 0;
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
    pixel_t colours[16], row[128];
    for (int y = 0; y < (stretchY || mirrorY ? 64 : 128); ++y, bytes += 64) {
      if (y == 0 || raster)
        lineColours(memory, y, colours);
      const int destY = stretchY ? 2 * y : flipY ? 127 - y : y;
      pixel_t* dst = buffer + destY * 128;
      pixel_t* pixels = (mode == 2 || mode == 6 || mode == 130) ? dst : row;
      expandLine(bytes, colours, pixels);
      switch (mode) {
      case 1: case 3:
        for (int x = 0; x < 64; ++x)
          dst[2 * x] = dst[2 * x + 1] = row[x];
        break;
      case 5: case 7:
        std::copy_n(row, 64, dst);
        std::reverse_copy(row, row + 64, dst + 64);
        break;
      case 129: case 131: case 134:
        std::reverse_copy(row, row + 128, dst);
        break;
      case 133:
        for (int x = 0; x < 128; ++x)
          buffer[x * 128 + 127 - y] = row[x];
        break;
      case 135:
        for (int x = 0; x < 128; ++x)
          buffer[(127 - x) * 128 + y] = row[x];
        break;
      default:
        if (pixels != dst) std::copy_n(pixels, 128, dst);
        break;
      }
      if (stretchY || mirrorY)
        std::copy_n(dst, 128, buffer + (stretchY ? destY + 1 : 127 - y) * 128);
    }
  }

  const pixel_t *getBuffer() {
    return buffer;
  }

  /* the frame with an arrow on top, kept apart from the buffer because a 30 fps cart leaves the buffer up for two frames */
  const pixel_t *getBufferWithCursor(int x, int y) {
    static const char* const arrow[] = { "b", "bb", "bwb", "bwwb", "bwwwb", "bwbbb", "bb" };
    std::memcpy(overlay, buffer, sizeof(pixel_t) * r8::gfx::SCREEN_WIDTH * r8::gfx::SCREEN_HEIGHT);
    for (int row = 0; row < 7; ++row)
      for (int column = 0; arrow[row][column]; ++column) {
        const int px = x + column, py = y + row;
        if (px < 0 || py < 0 || px >= int(r8::gfx::SCREEN_WIDTH) || py >= int(r8::gfx::SCREEN_HEIGHT))
          continue;
        overlay[py * r8::gfx::SCREEN_WIDTH + px] = colorTable.get(arrow[row][column] == 'w' ? 7 : 0);
      }
    return overlay;
  }

  const pixel_t *getBufferWithMenu(const uint8_t* picture) {
    for (size_t i = 0; i < r8::gfx::SCREEN_WIDTH * r8::gfx::SCREEN_HEIGHT; ++i)
      overlay[i] = picture[i] == 0xff ? buffer[i] : pixel_t(colorTable.get(picture[i]));
    return overlay;
  }
protected:
  Screen(): buffer(new pixel_t[r8::gfx::SCREEN_WIDTH * r8::gfx::SCREEN_HEIGHT]), overlay(new pixel_t[r8::gfx::SCREEN_WIDTH * r8::gfx::SCREEN_HEIGHT]) {
  }

protected:
  r8::gfx::ColorTable colorTable;
private:
  static constexpr size_t PALETTES = 0x5f00;
  pixel_t *buffer;
  pixel_t *overlay;
  uint8_t seen[r8::gfx::BYTES_PER_SCREEN];
  uint8_t palettes[0x80];
  uint8_t mode = 0;
  bool drawn = false;
};

struct Screen32 : Screen<uint32_t> {
public:
  Screen32() {
    colorTable.init(ColorMapper32());
  }
private:
  struct ColorMapper32
  {
    r8::gfx::ColorTable::pixel_t operator()(uint8_t r, uint8_t g, uint8_t b) const { return 0xff000000 | (r << 16) | (g << 8) | b; }
  };
};

struct Screen16 : Screen<uint16_t> {
public:
  Screen16() {
    colorTable.init(ColorMapper16());
  }
private:
  struct ColorMapper16
  {
    r8::gfx::ColorTable::pixel_t operator()(uint8_t r, uint8_t g, uint8_t b) const {
#ifdef ABGR1555
      return ((b & 0xf8) << 7) | ((g & 0xf8) << 2) | ((r & 0xf8) >> 3);
#else
      return ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | ((b & 0xf8) >> 3);
#endif
    }
  };
};

Screen16 *screen16;
Screen32 *screen32;
int16_t* audioBuffer;

static void fallback_log(enum retro_log_level level, const char *fmt, ...)
{
  (void)level;
  va_list va;
  va_start(va, fmt);
  vfprintf(stderr, fmt, va);
  va_end(va);
}

struct RetroArchEnv
{
  retro_video_refresh_t video;
  retro_audio_sample_t audio;
  retro_audio_sample_batch_t audioBatch;
  retro_input_poll_t inputPoll;
  retro_input_state_t inputState;
  retro_log_printf_t logger = fallback_log;
  retro_environment_t retro_cb;

  uint32_t frameCounter;
  bool bitmasks = false;
  uint16_t pads[retro8::PLAYER_COUNT] = {};

  bool pressed(unsigned port, unsigned id) const
  {
    if (port >= retro8::PLAYER_COUNT || id >= 16) return false;
    if (bitmasks) return (pads[port] & (1u << id)) != 0;
    return inputState(port, RETRO_DEVICE_JOYPAD, 0, id) != 0;
  }
  bool buttonStates[retro8::PLAYER_COUNT][retro8::BUTTON_COUNT] = {};
  bool isRGB32;
  bool canRepeat = false;
};

RetroArchEnv env;

/* Carts that poke(0x5f2d, 1) read a mouse through stat(32) onwards. A real mouse or pointer from the frontend drives it, so
   does a stick, and holding Y turns the d-pad into the cursor for devices without sticks. L1 and R1 are the left and right
   clicks and either L2 or R2 the middle one. Nothing changes for a cart that never turns the mouse on. */
namespace mouse
{
  enum class Source { AUTO, RIGHT, LEFT, DPAD, OFF };

  struct Options
  {
    Source source = Source::AUTO;
    float speed = 128.0f;
    float deadzone = 0.2f;
    unsigned hold = RETRO_DEVICE_ID_JOYPAD_Y;
    bool cursor = false;
    bool centre = false;
  };

  struct Cursor
  {
    float x = 64.0f, y = 64.0f;
    float movedX = 0.0f, movedY = 0.0f;
    int32_t wheel = 0;
    uint8_t buttons = 0;
    bool holding = false;
    int32_t dpadFrames = 0;
    bool announced = false;
  };

  Options options;
  Cursor cursor;

  static const retro_core_option_definition definitions[] = {
    { "picante8_mouse_source", "Mouse Control",
      "What moves the mouse for carts that use one. Auto takes either stick and also lets the hold button turn the D-Pad into the cursor.",
      { { "auto", "Auto" }, { "right", "Right Stick" }, { "left", "Left Stick" }, { "dpad", "D-Pad Hold" }, { "off", "Disabled" }, { NULL, NULL } },
      "auto" },
    { "picante8_mouse_speed", "Mouse Speed", "How far the cursor travels in a second with the stick pushed all the way.",
      { { "64", "Slow" }, { "128", "Normal" }, { "192", "Fast" }, { "256", "Very Fast" }, { NULL, NULL } },
      "128" },
    { "picante8_mouse_deadzone", "Mouse Stick Deadzone", "How far a stick moves before the cursor follows it.",
      { { "10", "10%" }, { "15", "15%" }, { "20", "20%" }, { "25", "25%" }, { "30", "30%" }, { NULL, NULL } },
      "20" },
    { "picante8_mouse_hold", "Mouse Hold Button",
      "While held, the D-Pad moves the cursor and O and X also click left and right.",
      { { "y", "Y" }, { "select", "Select" }, { NULL, NULL } },
      "y" },
    { "picante8_mouse_cursor", "Mouse Cursor",
      "Shows an arrow at the mouse for carts that do not draw their own, or hides it. A cart that draws its own pointer keeps it.",
      { { "off", "Hidden" }, { "on", "Shown" }, { NULL, NULL } },
      "off" },
    { "picante8_mouse_function", "Mouse Function",
      "Free Movement leaves the cursor where it is moved to. Return to Centre places it out from the middle of the screen as far as the stick is pushed, and glides it back to the middle when the stick and D-Pad are let go.",
      { { "free", "Free Movement" }, { "centre", "Return to Centre" }, { NULL, NULL } },
      "free" },
    { "picante8_keyboard_dpad", "Keyboard D-Pad",
      "For carts that read the keyboard, the D-Pad also holds these keys.",
      { { "arrows", "Arrow Keys" }, { "wasd", "WASD" }, { "esdf", "ESDF" }, { "ijkl", "IJKL" }, { "off", "Disabled" }, { NULL, NULL } },
      "arrows" },
    { "picante8_keyboard_key", "Keyboard X Button",
      "For carts that read the keyboard, the X button presses this key. O and X still press Z and X.",
      { { "space", "Space" }, { "enter", "Enter" }, { "shift", "Shift" }, { "tab", "Tab" }, { "escape", "Escape" }, { "off", "Disabled" }, { NULL, NULL } },
      "space" },
    { NULL, NULL, NULL, { { NULL, NULL } }, NULL },
  };

  static const retro_variable legacy[] = {
    { "picante8_mouse_source", "Mouse Control; auto|right|left|dpad|off" },
    { "picante8_mouse_speed", "Mouse Speed; 128|192|256|64" },
    { "picante8_mouse_deadzone", "Mouse Stick Deadzone; 20|25|30|10|15" },
    { "picante8_mouse_hold", "Mouse Hold Button; y|select" },
    { "picante8_mouse_cursor", "Mouse Cursor; off|on" },
    { "picante8_mouse_function", "Mouse Function; free|centre" },
    { "picante8_keyboard_dpad", "Keyboard D-Pad; arrows|wasd|esdf|ijkl|off" },
    { "picante8_keyboard_key", "Keyboard X Button; space|enter|shift|tab|escape|off" },
    { NULL, NULL },
  };

  static const char* value(const char* key)
  {
    retro_variable variable = { key, nullptr };
    return env.retro_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &variable) && variable.value ? variable.value : "";
  }

  void readOptions()
  {
    const std::string source = value("picante8_mouse_source");
    options.source = source == "right" ? Source::RIGHT : source == "left" ? Source::LEFT : source == "dpad" ? Source::DPAD
                   : source == "off" ? Source::OFF : Source::AUTO;

    const int speed = std::atoi(value("picante8_mouse_speed"));
    options.speed = speed > 0 ? float(speed) : 128.0f;

    const int deadzone = std::atoi(value("picante8_mouse_deadzone"));
    options.deadzone = deadzone > 0 && deadzone < 100 ? deadzone / 100.0f : 0.2f;

    const std::string hold = value("picante8_mouse_hold");
    options.hold = hold == "select" ? RETRO_DEVICE_ID_JOYPAD_SELECT : RETRO_DEVICE_ID_JOYPAD_Y;

    options.cursor = std::string(value("picante8_mouse_cursor")) == "on";
    options.centre = std::string(value("picante8_mouse_function")) == "centre";
  }

  void reset()
  {
    cursor = Cursor();
  }

  bool enabled()
  {
    return machine && (machine->memory().base()[0x5f2d] & 1) && options.source != Source::OFF;
  }

  bool holding()
  {
    return cursor.holding;
  }

  /* the stick's push past the deadzone, squared so small pushes stay precise */
  static bool stick(unsigned index, float& vx, float& vy)
  {
    const float x = env.inputState(0, RETRO_DEVICE_ANALOG, index, RETRO_DEVICE_ID_ANALOG_X) / 32768.0f;
    const float y = env.inputState(0, RETRO_DEVICE_ANALOG, index, RETRO_DEVICE_ID_ANALOG_Y) / 32768.0f;
    const float length = std::sqrt(x * x + y * y);
    if (length <= options.deadzone)
      return false;

    const float push = std::min(1.0f, (length - options.deadzone) / (1.0f - options.deadzone));
    const float scale = push * push * options.speed / 60.0f / length;
    vx = x * scale;
    vy = y * scale;
    return true;
  }

  /* the stick's direction scaled by how far it is pushed past the deadzone, for Return to Centre */
  static bool aim(unsigned index, float& ax, float& ay)
  {
    const float x = env.inputState(0, RETRO_DEVICE_ANALOG, index, RETRO_DEVICE_ID_ANALOG_X) / 32768.0f;
    const float y = env.inputState(0, RETRO_DEVICE_ANALOG, index, RETRO_DEVICE_ID_ANALOG_Y) / 32768.0f;
    const float length = std::sqrt(x * x + y * y);
    if (length <= options.deadzone)
      return false;

    const float push = std::min(1.0f, (length - options.deadzone) / (1.0f - options.deadzone));
    ax = x / length * push;
    ay = y / length * push;
    return true;
  }

  static void announce()
  {
    if (cursor.announced)
      return;
    cursor.announced = true;

    const char* hold = options.hold == RETRO_DEVICE_ID_JOYPAD_SELECT ? "Select" : "Y";
    static char text[160];
    switch (options.source)
    {
    case Source::RIGHT: snprintf(text, sizeof(text), "Mouse: Right Stick moves, L1 clicks, R1 right clicks, L2 middle clicks"); break;
    case Source::LEFT: snprintf(text, sizeof(text), "Mouse: Left Stick moves, L1 clicks, R1 right clicks"); break;
    case Source::DPAD: snprintf(text, sizeof(text), "Mouse: hold %s and use the D-Pad, L1 clicks, R1 right clicks", hold); break;
    default: snprintf(text, sizeof(text), "Mouse: a stick or %s with the D-Pad moves, L1 clicks, R1 right clicks", hold); break;
    }

    retro_message message = { text, 240 };
    env.retro_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
  }

  /* runs every 60 Hz frame before the buttons are read */
  void update()
  {
    if (!enabled())
    {
      cursor.holding = false;
      cursor.buttons = 0;
      return;
    }

    announce();

    const auto pad = [](unsigned id) { return env.pressed(0, id); };

    float vx = 0.0f, vy = 0.0f;
    float ax = 0.0f, ay = 0.0f;
    bool aimed = false;
    const bool sticks = options.source == Source::AUTO || options.source == Source::RIGHT || options.source == Source::LEFT;
    const bool right = options.source == Source::RIGHT || options.source == Source::AUTO;
    const bool left = options.source == Source::LEFT || options.source == Source::AUTO;
    if (options.centre)
    {
      aimed = right && aim(RETRO_DEVICE_INDEX_ANALOG_RIGHT, ax, ay);
      if (!aimed && left)
        aimed = aim(RETRO_DEVICE_INDEX_ANALOG_LEFT, ax, ay);
    }
    else
    {
      if (right)
        stick(RETRO_DEVICE_INDEX_ANALOG_RIGHT, vx, vy);
      if (left && vx == 0.0f && vy == 0.0f)
        stick(RETRO_DEVICE_INDEX_ANALOG_LEFT, vx, vy);
    }

    uint8_t buttons = 0;
    cursor.holding = (options.source == Source::AUTO || options.source == Source::DPAD) && pad(options.hold);
    if (cursor.holding)
    {
      const int dx = pad(RETRO_DEVICE_ID_JOYPAD_RIGHT) - pad(RETRO_DEVICE_ID_JOYPAD_LEFT);
      const int dy = pad(RETRO_DEVICE_ID_JOYPAD_DOWN) - pad(RETRO_DEVICE_ID_JOYPAD_UP);
      if (dx || dy)
      {
        /* a single tap moves one pixel, holding speeds up to the stick's full speed over half a second */
        const float step = cursor.dpadFrames == 0 ? 1.0f : std::min(options.speed / 60.0f, 0.5f + cursor.dpadFrames * options.speed / 1800.0f);
        if (cursor.dpadFrames == 0 || cursor.dpadFrames > 8)
        {
          vx += dx * step;
          vy += dy * step;
        }
        ++cursor.dpadFrames;
      }
      else
        cursor.dpadFrames = 0;

      if (pad(RETRO_DEVICE_ID_JOYPAD_A)) buttons |= 1;
      if (pad(RETRO_DEVICE_ID_JOYPAD_B)) buttons |= 2;
    }
    else
      cursor.dpadFrames = 0;

    if (sticks || options.source == Source::DPAD)
    {
      if (pad(RETRO_DEVICE_ID_JOYPAD_L)) buttons |= 1;
      if (pad(RETRO_DEVICE_ID_JOYPAD_R)) buttons |= 2;
      if (pad(RETRO_DEVICE_ID_JOYPAD_L2)) buttons |= 4;
    }

    /* a real mouse moves in its own pixels, halved so a desktop mouse does not race across 128 */
    vx += env.inputState(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X) * 0.5f;
    vy += env.inputState(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y) * 0.5f;
    if (env.inputState(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT)) buttons |= 1;
    if (env.inputState(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT)) buttons |= 2;
    if (env.inputState(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_MIDDLE)) buttons |= 4;
    if (env.inputState(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_WHEELUP)) ++cursor.wheel;
    if (env.inputState(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_WHEELDOWN)) --cursor.wheel;

    /* a touch screen places the cursor where it is pressed, and only then, since an idle pointer reads as the centre */
    if (env.inputState(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED))
    {
      const float px = (env.inputState(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X) + 32768) * 128.0f / 65536.0f;
      const float py = (env.inputState(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y) + 32768) * 128.0f / 65536.0f;
      vx += px - cursor.x;
      vy += py - cursor.y;
      buttons |= 1;
    }

    if (options.centre && aimed)
    {
      vx = 63.5f + ax * 63.5f - cursor.x;
      vy = 63.5f + ay * 63.5f - cursor.y;
    }
    else if (options.centre && vx == 0.0f && vy == 0.0f && !(buttons & 1))
    {
      /* nothing is moving it, so it eases back to the middle */
      vx = (63.5f - cursor.x) * 0.25f;
      vy = (63.5f - cursor.y) * 0.25f;
      if (std::fabs(vx) < 0.05f && std::fabs(vy) < 0.05f) vx = 63.5f - cursor.x, vy = 63.5f - cursor.y;
    }

    cursor.x = std::min(127.0f, std::max(0.0f, cursor.x + vx));
    cursor.y = std::min(127.0f, std::max(0.0f, cursor.y + vy));
    cursor.movedX += vx;
    cursor.movedY += vy;
    cursor.buttons = buttons;

    auto& state = machine->state().mouse;
    state.x = int32_t(cursor.x);
    state.y = int32_t(cursor.y);
    state.buttons = cursor.buttons;
    state.wheel = cursor.wheel;
    state.dx = int32_t(cursor.movedX);
    state.dy = int32_t(cursor.movedY);
  }

  /* called once the cart has run a frame, so movement and the wheel count again from there */
  void consumed()
  {
    cursor.movedX -= int32_t(cursor.movedX);
    cursor.movedY -= int32_t(cursor.movedY);
    cursor.wheel = 0;
    if (machine)
    {
      machine->state().mouse.wheel = 0;
      machine->state().mouse.dx = 0;
      machine->state().mouse.dy = 0;
    }
  }

  /* 0x5f2d bit 1 makes the left and right buttons press O and X */
  bool pressesButton(unsigned button)
  {
    if (!enabled() || !(machine->memory().base()[0x5f2d] & 2))
      return false;
    return (button == 4 && (cursor.buttons & 1)) || (button == 5 && (cursor.buttons & 2));
  }

  bool drawCursor()
  {
    return options.cursor && enabled();
  }
}

/* Carts in devkit mode read the keyboard with stat(28) for keys held and stat(30) and stat(31) for typed characters. The
   D-Pad, O, X and the spare X button stand in for keys, and a real keyboard from the frontend works as well. */
namespace keyboard
{
  struct Key { uint8_t code; char typed; };

  static const Key directions[][4] = {
    { { 82, 0 }, { 81, 0 }, { 80, 0 }, { 79, 0 } },          /* arrows: up, down, left, right */
    { { 26, 'w' }, { 22, 's' }, { 4, 'a' }, { 7, 'd' } },
    { { 8, 'e' }, { 7, 'd' }, { 22, 's' }, { 9, 'f' } },
    { { 12, 'i' }, { 14, 'k' }, { 13, 'j' }, { 15, 'l' } },
  };

  int dpad = 0;
  Key extra = { 44, ' ' };
  std::array<bool, 256> previous = {};

  void readOptions()
  {
    const std::string set = mouse::value("picante8_keyboard_dpad");
    dpad = set == "off" ? -1 : set == "wasd" ? 1 : set == "esdf" ? 2 : set == "ijkl" ? 3 : 0;

    const std::string key = mouse::value("picante8_keyboard_key");
    extra = key == "enter" ? Key{ 40, '\r' } : key == "shift" ? Key{ 225, 0 } : key == "tab" ? Key{ 43, '\t' }
          : key == "escape" ? Key{ 41, 0 } : key == "off" ? Key{ 0, 0 } : Key{ 44, ' ' };
  }

  /* a real keyboard, from the libretro key to the SDL scancode PICO-8 uses and the character it types */
  static void real(std::array<bool, 256>& held)
  {
    const auto down = [](unsigned key) { return env.inputState(0, RETRO_DEVICE_KEYBOARD, 0, key) != 0; };
    for (unsigned i = 0; i < 26; ++i)
      if (down(RETROK_a + i)) held[4 + i] = true;
    for (unsigned i = 1; i <= 9; ++i)
      if (down(RETROK_0 + i)) held[29 + i] = true;
    const unsigned keys[][2] = {
      { RETROK_0, 39 }, { RETROK_RETURN, 40 }, { RETROK_ESCAPE, 41 }, { RETROK_BACKSPACE, 42 }, { RETROK_TAB, 43 },
      { RETROK_SPACE, 44 }, { RETROK_RIGHT, 79 }, { RETROK_LEFT, 80 }, { RETROK_DOWN, 81 }, { RETROK_UP, 82 },
      { RETROK_LCTRL, 224 }, { RETROK_LSHIFT, 225 }, { RETROK_LALT, 226 }, { RETROK_RCTRL, 228 }, { RETROK_RSHIFT, 229 },
      { RETROK_RALT, 230 },
    };
    for (const auto& key : keys)
      if (down(key[0])) held[key[1]] = true;
  }

  static char typed(int code)
  {
    if (code >= 4 && code <= 29) return char('a' + code - 4);
    if (code >= 30 && code <= 38) return char('1' + code - 30);
    switch (code)
    {
    case 39: return '0';
    case 40: return '\r';
    case 42: return '\b';
    case 43: return '\t';
    case 44: return ' ';
    default: return 0;
    }
  }

  /* runs every 60 Hz frame after the mouse, so the D-Pad only types while it is not moving the cursor */
  void update()
  {
    if (!machine)
      return;

    auto& state = machine->state().keyboard;
    if (!(machine->memory().base()[0x5f2d] & 1))
    {
      state.held.fill(false);
      state.typed.clear();
      previous.fill(false);
      return;
    }

    std::array<bool, 256> held = {};
    const auto pad = [](unsigned id) { return env.pressed(0, id); };
    if (!mouse::holding())
    {
      static const unsigned ids[] = {
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT
      };
      for (int i = 0; dpad >= 0 && i < 4; ++i)
        if (pad(ids[i])) held[directions[dpad][i].code] = true;
      if (pad(RETRO_DEVICE_ID_JOYPAD_A)) held[29] = true;
      if (pad(RETRO_DEVICE_ID_JOYPAD_B)) held[27] = true;
    }
    if (extra.code && pad(RETRO_DEVICE_ID_JOYPAD_X)) held[extra.code] = true;
    real(held);

    for (int code = 0; code < 256; ++code)
      if (held[code] && !previous[code] && typed(code) && state.typed.size() < 32)
        state.typed += typed(code);

    previous = held;
    state.held = held;
  }
}

//TODO
uint32_t Platform::getTicks() { return 0; }

static bool tryScreen32() {
  retro_pixel_format pixelFormat = RETRO_PIXEL_FORMAT_XRGB8888;
  if (!env.retro_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &pixelFormat))
    return false;
  env.isRGB32 = true;
  screen32 = new Screen32();
  env.logger(retro_log_level::RETRO_LOG_INFO, "Initializing XRGB8888 screen buffer of %d bytes\n", 4*r8::gfx::SCREEN_WIDTH*r8::gfx::SCREEN_HEIGHT);
  return true;
}

static bool tryScreen16() {
  retro_pixel_format pixelFormat = RETRO_PIXEL_FORMAT_RGB565;
  if (!env.retro_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &pixelFormat))
    return false;
  env.isRGB32 = false;
  screen16 = new Screen16();
  env.logger(retro_log_level::RETRO_LOG_INFO, "Initializing RGB565 screen buffer of %d bytes\n", 2*r8::gfx::SCREEN_WIDTH*r8::gfx::SCREEN_HEIGHT);
  return true;
}

static struct retro_input_descriptor input_desc[] = {
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "Left" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "Down" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "Up" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "O" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "X" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Pause Menu" },
    { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "Left" },
    { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "Down" },
    { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
    { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "Up" },
    { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "O" },
    { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "X" },
    { 2, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "Left" },
    { 2, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "Down" },
    { 2, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
    { 2, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "Up" },
    { 2, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "O" },
    { 2, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "X" },
    { 3, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "Left" },
    { 3, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "Down" },
    { 3, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
    { 3, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "Up" },
    { 3, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "O" },
    { 3, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "X" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,     "Mouse D-Pad Hold" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,     "Mouse Left Click" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,     "Mouse Right Click" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,    "Mouse Middle Click" },
    { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,     "Keyboard Key" },
    { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Mouse X" },
    { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Mouse Y" },

    { 0 },
};


static void release()
{
  delete screen16;
  delete screen32;
  screen16 = nullptr;
  screen32 = nullptr;
  delete machine;
  machine = nullptr;
}

static void changedCart()
{
  input.setMachine(machine);
  input.reset();
  std::memset(env.buttonStates, 0, sizeof(env.buttonStates));
  menu.close();
}

static void showError()
{
  static std::string text;
  if (lua::cartError.empty())
    return;
  text = "Cart error: " + lua::cartError;
  lua::cartError.clear();
  retro_message message = { text.c_str(), 300 };
  env.retro_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

template<typename pixel_t> static void show(const pixel_t* picture)
{
  env.video(picture, r8::gfx::SCREEN_WIDTH, r8::gfx::SCREEN_HEIGHT, r8::gfx::SCREEN_WIDTH * sizeof(pixel_t));
}

static void deliverAudio(const int16_t* samples)
{
  if (env.audioBatch)
  {
    size_t remaining = SAMPLES_PER_FRAME;
    while (remaining)
    {
      const size_t used = env.audioBatch(samples, remaining);
      if (!used || used >= remaining) break;
      samples += 2 * used;
      remaining -= used;
    }
  }
  else if (env.audio)
    for (size_t i = 0; i < SAMPLES_PER_FRAME; ++i)
      env.audio(samples[2 * i], samples[2 * i + 1]);
}

static void playSilence()
{
  std::memset(audioBuffer, 0, sizeof(audioBuffer[0]) * 2 * SAMPLES_PER_FRAME);
  deliverAudio(audioBuffer);
}

static void playSound(float from, float to)
{
#if SOUND_ENABLED
  int16_t* mono = audioBuffer;
  int16_t* stereo = audioBuffer + SAMPLES_PER_FRAME;
  machine->sound().renderSounds(mono, SAMPLES_PER_FRAME);
  if (from != 1.0f || to != 1.0f)
    for (int i = 0; i < SAMPLES_PER_FRAME; ++i)
      mono[i] = int16_t(mono[i] * (from + (to - from) * i / SAMPLES_PER_FRAME));
  for (int i = 0; i < SAMPLES_PER_FRAME; ++i)
    stereo[2 * i] = stereo[2 * i + 1] = mono[i];
  deliverAudio(stereo);
#else
  playSilence();
#endif
}

namespace pause
{
  uint16_t held = 0;
  uint16_t waiting = 0;
  uint16_t repeat = 0;
  bool asked = false;
  bool redraw = false;

  constexpr unsigned MAPPING[] = {
    RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
    RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_START
  };

  uint16_t buttons()
  {
    uint16_t down = 0;
    for (unsigned i = 0; i < 7; ++i)
      if (env.pressed(0, MAPPING[i]))
        down |= uint16_t(1 << i);
    return down;
  }

  uint8_t pressed()
  {
    const uint16_t down = buttons();
    uint16_t fresh = down & ~held;
    const uint16_t moving = down & (r8::Menu::BUTTON_UP | r8::Menu::BUTTON_DOWN);
    repeat = moving && moving == (held & (r8::Menu::BUTTON_UP | r8::Menu::BUTTON_DOWN)) ? repeat + 1 : 0;
    if (repeat >= 24 && repeat % 6 == 0)
      fresh |= moving;
    held = down;
    return uint8_t(fresh);
  }

  void open()
  {
    menu.open();
    held = buttons();
    repeat = 0;
    asked = false;
    redraw = true;
  }

  void close()
  {
    menu.close();
    waiting = buttons();
  }
}

extern "C"
{
  unsigned retro_api_version()
  {
    return RETRO_API_VERSION;
  }

  void retro_init()
  {
    audioBuffer = new int16_t[SAMPLES_PER_FRAME * 3];
  }

  void retro_deinit()
  {
    delete[] audioBuffer;
    audioBuffer = nullptr;
  }

  void retro_get_system_info(retro_system_info* info)
  {
    std::memset(info, 0, sizeof(*info));

    info->library_name = "Picante8";
#ifndef GIT_VERSION
#define GIT_VERSION ""
#endif
    info->library_version = "1.0.0" GIT_VERSION;
    info->need_fullpath = false;
    info->valid_extensions = "p8|png";
  }

  void retro_get_system_av_info(retro_system_av_info* info)
  {
    info->timing.fps = 60.0f;
    info->timing.sample_rate = SAMPLE_RATE;
    info->geometry.base_width = retro8::gfx::SCREEN_WIDTH;
    info->geometry.base_height = retro8::gfx::SCREEN_HEIGHT;
    info->geometry.max_width = retro8::gfx::SCREEN_WIDTH;
    info->geometry.max_height = retro8::gfx::SCREEN_HEIGHT;
    info->geometry.aspect_ratio = retro8::gfx::SCREEN_WIDTH / float(retro8::gfx::SCREEN_HEIGHT);
  }

  void retro_set_environment(retro_environment_t e)
  {
    env.retro_cb = e;

    retro_log_callback logger;
    if (e(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logger))
      env.logger = logger.log;

    e(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, input_desc);

    unsigned version = 0;
    if (e(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version) && version >= 1)
      e(RETRO_ENVIRONMENT_SET_CORE_OPTIONS, (void*)mouse::definitions);
    else
      e(RETRO_ENVIRONMENT_SET_VARIABLES, (void*)mouse::legacy);
  }

  void retro_set_video_refresh(retro_video_refresh_t callback) { env.video = callback; }
  void retro_set_audio_sample(retro_audio_sample_t callback) { env.audio = callback; }
  void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) { env.audioBatch = callback; }
  void retro_set_input_poll(retro_input_poll_t callback) { env.inputPoll = callback; }
  void retro_set_input_state(retro_input_state_t callback) { env.inputState = callback; }
  void retro_set_controller_port_device(unsigned port, unsigned device) { /* TODO */ }
  

  /* a state is the machine's own blob behind its length, so the zero padding the frontend's buffer adds is ignored */
  size_t retro_serialize_size(void)
  {
    std::string state;
    if (!machine || !machine->saveState(state))
      return 0;

    /* the Lua heap grows and shrinks between frames, so leave room for it to change before the save */
    const size_t size = sizeof(uint32_t) + state.size();
    return size + size / 4 + 65536;
  }

  bool retro_serialize(void *data, size_t size)
  {
    std::string state;
    if (!machine || !data || size < sizeof(uint32_t) || !machine->saveState(state) || state.size() > UINT32_MAX)
      return false;

    const uint32_t length = uint32_t(state.size());
    if (size - sizeof(length) < state.size())
      return false;

    std::memcpy(data, &length, sizeof(length));
    std::memcpy(static_cast<uint8_t*>(data) + sizeof(length), state.data(), state.size());
    std::memset(static_cast<uint8_t*>(data) + sizeof(length) + state.size(), 0, size - sizeof(length) - state.size());
    return true;
  }

  bool retro_unserialize(const void *data, size_t size)
  {
    uint32_t length = 0;
    if (!machine || !data || size < sizeof(length))
      return false;

    std::memcpy(&length, data, sizeof(length));
    if (size - sizeof(length) < length)
      return false;

    return machine->loadState(static_cast<const uint8_t*>(data) + sizeof(length), length);
  }
  void retro_cheat_reset(void) { }
  void retro_cheat_set(unsigned index, bool enabled, const char *code) { }
  unsigned retro_get_region(void) { return 0; }
  void *retro_get_memory_data(unsigned id) { return nullptr; }
  size_t retro_get_memory_size(unsigned id) { return 0; }

  bool retro_load_game_special(unsigned game_type, const struct retro_game_info *info, size_t num_info) { return false; }
  bool retro_load_game(const retro_game_info* info)
  {
    if (!info || !info->data)
      return false;

    mouse::reset();
    mouse::readOptions();
    keyboard::readOptions();

    const char* saveDirectory = nullptr;
    lua::cartdataDirectory.clear();
    if (env.retro_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &saveDirectory) && saveDirectory && *saveDirectory)
    {
      lua::cartdataDirectory = std::string(saveDirectory) + "/picante8";
      mkdir(lua::cartdataDirectory.c_str(), 0755);
    }

    bool repeats = false;
    env.canRepeat = env.retro_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &repeats) && repeats;
    env.bitmasks = env.retro_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, nullptr);
    env.frameCounter = 0;

#ifdef USE_RGB565
    if (!tryScreen16() && !tryScreen32())
#else
    if (!tryScreen32() && !tryScreen16())
#endif
    {
      env.logger(retro_log_level::RETRO_LOG_ERROR, "[Picante8] The frontend has no pixel format this core can use\n");
      return false;
    }

    const std::string path = info->path ? info->path : "";
    env.logger(RETRO_LOG_INFO, "[Picante8] Loading %s\n", path.c_str());
    if (!r8::io::startCart(machine, path, static_cast<const uint8_t*>(info->data), info->size))
    {
      env.logger(RETRO_LOG_ERROR, "[Picante8] The cartridge is damaged or its code could not be compiled\n");
      release();
      return false;
    }

    changedCart();
    return true;
  }

  void retro_unload_game(void)
  {
    if (machine)
      lua::cartdataFlush();
    release();
  }

  void retro_run()
  {
    if (!machine || !env.inputPoll || !env.inputState || !env.video || !audioBuffer) return;
    env.inputPoll();
    if (env.bitmasks)
      for (unsigned port = 0; port < r8::PLAYER_COUNT; ++port)
        env.pads[port] = uint16_t(env.inputState(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK));

    bool updated = false;
    if (env.retro_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
    {
      mouse::readOptions();
      keyboard::readOptions();
    }
    mouse::update();
    keyboard::update();

    if (menu.isOpen())
    {
      const uint8_t pressed = pause::pressed();
      if (pressed)
      {
        pause::redraw = true;
        menu.press(*machine, pressed);
        lua::cartdataFlush();
        showError();
      }

      if (lua::request != lua::Request::NONE)
      {
        if (r8::io::switchCart(machine))
          changedCart();
        menu.close();
      }

      if (menu.isOpen())
      {
        if (pause::redraw || !env.canRepeat)
        {
          static uint8_t picture[r8::gfx::SCREEN_WIDTH * r8::gfx::SCREEN_HEIGHT];
          std::memset(picture, 0xff, sizeof(picture));
          menu.draw(*machine, picture);
          if (env.isRGB32)
            show(screen32->getBufferWithMenu(picture));
          else
            show(screen16->getBufferWithMenu(picture));
          pause::redraw = false;
        }
        else
          env.video(nullptr, r8::gfx::SCREEN_WIDTH, r8::gfx::SCREEN_HEIGHT, 0);
        playSilence();
        return;
      }
      pause::close();
      pause::redraw = true;
    }

    const uint16_t down = pause::buttons();
    pause::waiting &= down;

    for (unsigned player = 0; player < retro8::PLAYER_COUNT; ++player)
      for (unsigned button = 0; button < retro8::BUTTON_COUNT; ++button)
      {
        /* while the hold button turns the d-pad into the cursor, the d-pad and O and X stop reaching the cart */
        bool pressed = env.pressed(player, pause::MAPPING[button]) &&
          !(player == 0 && (mouse::holding() || (pause::waiting >> button & 1)));
        if (player == 0 && mouse::pressesButton(button))
          pressed = true;
        if (env.buttonStates[player][button] != pressed)
          input.manageKey(player, button, pressed);
        env.buttonStates[player][button] = pressed;
      }

    const bool start = (down & ~pause::waiting) & r8::Menu::BUTTON_START;
    if (start && !(pause::held & r8::Menu::BUTTON_START))
      pause::asked = true;
    pause::held = down;
    machine->state().buttons[0].set(r8::button_t::PAUSE, start);

    bool fresh = false;

    /* if code is at 60fps or every 2 frames (30fps) */
    if (machine->code().require60fps() || env.frameCounter % 2 == 0)
    {
      input.manageKeyRepeat();
      /* call _update and _draw of PICO-8 code, or carry on from the last flip() */
      machine->code().frame();
      mouse::consumed();
      lua::cartdataFlush();
      showError();

      if (lua::request == lua::Request::PAUSE)
      {
        lua::request = lua::Request::NONE;
        pause::open();
      }
      else if (lua::request != lua::Request::NONE)
      {
        if (r8::io::switchCart(machine))
          changedCart();
      }
      else if (pause::asked)
      {
        uint8_t& suppressed = machine->memory().base()[0x5f30];
        if (suppressed != 1)
          pause::open();
        suppressed = 0;
      }
      pause::asked = false;

      if (env.isRGB32 ? screen32->changed(machine->memory()) : screen16->changed(machine->memory()))
      {
        if (env.isRGB32)
          screen32->draw(machine->memory());
        else
          screen16->draw(machine->memory());
        fresh = true;
      }
    }

    const bool arrow = mouse::drawCursor();
    const int ax = int(mouse::cursor.x), ay = int(mouse::cursor.y);
    if (!fresh && !arrow && !pause::redraw && env.canRepeat && env.frameCounter > 0)
      env.video(nullptr, r8::gfx::SCREEN_WIDTH, r8::gfx::SCREEN_HEIGHT, 0);
    else if (env.isRGB32)
      show(arrow ? screen32->getBufferWithCursor(ax, ay) : screen32->getBuffer());
    else
      show(arrow ? screen16->getBufferWithCursor(ax, ay) : screen16->getBuffer());

    const bool opening = menu.isOpen(), closing = pause::redraw && !opening;
    pause::redraw = opening || arrow;
    ++env.frameCounter;

    playSound(closing ? 0.0f : 1.0f, opening ? 0.0f : 1.0f);
    input.tick();
  }

  void retro_reset()
  {
    if (machine && r8::io::resetCart(machine))
      changedCart();
  }
}
