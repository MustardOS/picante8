#pragma once

#include "machine.h"

#include <algorithm>
#include <cstring>

namespace retro8
{
namespace raster
{
  inline void put(uint8_t& cell, uint8_t value, uint8_t mask) { cell = uint8_t((cell & ~mask) | (value & mask)); }

  inline void dot(const Machine::Target& t, const Machine::Brush& brush, coord_t x, coord_t y)
  {
    if (x < t.x0 || x >= t.x1 || y < t.y0 || y >= t.y1)
      return;
    const int from = (x & 3) * 4, to = (x & 1) * 4;
    put(t.pixels[y * gfx::SCREEN_PITCH + (x >> 1)], uint8_t(((brush.value[y & 3] >> from) & 0x0f) << to),
      uint8_t(((brush.mask[y & 3] >> from) & 0x0f) << to));
  }

  inline void span(const Machine::Target& t, const Machine::Brush& brush, coord_t x0, coord_t x1, coord_t y)
  {
    if (y < t.y0 || y >= t.y1)
      return;
    x0 = std::max(x0, t.x0);
    x1 = std::min(x1, t.x1 - 1);
    if (x0 > x1)
      return;

    uint8_t* row = t.pixels + y * gfx::SCREEN_PITCH;
    const uint8_t value[2] = { uint8_t(brush.value[y & 3]), uint8_t(brush.value[y & 3] >> 8) };
    const uint8_t mask[2] = { uint8_t(brush.mask[y & 3]), uint8_t(brush.mask[y & 3] >> 8) };
    const coord_t first = x0 >> 1, last = x1 >> 1;
    const uint8_t left = (x0 & 1) ? 0xf0 : 0xff, right = (x1 & 1) ? 0xff : 0x0f;

    if (first == last)
    {
      put(row[first], value[first & 1], mask[first & 1] & left & right);
      return;
    }

    put(row[first], value[first & 1], mask[first & 1] & left);
    if (value[0] == value[1] && (mask[0] & mask[1]) == 0xff)
      std::memset(row + first + 1, value[0], last - first - 1);
    else
      for (coord_t at = first + 1; at < last; ++at)
        put(row[at], value[at & 1], mask[at & 1]);
    put(row[last], value[last & 1], mask[last & 1] & right);
  }
}
}
