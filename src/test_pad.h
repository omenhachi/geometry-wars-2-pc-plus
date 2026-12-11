#pragma once

// Tests only: gw2_test_pad="16:down,17.5:a" presses pad buttons at those seconds after start, so a test can walk the
// menus with no input from (or focus taken from) anyone's windows. Names: up down left right a b x y lb rb start back.
// Entries m<x>x<y>, lmb and lmbup are a pretend mouse, handed to the caller (the Experimental build feeds them to ImGui).
// ls<x>x<y> and rs<x>x<y> hold the left or right stick there (each axis -32767 to 32767) until changed; rt presses
// the right trigger (bomb). Entries must be in time order.

#include <cstdint>
#include <functional>

namespace gw2::test_pad {

struct Press {
  double at = 0;
  uint16_t buttons = 0;
  int mouse = 0;  // 1 move to x, y; 2 left button down; 3 left button up; 4 left stick, 5 right stick at x, y; 6 right trigger
  float x = 0, y = 0;
};

// Each game frame: presses whatever is due. Mouse entries go to `mouse`, when given.
void Service(const std::function<void(const Press&)>& mouse = {});

}  // namespace gw2::test_pad
