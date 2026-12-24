#include "machine.h"
#include "raster.h"

#include "gen/pico_font.h"

#include <algorithm>
#include <cstring>

using namespace retro8;

namespace
{
  constexpr coord_t FONT_WIDTH = 4, FONT_WIDE_WIDTH = 8, FONT_HEIGHT = 6, GLYPH_SIZE = 8, TAB_WIDTH = 16;
  constexpr coord_t LAST_LINE = gfx::SCREEN_HEIGHT - FONT_HEIGHT;

  constexpr address_t CUSTOM_FONT = 0x5600, TEXT_ATTRIBUTES = 0x5f58, SOUNDS = 0x3200;
  constexpr int SOUND_SIZE = 68, SOUND_NOTES = 32;

  enum : uint8_t
  {
    ENABLED = 0x01, BORDER = 0x02, WIDE = 0x04, TALL = 0x08, SOLID = 0x10, INVERT = 0x20, STRIPEY = 0x40, CUSTOM = 0x80
  };

  constexpr uint8_t NO_SCROLL = 0x40;

  int digit(uint8_t c)
  {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    return 0;
  }

  int hex(uint8_t c)
  {
    const int value = digit(c >= 'A' && c <= 'F' ? uint8_t(c + 32) : c);
    return value < 16 ? value : 0;
  }
}

struct Machine::Writer
{
  Machine& machine;
  Memory& memory;
  uint8_t* ram;
  PrintState& s;
  const uint8_t* text;
  const size_t length;

  Target target;
  Brush ink, paper, edge;

  Writer(Machine& machine, PrintState& state, const char* text, size_t length)
    : machine(machine), memory(machine._memory), ram(machine._memory.base()), s(state),
      text(reinterpret_cast<const uint8_t*>(text)), length(length)
  {
    refresh();
  }

  void refresh()
  {
    target = machine.target();
    ink = machine.brush(color_t(s.color & 0x0f), true);
    paper = machine.brush(color_t(s.background));
    edge = machine.brush(color_t((s.follows ? s.color : s.outlineColor) & 0x0f), true);
  }

  int next()
  {
    if (s.position < length)
      return text[s.position++];
    s.position = length + 1;
    return 0;
  }

  int argument() { return digit(uint8_t(next())); }
  bool over() const { return s.position > length; }

  void reach()
  {
    s.right = std::max(s.right, s.x);
    s.lowest = std::max(s.lowest, s.y);
  }

  void useDefaultFont()
  {
    s.flags &= ~CUSTOM;
    s.width = FONT_WIDTH;
    s.wideWidth = FONT_WIDE_WIDTH;
    s.height = FONT_HEIGHT;
    s.offsetX = s.offsetY = 0;
    s.tab = TAB_WIDTH;
  }

  void useCustomFont()
  {
    const uint8_t* font = ram + CUSTOM_FONT;
    s.flags |= CUSTOM;
    s.width = font[0];
    s.wideWidth = font[1];
    s.height = font[2];
    s.offsetX = font[3];
    s.offsetY = font[4];
    s.tab = font[6] ? font[6] : TAB_WIDTH;
  }

  void begin()
  {
    const uint8_t* defaults = ram + TEXT_ATTRIBUTES;

    s.flags = BORDER;
    if (defaults[0] & ENABLED)
      s.flags = defaults[0] & ~(ENABLED | CUSTOM);

    if ((defaults[0] & (ENABLED | CUSTOM)) == (ENABLED | CUSTOM))
      useCustomFont();
    else
      useDefaultFont();

    if (defaults[1] & 0x0f) s.width = defaults[1] & 0x0f;
    if (defaults[1] >> 4) s.height = defaults[1] >> 4;
    if (defaults[2] & 0x0f) s.wideWidth = defaults[2] & 0x0f;
    if (defaults[2] >> 4) s.tab = ((defaults[2] >> 4) + 1) * 4;
    if (defaults[3] & 0x0f) s.offsetX = defaults[3] & 0x0f;
    if (defaults[3] >> 4) s.offsetY = defaults[3] >> 4;

    s.homeX = s.right = s.x;
    s.homeY = s.lowest = s.y;
    s.repeat = 1;
    s.started = true;
  }

  void newline()
  {
    s.y += s.lineHeight ? s.lineHeight : s.height;
    s.x = s.homeX;
    s.lineHeight = 0;
    if (s.y - target.cy - s.shift > LAST_LINE)
      s.shift += FONT_HEIGHT;
  }

  void block(const Brush& brush, coord_t x, coord_t y)
  {
    const bool whole = !(s.flags & STRIPEY);
    const coord_t w = whole && (s.flags & WIDE) ? 2 : 1, h = whole && (s.flags & TALL) ? 2 : 1;
    for (coord_t line = 0; line < h; ++line)
      for (coord_t column = 0; column < w; ++column)
        raster::dot(target, brush, x + column, y + line);
  }

  void surround(const uint8_t* rows, coord_t columns, coord_t lines, coord_t x, coord_t y)
  {
    constexpr int SIZE = GLYPH_SIZE * 2 + 2;
    uint32_t inside[SIZE] = {}, around[SIZE] = {};
    const int across = s.flags & WIDE ? 2 : 1, down = s.flags & TALL ? 2 : 1;
    const uint32_t wide = across == 2 && !(s.flags & STRIPEY) ? 3 : 1;
    const int tall = down == 2 && !(s.flags & STRIPEY) ? 2 : 1;

    for (int row = 0; row < lines; ++row)
      for (int column = 0; column < columns; ++column)
        if ((rows[row] >> column) & 1)
          for (int line = 0; line < tall; ++line)
            inside[1 + row * down + line] |= wide << (1 + column * across);

    for (int neighbour = 0; neighbour < 8; ++neighbour)
      if (s.outline & (1 << neighbour))
      {
        const int cell = neighbour < 4 ? neighbour : neighbour + 1, dx = cell % 3 - 1, dy = cell / 3 - 1;
        for (int row = std::max(0, -dy); row < SIZE - std::max(0, dy); ++row)
          around[row + dy] |= dx < 0 ? inside[row] >> 1 : inside[row] << dx;
      }

    for (int row = 0; row < SIZE; ++row)
      for (uint32_t bits = around[row] & ~inside[row], column = 0; bits; bits >>= 1, ++column)
        if (bits & 1)
          raster::dot(target, edge, x + coord_t(column) - 1, y + row - 1);
  }

  void stamp(const uint8_t* rows, coord_t w, coord_t h, bool padded)
  {
    const coord_t across = s.flags & WIDE ? 2 : 1, down = s.flags & TALL ? 2 : 1;
    const coord_t border = padded && (s.flags & BORDER) ? 1 : 0;
    const coord_t x = s.x + s.offsetX - target.cx, y = s.y + s.offsetY - target.cy;

    if (x - 2 >= target.x1 || y - 2 >= target.y1 || x + w * across + 2 <= target.x0 || y + h * down + 2 <= target.y0)
      return;

    if (s.flags & SOLID)
      for (coord_t line = y - border * down; line < y + h * down; ++line)
        raster::span(target, paper, x - border * across, x + w * across - 1, line);

    const auto set = [&](coord_t column, coord_t row) {
      return column >= 0 && row >= 0 && column < GLYPH_SIZE && row < GLYPH_SIZE && ((rows[row] >> column) & 1);
    };

    if (s.flags & INVERT)
    {
      for (coord_t row = -border; row < h; ++row)
        for (coord_t column = -border; column < w; ++column)
          if (!set(column, row))
            block(ink, x + column * across, y + row * down);
      return;
    }

    const coord_t columns = std::min(w, GLYPH_SIZE), lines = std::min(h, GLYPH_SIZE);
    const uint8_t kept = uint8_t((1 << columns) - 1);

    if (s.outline)
      surround(rows, columns, lines, x, y);
    if (s.outline && s.hollow)
      return;

    for (coord_t row = 0; row < lines; ++row)
    {
      uint8_t bits = rows[row] & kept;
      for (coord_t column = 0; bits; ++column, bits >>= 1)
        if (bits & 1)
          block(ink, x + column * across, y + row * down);
    }

    if (s.underline)
      for (coord_t line = y + (h - 1) * down; line < y + h * down; ++line)
        raster::span(target, ink, x, x + w * across - 1, line);
  }

  void advance(coord_t w, coord_t h)
  {
    s.lastX = s.x;
    s.lastY = s.y;
    s.lastWidth = w;
    s.x += w * (s.flags & WIDE ? 2 : 1);
    h *= s.flags & TALL ? 2 : 1;
    s.lineHeight = std::max(s.lineHeight, h);
    s.shift = std::max(s.shift, s.y + s.offsetY + h - target.cy - coord_t(gfx::SCREEN_HEIGHT));
    reach();

    if (s.decorating)
    {
      s.x = s.savedX;
      s.y = s.savedY;
      s.decorating = false;
    }
    s.wait = s.delay;
  }

  void character(uint8_t c)
  {
    const bool custom = s.flags & CUSTOM;
    const uint8_t* rows = custom ? ram + CUSTOM_FONT + c * GLYPH_SIZE : gfx::FONT[c];
    coord_t w = c < 0x80 ? s.width : s.wideWidth;
    coord_t raise = 0;

    if (custom && (ram[CUSTOM_FONT + 5] & 0x01))
    {
      const uint8_t adjust = (ram[CUSTOM_FONT + 8 + (c - 16) / 2] >> ((c & 1) ? 4 : 0)) & 0x0f;
      w = std::max<coord_t>(0, w + ((adjust & 0x07) ^ 0x04) - 0x04);
      raise = adjust >> 3;
    }

    if (s.wrap && s.x + w > s.wrap)
      newline();

    s.y -= raise;
    stamp(rows, w, s.height, true);
    s.y += raise;
    advance(w, s.height);
  }

  void glyph(bool binary, bool padded)
  {
    const size_t size = binary ? GLYPH_SIZE : GLYPH_SIZE * 2;
    if (length - std::min(length, s.position) < size)
      return;

    uint8_t rows[GLYPH_SIZE];
    for (uint8_t& row : rows)
    {
      if (binary)
        row = uint8_t(next());
      else
      {
        row = uint8_t(hex(uint8_t(next())) << 4);
        row |= hex(uint8_t(next()));
      }
    }
    stamp(rows, GLYPH_SIZE, GLYPH_SIZE, padded);
    advance(GLYPH_SIZE, GLYPH_SIZE);
  }

  uint32_t number(int digits)
  {
    uint32_t value = 0;
    while (digits-- > 0)
      value = (value << 4) | uint32_t(hex(uint8_t(next())));
    return value;
  }

  void pokes(bool counted)
  {
    uint32_t to = number(4);
    uint32_t count = counted ? number(4) : UINT32_MAX;
    for (; count > 0 && s.position < length; --count, ++to)
      if (to < 0x10000)
        ram[to] = uint8_t(next());
    if (!counted)
      s.position = length + 1;
    refresh();
  }

  void toggle(uint8_t flags, bool off) { s.flags = off ? s.flags & ~flags : s.flags | flags; }

  void special()
  {
    int c = next();
    const bool off = c == '-';
    if (off)
      c = next();

    switch (c)
    {
      case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8': case '9':
        s.wait = 1 << (c - '1');
        break;
      case 'c':
        machine.cls(color_t(argument() & 0x0f));
        s.x = s.y = 0;
        refresh();
        break;
      case 'd': s.delay = argument(); break;
      case 'g': s.x = s.homeX; s.y = s.homeY; break;
      case 'h': s.homeX = s.x; s.homeY = s.y; break;
      case 'j':
        s.x = argument() * 4;
        s.y = argument() * 4;
        reach();
        break;
      case 'o':
      {
        const int color = next();
        s.hollow = color == '!';
        s.follows = color == '!' || color == '$';
        s.outlineColor = uint8_t(digit(uint8_t(color)));
        s.outline = uint8_t(number(2));
        refresh();
        break;
      }
      case 'r': s.wrap = argument() * 4; break;
      case 's': s.tab = argument() * 4; break;
      case 'u': s.underline = !off; break;
      case 'x': s.width = argument(); s.wideWidth = s.width + FONT_WIDE_WIDTH - FONT_WIDTH; break;
      case 'y': s.height = argument(); break;
      case 'w': toggle(WIDE, off); break;
      case 't': toggle(TALL, off); break;
      case '=': toggle(STRIPEY, off); break;
      case 'p': toggle(WIDE | TALL | STRIPEY, off); break;
      case 'i': toggle(INVERT, off); break;
      case 'b': toggle(BORDER, off); break;
      case '#': toggle(SOLID, off); break;
      case '@': pokes(true); break;
      case '!': pokes(false); break;
      case '.': glyph(true, false); break;
      case ':': glyph(false, false); break;
      case ',': glyph(true, true); break;
      case ';': glyph(false, true); break;
      default: break;
    }
  }

  uint8_t peek() const { return s.position < length ? text[s.position] : 0; }

  static bool ends(uint8_t c) { return c == 0 || c == ' ' || c == '\n'; }

  void beep()
  {
#if SOUND_ENABLED
    sfx::APU& sound = machine._sound;

    if (peek() >= '0' && peek() <= '9')
    {
      int index = next() - '0';
      if (peek() >= '0' && peek() <= '9')
        index = index * 10 + next() - '0';
      while (!ends(peek()))
        next();
      if (peek() == ' ')
        next();
      sound.play(index & 63, -1, 0, 0);
      return;
    }

    int index = 63;
    for (int candidate = 63; candidate >= 60; --candidate)
    {
      bool busy = false;
      for (int channel = 0; channel < int(sfx::APU::CHANNEL_COUNT); ++channel)
        busy |= sound.channelSound(channel) == candidate;
      if (!busy)
      {
        index = candidate;
        break;
      }
    }

    uint8_t* data = ram + SOUNDS + index * SOUND_SIZE;
    std::memset(data, 0, SOUND_SIZE);

    static constexpr uint8_t SEMITONES[7] = { 9, 11, 0, 2, 4, 5, 7 };
    int speed = 4, octave = 3, instrument = 5, volume = 5, effect = 0, notes = 0;
    bool silent = false;

    for (;; )
    {
      if (peek() == 's') { next(); speed = argument(); }
      else if (peek() == 'l') { next(); data[66] = uint8_t(argument()); data[67] = uint8_t(argument()); }
      else if (peek() == 'z') { next(); data[64] = uint8_t(argument() * 2); }
      else break;
    }

    while (notes < SOUND_NOTES && !ends(peek()))
    {
      const uint8_t c = uint8_t(next());
      if (c == 'i') { instrument = argument(); silent = true; }
      else if (c == 'v') { volume = argument(); silent = true; }
      else if (c == 'x') { effect = argument(); silent = true; }
      else if (c == '.') ++notes;
      else
      {
        int pitch = c >= 'a' && c <= 'g' ? SEMITONES[c - 'a'] : 0;
        if (c >= 'a' && c <= 'g' && (peek() == '#' || peek() == '-'))
          pitch += next() == '#' ? 1 : -1;
        if (peek() >= '0' && peek() <= '5')
          octave = next() - '0';
        pitch = std::max(0, std::min(63, pitch + octave * 12));
        const uint16_t note = uint16_t(pitch | (instrument & 7) << 6 | (volume & 7) << 9 | (effect & 7) << 12);
        data[notes * 2] = uint8_t(note);
        data[notes * 2 + 1] = uint8_t(note >> 8);
        ++notes;
      }
    }

    if (peek() == ' ' || notes == SOUND_NOTES)
      next();

    if (notes == 0 && !silent)
    {
      data[0] = 46;
      data[1] = 10;
      speed = 16;
    }
    data[65] = uint8_t(speed);
    sound.play(index, -1, 0, 0);
#else
    while (!ends(peek()))
      next();
#endif
  }

  void step(uint8_t c)
  {
    if (c >= 16)
      return character(c);

    switch (c)
    {
      case 0: s.position = length + 1; break;
      case 1: s.repeat = argument(); break;
      case 2:
        s.background = uint8_t(argument());
        s.flags |= SOLID;
        paper = machine.brush(color_t(s.background));
        break;
      case 3: s.x += argument() - 16; reach(); break;
      case 4: s.y += argument() - 16; reach(); break;
      case 5: s.x += argument() - 16; s.y += argument() - 16; reach(); break;
      case 6: special(); break;
      case 7: beep(); break;
      case 8: s.x -= (s.lastWidth ? s.lastWidth : s.width) * (s.flags & WIDE ? 2 : 1); break;
      case 9:
      {
        const coord_t from = (s.flags & CUSTOM) && (ram[CUSTOM_FONT + 5] & 0x02) ? s.homeX : 0;
        if (s.tab > 0)
          s.x = from + ((s.x - from) / s.tab + 1) * s.tab;
        reach();
        break;
      }
      case 10: newline(); break;
      case 11:
      {
        const int offset = argument();
        s.savedX = s.x;
        s.savedY = s.y;
        s.x = s.lastX + (offset & 3) - 2;
        s.y = s.lastY + (offset >> 2) - 8;
        s.decorating = true;
        break;
      }
      case 12:
        s.color = uint8_t(argument());
        refresh();
        break;
      case 13: s.x = s.homeX; break;
      case 14: useCustomFont(); break;
      case 15: useDefaultFont(); break;
      default: break;
    }
  }

  void scroll()
  {
    if (s.shift <= 0)
      return;

    uint8_t* pixels = target.pixels;
    const size_t moved = size_t(std::min<coord_t>(s.shift, gfx::SCREEN_HEIGHT)) * gfx::SCREEN_PITCH;
    std::memmove(pixels, pixels + moved, gfx::BYTES_PER_SCREEN - moved);
    std::memset(pixels + gfx::BYTES_PER_SCREEN - moved, 0, moved);
    s.y -= s.shift;
  }

  void finish()
  {
    if (s.position == length)
      newline();
    if (s.scrolls && !(ram[address::DRAW_FLAGS] & NO_SCROLL))
      scroll();
    s.lowest = std::max(s.lowest, s.y);

    *memory.cursor() = { uint8_t(s.x), uint8_t(s.y) };
    memory.penColor()->value = s.color;
  }

  bool run(bool canWait)
  {
    if (!s.started)
      begin();

    while (s.position < length)
    {
      const uint8_t c = text[s.position++];
      const size_t after = s.position;
      const int times = s.repeat;
      s.repeat = 1;

      for (int i = 0; i < times; ++i)
      {
        s.position = after;
        step(c);
        if (over())
          break;
      }

      if (s.wait > 0)
      {
        if (canWait && !over())
        {
          s.waited = true;
          return false;
        }
        s.wait = 0;
      }
    }

    finish();
    return true;
  }
};

bool Machine::print(PrintState& state, const char* text, size_t length, bool canWait)
{
  return Writer(*this, state, text, length).run(canWait);
}
