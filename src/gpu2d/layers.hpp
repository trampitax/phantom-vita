// The 2D's layers drawn on the CPU, only when what they are made of changes (docs/PLAN.md, "The 2D composition made
// for the Vita's GPU"): a whole BG as a picture, which the GPU then scrolls or turns, and an engine's sprites as a
// picture of the screen. Pixels are RGBA bytes: 6-bit channels as melonDS blends them (color6), and in the alpha byte
// 31 for a BG's pixels, sprite_code for a sprite's, 0 where there is nothing.
#pragma once

#include <cstdint>
#include <vector>

#include "frame_data.hpp"

namespace gpu2d {

// A BG's picture, by what decides it besides VRAM and palettes.
struct BgSource {
    enum Kind : uint8_t { Text, Affine, ExtendedTiles, Bitmap, Direct };
    uint8_t engine = 0;
    uint8_t kind = Text;
    uint8_t colors256 = 0;   // Text
    uint8_t ext_palette = 0;  // the extended palettes, from slot ext_slot
    uint8_t ext_slot = 0;
    uint8_t pad[3] = {};
    uint32_t tileset = 0, tilemap = 0;  // (bitmaps: tilemap is their start)
    uint16_t width = 0, height = 0;
    bool operator==(const BgSource& o) const;
};

// The source of an engine's BG for a line, its kind (bg_kind: 1 text, 2 affine, 3 extended, 4 large).
BgSource bg_source(int engine, int bg, int kind, const EngineLine& l);

// Draws it. rows: which rows of 16 of the standard palette it took colours from (a bit each).
void draw_bg(const FrameData& d, const BgSource& s, std::vector<uint32_t>& out, uint32_t& rows);

// An engine's sprites (256x192; not the OBJ window's), as melonDS's DrawSprites leaves them in OBJLine.
// extra: rows that many pixels wider on each side (the DS's 256 in the middle); in a wide picture engine A's moved as d.hud says.
void draw_sprites(const FrameData& d, int engine, uint32_t* out, int extra = 0);
// The alpha byte of a sprite's pixel: 1 + its BG priority + 4 * (0 normal, 1 semi-transparent, 1 + alpha (1-16) for
// bitmap sprites).

// The DS's 15-bit colour (and bit 15) as melonDS takes it for drawing, 6 bits a channel.
inline uint32_t color6(uint32_t c) {
    return ((c & 0x001F) << 1) | ((((c & 0x03E0) >> 4) | ((c & 0x8000) >> 15)) << 8) | (((c & 0x7C00) >> 9) << 16);
}

}  // namespace gpu2d
