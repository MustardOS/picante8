#include <cstring>
#include <vector>
#include "machine.h"
#include "raster.h"

#include <algorithm>
#include <cmath>

using namespace retro8;
using raster::put;
using raster::dot;
using raster::span;

Machine::Target Machine::target()
{
  const auto* clip = _memory.clipRect();
  const auto* camera = _memory.camera();
  Target t;
  t.pixels = reinterpret_cast<uint8_t*>(_memory.screenData());
  t.cx = camera->x();
  t.cy = camera->y();
  t.x0 = clip->x0;
  t.y0 = clip->y0;
  t.x1 = std::min<coord_t>(clip->x1, gfx::SCREEN_WIDTH);
  t.y1 = std::min<coord_t>(clip->y1, gfx::SCREEN_HEIGHT);
  return t;
}

namespace
{
  constexpr uint16_t SPREAD[16] = {
    0x0000, 0xf000, 0x0f00, 0xff00, 0x00f0, 0xf0f0, 0x0ff0, 0xfff0, 0x000f, 0xf00f, 0x0f0f, 0xff0f, 0x00ff, 0xf0ff, 0x0fff, 0xffff
  };

  constexpr uint8_t FILL_TRANSPARENT = 0x01, FILL_SPRITES = 0x02, FILL_GLOBAL = 0x04;

  void around(const Machine::Target& t, const Machine::Brush& brush, coord_t x0, coord_t x1, coord_t y)
  {
    span(t, brush, t.x0, x0 - 1, y);
    span(t, brush, x1 + 1, t.x1 - 1, y);
  }
}

Machine::Brush Machine::brush(color_t color, bool plain)
{
  const uint8_t* ram = _memory.base();
  const uint8_t* fill = ram + address::FILL_PATTERN;
  const gfx::palette_t* palette = _memory.paletteAt(gfx::DRAW_PALETTE_INDEX);
  const uint16_t pattern = plain ? 0 : uint16_t(fill[0] | (fill[1] << 8));
  const uint8_t planes = bitplanes();

  uint8_t low = palette->get(color_t(color & 0x0f)), high = palette->get(color_t((color >> 4) & 0x0f));
  if (fill[2] & FILL_GLOBAL)
  {
    const uint8_t both = ram[0x5f60 + low];
    low = both & 0x0f;
    high = both >> 4;
  }

  uint16_t mask = 0xffff;
  if (planes)
  {
    low &= planes >> 4;
    high &= planes >> 4;
    mask = uint16_t((planes & 0x0f) * 0x1111);
  }

  Brush out;
  for (int line = 0; line < 4; ++line)
  {
    const uint16_t set = pattern ? SPREAD[(pattern >> (12 - line * 4)) & 0x0f] : 0;
    out.value[line] = uint16_t((low * 0x1111 & ~set) | (high * 0x1111 & set));
    out.mask[line] = (fill[2] & FILL_TRANSPARENT) ? uint16_t(mask & ~set) : mask;
  }
  return out;
}

void Machine::color(color_t color)
{
  gfx::color_byte_t* penColor = _memory.penColor();
  penColor->low(color);
}

void Machine::cls(color_t color)
{
  const auto ink = color_t(color & 0x0f);
  std::fill_n(_memory.screenData(), gfx::BYTES_PER_SCREEN, gfx::color_byte_t(ink, ink));

  _memory.clipRect()->reset();
  *_memory.cursor() = { 0, 0 };
}

void Machine::pset(coord_t x, coord_t y, color_t color)
{
  const Target t = target();
  dot(t, brush(color), x - t.cx, y - t.cy);
}

color_t Machine::pget(coord_t x, coord_t y)
{
  x -= memory().camera()->x();
  y -= memory().camera()->y();

  if (x < 0 || y < 0 || x >= (coord_t)gfx::SCREEN_WIDTH || y >= (coord_t)gfx::SCREEN_HEIGHT)
    return static_cast<color_t>(0);
  return _memory.screenData(x, y)->get(x);
}

namespace
{
  template<typename Plot> void walk(coord_t a0, coord_t b0, coord_t a1, coord_t b1, coord_t first, coord_t last, bool tall, Plot plot)
  {
    if (a0 > a1)
    {
      std::swap(a0, a1);
      std::swap(b0, b1);
    }

    const int64_t rise = int64_t(b1 - b0) * 65536, run = std::max(1, a1 - a0);
    const int64_t step = rise >= 0 || tall ? rise / run : -((-rise + run - 1) / run);
    int64_t at = int64_t(b0) * 65536 + 0x8000;

    if (a0 < first)
    {
      at += step * (first - a0);
      a0 = first;
    }
    for (a1 = std::min(a1, last - 1); a0 <= a1; ++a0, at += step)
      plot(a0, coord_t(at >> 16));
  }
}

void Machine::line(coord_t x0, coord_t y0, coord_t x1, coord_t y1, color_t color)
{
  const Target t = target();
  const Brush b = brush(color);

  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;

  if (y0 == y1)
    span(t, b, std::min(x0, x1), std::max(x0, x1), y0);
  else if (std::abs(x1 - x0) >= std::abs(y1 - y0))
    walk(x0, y0, x1, y1, t.x0, t.x1, false, [&](coord_t x, coord_t y) { dot(t, b, x, y); });
  else
    walk(y0, x0, y1, x1, t.y0, t.y1, true, [&](coord_t y, coord_t x) { dot(t, b, x, y); });
}

void Machine::rect(coord_t x0, coord_t y0, coord_t x1, coord_t y1, color_t color)
{
  const Target t = target();
  const Brush b = brush(color);

  if (x0 > x1) std::swap(x0, x1);
  if (y0 > y1) std::swap(y0, y1);
  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;

  span(t, b, x0, x1, y0);
  span(t, b, x0, x1, y1);
  for (coord_t y = std::max(y0 + 1, t.y0), end = std::min(y1, t.y1); y < end; ++y)
  {
    dot(t, b, x0, y);
    dot(t, b, x1, y);
  }
}

void Machine::rectfill(coord_t x0, coord_t y0, coord_t x1, coord_t y1, color_t color, bool inverted)
{
  const Target t = target();
  const Brush b = brush(color);

  if (x0 > x1) std::swap(x0, x1);
  if (y0 > y1) std::swap(y0, y1);
  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;

  if (inverted)
  {
    for (coord_t y = t.y0; y < t.y1; ++y)
      if (y < y0 || y > y1)
        span(t, b, t.x0, t.x1 - 1, y);
      else
        around(t, b, x0, x1, y);
    return;
  }

  for (coord_t y = std::max(y0, t.y0), end = std::min(y1 + 1, t.y1); y < end; ++y)
    span(t, b, x0, x1, y);
}

namespace
{
  template<typename Step> void eighth(coord_t r, Step step)
  {
    int64_t d = 3 - 2 * int64_t(r);
    for (coord_t x = 0, y = r; x <= y; ++x)
    {
      const bool inward = d > 0;
      step(x, y, inward || x + 1 > y);
      if (inward)
      {
        --y;
        d += 4 * int64_t(x - y) + 6;
      }
      else
        d += 4 * int64_t(x) + 6;
    }
  }
}

void Machine::circ(coord_t x0, coord_t y0, coord_t x1, coord_t y1, amount_t r, color_t color)
{
  const Target t = target();
  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;
  if (r < 0 || x1 + r < t.x0 || x0 - r >= t.x1 || y1 + r < t.y0 || y0 - r >= t.y1)
    return;

  const Brush b = brush(color);
  eighth(r, [&](coord_t x, coord_t y, bool) {
    dot(t, b, x1 + x, y1 + y);
    dot(t, b, x0 - x, y1 + y);
    dot(t, b, x1 + x, y0 - y);
    dot(t, b, x0 - x, y0 - y);
    dot(t, b, x1 + y, y1 + x);
    dot(t, b, x0 - y, y1 + x);
    dot(t, b, x1 + y, y0 - x);
    dot(t, b, x0 - y, y0 - x);
  });
}

void Machine::circfill(coord_t x0, coord_t y0, coord_t x1, coord_t y1, amount_t r, color_t color, bool inverted)
{
  const Target t = target();
  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;
  if (r < 0 || (!inverted && (x1 + r < t.x0 || x0 - r >= t.x1 || y1 + r < t.y0 || y0 - r >= t.y1)))
    return;

  const Brush b = brush(color);
  const auto row = [&](coord_t offset, coord_t half) {
    if (inverted)
    {
      around(t, b, x0 - half, x1 + half, y1 + offset);
      if (offset || y0 != y1)
        around(t, b, x0 - half, x1 + half, y0 - offset);
    }
    else
    {
      span(t, b, x0 - half, x1 + half, y1 + offset);
      if (offset || y0 != y1)
        span(t, b, x0 - half, x1 + half, y0 - offset);
    }
  };

  eighth(r, [&](coord_t x, coord_t y, bool last) {
    row(x, y);
    if (last && y > x)
      row(y, x);
  });

  if (inverted)
    for (coord_t y = t.y0; y < t.y1; ++y)
      if (y < y0 - r || y > y1 + r)
        span(t, b, t.x0, t.x1 - 1, y);
}

namespace
{
  template<typename Plot> void quarter(coord_t a, coord_t b, Plot plot)
  {
    const double w = std::max(double(a), 1e-9), h = std::max(double(b), 1e-9);
    const double diagonal = std::sqrt(w * w + h * h);
    const double columns = w * w / diagonal + 0.5, rows = h * h / diagonal + 0.5;

    for (coord_t x = 0; x <= a && x < columns; ++x)
      plot(x, coord_t(h * std::sqrt(std::max(0.0, 1.0 - (x / w) * (x / w))) + 0.5));
    for (coord_t y = 0; y <= b && y < rows; ++y)
      plot(coord_t(w * std::sqrt(std::max(0.0, 1.0 - (y / h) * (y / h))) + 0.5), y);
  }
}

void Machine::oval(coord_t x0, coord_t y0, coord_t x1, coord_t y1, color_t color)
{
  const Target t = target();
  const Brush brush = this->brush(color);

  if (x0 > x1) std::swap(x0, x1);
  if (y0 > y1) std::swap(y0, y1);
  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;
  if (x1 < t.x0 || x0 >= t.x1 || y1 < t.y0 || y0 >= t.y1)
    return;

  const coord_t a = (x1 - x0) / 2, b = (y1 - y0) / 2;
  quarter(a, b, [&](coord_t x, coord_t y) {
    dot(t, brush, x0 + a - x, y0 + b - y);
    dot(t, brush, x1 - a + x, y0 + b - y);
    dot(t, brush, x0 + a - x, y1 - b + y);
    dot(t, brush, x1 - a + x, y1 - b + y);
  });
}

void Machine::ovalfill(coord_t x0, coord_t y0, coord_t x1, coord_t y1, color_t color, bool inverted)
{
  const Target t = target();
  const Brush brush = this->brush(color);

  if (x0 > x1) std::swap(x0, x1);
  if (y0 > y1) std::swap(y0, y1);
  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;
  if (!inverted && (x1 < t.x0 || x0 >= t.x1 || y1 < t.y0 || y0 >= t.y1))
    return;

  const coord_t a = (x1 - x0) / 2, b = (y1 - y0) / 2;
  _half.assign(b + 1, -1);
  quarter(a, b, [&](coord_t x, coord_t y) { _half[y] = std::max(_half[y], x); });

  for (coord_t y = t.y0; y < t.y1; ++y)
  {
    const coord_t offset = y <= y0 + b ? y0 + b - y : y - (y1 - b);
    if (offset >= 0 && offset <= b && _half[offset] >= 0)
    {
      if (inverted)
        around(t, brush, x0 + a - _half[offset], x1 - a + _half[offset], y);
      else
        span(t, brush, x0 + a - _half[offset], x1 - a + _half[offset], y);
    }
    else if (inverted)
      span(t, brush, t.x0, t.x1 - 1, y);
  }
}

Machine::Ink Machine::ink(bool mapped)
{
  const uint8_t* ram = _memory.base();
  const uint8_t* fill = ram + address::FILL_PATTERN;
  const gfx::palette_t* palette = _memory.paletteAt(gfx::DRAW_PALETTE_INDEX);
  const uint8_t planes = bitplanes();
  static constexpr uint8_t UNTOUCHED[16] = { 0x10, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

  Ink out;
  out.patterned = (fill[2] & FILL_SPRITES) != 0;
  out.plain = !planes && !out.patterned && std::memcmp(ram + address::PALETTES, UNTOUCHED, sizeof(UNTOUCHED)) == 0;
  out.pattern = out.patterned ? uint16_t(fill[0] | (fill[1] << 8)) : 0;
  if (out.plain)
    return out;

  for (int i = 0; i < 16; ++i)
  {
    uint8_t low = palette->get(color_t(i)), high = low;
    if (out.patterned)
    {
      if (!mapped)
        low = uint8_t(i);
      high = ram[0x5f60 + low] >> 4;
      low = ram[0x5f60 + low] & 0x0f;
    }
    const uint8_t mask = palette->transparent(color_t(i)) ? 0 : (planes ? planes & 0x0f : 0x0f);
    const uint8_t keep = planes ? planes >> 4 : 0x0f;
    out.value[i] = low & keep;
    out.value[i + 16] = high & keep;
    out.mask[i] = mask;
    out.mask[i + 16] = (fill[2] & FILL_TRANSPARENT) ? 0 : mask;
  }
  return out;
}

namespace
{
  inline void inkDot(uint8_t* row, const Machine::Ink& ink, coord_t x, coord_t y, uint8_t colour)
  {
    const int to = (x & 1) * 4;
    if (ink.plain)
    {
      if (colour)
        put(row[x >> 1], uint8_t(colour << to), uint8_t(0x0f << to));
      return;
    }
    if (ink.pattern & (0x8000 >> (((y & 3) << 2) | (x & 3))))
      colour |= 0x10;
    put(row[x >> 1], uint8_t(ink.value[colour] << to), uint8_t(ink.mask[colour] << to));
  }

  inline void inkEight(uint8_t* row, const Machine::Ink& ink, coord_t x, coord_t y, uint32_t pixels, coord_t from, coord_t to)
  {
    uint32_t mask;
    if (ink.plain)
    {
      mask = pixels | (pixels >> 1);
      mask = ((mask | (mask >> 2)) & 0x11111111) * 15;
    }
    else
    {
      const uint32_t set = ink.pattern ? uint32_t((ink.pattern << ((y & 3) * 4)) & 0xf000) >> 12 : 0;
      uint32_t value = 0;
      mask = 0;
      for (int i = 0; i < 8; ++i)
      {
        const uint8_t colour = uint8_t(((pixels >> (i * 4)) & 0x0f) | (((set >> (3 - ((x + i) & 3))) & 1) << 4));
        value |= uint32_t(ink.value[colour]) << (i * 4);
        mask |= uint32_t(ink.mask[colour]) << (i * 4);
      }
      pixels = value;
    }

    if (from > 0 || to < 8)
      mask &= uint32_t(((uint64_t(1) << ((to - from) * 4)) - 1) << (from * 4));

    const int shift = (x & 1) * 4;
    uint64_t wideMask = uint64_t(mask) << shift, wideValue = uint64_t(pixels) << shift;
    for (coord_t at = x >> 1; wideMask; ++at, wideMask >>= 8, wideValue >>= 8)
      if (wideMask & 0xff)
        put(row[at], uint8_t(wideValue), uint8_t(wideMask));
  }

  inline uint32_t eightPixels(const uint8_t* source, bool flip)
  {
    uint32_t pixels = source[0] | (source[1] << 8) | (source[2] << 16) | (uint32_t(source[3]) << 24);
    if (flip)
    {
      pixels = ((pixels >> 4) & 0x0f0f0f0f) | ((pixels & 0x0f0f0f0f) << 4);
      pixels = ((pixels >> 8) & 0x00ff00ff) | ((pixels & 0x00ff00ff) << 8);
      pixels = (pixels >> 16) | (pixels << 16);
    }
    return pixels;
  }

  void sprite(const Machine::Target& t, const Machine::Ink& ink, const uint8_t* source, coord_t x, coord_t y, coord_t w, coord_t h, bool flipX, bool flipY)
  {
    const coord_t top = std::max(y, t.y0), bottom = std::min(y + h, t.y1);
    if (x >= t.x1 || x + w <= t.x0)
      return;

    for (coord_t line = top; line < bottom; ++line)
    {
      const uint8_t* from = source + (flipY ? h - 1 - (line - y) : line - y) * gfx::SPRITE_SHEET_PITCH;
      uint8_t* row = t.pixels + line * gfx::SCREEN_PITCH;

      if (w == 8)
      {
        inkEight(row, ink, x, line, eightPixels(from, flipX), std::max(0, t.x0 - x), std::min(8, t.x1 - x));
        continue;
      }

      for (coord_t at = std::max(0, t.x0 - x), end = std::min(w, t.x1 - x); at < end;)
      {
        const coord_t column = flipX ? w - 1 - at : at;
        if (end - at >= 8 && (flipX ? (column & 7) == 7 : (column & 7) == 0))
        {
          inkEight(row, ink, x + at, line, eightPixels(from + (column >> 3) * 4, flipX), 0, 8);
          at += 8;
          continue;
        }
        inkDot(row, ink, x + at, line, (from[column >> 1] >> ((column & 1) * 4)) & 0x0f);
        ++at;
      }
    }
  }
}

void Machine::spr(index_t idx, coord_t x, coord_t y)
{
  const Target t = target();
  sprite(t, ink(), reinterpret_cast<const uint8_t*>(_memory.spriteAt(idx)), x - t.cx, y - t.cy, gfx::SPRITE_WIDTH, gfx::SPRITE_HEIGHT, false, false);
}

void Machine::spr(index_t idx, coord_t x, coord_t y, float sw, float sh, bool flipX, bool flipY)
{
  const Target t = target();
  const coord_t w = std::min<coord_t>(sw * gfx::SPRITE_WIDTH, gfx::SPRITE_SHEET_WIDTH - (idx % gfx::SPRITES_PER_SPRITE_SHEET_ROW) * gfx::SPRITE_WIDTH);
  const coord_t h = std::min<coord_t>(sh * gfx::SPRITE_HEIGHT, gfx::SPRITE_SHEET_HEIGHT - (idx / gfx::SPRITES_PER_SPRITE_SHEET_ROW) * gfx::SPRITE_HEIGHT);

  if (w > 0 && h > 0)
    sprite(t, ink(), reinterpret_cast<const uint8_t*>(_memory.spriteAt(idx)), x - t.cx, y - t.cy, w, h, flipX, flipY);
}

namespace
{
  struct Sampler
  {
    int64_t start, step;
    coord_t first, last;

    Sampler(coord_t from, coord_t size, coord_t target, coord_t sheet, bool flip)
    {
      const int64_t low = int64_t(std::max(from, 0)) << 16, high = int64_t(std::min(from + size, sheet)) * 65536;
      step = (int64_t(size) << 16) / target;
      start = int64_t(from) * 65536 + step / 2;
      first = start < 0 ? coord_t((-start + step - 1) / step) : 0;
      start += step * first;
      last = start < high ? coord_t(std::min<int64_t>(target, first + (high - start + step - 1) / step)) : first;
      if (flip)
      {
        start = high - (start - low) - 1;
        step = -step;
      }
      start -= step * first;
    }

    coord_t operator()(coord_t at) const { return coord_t((start + step * at) >> 16); }
  };
}

void Machine::sspr(coord_t sx, coord_t sy, coord_t sw, coord_t sh, coord_t dx, coord_t dy, coord_t dw, coord_t dh, bool flipX, bool flipY)
{
  if (dw < 0)
  {
    dw = -dw;
    dx -= dw;
    flipX = !flipX;
  }
  if (dh < 0)
  {
    dh = -dh;
    dy -= dh;
    flipY = !flipY;
  }
  if (sw <= 0 || sh <= 0 || sw > (coord_t)gfx::SPRITE_SHEET_WIDTH || sh > (coord_t)gfx::SPRITE_SHEET_HEIGHT || dw == 0 || dh == 0)
    return;

  const Target t = target();
  dx -= t.cx;
  dy -= t.cy;

  const Sampler across(sx, sw, dw, gfx::SPRITE_SHEET_WIDTH, flipX), down(sy, sh, dh, gfx::SPRITE_SHEET_HEIGHT, flipY);
  const coord_t left = std::max(across.first, t.x0 - dx), right = std::min(across.last, t.x1 - dx);
  const coord_t top = std::max(down.first, t.y0 - dy), bottom = std::min(down.last, t.y1 - dy);
  if (left >= right || top >= bottom)
    return;

  const Ink ink = this->ink();
  const uint8_t* sheet = reinterpret_cast<const uint8_t*>(_memory.spriteSheet());
  uint8_t columns[gfx::SCREEN_WIDTH];
  for (coord_t x = left; x < right; ++x)
    columns[x - left] = uint8_t(across(x) & 0x7f);

  for (coord_t y = top; y < bottom; ++y)
  {
    const uint8_t* source = sheet + (down(y) & 0x7f) * gfx::SPRITE_SHEET_PITCH;
    uint8_t* row = t.pixels + (dy + y) * gfx::SCREEN_PITCH;
    for (coord_t x = left; x < right; ++x)
    {
      const uint8_t column = columns[x - left];
      inkDot(row, ink, dx + x, dy + y, (source[column >> 1] >> ((column & 1) * 4)) & 0x0f);
    }
  }
}

void Machine::tline(coord_t x0, coord_t y0, coord_t x1, coord_t y1, uint32_t mx, uint32_t my, uint32_t mdx, uint32_t mdy, int bits, sprite_flags_t layer)
{
  const Target t = target();
  const Ink ink = this->ink(false);
  const uint8_t* ram = _memory.base();
  const uint8_t* sheet = reinterpret_cast<const uint8_t*>(_memory.spriteSheet());
  const auto mask = [](uint8_t tiles) { return (tiles ? tiles : 256) * 8 - 1; };
  const int32_t maskX = mask(ram[0x5f38]), maskY = mask(ram[0x5f39]);
  const coord_t offsetX = ram[0x5f3a], offsetY = ram[0x5f3b];
  const coord_t width = _memory.mapWidth(), height = _memory.mapHeight();
  const uint8_t* rows[2] = { _memory.spriteInTileMap(0, 0), _memory.legacyMap() ? _memory.spriteInTileMap(0, 32) - 32 * width : nullptr };
  const bool everything = (ram[address::DRAW_FLAGS] & 0x08) != 0;

  x0 -= t.cx; x1 -= t.cx;
  y0 -= t.cy; y1 -= t.cy;

  const auto plot = [&](coord_t x, coord_t y, uint32_t mapX, uint32_t mapY) {
    const int32_t u = (int32_t(mapX) >> bits) & maskX, v = (int32_t(mapY) >> bits) & maskY;
    const coord_t tx = (u >> 3) + offsetX, ty = (v >> 3) + offsetY;
    if (tx >= width || ty >= height)
      return;
    const uint8_t tile = rows[rows[1] && ty >= 32][ty * width + tx];
    if ((!tile && !everything) || (layer && !(layer & ram[address::SPRITE_FLAGS + tile])))
      return;
    const uint32_t sx = (tile & 0x0f) * 8 + (u & 7), sy = (tile >> 4) * 8 + (v & 7);
    inkDot(t.pixels + y * gfx::SCREEN_PITCH, ink, x, y, (sheet[sy * gfx::SPRITE_SHEET_PITCH + (sx >> 1)] >> ((sx & 1) * 4)) & 0x0f);
  };

  const bool steep = std::abs(y1 - y0) > std::abs(x1 - x0);
  const coord_t from = steep ? y0 : x0;
  const auto at = [&](coord_t along) { return uint32_t(std::abs(along - from)); };

  if (steep)
    walk(y0, x0, y1, x1, t.y0, t.y1, true, [&](coord_t y, coord_t x) {
      if (x >= t.x0 && x < t.x1)
        plot(x, y, mx + mdx * at(y), my + mdy * at(y));
    });
  else
    walk(x0, y0, x1, y1, t.x0, t.x1, false, [&](coord_t x, coord_t y) {
      if (y >= t.y0 && y < t.y1)
        plot(x, y, mx + mdx * at(x), my + mdy * at(x));
    });
}

void Machine::pal(color_t c0, color_t c1, palette_index_t index)
{
  gfx::palette_t* palette = _memory.paletteAt(index);
  palette->set(c0, c1);
}


/* the part of a w by h block at x, y that the camera and clip leave on screen, as offsets into the block */
bool Machine::visible(coord_t& x, coord_t& y, coord_t w, coord_t h, coord_t& x0, coord_t& y0, coord_t& x1, coord_t& y1)
{
  const Target t = target();
  x -= t.cx;
  y -= t.cy;

  x0 = std::max<coord_t>(0, t.x0 - x);
  y0 = std::max<coord_t>(0, t.y0 - y);
  x1 = std::min<coord_t>(w, t.x1 - x);
  y1 = std::min<coord_t>(h, t.y1 - y);
  return x0 < x1 && y0 < y1;
}

void Machine::map(coord_t cx, coord_t cy, coord_t x, coord_t y, amount_t cw, amount_t ch, sprite_flags_t layer)
{
  /* tiles wholly outside the camera and clip draw nothing, so the loop skips them */
  coord_t sx = x, sy = y, px0, py0, px1, py1;
  if (cw <= 0 || ch <= 0 || !visible(sx, sy, cw * gfx::SPRITE_WIDTH, ch * gfx::SPRITE_HEIGHT, px0, py0, px1, py1))
    return;

  const amount_t tx0 = px0 / gfx::SPRITE_WIDTH, tx1 = (px1 + gfx::SPRITE_WIDTH - 1) / gfx::SPRITE_WIDTH;
  const amount_t ty0 = py0 / gfx::SPRITE_HEIGHT, ty1 = (py1 + gfx::SPRITE_HEIGHT - 1) / gfx::SPRITE_HEIGHT;

  const Target t = target();
  const Ink ink = this->ink();

  for (amount_t ty = ty0; ty < ty1; ++ty)
  {
    for (amount_t tx = tx0; tx < tx1; ++tx)
    {
      const coord_t mx = cx + tx, my = cy + ty;
      if (!_memory.inMap(mx, my))
        continue;

      const sprite_index_t index = *_memory.spriteInTileMap(mx, my);

      /* TODO: experimentally the behavior is layer & flags != 0 instead that layer & flags == layer */
      if ((index != 0 || (_memory.base()[address::DRAW_FLAGS] & 0x08)) &&
          (!layer || (layer & *_memory.spriteFlagsFor(index)) != 0))
        sprite(t, ink, reinterpret_cast<const uint8_t*>(_memory.spriteAt(index)), sx + tx * gfx::SPRITE_WIDTH, sy + ty * gfx::SPRITE_HEIGHT,
          gfx::SPRITE_WIDTH, gfx::SPRITE_HEIGHT, false, false);
    }
  }
}

namespace
{
  constexpr uint32_t STATE_MAGIC = 0x31533850; /* "P8S1" */

  void putChunk(std::string& out, const void* data, size_t size)
  {
    const uint32_t length = uint32_t(size);
    out.append(reinterpret_cast<const char*>(&length), sizeof(length));
    out.append(static_cast<const char*>(data), size);
  }

  void putChunk(std::string& out, const std::string& chunk)
  {
    putChunk(out, chunk.data(), chunk.size());
  }

  // Chunks borrow the caller's state buffer for the duration of loadState.
  struct Chunk
  {
    const char* data;
    size_t size;
  };

  bool getChunk(const uint8_t*& at, const uint8_t* end, Chunk& chunk)
  {
    uint32_t length = 0;
    if (size_t(end - at) < sizeof(length)) return false;
    std::memcpy(&length, at, sizeof(length));
    at += sizeof(length);
    if (size_t(end - at) < length) return false;
    chunk = {reinterpret_cast<const char*>(at), length};
    at += length;
    return true;
  }
}

bool Machine::saveState(std::string& out)
{
  std::string lua;
  if (!_code.saveState(lua))
    return false;

  std::string sound;
#if SOUND_ENABLED
  _sound.saveState(sound);
#endif
  // One magic word and nine length-prefixed chunks, including the legacy RNG slot.
  out.clear();
  out.reserve(10 * sizeof(uint32_t) + Memory::MEMORY_SIZE + address::CART_DATA_LENGTH +
              sizeof(_state.lastLineEnd) + lua::cartParam.size() + lua::cartBreadcrumb.size() +
              sound.size() + lua.size() + sizeof(lua::tlineBits));
  out.append(reinterpret_cast<const char*>(&STATE_MAGIC), sizeof(STATE_MAGIC));
  putChunk(out, _memory.base(), Memory::MEMORY_SIZE);
  putChunk(out, _memory.backup(), address::CART_DATA_LENGTH);
  putChunk(out, "", 0);
  putChunk(out, &_state.lastLineEnd, sizeof(_state.lastLineEnd));
  putChunk(out, lua::cartParam);
  putChunk(out, lua::cartBreadcrumb);
  putChunk(out, sound);
  putChunk(out, lua);
  putChunk(out, &lua::tlineBits, sizeof(lua::tlineBits));
  return true;
}

bool Machine::loadState(const uint8_t* data, size_t size)
{
  if (!data) return false;
  const uint8_t* at = data;
  const uint8_t* end = data + size;

  uint32_t magic = 0;
  if (size < sizeof(magic)) return false;
  std::memcpy(&magic, at, sizeof(magic));
  at += sizeof(magic);
  if (magic != STATE_MAGIC) return false;

  Chunk memory, backup, rnd, lineEnd, param, breadcrumb, sound, lua;
  if (!getChunk(at, end, memory) || !getChunk(at, end, backup) || !getChunk(at, end, rnd) || !getChunk(at, end, lineEnd) ||
      !getChunk(at, end, param) || !getChunk(at, end, breadcrumb) || !getChunk(at, end, sound) || !getChunk(at, end, lua))
    return false;

  if (memory.size != size_t(Memory::MEMORY_SIZE) || backup.size != size_t(address::CART_DATA_LENGTH) ||
      lineEnd.size != sizeof(_state.lastLineEnd))
    return false;

  /* the Lua state goes first, as it is the part that can be refused */
  if (!_code.loadState(std::string(lua.data, lua.size)))
    return false;

  std::memcpy(_memory.base(), memory.data, memory.size);
  std::memcpy(_memory.backupData(), backup.data, backup.size);
  if (_memory.randomIsStuck())
    _memory.seed(0);
  std::memcpy(&_state.lastLineEnd, lineEnd.data, lineEnd.size);
  lua::cartParam.assign(param.data, param.size);
  lua::cartBreadcrumb.assign(breadcrumb.data, breadcrumb.size);

  Chunk bits;
  if (getChunk(at, end, bits) && bits.size == sizeof(lua::tlineBits))
    std::memcpy(&lua::tlineBits, bits.data, bits.size);

#if SOUND_ENABLED
  if (sound.size)
    _sound.loadState(sound.data, sound.size);
#endif
  return true;
}
