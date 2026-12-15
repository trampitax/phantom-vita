// GPU step 3 (docs/PLAN.md): a DS 3D picture drawn on the GPU from a recorded frame (frame3d.hpp), as melonDS's
// software rasteriser (GPU3D_Soft.cpp) draws it, into a 256x192 picture in its colour buffer's format: 6 bits a
// colour channel, alpha 5 bits (r | g << 8 | b << 16 | a << 24 as RGBA bytes), what the 2D composition takes as the
// 3D layer (gpu2d::Composer::compose's tex3d).
//
// The same code on GLES 3.0 (the desktop) and vitaGL (the Vita), its shaders written once for both
// (render3d_shader.hpp). Drawn: vertex colours (and the toon/highlight table), textures (the 7 formats, decoded in
// the shader from the texture VRAM), Z or W depth, the alpha test, translucent pixels blended in the polygons' order
// (not twice over the same translucent polygon ID), the clear colour and depth, edge marking (with anti-aliasing's
// blend of a marked edge). Not yet: shadow polygons, wireframe and line polygons, fog, anti-aliasing of polygon
// edges, the clear bitmap.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "frame3d.hpp"

namespace gpu3d {

class Renderer {
public:
    // Needs a current GL context; false with error() saying why. flip: as gpu2d::Composer::init's. in_place (the
    // Vita): the texture VRAM written straight into its texture's memory (the GPU must be done with the last frame).
    bool init(bool flip = false, bool in_place = true);
    void set_source_dump(std::string prefix) { dump_prefix_ = std::move(prefix); }
    void shutdown();
    const std::string& error() const { return error_; }
    const std::string& notes() const { return notes_; }

    // Draws a frame into texture(). Leaves the default framebuffer bound.
    void draw(const Frame& f);
    unsigned texture() const { return final_; }
    // The picture, as melonDS's colour buffer holds it, line 0 first, 256 a line.
    void read(std::vector<uint32_t>& out);

    struct Stats {
        uint64_t frames = 0, polygons = 0, draws = 0, vram_uploads = 0;
        // frames profiled (set_profile), and their time in each part (µs, the GPU's included: glFinish after each)
        uint64_t profiled = 0, upload_us = 0, polygons_us = 0, ids_us = 0, final_us = 0;
    };
    const Stats& stats() const { return stats_; }

    // The next draw timed part by part (a glFinish after each: slower).
    void set_profile(bool on) { profile_ = on; }
    // To see what costs what: kNoTextures draws every polygon untextured, kNoEdges skips edge marking (and the ID
    // pass it needs).
    enum : unsigned { kNoTextures = 1, kNoEdges = 2 };
    void set_options(unsigned options) { options_ = options; }

    struct Vertex {
        float x, y, z, w;  // clip space
        float r, g, b;     // the vertex colour, 0-511
        float s, t;        // texture coordinates, 12.4
        float info[4];     // the polygon's alpha + mode * 32 + ID * 128, TexParam low and high, TexPalette
    };

private:
    void upload(const Frame& f);

    std::string error_, dump_prefix_, notes_;
    bool flip_ = false;
    unsigned programs_[2] = {};  // Z-buffering, W-buffering
    unsigned fbo_ = 0, color_ = 0, depth_ = 0, vram_ = 0;
    unsigned id_ = 0, id_fbo_ = 0, id_depth_ = 0;  // the opaque pixels' polygon IDs and depths (edge marking)
    unsigned final_ = 0, final_fbo_ = 0, final_program_ = 0;  // the picture after the final pass
    uint8_t* mem_ = nullptr;  // the Vita: the VRAM texture's memory, rows mem_stride_ bytes apart
    unsigned mem_stride_ = 0;
    uint32_t tex_version_ = 0, pal_version_ = 0;  // what the VRAM texture holds (Frame::tex_version, pal_version)
    std::vector<uint8_t> staging_;
    std::vector<Vertex> verts_;
    Stats stats_;
    bool profile_ = false;
    unsigned options_ = 0;
};

}  // namespace gpu3d
