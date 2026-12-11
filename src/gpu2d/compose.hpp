// The GPU composition of a frame's 2D (docs/PLAN.md, GPU step 2): both engines' 192 lines, from a FrameData, as
// melonDS's software renderer draws them (GPU2D_Soft.cpp, GPU_Soft.cpp), to the colour it would put on the screen.
//
// One draw: the whole FrameData goes to the GPU as a block of bytes, and a fragment shader works out each pixel from
// the line records, VRAM, palettes and the 3D layer. Out comes a 256x384 RGBA8 picture: engine A's lines in rows
// 0-191, engine B's in rows 192-383 (which screen each line goes to is FrameLines::screen_swap).
//
// Not composed yet (counted by Composer::unsupported): engine A's VRAM and FIFO display modes. Composed only nearly:
// sprite mosaic (melonDS also latches what transparent sprite pixels leave in OBJLine, which the sprite pass drops).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "frame_data.hpp"

namespace gpu2d {

class Composer {
public:
    // Needs a current GL context (GLES 3.0 on the desktop). False, with error() saying why, if anything fails.
    bool init();
    void shutdown();
    const std::string& error() const { return error_; }

    // Composes a frame; then read() gives its pixels, as melonDS's (0xAARRGGBB), 256 per line, 384 lines.
    void compose(const FrameData& d);
    void read(std::vector<uint32_t>& out);

    // What in this frame's records the shader does not compose yet: lines of each engine using it.
    struct Unsupported {
        int display_mode = 0, obj_mosaic = 0;
    };
    static Unsupported unsupported(const FrameData& d);

    struct Vertex {
        float x, y, z;  // target pixels, depth
        uint32_t id;    // engine * 128 + sprite number
    };

private:
    std::string error_;
    unsigned program_ = 0, vao_ = 0, tex_ = 0, fbo_ = 0, color_ = 0;
    unsigned sprite_program_ = 0, sprite_vao_ = 0, sprite_vbo_ = 0, obj_ = 0, obj_fbo_ = 0, depth_ = 0;
    unsigned objwin_ = 0, objwin_fbo_ = 0;
    int window_uniform_ = -1;
    int tex_rows_ = 0;
    std::vector<uint8_t> staging_;
    std::vector<Vertex> quads_, window_quads_;
};

}  // namespace gpu2d
