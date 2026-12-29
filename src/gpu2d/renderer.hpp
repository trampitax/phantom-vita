// Our melonDS renderer (docs/PLAN.md, GPU step 2).
//
// Installed in place of melonDS's software renderer (gpu2d::install, by wrapping GPU::SetRenderer at link time), it
// records the 2D state of every scanline (line_state.hpp). In this first stage it still has melonDS's software
// renderer draw everything (it keeps one inside and hands it every call), so the picture is the same; the GPU
// composition replaces that drawing in the next stages.
#pragma once

#include <cstdint>

#include "../gpu3d/frame3d.hpp"
#include "frame_data.hpp"
#include "line_state.hpp"

namespace gpu2d {

enum class Mode {
    Off,     // melonDS's software renderer, as upstream installs it
    Record,  // ours: records each line, melonDS's software renderer still draws
    Frames,  // as Record, and at the end of each frame takes everything else the GPU needs (last_data)
    Gpu,     // ours only records and takes each frame's data for the sink: melonDS's software 2D draws nothing
             // (its framebuffers keep what they had: the picture is the sink's to draw)
};

// Which renderer GPU::SetRenderer installs from now on (set before the runtime is created).
void set_mode(Mode mode);

// Mode::Gpu: where each frame's data goes, at the start of VBlank on the emulation's thread. acquire gives a FrameData
// to fill (or null: the frame is skipped); publish hands it over once filled.
// With set_gpu_3d, frame3d gives the 3D frame that goes with the FrameData acquire last gave (it keeps the texture
// VRAM it last had: only what changed since is copied in).
struct Sink {
    FrameData* (*acquire)(void* user) = nullptr;
    void (*publish)(void* user) = nullptr;
    gpu3d::Frame* (*frame3d)(void* user) = nullptr;
    // The one camera (gx::set_seam): a frame whose 3D is the top screen's list is not shown, its list only set aside.
    // top3d, given the screen engine A showed it on (0 top, 1 touch): where it goes, or null to hand the frame over as
    // any other; then publish_top. (Nothing else of the frame is taken: half the frames' copying saved.)
    gpu3d::Frame* (*top3d)(void* user, int screen) = nullptr;
    void (*publish_top)(void* user) = nullptr;
    void* user = nullptr;
};
void set_sink(const Sink& sink);

struct Stats {
    uint64_t frames = 0;         // frames finished
    uint64_t whole_frames = 0;   // of them with all 192 lines recorded
    uint64_t lines = 0;          // lines recorded
    // The emulation thread waiting for the 3D thread, in all (µs): melonDS's own wait at VCOUNT 192
    // (Finish3DRendering), and read_3d's for the thread to be idle at VBlank (Mode::Gpu, threaded).
    uint64_t wait_finish_us = 0, wait_idle_us = 0;
    // Taking the frame's data at VBlank (VRAM, palettes, OAM, the 3D; µs in all), and how many VRAM regions it
    // copied (of 8 a frame: only those changed since that FrameData last had them).
    uint64_t fill_us = 0, region_copies = 0;
    // set_gpu_3d: 3D frames recorded, and texture VRAM regions (texture, palettes) copied to the sink's frames
    uint64_t frames_3d = 0, tex_copies = 0;
    uint64_t same_3d = 0;     // of those, the ones that were the one before again
};
Stats stats();

// Whether the game now shows 3D on both screens (FrameData::captured), as of the last frame; the emulation's thread. It holds for
// half a second after the last such frame.
bool two_screens();

// Whether the pause's dark lines lie over the game, in the last frame (sheet_over). The emulation's thread.
bool paused();
// The sprites (OAM, 1024 bytes) of the bottom screen in the last frame.
const uint8_t* bottom_sprites();

// The wide picture (wide.hpp). set_wide_pictures: the 3D recorded has the margins (set before the runtime is created, with
// gx::set_wide_extra). wide_layout, at any time: whether engine A, on the bottom screen, may be shown so now; message: a conversation.
void set_wide_pictures(bool on);
void wide_layout(bool on, bool message);
// Whether engine B's lines are composed (the one camera shows engine A's alone): else its VRAM is not copied into the
// frames handed over (the top screen's captured picture, rewritten every frame), until it is wanted again.
void set_engine_b(bool wanted);
// Engine A's sprites as moved in the frame last taken, if it is a wide one; else null. The emulation's thread.
const Hud* wide_hud();
bool wide_flat();  // and whether something lies over the middle of it, to be touched where it is seen (a message, the pause)

// The last whole frame's records (valid until the next frame ends), or null before the first one.
const FrameLines* last_frame();

// Mode::Frames: the last whole frame's data (valid until the next frame ends), or null.
const FrameData* last_data();

// GPU step 3: record each 3D frame melonDS renders (set before the runtime is created). Mode::Frames: last_3d is
// the one last_data's out3d was drawn from (valid until the next frame ends), or null.
void set_record_3d(bool on);
const gpu3d::Frame* last_3d();

// GPU step 3, Mode::Gpu: the 3D drawn on the GPU (set before the runtime is created). melonDS's software 3D draws
// nothing: each frame handed to the 3D renderer is recorded, and goes to the sink with the FrameData its lines are
// shown in (FrameData::gpu3d set, out3d left as it was), for the sink to draw (gpu3d::Renderer).
void set_gpu_3d(bool on);

}  // namespace gpu2d
