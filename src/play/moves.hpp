// What the buttons ask of Link beyond upstream's hooks (ph_pad_hooks.hpp), which serve a press only if it comes while the
// game looks: it looks 20 times a second, and not at all during a stroke of the sword (half a second).
//
//   cross     kept until the next stroke can begin; a wide stroke, walking too (upstream's, with a direction, is a stab)
//   circle    with something over his head: thrown the way the stick points, else the way he faces, and well away from
//             him (upstream's hook ignores it while he walks, and throws at his feet); walking up against something:
//             lifted, opened or talked to, rather than a roll, or a walk to somebody farther away
//   L or R    held, an item is ready, and is aimed with the right stick (upstream's item_aim.hpp): the other of the two
//             uses it (held: draws the boomerang's path, let go: thrown); circle the same, cross cancels
#pragma once

#include <cstdint>

#include "item_aim.hpp"
#include "ntr/runtime.hpp"
#include "pad.hpp"

namespace play {

class Moves {
public:
    // One refresh, before the buttons go to upstream's hooks. Changes `p` (the stick), `held` and `pressed` to what the
    // hooks should see; true: touch the screen at x, y (unless a finger does).
    bool step(ntr::Runtime& rt, Pad& p, uint32_t& held, uint32_t& pressed, int& x, int& y);
    bool aiming() const { return aiming_; }  // the right stick is the item's
    bool blow() const { return blow_; }
    const ntr::AimHud& hud() const { return hud_; }

private:
    ntr::ItemAim aim_;
    ntr::AimHud hud_;
    bool aiming_ = false, blow_ = false;
    uint32_t ready_ = 0;                       // L or R: the one pressed first
    int tap_x_ = 0, tap_y_ = 0, tap_left_ = 0;  // a touch of ours: a throw, or (act_) what he stands against
    bool act_ = false;
    int wait_left_ = 0, after_left_ = 0;        // standing before and after it
    static constexpr int kPast = 9;
    unsigned refresh_ = 0;
    double past_x_[kPast] = {}, past_z_[kPast] = {};  // where he was in the last refreshes
    int pushing_ = 0;                          // refreshes the stick has been held
    bool against_ = false;                     // he stands against something: where, and which way he walked
    double against_x_ = 0, against_z_ = 0;
    float against_way_x_ = 0, against_way_y_ = 0;
    int stand_left_ = 0;                       // Link held still for upstream's circle
};

}  // namespace play
