// The 2D composition made for the Vita's GPU (docs/PLAN.md): the same picture as gpu2d::Composer's first way (its
// shaders decode VRAM and read the line records a pixel at a time: ~65 ms of GPU a frame, run 25.1), with that work
// on the CPU and only when something changes: BGs and sprites drawn into textures (layers.hpp); each BG placed on the
// screen by textured rectangles; and the merge drawn in rectangles over which the lines' state (priorities, windows,
// blending, brightness) is the same, as uniforms, with no integers in the shader.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "layers.hpp"

namespace gpu2d {

class FastComposer {
public:
    // extra: the pictures that many pixels wider on each side (wide.hpp), and tex3d with them.
    bool init(bool flip, int extra, const std::string& dump_prefix, std::string& error, std::string& notes);
    void shutdown();
    bool ready() const { return merges_[0].program != 0; }

    // Whether this frame uses nothing it leaves to the first way: the OBJ window, BG mosaic, the VRAM and FIFO display
    // modes.
    static bool supports(const FrameData& d);

    int width() const { return width_; }

    // Engine A's part of the picture, 192 lines at the top, made that many times finer (1 or 2), for a 3D picture that is; the 2D's pixels
    // are then squares of them. Engine B's stays as it is, below it: the DS's other screen, seen small or with no 3D of its own.
    // False, and as it was, if there is no room.
    bool set_scale(int scale, std::string& notes);
    int out_width() const { return width_ * scale_; }
    int out_height() const { return 192 * scale_ + 192; }

    // Into fbo (out_width() x out_height(), as Composer's picture). tex3d: the 3D layer with d.gpu3d (else d.out3d is uploaded).
    void compose(const FrameData& d, unsigned tex3d, unsigned fbo);
    // Engine A's lines alone (1), or both (2): the one camera shows A's screen only, and B's (the top screen's captured
    // picture, a BG drawn again each frame) would cost the CPU for nothing.
    void set_engines(int n) { engines_ = n; }

    // Pictures' lines (v0-v1 of each one's height) as they are into rows y0-y1 of the framebuffer, `height` rows high: together
    // all of it (what a pass leaves undrawn is not counted on to stay: the Vita's GPU draws in tiles).
    struct Strip {
        unsigned texture;
        float v0, v1;
        int y0, y1;
        float u0 = 0, u1 = 1;
        int x1 = 0;  // up to that column (0: all of them)
    };
    void copy(const Strip* strips, int count, unsigned fbo, int width, int height);

    struct Stats {
        uint64_t frames = 0, bgs_drawn = 0, sprites_drawn = 0, rectangles = 0, draws = 0, light = 0;  // (light: rectangles with the lighter shader)
        uint64_t layers_us = 0;  // the CPU drawing BGs and sprites (and their uploads)
    };
    const Stats& stats() const { return stats_; }

private:
    struct Picture {  // a BG's
        BgSource source;
        unsigned texture = 0;
        uint32_t vram = 0, ext = 0, rows = 0;  // the versions it was drawn from, the palette rows it used
        uint8_t palette[512];
        uint64_t used = 0;  // the frame it was last wanted
        std::vector<uint8_t> blank;  // by line: nothing on it
    };
    struct Vertex {
        float x, y, u, v;
    };
    const Picture& picture(const FrameData& d, const BgSource& s);
    void sprites(const FrameData& d);
    void backgrounds(const FrameData& d, unsigned tex3d);
    void merge(const FrameData& d, unsigned fbo);

    int extra_ = 0, width_ = 256, scale_ = 1;
    int engines_ = 2;
    unsigned fine_ = 0, fine_fbo_ = 0;  // BG 0's picture, whichever engine's, where it is finer: the 3D is BG 0
    unsigned copy_ = 0, clip_ = 0;
    struct Merge {  // the merge's programs: for every layer; where one at most can show
        unsigned program = 0;
        int u_tall = -1, u_on = -1, u_ord = -1, u_t1 = -1, u_t2 = -1, u_is3d = -1, u_obj = -1, u_back = -1, u_backt = -1, u_fx = -1, u_ev = -1,
            u_master = -1;
    } merges_[2];
    // Of each engine's lines: no BG picture (by BG), no sprite has anything on it.
    bool blank_[2][4][192] = {}, no_sprites_[2][192] = {};
    unsigned direct_ = 0;  // the 3D's own picture, read by the merge as engine A's BG 0: not scrolled
    unsigned bg_[4] = {}, bg_fbo_[4] = {};
    unsigned obj_ = 0, out3d_ = 0;
    std::vector<Picture> pictures_;
    std::vector<uint32_t> pixels_, obj_pixels_;
    // what each engine's sprites were last drawn from
    struct Sprites {
        bool drawn = false;
        uint32_t vram = 0, ext = 0;
        uint8_t oam[1024], palette[512];
        ObjLine lines[192];
        uint8_t mosaic[192];
        uint32_t wide;
        Hud hud;
    } held_[2];
    std::vector<Vertex> verts_;
    Stats stats_;
};

}  // namespace gpu2d
