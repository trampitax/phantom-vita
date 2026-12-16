// The player's controls, and where the DS's screens are on the Vita's (the touch screen is the DS's bottom one).
#pragma once

#include <cstdint>

namespace play {

struct Rect {
    int x, y, w, h;
};
// How the two screens share the 960x544 display.
struct Layout {
    Rect top, bottom;
    Rect text;  // what is left, for a few lines of text
    bool large = false;  // the bottom one shown large enough for a 3D finer than the DS's
    bool over = false;  // the bottom one fills the display, the top one (as opaque as play::Settings says) and the text over it
};
constexpr int kLayouts = 4;
constexpr int kTwoScreens = 2;  // (both the same) in place of an `over` one while a scene plays across both: the intro, the shop
constexpr Layout kLayout[kLayouts] = {
    // the bottom one over the whole display, stretched (a third wider than it should be), the top one, the map, in the corner
    // the game leaves free
    {{712, 8, 240, 180}, {0, 0, 960, 544}, {712, 194, 240, 112}, true, true},
    {{720, 2, 240, 180}, {0, 2, 720, 540}, {728, 196, 232, 346}, true},  // the bottom one large: where the game is played
    {{0, 92, 480, 360}, {480, 92, 480, 360}, {8, 466, 944, 76}},       // both the same
    {{0, 2, 720, 540}, {720, 2, 240, 180}, {728, 196, 232, 346}},      // the top one large: the map
};

struct Pad {
    float lx = 0, ly = 0;  // the left stick, -1 to 1, down positive
    float rx = 0, ry = 0;  // the right one
    uint32_t buttons = 0;  // the DS's (ntr::Key)
    bool touching = false;
    int tx = 0, ty = 0;    // on the DS's touch screen
    bool finger = false;   // any finger, and where on the display (our own window's)
    int fx = 0, fy = 0;
};

// Marks over the bottom screen (an item's aim), in the DS's pixels: squares `size` wide around x, y.
struct Mark {
    float x, y, size;
    bool bright;
};
constexpr int kMostMarks = 72;

// A finger at x, y of the display, on the bottom screen of `r`: where on the DS's. `held`: it was on it already, and may
// leave by its edges (a line drawn up to the edge of the map).
inline bool to_ds(const Rect& r, int x, int y, bool held, int& tx, int& ty) {
    const bool in = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
    if (!in && !held) return false;
    const auto clamp = [](int v, int most) { return v < 0 ? 0 : v > most ? most : v; };
    tx = clamp((x - r.x) * 256 / r.w, 255);
    ty = clamp((y - r.y) * 192 / r.h, 191);
    return true;
}

// The console's controls now (src/vita/pad_vita.cpp); elsewhere, nothing.
#ifdef __vita__
void pad_start();
Pad pad_read(int layout);
int system_language();  // the console's, as the DS numbers them (1 English, 2 French, 5 Spanish...)
#else
inline void pad_start() {}
inline Pad pad_read(int) { return {}; }
#endif

}  // namespace play
