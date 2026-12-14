// What one 2D engine draws a scanline with: melonDS's GPU2D::Unit state as its software renderer reads it, taken at
// the same moment (GPU::StartHBlank, after UpdateRegistersPreDraw, when it calls Renderer::DrawScanline).
//
// The GPU composes a whole screen from these 192 records at the end of the frame (docs/PLAN.md, GPU step 2), so every
// register that may change between lines is here: scrolling, affine reference points as they advance, windows as
// they open and close, blending, brightness. What changes once a frame at most (VRAM, palettes, OAM) is not.
#pragma once

#include <cstddef>
#include <cstdint>

namespace gpu2d {

struct EngineLine {
    uint32_t dispcnt;        // DISPCNT
    uint16_t bgcnt[4];       // BGxCNT
    uint16_t bg_x[4];        // BGxHOFS
    uint16_t bg_y[4];        // BGxVOFS
    int32_t aff_x[2];        // BG2/BG3 affine reference point, as advanced for this line (BGxXRefInternal)
    int32_t aff_y[2];
    int16_t pa[2], pb[2], pc[2], pd[2];  // BG2/BG3 affine parameters
    uint8_t win0[4], win1[4];  // WINx coordinates (x1, x2, y1, y2 as melonDS keeps them)
    uint8_t wincnt[4];         // WININ (0, 1), WINOUT (2), OBJ window (3)
    uint8_t layer_enable;      // layers enabled (melonDS applies DISPCNT's enables two lines late)
    uint8_t obj_enable;
    uint8_t forced_blank;
    uint8_t powered;           // the engine is on (POWCNT1; off, A shows black and B white)
    uint8_t win0_active, win1_active;
    uint8_t bg_mosaic_w, bg_mosaic_h, obj_mosaic_w, obj_mosaic_h;
    uint8_t bg_mosaic_y, obj_mosaic_y;
    uint32_t bg_mosaic_line;   // the BG line mosaic holds (melonDS's BGMosaicLine)
    uint8_t eva, evb, evy, pad0;
    uint16_t blendcnt;         // BLDCNT
    uint16_t master_brightness;
};
// The shaders read a record 32 bits at a time (compose_shader.hpp): these groups share an aligned word.
static_assert(offsetof(EngineLine, layer_enable) % 4 == 0 &&
              offsetof(EngineLine, powered) == offsetof(EngineLine, layer_enable) + 3,
              "layer_enable, obj_enable, forced_blank, powered: one word");
static_assert(offsetof(EngineLine, win0_active) % 2 == 0 &&
              offsetof(EngineLine, win1_active) == offsetof(EngineLine, win0_active) + 1,
              "win0_active, win1_active: one halfword");
static_assert(offsetof(EngineLine, eva) % 4 == 0 && offsetof(EngineLine, wincnt) % 4 == 0 &&
              offsetof(EngineLine, win0) % 4 == 0 && offsetof(EngineLine, win1) % 4 == 0 &&
              offsetof(EngineLine, bgcnt) % 4 == 0 && sizeof(EngineLine) % 4 == 0,
              "aligned words");

// What one engine draws a line's sprites with. melonDS draws them a line ahead (GPU::StartHBlank calls DrawSprites(line
// + 1) after DrawScanline(line); line 0's at VCOUNT 262), so this is taken then, apart from EngineLine.
struct ObjLine {
    uint32_t dispcnt;       // DISPCNT (sprite mapping, extended palettes)
    uint32_t mosaic_line;   // the line sprite mosaic holds (OBJMosaicLine)
    uint8_t enable;         // OBJEnable (melonDS applies DISPCNT's enable a line late)
    uint8_t powered;        // the engine is on (off, melonDS leaves its sprite line as it was)
    uint8_t pad[2];
};
static_assert(offsetof(ObjLine, enable) % 4 == 0 && offsetof(ObjLine, powered) == offsetof(ObjLine, enable) + 1 &&
              sizeof(ObjLine) % 4 == 0,
              "aligned words");

// One frame of records, both engines.
struct FrameLines {
    EngineLine a[192];
    EngineLine b[192];
    ObjLine obj_a[192];
    ObjLine obj_b[192];
    uint8_t screen_swap[192];  // POWCNT1 bit 15 per line: engine A on the top screen
    uint8_t screens_on[192];   // POWCNT1 bit 0 per line: the screens show anything (off, both black)
    uint32_t recorded;         // lines recorded this frame (192 when the frame was whole)
};

}  // namespace gpu2d
