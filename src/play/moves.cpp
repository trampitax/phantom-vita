#include "moves.hpp"

#include <algorithm>
#include <cmath>

#include "ntr/recomp.h"
#include "ph_aim.hpp"
#include "ph_pad_hooks.hpp"

namespace {

// The sword's press, kept for the hook (refreshes left): a little longer than what is left of a stroke after its first half.
constexpr int kKept = 20;
int g_stroke = 0;

}  // namespace

extern "C" int __real_ph_pad_slash(NtrCpu* c);

// Where the game found no stroke of the stylus (ph_pad_hooks.cpp): ours is the press kept from before.
extern "C" int __wrap_ph_pad_slash(NtrCpu* c) {
    if (__real_ph_pad_slash(c)) {
        g_stroke = 0;
        ntr_wr32(c, c->r[5], 2);  // (the wide one)
        return 1;
    }
    if (!g_stroke) return 0;
    g_stroke = 0;
    ntr_wr32(c, c->r[5], 2);
    c->r[0] = 1;
    return 1;
}

// Cross held: upstream's movement (ph_pad_move) has the stylus just put down at every refresh; ours holds it on, its time
// growing, as a stylus kept down would - what has the Goron child roll once he has walked a little (and does nothing
// else for Link, who runs either way).
namespace {
bool g_held_on = false;  // cross held, the stick or the D-pad pushed (Moves::step)
int g_held_for = 0;      // refreshes the stylus has been held on so
constexpr uint32_t kTouchDuration = 0x60;  // PlayerControl (as ph_pad_hooks.cpp)
}  // namespace

extern "C" int __real_ph_pad_move(NtrCpu* c);
extern "C" int __wrap_ph_pad_move(NtrCpu* c) {
    const int took = __real_ph_pad_move(c);
    if (took && g_held_on) {
        g_held_for = std::min(g_held_for + 1, 0x7FFF);
        ntr_wr16(c, c->r[4] + kTouchDuration, uint32_t(g_held_for));  // (r4: the PlayerControl, kept by the call)
    } else if (!g_held_on) {
        g_held_for = 0;
    }
    return took;
}

namespace play {

namespace {

constexpr uint32_t kDpad = ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight;
constexpr uint32_t kItemKeys = ntr::KeyL | ntr::KeyR;
constexpr float kThrow = 80;       // how far a throw is asked for, in the touch screen's pixels
constexpr float kAhead = 30;       // ... and what he stands against (about a unit of the world)
constexpr int kThrowTouch = 6;     // refreshes (the game reads the screen once in three)
constexpr int kStop = 6;           // ... he is made to stand before such a touch
constexpr int kAfter = 12;         // ... and after it, or the stick held would have him walk away again
constexpr int kStand = kStop + 8 + kAfter;  // the same for upstream's circle: its press seen, then its four of touch

constexpr bool ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

// What is around Link, from the game's list of actors (the addresses: ph_pad_hooks.cpp).
enum class Near { Nothing, Held, Ahead };
Near near(ntr::Runtime& rt, float way_x, float way_y) {
    const uint32_t mgr = rt.peek32(0x027E0FE4);
    if (!ram(mgr)) return Near::Nothing;
    const uint32_t table = rt.peek32(mgr + 0x10);
    if (!ram(table)) return Near::Nothing;
    const uint32_t count = std::min({(rt.peek32(mgr + 4) & 0xFFFF) + 1, rt.peek32(mgr) & 0xFFFF, uint32_t(1024)});
    const auto q12 = [&](uint32_t a) { return double(int32_t(rt.peek32(a))) / 4096; };
    const double lx = q12(0x027E0F94), ly = q12(0x027E0F98), lz = q12(0x027E0F9C);
    Near found = Near::Nothing;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t a = rt.peek32(table + 4 * i);
        if (!ram(a)) continue;
        const uint32_t type = rt.peek32(a + 4);
        // (not Ciela, nor what Link has thrown or shot, nor a place to dig, which is not seen)
        static constexpr uint32_t kSkip[] = {0, 'NULL', 'NAVI', 'FCNV', 'WSNV', 'PLDM', 'ARRW', 'BOMB', 'BMTY', 'DGTG'};
        const bool skip = std::find(std::begin(kSkip), std::end(kSkip), type) != std::end(kSkip);
        const double dx = q12(a + 0x48) - lx, dz = q12(a + 0x50) - lz, d = std::hypot(dx, dz), size = q12(a + 0x88);
        // (a bomb is held too)
        if (d < 1.5 && q12(a + 0x4C) - ly > 0.75 && (!skip || type == 'BOMB')) return Near::Held;
        if (skip || size <= 0 || d < 0.001 || d - size > 0.9) continue;
        if ((dx * way_x + dz * way_y) / d > 0.7) found = Near::Ahead;
    }
    return found;
}

// What Link does (the game's number for it: the first words of the object at 0x027E0FD0).
enum { kLever = 6, kBlock = 7, kPush = 8, kPull = 9 };
int link_does(ntr::Runtime& rt) {
    const uint32_t state = rt.peek32(0x027E0FD0);
    return ram(state) ? int(rt.peek32(state + 4)) : -1;
}

}  // namespace

// A block of stone or a lever in Link's hands. The game shows arrows to touch, beyond him and beyond the block, and does nothing
// with the stick; a touch anywhere else lets go. After a step of the block he lets go by himself.
// True: the touch at x, y, if it is not negative; the buttons and the stick are not for anything else.
bool Moves::in_hand(ntr::Runtime& rt, Pad& p, uint32_t& held, uint32_t& pressed, bool message, int& x, int& y) {
    constexpr int kTouch = 6, kEvery = 18;  // an arrow touched so long, and again after so long if nothing came of it
    constexpr float kAway = 33, kDeep = 27;  // from Link to the arrow behind him; the block's size, on the screen
    const int does = link_does(rt);
    // (pushing or pulling only after taking the block: the Goron child's roll is the same number, straight after a walk)
    const bool in = !message && does >= kLever && does <= kPull && (does <= kBlock || hand_ != 0);
    const auto q12 = [&rt](uint32_t a) { return double(int32_t(rt.peek32(a))) / 4096; };
    const double angle = double(rt.peek32(0x027E0FAC) & 0xFFFF) * (6.283185307179586 / 65536);
    float stick_x = p.lx, stick_y = p.ly;
    if (held & kDpad) {
        stick_x = float(!!(held & ntr::KeyRight)) - float(!!(held & ntr::KeyLeft));
        stick_y = float(!!(held & ntr::KeyDown)) - float(!!(held & ntr::KeyUp));
    }
    const bool pushed = std::hypot(stick_x, stick_y) > 0.5f;
    x = y = -1;
    // (while he holds a block the hook does not see him, and the camera stays)
    int lx = 0, ly = 0;
    const bool seen = ph::padhooks::link_on_screen(lx, ly);
    if (seen && (!in || lx != seen_x_ || ly != seen_y_))
        seen_x_ = lx, seen_y_ = ly, free_x_ = q12(0x027E0F94), free_z_ = q12(0x027E0F9C);
    steady_ = angle == turning_ ? steady_ + 1 : 0, turning_ = angle;
    if (!in) {
        float face_x = 0, face_y = 1;
        if (hand_) {
            // (moved: taken again if circle has been held all along, once the hook has seen where he is now)
            const bool moved = hand_ == kPush || hand_ == kPull;
            hand_ = 0, hand_rest_ = 30;
            hand_wait_ = moved && hand_again_ && !message ? 12 : 0;
        } else if (steady_ > 4 && ph::padhooks::link_facing(face_x, face_y)) {  // (the hook sees him turn later)
            free_turn_ = angle - std::atan2(face_x, face_y);
        }
        if (!(held & ntr::KeyA) || message) hand_wait_ = 0;
        if (hand_wait_ > 0 && --hand_wait_ == 0 && seen) {
            const double way = angle - free_turn_;
            tap_x_ = std::clamp(int(std::lround(lx + std::sin(way) * kAhead * narrower_)), 0, 255);
            tap_y_ = std::clamp(int(std::lround(ly + std::cos(way) * kAhead)), 0, 191);
            tap_left_ = kThrowTouch, wait_left_ = 0, act_ = true;
        }
        if (hand_rest_ > 0) hand_rest_ = pushed ? hand_rest_ - 1 : 0;
        if (hand_rest_ > 0) p.lx = p.ly = 0, held &= ~kDpad;
        return false;
    }
    if (does != hand_) {
        if (!hand_) hand_stick_x_ = stick_x, hand_stick_y_ = stick_y, hand_ready_ = !pushed, hand_again_ = true;
        hand_ = does, hand_time_ = 0;
    }
    hand_time_++, hand_wait_ = 0;
    g_stroke = 0, tap_left_ = stand_left_ = wait_left_ = after_left_ = 0, against_ = false, pushing_ = 0;
    const bool let_go = pressed & (ntr::KeyA | ntr::KeyB);
    if (!(held & ntr::KeyA)) hand_again_ = false;
    if (!pushed || hand_again_ || stick_x * hand_stick_x_ + stick_y * hand_stick_y_ < 0.25f) hand_ready_ = true;
    p.lx = p.ly = 0;
    held &= ~(kDpad | ntr::KeyA | ntr::KeyB), pressed &= ~(ntr::KeyA | ntr::KeyB);
    // (a lever coming out is kBlock too, with no block in the object of Link, 0x027E0FD4)
    const uint32_t link = rt.peek32(0x027E0FD4);
    if (does > kBlock || !seen || (does == kBlock && !(ram(link) && rt.peek32(link + 0xE0)))) return true;
    const double way = angle - free_turn_;
    const float ahead_x = float(std::sin(way)), ahead_y = float(std::cos(way));
    const float link_x = float(lx + (q12(0x027E0F94) - free_x_) * 29 * narrower_), link_y = float(ly + (q12(0x027E0F9C) - free_z_) * 26) - 3;
    float to = 0;  // from Link, the way he faces
    if (let_go) {
        hand_time_ = 0, hand_let_go_ = kTouch;
    } else if (pushed && hand_ready_ && hand_time_ > 9 && hand_time_ % kEvery < kTouch) {
        const float along = (stick_x * ahead_x + stick_y * ahead_y) / std::hypot(stick_x, stick_y);
        if (along < -0.7f) to = -kAway;
        if (along > 0.7f && does == kBlock) to = kAway + kDeep;
    }
    if (hand_let_go_ > 0) {
        // (beside him, where there is never an arrow)
        hand_let_go_--;
        x = std::clamp(int(link_x + 30 * ahead_y * narrower_), 0, 255), y = std::clamp(int(link_y + 30 * ahead_x), 0, 191);
    } else if (to != 0) {
        x = std::clamp(int(std::lround(link_x + ahead_x * to * narrower_)), 0, 255), y = std::clamp(int(std::lround(link_y + ahead_y * to)), 0, 191);
    }
    return true;
}

bool Moves::step(ntr::Runtime& rt, Pad& p, uint32_t& held, uint32_t& pressed, int& x, int& y) {
    const uint32_t control = rt.peek32(0x027E0FB8);  // gPlayerControl; +0x7C: Link moves this refresh
    const bool free = ram(control) && (rt.peek32(control + 0x7C) & 0xFF);
    const bool message = rt.peek32(0x027E0C6C) & 0xFF;
    blow_ = false, g_held_on = false;

    if (in_hand(rt, p, held, pressed, message, x, y)) {
        if (aim_.profile() != ntr::AimProfile::None) aim_.reset();
        aiming_ = false, hud_ = {};
        return x >= 0;
    }

    // The item held ready.
    const uint32_t shoulders = held & kItemKeys;
    if (!(shoulders & ready_)) ready_ = shoulders & (~shoulders + 1);
    const uint32_t game_held = (held & ~kItemKeys) | ready_;
    const ntr::AimCtx ctx = ph::aim::context([&rt](uint32_t a) { return rt.peek32(a); }, game_held, free);
    aiming_ = free && ready_ && !message && ntr::ItemAim::supports(ctx.profile);
    if (aiming_) {
        ntr::AimRaw raw;
        raw.lx = p.lx, raw.ly = p.ly, raw.rx = p.rx, raw.ry = p.ry;
        raw.rt = (shoulders & ~ready_) ? 1.0f : 0.0f;
        // A path (the boomerang, the bombchu), as Link stands to draw it: either stick draws from him at once, and let go,
        // he throws; circle throws sooner. (Once drawn the game throws it whatever: cross is nothing then.)
        if (ctx.profile == ntr::AimProfile::Path) {
            const bool left = std::hypot(p.lx, p.ly) > std::hypot(p.rx, p.ry);
            const float sx = left ? p.lx : p.rx, sy = left ? p.ly : p.ry;
            const bool pushed = std::hypot(sx, sy) > 0.3f;
            if (drawing_) pressed &= ~ntr::KeyB;
            if (pushed && !(held & ntr::KeyA)) drawing_ = true, rest_ = 0;
            else if (drawing_ && (!pushed || (pressed & ntr::KeyA)) && (++rest_ >= kRest || (pressed & ntr::KeyA))) drawing_ = false, thrown_ = true;
            if (!(held & ntr::KeyA)) thrown_ = false;
            raw.rx = sx, raw.ry = sy, raw.lx = raw.ly = 0;
            if (drawing_) raw.rt = 1;
            if (thrown_) held &= ~ntr::KeyA;  // (the circle that threw is not the next path's)
            p.lx = p.ly = 0, held &= ~kDpad;
        } else {
            drawing_ = thrown_ = false;
        }
        // Around Link (the bow, the bombs): the left stick, or the D-pad, turns the aim as well, and it stays where it was
        // turned to; cross or circle shoots there (a short press of the pen, let go). Link stands meanwhile.
        const bool radial = ctx.profile == ntr::AimProfile::Radial;
        if (radial) {
            float sx = p.lx, sy = p.ly;
            if (held & kDpad) {
                sx = float(!!(held & ntr::KeyRight)) - float(!!(held & ntr::KeyLeft));
                sy = float(!!(held & ntr::KeyDown)) - float(!!(held & ntr::KeyUp));
            }
            const float pushed = std::hypot(sx, sy);
            if (pushed > 0.3f) turn_x_ = sx, turn_y_ = sy, turned_ = true;
            if (std::hypot(p.rx, p.ry) <= 0.3f && turned_) raw.rx = turn_x_, raw.ry = turn_y_;
            raw.lx = raw.ly = 0;
            // The bow: drawn as soon as the stick turns the aim, the pen down there, so that Link turns with it; the stick
            // held the same way a while takes the aim out to the screen's edge, where the game moves the view that way (a
            // target far off), and pushed another way brings it back in; let go, it stays. Cross or circle shoots.
            const bool bow = !ctx.throws && !ctx.needs_mic;
            if (pushed > 0.6f) {
                const float along = (sx * held_way_x_ + sy * held_way_y_) / (pushed * std::max(0.01f, std::hypot(held_way_x_, held_way_y_)));
                if (held_way_ == 0 || along < 0.95f) held_way_ = 1, held_way_x_ = sx, held_way_y_ = sy;
                else held_way_++;
            } else {
                held_way_ = 0;
            }
            if (lift_ > 0) lift_--;
            if (bow && pushed > 0.3f && lift_ == 0) drawn_ = true;
            if (pressed & (ntr::KeyA | ntr::KeyB)) {
                if (drawn_) drawn_ = false, held_way_ = 0, lift_ = kShot;  // (let go: the shot, the pen up a moment)
                else shot_ = kShot;
            }
            if (drawn_ && held_way_ >= kSteady) reach_ = std::min(reach_ + 2.0f, kReach);
            else if (drawn_ && held_way_ > 0) reach_ = std::max(reach_ - 4.0f, 0.0f);
            else if (!drawn_ && lift_ == 0 && shot_ == 0 && !(held & ntr::KeyA)) reach_ = 0;
            p.lx = p.ly = 0, held &= ~kDpad;
        }
        raw.lt = (held & ntr::KeyY) ? 1.0f : 0.0f;
        raw.a_held = ((held & ntr::KeyA) && lift_ == 0) || shot_ > 0 || drawn_, raw.b_pressed = !radial && (pressed & ntr::KeyB);
        if (shot_ > 0) shot_--;
        ntr::AimTuning tune;
        tune.trace_speed = tune.reticle_speed = aim_speed_;
        ntr::AimCtx aim_ctx = ctx;
        aim_ctx.radius_px += reach_;
        const ntr::AimOut out = aim_.step(aim_ctx, raw, tune);
        hud_ = out.hud, blow_ = out.blow;
        if (out.suppress_move) p.lx = p.ly = 0, held &= ~kDpad;
        constexpr uint32_t kTaken = ntr::KeyA | ntr::KeyB | ntr::KeyY;
        held = (held & ~(kItemKeys | kTaken)) | ready_;
        pressed &= ~(kTaken | (kItemKeys & ~ready_));
        g_stroke = 0, tap_left_ = stand_left_ = wait_left_ = after_left_ = 0;
        x = out.touch.x, y = out.touch.y;
        return out.touch.on;
    }
    if (aim_.profile() != ntr::AimProfile::None) aim_.reset();
    hud_ = {}, drawing_ = thrown_ = false, turned_ = drawn_ = false, shot_ = held_way_ = lift_ = 0, reach_ = 0;

    g_held_on = (held & ntr::KeyB) && !message && ((held & kDpad) || std::hypot(p.lx, p.ly) > 0.25f);

    // The sword.
    if (g_stroke > 0) g_stroke--;
    if ((pressed & ntr::KeyB) && !message) g_stroke = kKept;
    if (message) g_stroke = 0;

    // Circle.
    float way_x = p.lx, way_y = p.ly;
    bool walking = std::hypot(way_x, way_y) > 0.25f;
    if (!walking && (held & kDpad)) {
        way_x = float(!!(held & ntr::KeyRight)) - float(!!(held & ntr::KeyLeft));
        way_y = float(!!(held & ntr::KeyDown)) - float(!!(held & ntr::KeyUp));
        walking = way_x != 0 || way_y != 0;
    }
    if (!walking && !ph::padhooks::link_facing(way_x, way_y)) way_x = 0, way_y = 1;
    const float length = std::hypot(way_x, way_y);
    way_x /= length, way_y /= length;
    // What he walks against and cannot pass: barrels, pots, signs and chests are the map's, not in the game's list of
    // actors, so this is how they are known. It counts until he leaves the place.
    const auto q12 = [&rt](uint32_t a) { return double(int32_t(rt.peek32(a))) / 4096; };
    const double px = q12(0x027E0F94), pz = q12(0x027E0F9C);
    const int at = refresh_++ % kPast;
    if (walking && free && !message) {
        // (he runs 0.45 in so many refreshes, and slides around a barrel at less than half of it)
        const bool runs = !(held & ntr::KeyY) && ((held & kDpad) || std::hypot(p.lx, p.ly) >= 0.6f);
        pushing_ = std::min(pushing_ + 1, kPast + 1);
        if (pushing_ > kPast && std::hypot(px - past_x_[at], pz - past_z_[at]) < (runs ? 0.22 : 0.06))
            against_ = true, against_x_ = px, against_z_ = pz, against_way_x_ = way_x, against_way_y_ = way_y;
    } else {
        pushing_ = 0;
    }
    past_x_[at] = px, past_z_[at] = pz;
    if (against_ && std::hypot(px - against_x_, pz - against_z_) > 0.3) against_ = false;

    if ((pressed & ntr::KeyA) && !message) {
        // (the world's way: the camera may look another way; the game has Link's own in both)
        float face_x = 0, face_y = 1;
        double turn = 0;
        if (ph::padhooks::link_facing(face_x, face_y))
            turn = double(rt.peek32(0x027E0FAC) & 0xFFFF) * (6.283185307179586 / 65536) - std::atan2(face_x, face_y);
        const double to = std::atan2(way_x, way_y) + turn;
        const Near what = near(rt, float(std::sin(to)), float(std::cos(to)));
        int lx = 0, ly = 0;
        act_ = false;
        if (what == Near::Held && ph::padhooks::link_on_screen(lx, ly)) {
            // (no farther than the screen's edge, the way kept)
            float far = kThrow;
            if (way_x > 0.01f) far = std::min(far, (250 - lx) / way_x);
            if (way_x < -0.01f) far = std::min(far, (5 - lx) / way_x);
            if (way_y > 0.01f) far = std::min(far, (186 - ly) / way_y);
            if (way_y < -0.01f) far = std::min(far, (5 - ly) / way_y);
            tap_x_ = int(std::lround(lx + way_x * far)), tap_y_ = int(std::lround(ly + way_y * far)), tap_left_ = kThrowTouch;
            pressed &= ~ntr::KeyA;
        } else if (what == Near::Ahead && (against_ || !walking)) {
            if (walking) stand_left_ = kStand, pressed &= ~ntr::KeyA;  // (pressed once he has stopped)
        } else if (free && against_ && way_x * against_way_x_ + way_y * against_way_y_ > 0.7f &&
                   ph::padhooks::link_on_screen(lx, ly)) {
            tap_x_ = std::clamp(int(std::lround(lx + way_x * kAhead * narrower_)), 0, 255);
            tap_y_ = std::clamp(int(std::lround(ly + way_y * kAhead)), 0, 191), tap_left_ = kThrowTouch;
            // (walking, he must have stopped, or the touch is taken for the stylus leading him on)
            wait_left_ = walking ? kStop : 0, act_ = true;
            pressed &= ~ntr::KeyA;
        }
    }
    if (after_left_ > 0) after_left_--;
    if (tap_left_ > 0 || stand_left_ > 0 || after_left_ > 0) p.lx = p.ly = 0, held &= ~kDpad;
    if (stand_left_ > 0 && --stand_left_ == kStand - kStop) pressed |= ntr::KeyA;
    if (tap_left_ == 0) return false;
    if (wait_left_ > 0) return wait_left_--, false;
    if (--tap_left_ == 0 && act_) after_left_ = kAfter;
    x = tap_x_, y = tap_y_;
    return true;
}

}  // namespace play
