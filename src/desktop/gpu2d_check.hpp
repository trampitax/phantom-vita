// The desktop harness of GPU step 2 (docs/PLAN.md): each frame, our GPU composition of the 2D (gpu2d::Composer)
// against melonDS's picture, pixel by pixel; and pictures of the first frames that differ.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace desktop {

class Gpu2dCheck {
public:
    // dump_prefix: where the pictures go (<prefix>-NNNNN.ppm); dumps: how many frames that differ to keep;
    // dump_every: also every Nth frame compared (0: none), to see which scenes a run went through.
    // with_3d (GPU step 3, gpu3d=2): the composition takes its 3D layer from the 3D drawn on the GPU, not melonDS's.
    Gpu2dCheck(std::filesystem::path dump_prefix, int dumps, int dump_every, bool with_3d = false);
    ~Gpu2dCheck();

    // One frame, with melonDS's screens (as the runtime hands them to the host): composes the frame's data, if
    // gpu2d took it (gpu2d::last_data), and compares. The first call sets up the GL context on the calling thread.
    void frame(const uint32_t* top, const uint32_t* bottom);

    std::string report() const;

private:
    struct Impl;
    Impl* impl_;
};

}  // namespace desktop
