// The sea's mesh: 24 strips of 25 pairs of points, sent to the geometry engine in every picture. The game's loop
// (fn_ov015_0212a700, overlay 15) copies, scales and writes out each point by itself, ~3700 words in all; here a strip is made and
// handed over in one go, with the same words. tools/arm9_opt.py puts the call at the start of the loop's turn for a strip.
#include <cstdint>

#include "gx.hpp"
#include "ntr/recomp.h"

// r0: the strip, then all ones: done. [sp] holds the strip too. r10: the sea's object; r8: the waves' scale.
extern "C" void ph_sea_strip(NtrCpu* c) {
    constexpr uint32_t kColumns = 25;
    constexpr uint32_t kNormal = 0x04000484, kTexture = 0x04000488, kVertex = 0x0400048C, kBegin = 0x04000500, kEnd = 0x04000504;
    const uint32_t sea = c->r[10], strip = c->r[0], step = ntr_rd32(c, sea + 76), points = ntr_rd32(c, sea + 100);
    const int32_t scale = int32_t(c->r[8]);

    gx::Word list[3 + kColumns * 6], *to = list;
    *to++ = {kBegin, 2};
    *to++ = {kNormal, 0x7FC00};
    const uint32_t t = strip * step - 0x800;
    const auto scaled = [&](uint32_t at) { return uint32_t((int64_t(int32_t(ntr_rd32(c, at))) * scale + 0x800) >> 12) & 0xFFFF; };
    for (uint32_t k = 0; k < kColumns; k++) {
        const uint32_t s = ((k * step - 0x800) << 4) & 0xFFFF;
        for (uint32_t side = 0; side < 2; side++) {
            const uint32_t point = ntr_rd32(c, points + 4 * ((strip + side) * kColumns + k));
            *to++ = {kTexture, s | ((t + side * step) << 4) << 16};
            *to++ = {kVertex, scaled(point) | scaled(point + 4) << 16};
            *to++ = {kVertex, scaled(point + 8)};
        }
    }
    *to++ = {kEnd, 0};
    const int count = int(to - list);
    if (!gx::write_list(list, count))
        for (int i = 0; i < count; i++) ntr_wr32(c, list[i].addr, list[i].value);
    c->cycles += kColumns * (82 + 2 * 22) + 3;  // (the loop's own)
    c->r[0] = ~0u;
}
