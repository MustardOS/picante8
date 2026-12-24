#include "menu.h"

#include "machine.h"
#include "gen/pico_font.h"

#include <algorithm>

using namespace retro8;

std::vector<Menu::Item> Menu::items(Machine& machine)
{
  std::vector<Item> items = { { Kind::CONTINUE, 0, "continue" } };
  for (auto& item : machine.code().menuItems())
    items.push_back({ Kind::CART, item.index, item.label });
  if (!lua::cartBreadcrumb.empty())
    items.push_back({ Kind::BACK, 0, lua::cartBreadcrumb });
  items.push_back({ Kind::RESET, 0, "reset cart" });
  return items;
}

int Menu::lines(Machine& machine)
{
  return int(machine.code().menuItems().size()) + (lua::cartBreadcrumb.empty() ? 2 : 3);
}

void Menu::press(Machine& machine, uint8_t buttons)
{
  const std::vector<Item> list = items(machine);
  const int count = int(list.size());
  _selected = std::min(_selected, count - 1);

  if (buttons & BUTTON_UP)
    _selected = (_selected + count - 1) % count;
  if (buttons & BUTTON_DOWN)
    _selected = (_selected + 1) % count;

  const Item& item = list[_selected];
  const uint8_t sideways = buttons & (BUTTON_LEFT | BUTTON_RIGHT);
  const uint8_t chosen = buttons & (BUTTON_O | BUTTON_X | BUTTON_START);

  if (item.kind == Kind::CART)
  {
    if (chosen || sideways)
      _open = machine.code().chooseMenuItem(item.index, chosen | sideways) || !chosen;
    return;
  }

  if (!chosen)
    return;

  if (item.kind == Kind::RESET || item.kind == Kind::BACK)
  {
    lua::pendingParam.clear();
    lua::request = item.kind == Kind::RESET ? lua::Request::RESET : lua::Request::BACK;
  }
  _open = false;
}

void Menu::draw(Machine& machine, uint8_t* picture) const
{
  constexpr uint8_t BLACK = 0, WHITE = 7;
  const std::vector<Item> list = items(machine);
  const int bottom = top(int(list.size())) + height(int(list.size())) - 1, right = LEFT + WIDTH - 1;
  int y = top(int(list.size()));

  for (int py = y; py <= bottom; ++py)
    for (int px = LEFT; px <= right; ++px)
    {
      const bool edge = py == y + 1 || py == bottom - 1 || px == LEFT + 1 || px == right - 1;
      const bool outside = py == y || py == bottom || px == LEFT || px == right;
      picture[py * 128 + px] = edge && !outside ? WHITE : BLACK;
    }

  const auto glyph = [&](uint8_t c, int x, int line) {
    const int width = c < 0x80 ? 4 : 8;
    for (int row = 0; row < 6; ++row)
      for (int column = 0; column < width && x + column < right - 1; ++column)
        if ((gfx::FONT[c][row] >> column) & 1)
          picture[(line + row) * 128 + x + column] = WHITE;
    return x + width;
  };

  y += MARGIN + 1;
  for (size_t i = 0; i < list.size(); ++i, y += LINE)
  {
    const bool selected = int(i) == _selected;
    if (selected)
      glyph(0x17, LEFT + 4, y);
    int x = LEFT + 10 + selected;
    for (const char c : list[i].label)
      if (uint8_t(c) >= 16)
        x = glyph(uint8_t(c), x, y);
  }
}
