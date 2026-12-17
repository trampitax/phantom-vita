// The wide picture (docs/PLAN.md, "The wide picture"): engine A's 3D drawn kWideExtra pixels wider on each side than the DS's 256,
// and the 2D in the middle of it, its edge pieces (hearts, Menu) moved out to the sides.
//
// With the pictures made wide (gpu2d::set_wide_pictures) they are so always: one that is not wide (the title, a menu, any layout
// but the one over the whole display) lies in the middle 256 pixels of them, and only those are shown.
#pragma once

#include <cstdint>

namespace gpu2d {

constexpr int kWideExtra = 40;  // 336 x 192: 1.75, the display's 1.765 to a hundredth, and a multiple of 16 for the Vita's GPU

// Engine A's sprites in a wide picture: how far each goes sideways from the middle.
struct Hud {
    int8_t dx[128] = {};
    struct Piece {
        int16_t x0, y0, x1, y1;  // where the game has it
        int16_t dx;
    };
    Piece pieces[32];
    int count = 0;
    bool sheet = false;  // the whole screen under sprites of 64 x 64 (the pause's dark lines): repeated in the margins
};

// From engine A's OAM (1024 bytes). Sprites that touch go together. Those along the top and the bottom that reach a side go out
// to it (hearts, Menu), and so do tall ones along a side (the ship's Go and Stop); the rest go as the 3D under them does,
// which is spread wider (a mark over somebody's head), save in a conversation (`message`: the box and its answers stay
// together in the middle). One moved last time that has not changed
// keeps its move, whatever it touches now (Menu under the box of a message).
class HudMoves {
public:
    const Hud& step(const uint8_t* oam, bool message);

private:
    Hud hud_;
    uint8_t oam_[1024] = {};
    bool message_ = false, done_ = false;
};

// Whether sprites of 64 x 64 cover the whole screen: the pause's dark lines (Hud::sheet).
bool sheet_over(const uint8_t* oam);

// A touch at x, y of the wide picture (x from -kWideExtra to 256 + kWideExtra): where the game must see it. What is 2D is where it
// is drawn; the world the game itself squeezes into its 256 pixels.
int wide_touch(const Hud& hud, bool message, float x, float y);

}  // namespace gpu2d
