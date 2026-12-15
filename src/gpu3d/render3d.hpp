// GPU step 3 (docs/PLAN.md): a DS 3D picture drawn on the GPU from a recorded frame (frame3d.hpp), as melonDS's
// software rasteriser (GPU3D_Soft.cpp) draws it, into a 256x192 picture in its colour buffer's format: 6 bits a
// colour channel, alpha 5 bits (r | g << 8 | b << 16 | a << 24), what the 2D composition takes as the 3D layer.
//
// First stage (the desktop, GLES 3.0): vertex colours (and the toon/highlight table), textures (the 7 formats,
// decoded in the shader from the texture VRAM), Z or W depth, the alpha test, translucent pixels blended in the
// polygons' order (not twice over the same translucent polygon ID), the clear colour and depth, edge marking. Not
// yet: shadow polygons, wireframe and line polygons, fog, anti-aliasing, the clear bitmap.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "frame3d.hpp"

namespace gpu3d {

class Renderer {
public:
    bool init();  // needs a current GL context; false with error() saying why
    void shutdown();
    const std::string& error() const { return error_; }

    void draw(const Frame& f);
    // The picture, as melonDS's colour buffer holds it, line 0 first, 256 a line.
    void read(std::vector<uint32_t>& out);

    struct Vertex {
        float x, y, z, w;  // clip space
        float r, g, b;     // the vertex colour, 0-511
        float s, t;        // texture coordinates, 12.4
        float alpha;       // the polygon's alpha, 0-31
        float mode;        // the polygon's mode (attr bits 4-5)
        uint32_t texparam, texpal;
    };

private:
    std::string error_;
    unsigned program_ = 0, fbo_ = 0, color_ = 0, depth_ = 0, vram_ = 0;
    int u_toon_ = -1, u_dispcnt_ = -1, u_wbuffer_ = -1, u_alpha_ref_ = -1, u_pass_ = -1, u_idpass_ = -1;
    unsigned id_ = 0, id_fbo_ = 0, id_depth_ = 0;  // the opaque pixels' polygon IDs and depths (edge marking)
    unsigned final_ = 0, final_fbo_ = 0, edge_program_ = 0;  // the picture after the final pass
    std::vector<uint8_t> staging_;
    std::vector<Vertex> verts_;
};

}  // namespace gpu3d
