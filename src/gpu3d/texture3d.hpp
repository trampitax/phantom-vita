// A DS 3D texture decoded on the CPU (GPU step 3, docs/PLAN.md): what SoftRenderer3D::TextureLookup gives for each of
// its texels, as a picture the GPU samples like any other.
#pragma once

#include <cstdint>
#include <vector>

namespace gpu3d {

struct Decoded {
    int width = 0, height = 0;
    std::vector<uint32_t> texels;  // RGBA bytes: 6-bit channels, 5-bit alpha (not scaled to 0-255)
    uint32_t alpha_min = 31, alpha_max = 0;
    bool translucent = false;  // any alpha from 1 to 30
    uint64_t hash = 0;         // of the texels
};

// tex: the flattened texture VRAM (512 KiB); pal: the texture palettes (128 KiB). texparam's format must not be 0.
void decode(const uint8_t* tex, const uint8_t* pal, uint32_t texparam, uint32_t texpal, Decoded& out);

}  // namespace gpu3d
