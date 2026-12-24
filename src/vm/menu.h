#pragma once

#include "defines.h"

#include <cstdint>
#include <string>
#include <vector>

namespace retro8
{
  class Machine;

  class Menu
  {
  public:
    static constexpr int WIDTH = 82, LEFT = 23, LINE = 8, MARGIN = 5;

    enum Button : uint8_t { BUTTON_LEFT = 1, BUTTON_RIGHT = 2, BUTTON_UP = 4, BUTTON_DOWN = 8, BUTTON_O = 16, BUTTON_X = 32, BUTTON_START = 64 };

    static int height(int lines) { return lines * LINE + MARGIN * 2; }
    static int top(int lines) { return (128 - height(lines)) / 2; }
    static int lines(Machine& machine);

    bool isOpen() const { return _open; }
    void open() { _open = true; _selected = 0; }
    void close() { _open = false; }

    void press(Machine& machine, uint8_t buttons);

    void draw(Machine& machine, uint8_t* picture) const;

  private:
    enum class Kind { CONTINUE, CART, BACK, RESET };
    struct Item { Kind kind; int index; std::string label; };

    static std::vector<Item> items(Machine& machine);

    bool _open = false;
    int _selected = 0;
  };
}
