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
};
constexpr int kLayouts = 3;
constexpr Layout kLayout[kLayouts] = {
    {{720, 2, 240, 180}, {0, 2, 720, 540}, {728, 196, 232, 346}},      // the bottom one large: where the game is played
    {{0, 92, 480, 360}, {480, 92, 480, 360}, {8, 466, 944, 76}},       // both the same
    {{0, 2, 720, 540}, {720, 2, 240, 180}, {728, 196, 232, 346}},      // the top one large: the map
};

struct Pad {
    float lx = 0, ly = 0;  // the left stick, -1 to 1, down positive
    float rx = 0, ry = 0;  // the right one
    uint32_t buttons = 0;  // the DS's (ntr::Key)
    bool touching = false;
    int tx = 0, ty = 0;    // on the DS's touch screen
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
