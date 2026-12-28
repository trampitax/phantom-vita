// GPU step 3 (docs/PLAN.md): what the GPU needs to draw one DS 3D picture, recorded from melonDS's GPU3D when it hands
// a frame to its renderer (Renderer::Start3DRendering, VCOUNT 215): the polygons, already transformed, clipped and
// sorted as melonDS's software rasteriser takes them, the rendering state, and the texture VRAM.
//
// Values as melonDS keeps them: positions in screen pixels (0-256, 0-192; wider in a wide picture), depth (FinalZ) and w (FinalW) as 24-bit
// integers, vertex colours 9 bits a channel (0-511: the software renderer takes the top 6), texture coordinates
// 12.4 fixed point.
#pragma once

#include <cstdint>
#include <vector>

namespace gpu3d {

struct Vertex {
    int32_t x, y;      // FinalPosition
    uint32_t z, w;     // the polygon's FinalZ, FinalW for this vertex
    int32_t r, g, b;   // FinalColor
    int16_t s, t;      // TexCoords
    uint8_t part_x, part_y;  // how far into its pixel it lies, in 256ths (gx.cpp's fine)
    int32_t clip[4];   // Position: x, y, z, w before the viewport (the one camera's map, seam.hpp)
};

struct Polygon {
    uint32_t attr = 0, texparam = 0, texpal = 0;
    uint32_t first = 0, count = 0;  // its vertices in Frame::verts
    bool wbuffer = false, translucent = false, shadow_mask = false, shadow = false, facing = false, line = false,
         degenerate = false;
};

struct Frame {
    uint32_t dispcnt = 0;  // DISP3DCNT as rendered
    uint8_t alpha_ref = 0;
    uint32_t clear_attr1 = 0, clear_attr2 = 0;
    uint16_t toon[32] = {}, edge[8] = {};
    uint32_t fog_color = 0, fog_offset = 0, fog_shift = 0;
    uint8_t fog_density[34] = {};
    std::vector<Polygon> polys;
    std::vector<Vertex> verts;
    // the texture and texture palette VRAM, flattened (melonDS's VRAMFlat_Texture, VRAMFlat_TexPal)
    std::vector<uint8_t> tex, texpal;
    // which contents they hold: a renderer that holds these already need not take them again (0: not known)
    uint32_t tex_version = 0, pal_version = 0;
    uint64_t recorded = 0;  // how many frames were recorded before this one (0: none yet)
    int8_t half = -1;       // the one camera (gx::seam_list): the screen its list was built for, -1 none
};

}  // namespace gpu3d
