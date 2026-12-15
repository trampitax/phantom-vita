// The desktop harness of GPU step 2 (see gpu2d_check.hpp).
#include "gpu2d_check.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include "compose.hpp"
#include "../gpu3d/render3d.hpp"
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

    // GPU step 3: the 3D layer drawn on the GPU (gpu3d::Renderer) against melonDS's (FrameData::out3d)
    bool r3d_tried = false, r3d_ready = false, with_3d = false;
    std::unique_ptr<gpu2d::FrameData> copy;  // with_3d: the frame's data, told to take the 3D from the GPU's
    gpu3d::Renderer r3d;
    std::vector<uint32_t> ours3d;
    uint64_t f3d = 0, f3d_exact = 0, px_exact = 0, px_close = 0, px_coverage = 0, px_off = 0;
    int dumps3d_left = 4;
    // what the frames use that the GPU 3D does not draw yet (frames with any)
    uint64_t use_fog = 0, use_edge = 0, use_aa = 0, use_shadow = 0, use_line = 0, use_wire = 0, use_bitmap = 0,
             use_polyid = 0;
    void count_use(const gpu3d::Frame& f) {
        bool shadow = false, line = false, wire = false, polyid = false;
        uint32_t first_id = 0xFFFFFFFF;
        for (const gpu3d::Polygon& p : f.polys) {
            shadow |= ((p.attr >> 4) & 3) == 3;
            line |= p.line;
            wire |= ((p.attr >> 16) & 0x1F) == 0;
            const uint32_t id = (p.attr >> 24) & 0x3F;
            if (((p.attr >> 16) & 0x1F) < 31) {  // translucent with the same id: melonDS skips the second
                if (first_id == 0xFFFFFFFF) first_id = id;
                else polyid |= id == first_id;
            }
        }
        use_fog += (f.dispcnt & (1 << 7)) != 0;
        use_edge += (f.dispcnt & (1 << 5)) != 0;
        use_aa += (f.dispcnt & (1 << 4)) != 0;
        use_bitmap += (f.dispcnt & (1 << 14)) != 0;
        use_shadow += shadow, use_line += line, use_wire += wire, use_polyid += polyid;
    }

    // melonDS's 3D, ours, and where they differ (red: one drew and the other not; yellow: colour off by more than 2
    // in a channel or alpha different; blue: off by 1-2), each widened from 6 bits.
    void dump3d(uint64_t frame, const uint32_t* melon) {
        char name[32];
        std::snprintf(name, sizeof name, "-3d-%05llu.ppm", (unsigned long long)frame);
        std::FILE* f = std::fopen((prefix.string() + name).c_str(), "wb");
        if (!f) return;
        std::fprintf(f, "P6\n768 192\n255\n");
        std::vector<uint8_t> row(768 * 3);
        for (int y = 0; y < 192; y++) {
            for (int x = 0; x < 256; x++) {
                const uint32_t m = melon[y * 256 + x], o = ours3d[y * 256 + x];
                auto rgb = [](uint32_t c, uint8_t* d) {
                    d[0] = uint8_t((c & 0x3F) << 2), d[1] = uint8_t(((c >> 8) & 0x3F) << 2), d[2] = uint8_t(((c >> 16) & 0x3F) << 2);
                };
                rgb(m, &row[x * 3]);
                rgb(o, &row[(256 + x) * 3]);
                uint8_t* d = &row[(512 + x) * 3];
                const int k = classify(m, o);
                d[0] = k == 1 || k == 2 ? 255 : 0;
                d[1] = k == 2 ? 255 : 0;
                d[2] = k == 3 ? 255 : 0;
            }
            std::fwrite(row.data(), 1, row.size(), f);
        }
        std::fclose(f);
    }
    // 0 the same, 1 one drew and the other not, 2 off by more than 2 (or alpha), 3 off by 1-2
    static int classify(uint32_t m, uint32_t o) {
        if (m == o) return 0;
        if (((m >> 24) != 0) != ((o >> 24) != 0)) return 1;
        if ((m >> 24) != (o >> 24)) return 2;
        int worst = 0;
        for (int c = 0; c < 24; c += 8) {
            const int dm = int((m >> c) & 0x3F), dout = int((o >> c) & 0x3F);
            worst = std::max(worst, std::abs(dm - dout));
        }
        return worst > 2 ? 2 : worst ? 3 : 0;
    }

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

Gpu2dCheck::Gpu2dCheck(std::filesystem::path dump_prefix, int dumps, int dump_every, bool with_3d) : impl_(new Impl) {
    impl_->with_3d = with_3d;
    impl_->prefix = std::move(dump_prefix);
    impl_->dumps_left = dumps;
    impl_->dump_every = dump_every;
}

Gpu2dCheck::~Gpu2dCheck() {
    if (impl_->ready) impl_->composer.shutdown();
    if (impl_->r3d_ready) impl_->r3d.shutdown();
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
    const gpu3d::Frame* f3 = gpu2d::last_3d();
    bool drawn3d = false;
    if (f3) {
        if (!m.r3d_tried) {
            m.r3d_tried = true;
            m.r3d_ready = m.r3d.init();
            if (!m.r3d_ready) std::fprintf(stderr, "gpu3d check: %s\n", m.r3d.error().c_str());
        }
        if (m.r3d_ready) {
            m.count_use(*f3);
            m.r3d.draw(*f3);
            m.r3d.read(m.ours3d);
            drawn3d = true;
            m.f3d++;
            uint64_t bad = 0;
            for (int i = 0; i < 256 * 192; i++) {
                switch (Impl::classify(d->out3d[i], m.ours3d[i])) {
                    case 0: m.px_exact++; break;
                    case 1: m.px_coverage++, bad++; break;
                    case 2: m.px_off++, bad++; break;
                    default: m.px_close++; break;
                }
            }
            if (!bad) m.f3d_exact++;
            const bool due3d = m.f3d == 1 || (m.dump_every > 0 && m.f3d % uint64_t(m.dump_every) == 0);
            if ((bad && m.dumps3d_left > 0) || due3d) {
                if (bad && m.dumps3d_left > 0) m.dumps3d_left--;
                m.dump3d(d->frame, d->out3d);
            }
        }
    }

    if (m.with_3d && drawn3d) {
        if (!m.copy) m.copy = std::make_unique<gpu2d::FrameData>();
        *m.copy = *d;
        m.copy->gpu3d = 1;
        m.composer.compose(*m.copy, m.r3d.texture());
    } else {
        m.composer.compose(*d);
    }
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
    std::string r = buf;
    const gpu2d::FastComposer::Stats& fs = m.composer.fast_stats();
    std::snprintf(buf, sizeof buf,
                  "  %llu frames composed the fast way, %llu the first; BGs drawn %llu, sprites %llu, rectangles a frame "
                  "%.0f in %.0f draws, the CPU's layers %.2f ms\n",
                  (unsigned long long)fs.frames, (unsigned long long)m.composer.slow_frames(),
                  (unsigned long long)fs.bgs_drawn, (unsigned long long)fs.sprites_drawn,
                  double(fs.rectangles) / double(fs.frames ? fs.frames : 1),
                  double(fs.draws) / double(fs.frames ? fs.frames : 1),
                  double(fs.layers_us) / 1000.0 / double(fs.frames ? fs.frames : 1));
    r += buf;
    if (m.f3d) {
        const double p3 = double(m.f3d) * 256 * 192;
        std::snprintf(buf, sizeof buf,
                      "gpu3d check: %llu frames, %llu exact; pixels: %.2f%% the same, %.2f%% off by 1-2, %.2f%% off "
                      "by more (or alpha), %.2f%% drawn by one only\n",
                      (unsigned long long)m.f3d, (unsigned long long)m.f3d_exact, 100.0 * double(m.px_exact) / p3,
                      100.0 * double(m.px_close) / p3, 100.0 * double(m.px_off) / p3,
                      100.0 * double(m.px_coverage) / p3);
        r += buf;
        std::snprintf(buf, sizeof buf,
                      "  frames using what is not drawn yet: fog %llu, edge marking %llu, anti-aliasing %llu, clear "
                      "bitmap %llu, shadow polygons %llu, lines %llu, wireframe %llu, translucent polygons sharing an "
                      "id %llu\n",
                      (unsigned long long)m.use_fog, (unsigned long long)m.use_edge, (unsigned long long)m.use_aa,
                      (unsigned long long)m.use_bitmap, (unsigned long long)m.use_shadow,
                      (unsigned long long)m.use_line, (unsigned long long)m.use_wire,
                      (unsigned long long)m.use_polyid);
        r += buf;
    }
    return r;
}

}  // namespace desktop
