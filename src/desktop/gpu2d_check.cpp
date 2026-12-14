// The desktop harness of GPU step 2 (see gpu2d_check.hpp).
#include "gpu2d_check.hpp"

#include <cstdio>
#include <vector>

#include "compose.hpp"
#include "gl_headless.hpp"
#include "renderer.hpp"

namespace desktop {

struct Gpu2dCheck::Impl {
    std::filesystem::path prefix;
    int dumps_left = 0;
    int dump_every = 0;
    bool tried = false, ready = false;
    std::string error;
    gpu2d::Composer composer;
    std::vector<uint32_t> ours;

    uint64_t frames = 0, skipped = 0, compared = 0;
    uint64_t exact[2] = {}, bad_pixels[2] = {}, bad_lines[2] = {};
    gpu2d::Composer::Unsupported unsupported;  // lines, summed over the frames compared
    uint64_t unsupported_frames = 0;           // frames compared with anything not composed yet

    // melonDS's picture next to ours (engine A over engine B), and where they differ.
    void dump(uint64_t frame, const uint32_t* const melon[2]) {
        char name[32];
        std::snprintf(name, sizeof name, "-%05llu.ppm", (unsigned long long)frame);
        const std::filesystem::path p = prefix.string() + name;
        std::FILE* f = std::fopen(p.string().c_str(), "wb");
        if (!f) return;
        std::fprintf(f, "P6\n768 384\n255\n");
        std::vector<uint8_t> row(768 * 3);
        for (int y = 0; y < 384; y++) {
            for (int x = 0; x < 256; x++) {
                const uint32_t m = melon[y / 192][(y % 192) * 256 + x];
                const uint32_t o = ours[y * 256 + x];
                const uint32_t px[3] = {m, o, (m & 0xFFFFFF) == (o & 0xFFFFFF) ? 0u : 0xFF00FFu};
                for (int k = 0; k < 3; k++) {
                    uint8_t* d = &row[(k * 256 + x) * 3];
                    d[0] = uint8_t(px[k] >> 16), d[1] = uint8_t(px[k] >> 8), d[2] = uint8_t(px[k]);
                }
            }
            std::fwrite(row.data(), 1, row.size(), f);
        }
        std::fclose(f);
    }
};

Gpu2dCheck::Gpu2dCheck(std::filesystem::path dump_prefix, int dumps, int dump_every) : impl_(new Impl) {
    impl_->prefix = std::move(dump_prefix);
    impl_->dumps_left = dumps;
    impl_->dump_every = dump_every;
}

Gpu2dCheck::~Gpu2dCheck() {
    if (impl_->ready) impl_->composer.shutdown();
    delete impl_;
}

void Gpu2dCheck::frame(const uint32_t* top, const uint32_t* bottom) {
    Impl& m = *impl_;
    if (!m.tried) {
        m.tried = true;
        m.ready = gl_headless_init(m.error) && m.composer.init();
        if (!m.ready && m.error.empty()) m.error = m.composer.error();
        if (!m.ready) std::fprintf(stderr, "gpu2d check: %s\n", m.error.c_str());
    }
    m.frames++;
    const gpu2d::FrameData* d = gpu2d::last_data();
    if (!m.ready || !top || !bottom || !d || d->frame != gpu2d::stats().frames) {
        m.skipped++;
        return;
    }
    m.composer.compose(*d);
    m.composer.read(m.ours);
    m.compared++;

    const gpu2d::Composer::Unsupported u = gpu2d::Composer::unsupported(*d);
    m.unsupported.display_mode += u.display_mode;
    m.unsupported.obj_mosaic += u.obj_mosaic;
    if (u.display_mode || u.obj_mosaic) m.unsupported_frames++;

    // melonDS's lines, per engine: A on the top screen where the line had POWCNT1's swap bit
    const uint32_t* melon[2];
    std::vector<uint32_t> arranged(2 * 192 * 256);
    bool differs = false;
    for (int e = 0; e < 2; e++) {
        uint64_t bad = 0;
        for (int v = 0; v < 192; v++) {
            const bool a_top = d->lines.screen_swap[v] != 0;
            const uint32_t* src = ((e == 0) == a_top ? top : bottom) + v * 256;
            const uint32_t* ours = &m.ours[(e * 192 + v) * 256];
            uint32_t* dst = &arranged[(e * 192 + v) * 256];
            int line_bad = 0;
            for (int x = 0; x < 256; x++) {
                dst[x] = src[x];
                if ((src[x] & 0xFFFFFF) != (ours[x] & 0xFFFFFF)) line_bad++;
            }
            bad += line_bad;
            if (line_bad) m.bad_lines[e]++;
        }
        m.bad_pixels[e] += bad;
        if (!bad) m.exact[e]++;
        else differs = true;
    }
    melon[0] = &arranged[0];
    melon[1] = &arranged[192 * 256];
    const bool due = m.compared == 1 || (m.dump_every > 0 && m.compared % uint64_t(m.dump_every) == 0);
    if ((differs && m.dumps_left > 0) || due) {
        if (differs && m.dumps_left > 0) m.dumps_left--;
        m.dump(d->frame, melon);
        // and as the Vita writes a frame it composed (gpu2d_replay reads either)
        char name[32];
        std::snprintf(name, sizeof name, "-%05llu.bin", static_cast<unsigned long long>(d->frame));
        if (FILE* f = std::fopen((m.prefix.string() + name).c_str(), "wb")) {
            std::vector<uint8_t> targets;
            m.composer.read_targets(targets);
            std::fwrite(d, sizeof *d, 1, f);
            std::fwrite(targets.data(), targets.size(), 1, f);
            std::fclose(f);
        }
    }
}

std::string Gpu2dCheck::report() const {
    const Impl& m = *impl_;
    char buf[640];
    if (!m.ready) {
        std::snprintf(buf, sizeof buf, "gpu2d check: not run (%s)\n", m.error.c_str());
        return buf;
    }
    const double px = double(m.compared) * 192 * 256;
    const double n = double(m.compared ? m.compared : 1);
    std::snprintf(buf, sizeof buf,
                  "gpu2d check: %llu frames, %llu compared (%llu without their data)\n"
                  "  engine A: %llu frames exact, %.3f%% of pixels differ, %.1f lines a frame differ\n"
                  "  engine B: %llu frames exact, %.3f%% of pixels differ, %.1f lines a frame differ\n"
                  "  not composed (exactly) yet, lines a frame (both engines): display modes %.1f, sprite mosaic %.1f; "
                  "frames with any: %llu\n",
                  (unsigned long long)m.frames, (unsigned long long)m.compared, (unsigned long long)m.skipped,
                  (unsigned long long)m.exact[0], px ? 100.0 * double(m.bad_pixels[0]) / px : 0.0,
                  double(m.bad_lines[0]) / n, (unsigned long long)m.exact[1],
                  px ? 100.0 * double(m.bad_pixels[1]) / px : 0.0, double(m.bad_lines[1]) / n,
                  double(m.unsupported.display_mode) / n, double(m.unsupported.obj_mosaic) / n,
                  (unsigned long long)m.unsupported_frames);
    return buf;
}

}  // namespace desktop
