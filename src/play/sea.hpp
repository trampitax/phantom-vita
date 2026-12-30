// The ship by the sticks and the buttons. The game has it all by stylus: the route is drawn on the chart, the rest are buttons on
// the touch screen, which are touched here in the player's place. Which of them there are, and whether the engine is at Go,
// is read off the sprites of the bottom screen.
//
//   right stick         the camera (the game's own: a stylus held away from the middle turns it, faster the farther)
//   left stick, D-pad   moves the cannon's mark over the screen       R or L   fires at it, again and again while held
//   cross               jumps                                        circle   Go, Stop
//   triangle            the chart; on the chart, triangle or cross goes back, and with a route drawn circle is GO!, cross CANCEL
//   Select held         with the right stick: what the right stick does elsewhere (play_host.hpp)
//
//   salvage arm:  left stick, D-pad   the lever (down: faster)     cross    the arrow back to the ship
//
// A finger comes first.
#pragma once

#include <cstdint>

#include "item_aim.hpp"
#include "pad.hpp"
#include "touch_seq.hpp"

namespace play {

class Sea {
public:
    // One refresh. `course`: where the game is; `sprites`: the bottom screen's OAM. Takes from `p`, `held` and `pressed` what is
    // the ship's; true: touch the screen at x, y (unless a finger does).
    bool step(int course, const uint8_t* sprites, bool message, Pad& p, uint32_t& held, uint32_t& pressed, int& x, int& y);
    bool here() const { return here_; }  // at sea: the right stick is the camera's, unless Select is held
    const ntr::AimHud& hud() const { return hud_; }

private:
    bool crane(const uint8_t* sprites, bool message, Pad& p, uint32_t& held, uint32_t& pressed, int& x, int& y);
    bool here_ = false;
    bool lever_ = false;  // held
    float lever_x_ = 128, lever_y_ = 172;
    int lever_rest_ = 0;
    int lever_at_x_ = 0, lever_at_y_ = 0, lever_lost_ = 100;  // where it was last seen, refreshes since
    ntr::TouchSeq touches_;
    ntr::AimHud hud_;
    float aim_x_ = 128, aim_y_ = 80;  // the cannon's mark, in the DS's pixels
    int aim_left_ = 0;                // refreshes it is still shown
    bool select_ = false, select_used_ = false;
    int select_left_ = 0;             // refreshes of a Select of ours, the player's being held back until let go
};

}  // namespace play
