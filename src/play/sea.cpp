#include "sea.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

#include "ntr/recomp.h"
#include "ntr/runtime.hpp"

namespace {

// The camera's turn this refresh, for the hook below. (The game and the controls are on the same thread.)
struct {
    bool ours = false;  // a touch of ours, or none, is on the screen: it is not to turn the camera
    float x = 0, y = 0;
} g_camera;

}  // namespace

// The free camera, once each time the game moves (the object: its vtable 0x020E4B08, overlay 0). What the stylus held away from the
// middle asks for is there by now: +0x16 whether it does, +0x1A and +0x1C how much to turn up or down and to the sides,
// in 65536ths of a turn, +0x20 no longer following the ship.
extern "C" void __real_fn_ov000_0209d274(NtrCpu* c);
extern "C" void __wrap_fn_ov000_0209d274(NtrCpu* c) {
    if (g_camera.ours) {
        const uint32_t at = c->r[0];
        const bool turns = g_camera.x != 0 || g_camera.y != 0;
        ntr_wr8(c, at + 0x16, turns);
        if (turns) {
            ntr_wr16(c, at + 0x1A, uint16_t(int(std::lround(g_camera.y * 340))));
            ntr_wr16(c, at + 0x1C, uint16_t(int(std::lround(g_camera.x * -560))));
            ntr_wr32(c, at + 0x20, 0);
        }
    }
    __real_fn_ov000_0209d274(c);
}

namespace play {

namespace {

constexpr int kAtSea = 0, kCannonGame = 1, kSalvage = 3;  // courses
constexpr uint32_t kDpad = ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight;
constexpr uint32_t kOurs = kDpad | ntr::KeyA | ntr::KeyB | ntr::KeyX | ntr::KeyY | ntr::KeyL | ntr::KeyR;
constexpr int kTouch = 6, kApart = 6;  // refreshes (the game reads the screen once in three)
constexpr int kShown = 180;
// The salvage arm's lever: its knob's middle (where the game puts it), how far it goes to the sides, and how far up or down
// the knob is taken (it has three places, 10 pixels apart: up, the arm slower; the middle; down, faster).
constexpr float kLeverX = 128, kLeverY = 173, kLeverAcross = 50, kLeverUpDown = 12;

// The game's buttons on the bottom screen.
struct Buttons {
    bool jump = false, engine = false, going = false, route = false, back = false, confirm = false;
    explicit Buttons(const uint8_t* oam) {
        for (int i = 0; i < 128; i++) {
            const uint8_t* a = oam + i * 8;
            const int attr0 = a[0] | a[1] << 8, attr1 = a[2] | a[3] << 8;
            if ((attr0 >> 8) & 3) continue;  // (hidden, or turned)
            const int size = (attr0 >> 14) << 2 | attr1 >> 14;  // shape, size
            const int x = (attr1 & 0x1FF) - ((attr1 & 0x100) ? 512 : 0), y = attr0 & 0xFF;
            if (size == (1 << 2 | 0) && x == 112 && y == 168) jump = true;
            if (size == (1 << 2 | 2) && x == 208 && y == 168) route = true;
            if (size == (1 << 2 | 2) && x == 222 && y == 87) engine = true;
            if (size == 0 && x == 216 && y > 80 && y < 106) going = true;  // (the frame around Go; around Stop, 24 lower)
            if (size == 2 && x > -4 && x < 4 && y == 159) back = true;
            if (size == (1 << 2 | 3) && x == 59 && y == 108) confirm = true;
        }
    }
};

// The salvage arm's lever, at the bottom of the touch screen: its frame's top left corner, and its red knob's middle (up
// and down in the frame), or none.
struct At {
    int x, y, knob_x = -1, knob_y = -1;
};
std::optional<At> lever(const uint8_t* oam) {
    std::optional<At> at;
    int knob_x = -1, knob_y = -1;
    for (int i = 0; i < 128; i++) {
        const uint8_t* a = oam + i * 8;
        const int attr0 = a[0] | a[1] << 8, attr1 = a[2] | a[3] << 8;
        if ((attr0 >> 8) & 3) continue;
        const int size = (attr0 >> 14) << 2 | attr1 >> 14, tile = (a[4] | a[5] << 8) & 0x3FF;
        const int x = (attr1 & 0x1FF) - ((attr1 & 0x100) ? 512 : 0), y = attr0 & 0xFF;
        if (size == 2 && y > 100 && y < 192 && tile == 276) at = At{x, y};
        if (size == 1 && y > 100 && y < 192 && tile == 292) knob_x = x + 8, knob_y = y + 8;
    }
    if (at) at->knob_x = knob_x, at->knob_y = knob_y;
    return at;
}

float curve(float v) { return v * std::fabs(v); }
// A stick out of its dead zone, its middle finer than its edge.
void stick(float& x, float& y) {
    const float far = std::hypot(x, y), in = std::clamp((far - 0.2f) / 0.75f, 0.0f, 1.0f);
    x = far > 0 ? curve(x / far * in) / std::max(0.01f, std::fabs(x / far)) : 0;
    y = far > 0 ? curve(y / far * in) / std::max(0.01f, std::fabs(y / far)) : 0;
}

}  // namespace

bool Sea::step(int course, const uint8_t* sprites, bool message, Pad& p, uint32_t& held, uint32_t& pressed, int& x, int& y) {
    g_camera = {};
    hud_ = {};
    here_ = course == kAtSea || course == kCannonGame;
    if (course == kSalvage && crane(sprites, message, p, held, pressed, x, y)) return true;
    if (!here_) {
        touches_.cancel(), aim_left_ = 0, aim_x_ = 128, aim_y_ = 80;
        select_ = false, select_left_ = 0;
        return false;
    }

    // Select: the game's only once it is let go, if the right stick was not used with it.
    const bool select = held & ntr::KeySelect;
    if (select && !select_) select_used_ = false;
    if (select && std::hypot(p.rx, p.ry) > 0.5f) select_used_ = true;
    if (!select && select_ && !select_used_) select_left_ = kTouch, pressed |= ntr::KeySelect;
    else pressed &= ~ntr::KeySelect;
    select_ = select;
    held &= ~ntr::KeySelect;
    if (select_left_ > 0) select_left_--, held |= ntr::KeySelect;

    const Buttons on(sprites);
    const bool sailing = on.jump || on.engine || on.route, chart = !sailing && (on.back || on.confirm);
    // (at sea with none of the buttons: a fight there, the cannon turned and fired by touch, the ship sailing itself)
    const bool fight = course == kAtSea && !sailing && !chart && !on.going;
    const bool aims = !message && (sailing || fight || course == kCannonGame);
    if (p.touching) touches_.cancel();
    const auto touch = [this](int tx, int ty) { touches_.cancel(), touches_.wait(3), touches_.press(tx, ty, kTouch), touches_.wait(kApart); };

    if (chart) {
        if (on.confirm) {
            if (pressed & ntr::KeyA) touch(91, 128);
            else if (pressed & ntr::KeyB) touch(163, 128);
        } else if (pressed & (ntr::KeyB | ntr::KeyX)) {
            touch(14, 177);
        }
        held &= ~kOurs, pressed &= ~kOurs;
        p.lx = p.ly = 0;
    } else if (aims) {
        if (!p.touching) {
            g_camera.ours = course == kAtSea;
            if (!select) g_camera.x = p.rx, g_camera.y = p.ry, stick(g_camera.x, g_camera.y);
        }
        if ((pressed & ntr::KeyB) && on.jump) touch(128, 180);
        else if ((pressed & ntr::KeyA) && on.engine) touch(238, on.going ? 127 : 97);
        else if ((pressed & ntr::KeyX) && on.route) touch(234, 181);
        // The cannon's mark: where the game has no buttons.
        float lx = p.lx, ly = p.ly;
        if (held & kDpad) {
            lx = float(!!(held & ntr::KeyRight)) - float(!!(held & ntr::KeyLeft));
            ly = float(!!(held & ntr::KeyDown)) - float(!!(held & ntr::KeyUp));
        }
        stick(lx, ly);
        const bool fires = held & (ntr::KeyR | ntr::KeyL);
        aim_y_ = std::clamp(aim_y_ + ly * 3.0f, 18.0f, 156.0f);
        // (Go and Stop are at the right, in the middle)
        aim_x_ = std::clamp(aim_x_ + lx * 3.2f, 6.0f, aim_y_ > 60 && aim_y_ < 140 ? 212.0f : 250.0f);
        if (fires || lx != 0 || ly != 0) aim_left_ = kShown;
        if (aim_left_ > 0) aim_left_--;
        if (fires && !touches_.busy() && !p.touching)
            touches_.press(int(std::lround(aim_x_)), int(std::lround(aim_y_)), 4), touches_.wait(5);
        hud_.shown = aim_left_ > 0, hud_.x = aim_x_, hud_.y = aim_y_, hud_.down = fires;
        held &= ~kOurs, pressed &= ~kOurs;
        p.lx = p.ly = 0;
    } else {
        touches_.cancel();
        return false;
    }
    return touches_.step(x, y);
}

// The salvage arm: the left stick, or the D-pad, holds the lever and pulls it to the side, the farther the more, and its red
// knob down (the arm goes down faster) or up (slower); B is the red arrow (back to the ship): cross.
bool Sea::crane(const uint8_t* sprites, bool message, Pad& p, uint32_t& held, uint32_t& pressed, int& x, int& y) {
    (void)message;  // (the game's words over the top screen, the arm's hit: it plays on)
    // (the game's sprites are all hidden at one refresh in two while it plays: the lever is where it was last seen, for a few)
    const std::optional<At> seen = sprites ? lever(sprites) : std::nullopt;
    if (seen) lever_seen_ = {seen->x, seen->y, seen->knob_x, seen->knob_y}, lever_lost_ = 0;
    else if (lever_lost_ < 100) lever_lost_++;
    if (lever_lost_ >= 6 || p.touching) {
        lever_ = false, lever_rest_ = lever_slip_ = lever_up_ = 0, touches_.cancel();
        return false;
    }
    // (out of its dead zone, as far as it is pushed)
    const auto out = [](float v) { return std::copysign(std::clamp((std::fabs(v) - 0.2f) / 0.7f, 0.0f, 1.0f), v); };
    float lx = out(p.lx), ly = out(p.ly);
    if (held & (ntr::KeyLeft | ntr::KeyRight)) lx = float(!!(held & ntr::KeyRight)) - float(!!(held & ntr::KeyLeft));
    if (held & (ntr::KeyUp | ntr::KeyDown)) ly = float(!!(held & ntr::KeyDown)) - float(!!(held & ntr::KeyUp));
    if (pressed & ntr::KeyB) touches_.cancel(), touches_.wait(3), touches_.press(16, 176, kTouch), touches_.wait(kApart);
    held &= ~kOurs, pressed &= ~kOurs;
    p.lx = p.ly = 0;
    if (touches_.busy()) return lever_ = false, touches_.step(x, y);
    // (lifted, for the game to see it, before taking the lever again)
    if (lever_up_ > 0) return lever_up_--, false;
    // The stick's place is the lever's: let go, the lever is taken back to the middle and let go.
    const bool rest = lx == 0 && ly == 0;
    if (rest && !lever_) return false;
    const float to_x = kLeverX + lx * kLeverAcross, to_y = kLeverY + (ly > 0.5f ? kLeverUpDown : ly < -0.5f ? -kLeverUpDown : 0);
    if (!lever_) {  // (taken where it is, and held still there a moment: the game sees the screen once in three refreshes)
        lever_ = true, lever_rest_ = lever_slip_ = 0, lever_hold_ = 4;
        lever_x_ = float(lever_seen_.x + 16);
        lever_y_ = float(lever_seen_.knob_y >= 0 ? lever_seen_.knob_y : lever_seen_.y + 16);
    } else if (lever_hold_ > 0) {
        lever_hold_--;
    } else {
        lever_x_ += std::clamp(to_x - lever_x_, -8.0f, 8.0f);
        lever_y_ += std::clamp(to_y - lever_y_, -3.0f, 3.0f);
    }
    // The game lets go of it at times (a touch it did not see begin on it, the arm hit): when it has not followed the touch
    // for a while, the touch is lifted and the lever taken again.
    const int kx = lever_seen_.knob_x >= 0 ? lever_seen_.knob_x : lever_seen_.x + 16;
    const bool off = std::fabs(kx - lever_x_) > 20 || (lever_seen_.knob_y >= 0 && std::fabs(lever_seen_.knob_y - lever_y_) > 12);
    lever_slip_ = off ? lever_slip_ + 1 : 0;
    if (lever_slip_ > 15) return lever_ = false, lever_up_ = 4, false;
    if (rest && std::fabs(lever_x_ - kLeverX) < 0.5f && std::fabs(lever_y_ - kLeverY) < 0.5f && ++lever_rest_ > 3) return lever_ = false;
    if (!rest) lever_rest_ = 0;
    x = int(std::lround(lever_x_)), y = int(std::lround(lever_y_));
    return true;
}

}  // namespace play
