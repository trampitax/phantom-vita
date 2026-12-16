// The display as the Vita shows the game played (src/vita/present_gl.cpp), on the desktop: a frame handed to the GPU's side, drawn
// and composed with the same code, and put on a 960x544 picture (nearest pixels) as play::kLayout's first has it.
#pragma once

#include <string>

#include "../gpu3d/frame3d.hpp"
#include "frame_data.hpp"

namespace desktop {

// One frame; every `every`th goes to <prefix>-shot-NNNNN.ppm. (All are composed: what the pictures keep is kept.)
void shot(const gpu2d::FrameData& d, const gpu3d::Frame& f, const std::string& prefix, int every);

}  // namespace desktop
