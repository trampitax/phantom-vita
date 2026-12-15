#include "texture3d.hpp"

#include <algorithm>

namespace gpu3d {

namespace {

uint32_t widen5(uint32_t c) {
    const uint32_t t = (c << 1) & 0x3E;
    return t ? t + 1 : 0;
}

uint32_t texel(uint32_t color, uint32_t alpha) {
    return widen5(color) | (widen5(color >> 5) << 8) | (widen5(color >> 10) << 16) | (alpha << 24);
}

// Compressed textures' colours between two others: (a * ka + b * kb) >> shift, a channel at a time.
uint32_t mix(uint32_t a, uint32_t b, uint32_t ka, uint32_t kb, uint32_t shift) {
    uint32_t r = 0;
    for (uint32_t mask : {0x1Fu, 0x3E0u, 0x7C00u}) r |= (((a & mask) * ka + (b & mask) * kb) >> shift) & mask;
    return r;
}

}  // namespace

void decode(const uint8_t* tex, const uint8_t* pal, uint32_t texparam, uint32_t texpal, Decoded& out) {
    const uint32_t base = (texparam & 0xFFFF) << 3, fmt = (texparam >> 26) & 7;
    const uint32_t w = 8u << ((texparam >> 20) & 7), h = 8u << ((texparam >> 23) & 7);
    const uint32_t alpha0 = (texparam & (1u << 29)) ? 0 : 31;
    auto t8 = [&](uint32_t a) -> uint32_t { return tex[a & 0x7FFFF]; };
    auto t16 = [&](uint32_t a) -> uint32_t { return tex[a & 0x7FFFE] | (tex[(a & 0x7FFFE) + 1] << 8); };
    auto p16 = [&](uint32_t a) -> uint32_t { return pal[a & 0x1FFFE] | (pal[(a & 0x1FFFE) + 1] << 8); };

    out.width = int(w);
    out.height = int(h);
    out.texels.resize(size_t(w) * h);
    uint32_t* dst = out.texels.data();

    if (fmt == 5) {  // compressed, 4x4 texels a block
        for (uint32_t by = 0; by < h; by += 4) {
            for (uint32_t bx = 0; bx < w; bx += 4) {
                const uint32_t addr = (base + by * (w >> 2) + bx) & 0x7FFFF;
                uint32_t slot1 = 0x20000 + ((addr & 0x1FFFC) >> 1);
                if (addr >= 0x40000) slot1 += 0x10000;
                const uint32_t info = t16(slot1), mode = info >> 14;
                const uint32_t at = (texpal << 4) + ((info & 0x3FFF) << 2);
                const uint32_t c0 = p16(at), c1 = p16(at + 2);
                uint32_t colors[4] = {texel(c0, 31), texel(c1, 31), 0, 0};
                if (mode == 1) colors[2] = texel(mix(c0, c1, 1, 1, 1), 31);
                else if (mode == 3) colors[2] = texel(mix(c0, c1, 5, 3, 3), 31);
                else colors[2] = texel(p16(at + 4), 31);
                if (mode == 2) colors[3] = texel(p16(at + 6), 31);
                else if (mode == 3) colors[3] = texel(mix(c0, c1, 3, 5, 3), 31);
                const bool slot1_data = addr >= 0x20000 && addr < 0x40000;  // (no texels there: 0)
                for (uint32_t y = 0; y < 4; y++) {
                    const uint32_t bits = slot1_data ? 0 : t8(addr + y);
                    for (uint32_t x = 0; x < 4; x++) dst[(by + y) * w + bx + x] = colors[(bits >> (2 * x)) & 3];
                }
            }
        }
    } else if (fmt == 7) {  // direct colour
        for (uint32_t i = 0; i < w * h; i++) {
            const uint32_t c = t16(base + i * 2);
            dst[i] = texel(c, (c & 0x8000) ? 31 : 0);
        }
    } else {
        // a palette: every value's texel first
        const uint32_t colors = fmt == 1 ? 32 : fmt == 2 ? 4 : fmt == 3 ? 16 : fmt == 4 ? 256 : 8;
        const uint32_t at = texpal << (fmt == 2 ? 3 : 4);
        uint32_t lut[256];
        for (uint32_t v = 0; v < 256; v++) {
            uint32_t alpha = (v % colors) ? 31 : alpha0;
            if (fmt == 1) alpha = ((v >> 3) & 0x1C) + (v >> 6);
            if (fmt == 6) alpha = v >> 3;
            lut[v] = texel(p16(at + (v % colors) * 2), alpha);
        }
        for (uint32_t i = 0; i < w * h; i++) {
            if (fmt == 2) dst[i] = lut[(t8(base + (i >> 2)) >> ((i & 3) * 2)) & 3];
            else if (fmt == 3) dst[i] = lut[(t8(base + (i >> 1)) >> ((i & 1) * 4)) & 15];
            else dst[i] = lut[t8(base + i)];
        }
    }

    out.alpha_min = 31;
    out.alpha_max = 0;
    out.translucent = false;
    uint64_t hash = 14695981039346656037ull;
    for (uint32_t t : out.texels) {
        const uint32_t a = t >> 24;
        out.alpha_min = std::min(out.alpha_min, a);
        out.alpha_max = std::max(out.alpha_max, a);
        out.translucent |= a > 0 && a < 31;
        hash = (hash ^ t) * 1099511628211ull;
    }
    out.hash = hash;
}

}  // namespace gpu3d
