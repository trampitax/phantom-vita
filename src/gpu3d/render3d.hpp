// GPU step 3 (docs/PLAN.md): a DS 3D picture drawn on the GPU from a recorded frame (frame3d.hpp), as melonDS's
// software rasteriser (GPU3D_Soft.cpp) draws it, into a 256x192 picture in its colour buffer's format: 6 bits a
// colour channel, alpha 5 bits (r | g << 8 | b << 16 | a << 24 as RGBA bytes), what the 2D composition takes as the
// 3D layer (gpu2d::Composer::compose's tex3d).
//
// The same code on GLES 3.0 (the desktop) and vitaGL (the Vita), its shaders written once for both
// (render3d_shader.hpp). The textures are decoded on the CPU (texture3d.hpp), each once, and again only when the
// texture VRAM changes. Drawn: vertex colours (and the toon/highlight table), textures (the 7 formats), Z or W depth,
// the alpha test, translucent pixels blended in the polygons' order (not twice over the same translucent polygon ID),
// the clear colour and depth, edge marking (with anti-aliasing's blend of a marked edge). Not yet: shadow polygons,
// wireframe and line polygons, fog, anti-aliasing of polygon edges, the clear bitmap.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "frame3d.hpp"
#include "texture3d.hpp"

namespace gpu3d {

class Renderer {
public:
    // Needs a current GL context; false with error() saying why. flip: as gpu2d::Composer::init's.
    // extra: the picture that many pixels wider on each side, as the frames' vertices then are (gx::set_wide_extra).
    bool init(bool flip = false, int extra = 0);
    // How many times finer than the DS's the pictures are, from the next one on: 1, as melonDS draws, or kMostScale, each vertex then where it
    // really is, not at a whole pixel of the DS's (Vertex::part_x). False, and as it was, if there is no room for them (notes()).
    static constexpr int kMostScale = 2;
    bool set_scale(int scale);
    int scale() const { return scale_; }
    int width() const { return width_ * scale_; }
    int height() const { return 192 * scale_; }
    void set_source_dump(std::string prefix) { dump_prefix_ = std::move(prefix); }
    void shutdown();
    const std::string& error() const { return error_; }
    const std::string& notes() const { return notes_; }

    // Draws a frame into texture(). Leaves the default framebuffer bound.
    void draw(const Frame& f);
    unsigned texture() const { return targets_[scale_ - 1].final; }
    // The picture, as melonDS's colour buffer holds it, line 0 first, width() a line.
    void read(std::vector<uint32_t>& out);

    struct Stats {
        uint64_t frames = 0, polygons = 0, draws = 0;
        uint64_t repeated = 0;  // of the frames, those that were the one before again: not drawn
        uint64_t decoded = 0, uploaded = 0;  // textures decoded, and of them those whose texels had changed
        // frames profiled (set_profile), and their time in each part (µs, the GPU's included: glFinish after each)
        uint64_t profiled = 0, textures_us = 0, polygons_us = 0, ids_us = 0, final_us = 0;
    };
    const Stats& stats() const { return stats_; }

    // The next draw timed part by part (a glFinish after each: slower).
    void set_profile(bool on) { profile_ = on; }
    // To see what costs what: kNoTextures draws every polygon untextured, kNoEdges skips edge marking (and the ID
    // pass it needs).
    enum : unsigned { kNoTextures = 1, kNoEdges = 2 };
    void set_options(unsigned options) { options_ = options; }
    // Whether a picture that has not changed is kept (the default) or drawn again all the same.
    void set_repeat(bool keep) { keep_ = keep; }
    // The next draw draws, whatever it is given.
    void forget() { drawn_ = 0; }

    struct Vertex {
        float x, y, z, w;  // clip space
        float r, g, b;     // the vertex colour, 0-511
        float s, t;        // texture coordinates, 0-1 over the texture
        float alpha, id;   // the polygon's
    };

private:
    struct Texture {
        unsigned name = 0;
        int width = 0, height = 0;
        uint32_t alpha_min = 31, alpha_max = 31;
        bool translucent = false;
        uint64_t hash = 0;
        uint64_t checked = 0;  // the texture VRAM it was last decoded from (contents_)
    };
    // The polygons' programs: [textured][mode: modulate, decal, toon][alphas tested], those there are.
    struct Program {
        unsigned name = 0;
        int toon = -1, highlight = -1, range = -1;
        uint64_t frame = 0;  // the frame its tables were last set for
    };
    const Texture& texture_for(const Frame& f, uint32_t texparam, uint32_t texpal);
    void drop_textures();

    std::string error_, dump_prefix_, notes_;
    bool flip_ = false;
    int width_ = 256;  // at the DS's size
    int scale_ = 1;
    Program programs_[2][3][2];
    unsigned id_programs_[2] = {};     // [textured]
    unsigned final_programs_[2] = {};  // [edge marking]
    unsigned inside_program_ = 0;      // edge marking away from the picture's edge (0: the other does)
    struct Targets {
        unsigned fbo = 0, color = 0, depth = 0;
        unsigned id = 0, id_fbo = 0, id_depth = 0;  // the opaque pixels' polygon IDs and depths (edge marking)
        unsigned final = 0, final_fbo = 0;          // the picture after the final pass
    };
    Targets targets_[kMostScale];  // by scale, made when first asked for
    bool make(int scale);
    void drop(int scale);
    std::unordered_map<uint64_t, Texture> textures_;  // by TexParam and TexPalette
    size_t texture_bytes_ = 0;
    uint64_t contents_ = 0;  // counts the texture VRAM's contents seen
    uint32_t tex_version_ = 0, pal_version_ = 0;
    uint64_t drawn_ = 0;  // the frame in texture() (Frame::recorded)
    unsigned drawn_options_ = 0;
    Decoded decoded_;
    std::vector<Vertex> verts_;
    Stats stats_;
    bool profile_ = false, keep_ = true;
    unsigned options_ = 0;
};

}  // namespace gpu3d
