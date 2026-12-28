#include <chrono>
#include "shots.hpp"

#include <cstdio>
#include <vector>

#include "../gpu3d/render3d.hpp"
#include "../gpu3d/seam.hpp"
#include "gx.hpp"
#include "compose.hpp"
#include "gl_headless.hpp"
#include "pad.hpp"
#include "renderer.hpp"
#include "same.hpp"
#include "ui.hpp"

namespace desktop {

void shot(const gpu2d::FrameData& d, const gpu3d::Frame& f, const std::string& prefix, int every) {
    static gpu2d::Composer composer;
    static gpu3d::Renderer r3d;
    static int state = 0;
    static unsigned long n = 0;
    if (!state) {
        std::string error;
        const bool ok = gl_headless_init(error) && composer.init(false, true, true, gpu2d::kWideExtra) &&
                        r3d.init(false, gpu2d::kWideExtra);
        if (!ok) std::fprintf(stderr, "shots: %s%s%s\n", error.c_str(), composer.error().c_str(), r3d.error().c_str());
        state = ok ? 1 : -1;
    }
    if (state < 0) return;
    const int scale = ui::look_menu.fine ? 2 : 1;
    if (!r3d.set_scale(scale) || !composer.set_scale(scale)) std::fprintf(stderr, "shots: no scale %d\n", scale);
    static gpu2d::Same same;
    static int last_scale = 0;
    if (scale != last_scale) same.forget(), last_scale = scale;
    const int seam_on = gx::seam_screen();
    // The one camera: the top screen's list kept, the touch screen's drawn with what only the top one has.
    static gpu3d::Frame top, merged;
    static gpu3d::SeamFit fit;
    static unsigned long fits = 0;
    if (seam_on >= 0 && f.half >= 0) {
        const int screen = d.lines.screen_swap[0] ? 0 : 1;
        if (!gpu3d::seam_on_screen(f.half, screen)) gx::seam_wrong();
        if (f.half == 0) top = f;
    }
    if (seam_on >= 0 && f.half == 1 && top.recorded) {
        const auto t0 = std::chrono::steady_clock::now();
        gpu3d::seam_merge(f, top, merged, fit);
        static double merge_us = 0;
        merge_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        if (fits % 60 == 0) std::fprintf(stderr, "seam: %.0f us a merge, %zu + %zu polygons\n", merge_us / double(fits + 1), f.polys.size(), top.polys.size());
        merged.tex = f.tex, merged.texpal = f.texpal, merged.tex_version = f.tex_version, merged.pal_version = f.pal_version;
        if (++fits % 60 == 1)
            std::fprintf(stderr, "seam: shared %d inliers %d added %d good %d error %.2f px\n", fit.shared, fit.inliers, fit.added,
                         fit.good, fit.error);
        r3d.draw(merged);
        composer.compose(d, r3d.texture());
        same.forget();
    } else if (seam_on >= 0 || !same.next(d, f.recorded, f.tex_version, f.pal_version)) {
        r3d.draw(f);
        composer.compose(d, r3d.texture());
    }
    constexpr int kW = 960, kH = 544;
    // The one camera (gx::set_seam, a test): engine A's picture on the seam's screen, the whole display.
    static std::vector<unsigned char> seam_px;
    const int seam = seam_on;
    if (seam >= 0 && (d.lines.screen_swap[0] != 0) == (seam == 0)) {
        std::vector<uint32_t> all;
        composer.read(all);
        const gpu2d::Composer::Area a = composer.area(0);
        const int pitch = composer.width();
        seam_px.assign(size_t(kW) * kH * 3, 0);
        // (the DS's 256 in the middle, 4:3; wide, all of it over the display)
        const bool wide = d.wide != 0;
        const int from = wide ? 0 : composer.margin() * a.scale, across = wide ? a.w : 256 * a.scale;
        const int w = wide ? kW : kH * 4 / 3, left = (kW - w) / 2;
        for (int y = 0; y < kH; y++)
            for (int x = left; x < left + w; x++) {
                const uint32_t c = all[size_t(a.y + y * a.h / kH) * pitch + from + (x - left) * across / w];
                for (int k = 0; k < 3; k++) seam_px[(size_t(y) * kW + x) * 3 + k] = static_cast<unsigned char>(c >> (16 - 8 * k));
            }
    }
    if (++n % static_cast<unsigned long>(every)) return;
    if (seam >= 0 && !seam_px.empty()) {
        char name[40];
        std::snprintf(name, sizeof name, "-shot-%05lu.ppm", n);
        if (FILE* o = std::fopen((prefix + name).c_str(), "wb")) {
            std::fprintf(o, "P6 %d %d 255\n", kW, kH);
            std::fwrite(seam_px.data(), 1, seam_px.size(), o);
            std::fclose(o);
        }
        return;
    }
    std::vector<uint32_t> px;
    composer.read(px);
    const int margin = composer.margin(), pitch = composer.width();
    const play::Layout& l = play::kLayout[ui::look_layout];
    std::vector<unsigned char> out(size_t(kW) * kH * 3);
    for (int screen = 1; screen >= 0; screen--) {
        const int e = (screen == 0) == (d.lines.screen_swap[0] != 0) ? 0 : 1;
        const bool whole = screen == 1 && d.wide && l.over;
        const play::Rect r = screen ? l.bottom : l.top;
        const play::Settings& s = ui::look_menu.now;
        const float opacity = screen || !l.over ? 1.0f : s.map ? float(s.map_opacity) / 100 : 0;
        const gpu2d::Composer::Area a = composer.area(e);
        const int from = whole ? 0 : margin * a.scale, across = whole ? a.w : 256 * a.scale;
        for (int y = 0; y < r.h; y++)
            for (int x = 0; x < r.w; x++) {
                const uint32_t c = px[size_t(a.y + y * a.h / r.h) * pitch + from + x * across / r.w];
                unsigned char* to = &out[(size_t(r.y + y) * kW + r.x + x) * 3];
                for (int k = 0; k < 3; k++)
                    to[k] = static_cast<unsigned char>(to[k] * (1 - opacity) + ((c >> (16 - 8 * k)) & 0xFF) * opacity);
            }
    }
    std::vector<uint32_t> panel(size_t(kW) * kH);
    play::draw_menu(panel.data(), ui::look_menu, ui::look_layout);
    for (size_t i = 0; i < panel.size(); i++)
        for (int k = 0; panel[i] && k < 3; k++) out[i * 3 + k] = static_cast<unsigned char>(panel[i] >> (8 * k));
    char name[32];
    std::snprintf(name, sizeof name, "-shot-%05lu.ppm", n);
    if (FILE* o = std::fopen((prefix + name).c_str(), "wb")) {
        std::fprintf(o, "P6 %d %d 255\n", kW, kH);
        std::fwrite(out.data(), 1, out.size(), o);
        std::fclose(o);
    }
}

}  // namespace desktop
