// gpu2d_replay: a frame the Vita composed (bench-NN-gpu2d-FFFFF.bin, gpu2d=3 with gpu2d_dumps), composed again here
// from the same FrameData, picture by picture beside the Vita's: where they differ tells a fault of the Vita's GPU
// path (Cg, vitaGL) from one of the data.
//
//   gpu2d_replay FILE.bin [OUT_PREFIX]
//
// Prints, for each picture (gpu2d::Composer::kTargetNames), how many pixels differ, also against the Vita's rows
// taken the other way up, and the first few that differ (as RGBA bytes); writes OUT_PREFIX-<picture>.ppm (the
// Vita's | the desktop's | the bytes that differ, magenta) for each that differs, and OUT_PREFIX-desktop.raw (the
// desktop's pictures, laid out as in the file).
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "compose.hpp"
#include "gl_headless.hpp"

namespace {

constexpr int kW = 256, kH = 384;

uint32_t px(const uint8_t* p, int x, int y) {
    const uint8_t* q = p + (size_t(y) * kW + x) * 4;
    return q[0] | q[1] << 8 | q[2] << 16 | uint32_t(q[3]) << 24;
}

void write_ppm(const std::string& path, const uint8_t* vita, const uint8_t* ours) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6 %d %d 255\n", kW * 3, kH);
    std::vector<uint8_t> row(kW * 3 * 3);
    for (int y = kH - 1; y >= 0; y--) {  // (GL's rows bottom up: row 0, engine A's line 0, at the top of the picture)
        for (int x = 0; x < kW; x++) {
            const uint32_t a = px(vita, x, y), b = px(ours, x, y);
            for (int c = 0; c < 3; c++) {
                row[(x) * 3 + c] = uint8_t(a >> (c * 8));
                row[(kW + x) * 3 + c] = uint8_t(b >> (c * 8));
            }
            const bool d = a != b;
            row[(2 * kW + x) * 3 + 0] = d ? 255 : 0;
            row[(2 * kW + x) * 3 + 1] = 0;
            row[(2 * kW + x) * 3 + 2] = d ? 255 : 0;
        }
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: gpu2d_replay FILE.bin [OUT_PREFIX]\n");
        return 2;
    }
    const std::string in = argv[1];
    const std::string out = argc > 2 ? argv[2] : in.substr(0, in.size() - 4);
    const size_t tsize = size_t(kW) * kH * 4;

    auto d = std::make_unique<gpu2d::FrameData>();
    std::vector<uint8_t> vita(gpu2d::Composer::kTargets * tsize);
    FILE* f = std::fopen(in.c_str(), "rb");
    if (!f || std::fread(d.get(), sizeof *d, 1, f) != 1 || std::fread(vita.data(), vita.size(), 1, f) != 1) {
        std::fprintf(stderr, "%s: cannot read a FrameData (%zu bytes) and %zu bytes of pictures\n", in.c_str(),
                     sizeof *d, vita.size());
        return 1;
    }
    std::fclose(f);

    std::string error;
    if (!desktop::gl_headless_init(error)) {
        std::fprintf(stderr, "no GL: %s\n", error.c_str());
        return 1;
    }
    gpu2d::Composer composer;
    if (!composer.init(false, true, false)) {
        std::fprintf(stderr, "composer: %s\n", composer.error().c_str());
        return 1;
    }
    composer.compose(*d);
    std::vector<uint8_t> ours;
    composer.read_targets(ours);
    if (FILE* o = std::fopen((out + "-desktop.raw").c_str(), "wb")) {  // (the desktop's pictures, as the file has them)
        std::fwrite(ours.data(), ours.size(), 1, o);
        std::fclose(o);
    }

    std::printf("%s: frame %llu\n", in.c_str(), static_cast<unsigned long long>(d->frame));
    for (int t = 0; t < gpu2d::Composer::kTargets; t++) {
        const uint8_t* a = vita.data() + t * tsize;
        const uint8_t* b = ours.data() + t * tsize;
        int differ = 0, differ_flipped = 0, rows = 0, nonzero_vita = 0, nonzero_ours = 0;
        for (int y = 0; y < kH; y++) {
            bool row_differs = false;
            for (int x = 0; x < kW; x++) {
                const uint32_t va = px(a, x, y), vb = px(b, x, y);
                if (va != vb) differ++, row_differs = true;
                if (px(a, x, kH - 1 - y) != vb) differ_flipped++;
                nonzero_vita += va != 0;
                nonzero_ours += vb != 0;
            }
            rows += row_differs;
        }
        std::printf("  %-6s %6d pixels differ (%d rows; the Vita's rows flipped: %d differ); not zero: vita %d, "
                    "desktop %d\n",
                    gpu2d::Composer::kTargetNames[t], differ, rows, differ_flipped, nonzero_vita, nonzero_ours);
        int shown = 0;
        for (int y = 0; y < kH && shown < 8 && differ; y++)
            for (int x = 0; x < kW && shown < 8; x++)
                if (px(a, x, y) != px(b, x, y)) {
                    std::printf("         row %3d x %3d: vita %08x desktop %08x\n", y, x, px(a, x, y), px(b, x, y));
                    shown++;
                }
        if (differ) write_ppm(out + "-" + gpu2d::Composer::kTargetNames[t] + ".ppm", a, b);
    }
    composer.shutdown();
    desktop::gl_headless_shutdown();
    return 0;
}
