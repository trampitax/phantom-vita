// Our melonDS renderer (docs/PLAN.md, GPU step 2).
//
// Installed in place of melonDS's software renderer (gpu2d::install, by wrapping GPU::SetRenderer at link time), it
// records the 2D state of every scanline (line_state.hpp). In this first stage it still has melonDS's software
// renderer draw everything (it keeps one inside and hands it every call), so the picture is the same; the GPU
// composition replaces that drawing in the next stages.
#pragma once

#include <cstdint>

#include "line_state.hpp"

namespace gpu2d {

enum class Mode {
    Off,     // melonDS's software renderer, as upstream installs it
    Record,  // ours: records each line, melonDS's software renderer still draws
};

// Which renderer GPU::SetRenderer installs from now on (set before the runtime is created).
void set_mode(Mode mode);

struct Stats {
    uint64_t frames = 0;         // frames finished
    uint64_t whole_frames = 0;   // of them with all 192 lines recorded
    uint64_t lines = 0;          // lines recorded
};
Stats stats();

// The last whole frame's records (valid until the next frame ends), or null before the first one.
const FrameLines* last_frame();

}  // namespace gpu2d
