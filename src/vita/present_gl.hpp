// The Vita's display through vitaGL (the GPU), on a thread of its own.
//
// Step 1 of the GPU renderer (docs/PLAN.md): the frames melonDS's software renderer makes go to the screen as two
// textures, drawn by the GPU, so that the vitaGL side (init, memory, shaders compiled on the console, uploads, swaps)
// is in place and measured before any rendering moves to the GPU.
//
// The emulation thread only copies the two screens into a triple buffer (present_frame); the present thread takes the
// newest, uploads it and draws it with a full-screen panel (a CPU-drawn RGBA picture: the bench's text) behind.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "pad.hpp"

namespace present {

// GPU step 2 (docs/PLAN.md): the present thread composes the DS screens itself, from each frame's 2D data
// (gpu2d::Composer), which our melonDS renderer hands over (gpu2d::Mode::Gpu, through gpu2d::set_sink: this sets
// it). Called before start. flip: see gpu2d::Composer::init. dumps, every: up to `dumps` frames, those whose number
// is a multiple of `every`, written to <dump_prefix>-NNNNN.bin as they were composed: the FrameData, then every
// picture of the composition (gpu2d::Composer::read_targets), for tools/gpu2d_replay to set beside the desktop's.
// in_place: the frame's data written straight into the texture (after glFinish), else by glTexSubImage2D.
// gpu3d (GPU step 3): the 3D drawn on the GPU too (gpu3d::Renderer), from each frame's recorded 3D (gpu2d::set_gpu_3d:
// this sets it), in place of melonDS's software 3D.
// fast: see gpu2d::Composer::init (off while there are dumps to write).
// wide: the pictures with the margins of gpu2d/wide.hpp.
// gpu3d_options: gpu3d::Renderer::set_options (to see what costs what).
void set_compose(bool flip, int dumps = 0, int every = 300, std::string dump_prefix = {}, bool in_place = true,
                 bool gpu3d = false, unsigned gpu3d_options = 0, bool fast = true, bool wide = false);

// With gpu3d, before start. profile: one frame in `profile` timed part by part (glFinish after each), 0 none.
// repeat: a 3D picture that has not changed is not drawn again (gpu3d::Renderer::set_repeat). check: one frame in
// `check` is drawn and composed a second time, from nothing, and both its pictures set beside the first ones (slow;
// 0 none): whether what was shown is what a full draw gives, apart for the pictures kept, timed and neither.
void set_gpu3d_tests(int profile, bool repeat, int check);

// Starts vitaGL and the present thread. `panel` is 960x544 RGBA (0xAABBGGRR), uploaded again whenever `panel_dirty`
// is set. False if vitaGL did not start (the reason is in the log); nothing else is then usable.
bool start(const uint32_t* panel, std::atomic<bool>* panel_dirty);

// Where the DS's screens go, before start or while running: at sizes that are not whole multiples, each DS pixel with
// its edges blended over one of the display's, no more. (The bench's: both at 1x.) With set_compose.
// The top one is drawn over the bottom one, as opaque as top_opacity says (1: entirely, 0: not at all). wide: a bottom screen whose picture is a
// wide one (FrameData::wide) is shown whole; else the DS's 256 pixels of it. scale: the 3D, and engine A's picture with it,
// so many times finer than the DS's (1, 2), from the next picture on; at 1 if there is no room.
// one: the one camera (play::kOneCamera): the 3D's two lists made one picture, shown at the touch screen's refreshes.
void set_screens(const play::Rect& top, const play::Rect& bottom, float top_opacity = 1, bool wide = false, int scale = 1,
                 bool one = false);
// How many pictures it has shown, each a new one; and how many of the game's 3D pictures it was too late for.
unsigned shown();
unsigned lost();

// Parts of the panel drawn over the screens too, where they are in it: text with no room beside them, our own window.
struct Strip {
    play::Rect at;
    float opacity;
};
constexpr int kMostStrips = 6;
void set_strips(const Strip* strips, int count);

// Marks drawn over the bottom screen from the next picture on (play::Mark), copied. With set_screens.
void set_marks(const play::Mark* marks, int count);

// The two DS screens (256x192, 0xAARRGGBB), copied: they may be reused once this returns. (Not with set_compose.)
void frame(const uint32_t* top, const uint32_t* bottom);

// What the present thread did so far, as report lines.
std::string report();

}  // namespace present
