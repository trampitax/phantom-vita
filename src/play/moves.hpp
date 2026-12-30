// What the buttons ask of Link beyond upstream's hooks (ph_pad_hooks.hpp), which serve a press only if it comes while the
// game looks: it looks 20 times a second, and not at all during a stroke of the sword (half a second).
//
//   cross     kept until the next stroke can begin; a wide stroke, walking too (upstream's, with a direction, is a stab)
//   circle    with something over his head: thrown the way the stick points, else the way he faces, and well away from
//             him (upstream's hook ignores it while he walks, and throws at his feet); walking up against something:
//             lifted, opened or talked to, rather than a roll, or a walk to somebody farther away
//   a block of stone or a lever in hand (circle): the stick does what the arrows on the touch screen do, along the way he
//             faces; circle or cross lets go; circle kept held: he takes the block again after each step
//   L or R    held, an item is ready, and is aimed with the right stick (upstream's item_aim.hpp): the other of the two
//             uses it (held: draws the boomerang's path, let go: thrown); circle the same, cross cancels. The boomerang's
//             path and the bombchu's: either stick draws it from Link, and let go, it is thrown (cross only before).
//             The bow and the bombs: the left stick (or the D-pad) turns the aim too, and it stays; cross or circle shoots.
//             The bow: drawn as the stick turns it (Link turns with the aim); held the same way a second, the aim goes
//             out to the edge (the view moves there)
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
    // How much narrower the world is across on the screen the game sees (the wide picture; 1: as on the DS).
    void set_wide(float narrower) { narrower_ = narrower; }
    void set_aim_speed(float px) { aim_speed_ = px; }  // DS pixels a refresh, the stick all the way

private:
    bool in_hand(ntr::Runtime& rt, Pad& p, uint32_t& held, uint32_t& pressed, bool message, int& x, int& y);

    int hand_ = 0;                             // the game's number for what Link does, when it is one of those of in_hand
    int hand_time_ = 0;                        // refreshes since then
    bool hand_ready_ = false;                  // the stick's push is meant for the block, not left from walking up to it
    bool hand_again_ = false;                  // circle held since he took it
    int hand_let_go_ = 0;                      // refreshes left of the touch that lets go
    int hand_wait_ = 0;                        // refreshes until he takes the block again
    int hand_rest_ = 0;                        // after it: the stick waits to be let go, so many refreshes
    float hand_stick_x_ = 0, hand_stick_y_ = 0;  // where the stick was when he took it
    double free_x_ = 0, free_z_ = 0, free_turn_ = 0;  // Link and the camera when upstream's hook last saw them
    double turning_ = 0;                       // his angle in the last refresh, and for how many it has been the same
    int steady_ = 0;
    int seen_x_ = -1, seen_y_ = -1;            // ... and where it saw him on the screen
    float narrower_ = 1, aim_speed_ = 2.4f;
    ntr::ItemAim aim_;
    ntr::AimHud hud_;
    bool aiming_ = false, blow_ = false;
    uint32_t ready_ = 0;                       // L or R: the one pressed first
    bool drawing_ = false, thrown_ = false;    // a path drawn by a stick; thrown with circle, still held
    int rest_ = 0;                             // refreshes its stick has been let go
    float turn_x_ = 0, turn_y_ = 0;            // around Link: the aim as the left stick last turned it
    bool turned_ = false;
    int shot_ = 0;                             // ... refreshes left of the press of cross or circle that shoots
    static constexpr int kShot = 8;
    int held_way_ = 0;                         // ... refreshes the stick has been held the same way
    float held_way_x_ = 0, held_way_y_ = 0;
    bool drawn_ = false;                       // the bow drawn (the stick turned it), the pen down, until cross or circle
    int lift_ = 0;                             // ... refreshes the pen stays up after the shot
    float reach_ = 0;                          // ... and how much farther out the aim is
    static constexpr int kSteady = 60;
    static constexpr float kReach = 100;
    static constexpr int kRest = 6;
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
