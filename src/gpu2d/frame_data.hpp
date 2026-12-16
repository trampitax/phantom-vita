// Everything the GPU composes one frame from (docs/PLAN.md, GPU step 2): the line records, and what changes at most
// once a frame, taken when the frame ends: melonDS's flattened VRAM per region, the palettes and OAM; and the 3D
// layer, as melonDS's 3D renderer hands each line to the 2D (6-bit colour, 5-bit alpha in bits 24-28).
//
// The GPU reads it as one block of bytes (compose.cpp), at the offsets of these fields.
#pragma once

#include <cstdint>

#include "line_state.hpp"
#include "wide.hpp"

namespace gpu2d {

// The flattened VRAM regions.
enum Region { kBgA, kBgB, kObjA, kObjB, kBgExtA, kBgExtB, kObjExtA, kObjExtB, kRegions };

struct FrameData {
    FrameLines lines;
    uint8_t palette[2048];       // standard palettes: BG A, OBJ A, BG B, OBJ B (512 bytes each)
    uint8_t oam[2048];           // OAM A, OAM B
    uint8_t bg_a[512 * 1024];    // VRAMFlat_ABG
    uint8_t bg_b[128 * 1024];    // VRAMFlat_BBG
    uint8_t obj_a[256 * 1024];   // VRAMFlat_AOBJ
    uint8_t obj_b[128 * 1024];   // VRAMFlat_BOBJ
    uint8_t bg_ext_a[32 * 1024];  // BG extended palettes, 4 slots of 8 KiB
    uint8_t bg_ext_b[32 * 1024];
    uint8_t obj_ext_a[8 * 1024];  // OBJ extended palettes
    uint8_t obj_ext_b[8 * 1024];
    uint32_t out3d[192 * 256];
    // GPU step 3: the 3D layer drawn on the GPU (gpu3d::Renderer) instead of out3d, read with melonDS's 3D X scroll
    // (GPU3D::RenderXPos) and, when the frame was aborted (GPU3D::AbortFrame), not at all (GetLine's zeros)
    uint32_t gpu3d;
    uint32_t render3d_xpos;
    uint32_t render3d_abort;
    uint32_t version[kRegions];  // of each region: the same number, the same contents (what was made from them holds)
    // The 3D on both screens (the intro): the game has engine A, with the 3D, change screens every frame, and capture what it
    // shows into VRAM, which engine B shows on the other screen a frame later. The GPU's pictures never get to that VRAM: the
    // Composer keeps A's for B.
    uint32_t captured;           // A's picture is captured, whole
    uint32_t shows_capture;      // and B shows nothing but the one captured in the frame before
    uint32_t wide;               // engine A's picture is a wide one, with its edge pieces moved (wide.hpp)
    Hud hud;
    uint64_t frame;              // which frame (Stats::frames when it ended)
};

}  // namespace gpu2d
