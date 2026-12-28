// The GPU composition of a frame's 2D (docs/PLAN.md, GPU step 2): both engines' 192 lines, from a FrameData, as
// melonDS's software renderer draws them (GPU2D_Soft.cpp, GPU_Soft.cpp), to the colour it would put on the screen.
//
// The whole FrameData goes to the GPU as a block of bytes (an RGBA8 texture 512 texels wide); a sprite pass draws the
// sprites, BG passes each BG, and a merge pass works out each pixel from those, the 3D layer and the line records
// (compose_shader.hpp). Out comes a 256x384 RGBA8 picture: engine A's lines in rows 0-191, engine B's in rows
// 192-383 (which screen each line goes to is FrameLines::screen_swap). The same code runs on GLES 3.0 (the desktop)
// and vitaGL (the Vita, its shaders in Cg).
//
// Not composed yet (counted by Composer::unsupported): engine A's VRAM and FIFO display modes. Composed only nearly:
// sprite mosaic (melonDS also latches what transparent sprite pixels leave in OBJLine, which the sprite pass drops).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "fast.hpp"
#include "frame_data.hpp"

namespace gpu2d {

// What a line's BG mode makes each BG of an engine: 0 nothing, 1 text, 2 affine, 3 extended, 4 large, 5 the 3D.
int bg_kind(int e, int bg, uint32_t dispcnt);

class Composer {
public:
    // Needs a current GL context. False, with error() saying why, if anything fails. flip: vitaGL keeps its
    // render targets' rows the other way up from GL's (only a run can tell: the bench's gpu2d_flip).
    // in_place (the Vita): the frame's data written straight into the texture's memory (after glFinish), else
    // through glTexSubImage2D.
    // fast: frames composed by FastComposer (fast.hpp) where it can, the rest (and all, if it does not start) by the
    // passes above.
    // extra: with the fast way, the picture that many pixels wider on each side (wide.hpp), and tex3d with it. What the first way
    // composes is 256 wide all the same: margin().
    bool init(bool flip = false, bool in_place = true, bool fast = true, int extra = 0);
    const FastComposer::Stats& fast_stats() const { return fast_.stats(); }
    uint64_t slow_frames() const { return slow_frames_; }
    // Where a shader that does not compile is written, as given to the compiler (prefix + its pass + ".txt").
    void set_source_dump(std::string prefix) { dump_prefix_ = std::move(prefix); }
    void shutdown();
    const std::string& error() const { return error_; }
    const std::string& notes() const { return notes_; }  // how long each program took to build, as log lines

    // Composes a frame into texture(). On the Vita the frame's data is written into a texture in place: the GPU must
    // be done with the last composition (glFinish). Leaves the default framebuffer bound. tex3d: with d.gpu3d, the
    // 3D layer (gpu3d::Renderer::texture()), else d.out3d.
    void compose(const FrameData& d, unsigned tex3d = 0);
    unsigned texture() const { return shown_both_ ? both_[last_ - 1].texture : plain() ? color_ : out_[last_ - 1].texture; }
    // Of the last: so many pixels, the DS's, on each side of the DS's 256.
    int margin() const { return slow_ ? 0 : extra_; }
    // How many times finer than the DS's engine A's picture is from the next one on, where the fast way makes it (FastComposer::set_scale):
    // to go with a 3D picture as fine.
    bool set_scale(int scale);
    // The fast way: engine A's lines alone (1) or both (2) (FastComposer::set_engines).
    void set_engines(int n) { fast_.set_engines(n); }
    // Of the last: the texture's size, and where in it an engine's picture is (with its margins), `scale` of its pixels to one of the DS's.
    int width() const { return (256 + 2 * margin()) * last_; }
    int height() const { return 192 * last_ + 192; }
    struct Area {
        int y, w, h, scale;  // (x: 0)
    };
    Area area(int engine) const {
        const int w = 256 + 2 * margin();
        return engine == 0 ? Area{0, w * last_, 192 * last_, last_} : Area{192 * last_, w, 192, 1};
    }
    // The desktop: the composed pixels, as melonDS's (0xAARRGGBB), width() per line, height() lines.
    void read(std::vector<uint32_t>& out);
    // Every picture of the last composition, as glReadPixels gives it (RGBA bytes, 256x384 each), one after another
    // in kTargetNames' order: to set a frame composed on the Vita beside the desktop's (tools/gpu2d_replay).
    static constexpr int kTargets = 7;
    static constexpr const char* kTargetNames[kTargets] = {"color", "obj", "objwin", "bg0", "bg1", "bg2", "bg3"};
    void read_targets(std::vector<uint8_t>& out);

    // What in this frame's records the shader does not compose yet: lines of each engine using it.
    struct Unsupported {
        int display_mode = 0, obj_mosaic = 0;
    };
    static Unsupported unsupported(const FrameData& d);

    struct Vertex {
        float x, y, z;   // clip space (z: the depth)
        float px, py;    // the target pixel: x 0-256, line 0-192
        float id;        // the engine; sprites: engine * 128 + sprite number
    };

private:
    void upload(const FrameData& d);
    void captures(const FrameData& d);

    int extra_ = 0;
    bool slow_ = false;  // the last one composed the first way
    int scale_ = 1, last_ = 1;  // the next one's, the last one's
    struct Picture {
        unsigned texture = 0, fbo = 0;
    };
    Picture out_[2];  // the fast way's, by scale, with the margins (at the DS's size without margins: color_)
    bool plain() const { return slow_ || (!extra_ && last_ == 1); }
    unsigned middle_ = 0, middle_fbo_ = 0;  // the 3D without them, for the first way

    // FrameData::captured: engine A's last picture on each screen (by FrameLines::screen_swap), and which frame it was
    unsigned kept_[2] = {}, kept_fbo_[2] = {};
    uint64_t kept_frame_[2] = {};
    Picture both_[2];                   // the composition with B's lines from those, by scale
    bool shown_both_ = false;           // and whether the last one is that

    FastComposer fast_;
    uint64_t slow_frames_ = 0;

    std::string error_, dump_prefix_, notes_;
    unsigned program_ = 0, tex_ = 0, fbo_ = 0, color_ = 0;
    unsigned sprite_program_ = 0, obj_ = 0, obj_fbo_ = 0;
    unsigned objwin_ = 0, objwin_fbo_ = 0;
    unsigned bg_programs_[3] = {};      // the BG passes: text; affine; extended and large
    unsigned bg_[4] = {}, bg_fbo_[4] = {};  // each BG's picture
    int window_uniform_ = -1;
    uint8_t* mem_ = nullptr;  // the Vita: the block's texture memory, rows mem_stride_ bytes apart
    unsigned mem_stride_ = 0;
    std::vector<uint8_t> staging_;
    std::vector<Vertex> quads_, window_quads_, screen_quads_;
    std::vector<Vertex> bg_quads_[3][4];  // [program][BG]
};

}  // namespace gpu2d
