#include "shots.hpp"

#include <cstdio>
#include <vector>

#include "../gpu3d/render3d.hpp"
#include "compose.hpp"
#include "gl_headless.hpp"
#include "pad.hpp"
#include "renderer.hpp"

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
    r3d.draw(f);
    composer.compose(d, r3d.texture());
    if (++n % static_cast<unsigned long>(every)) return;
    std::vector<uint32_t> px;
    composer.read(px);
    constexpr int kW = 960, kH = 544;
    const int margin = composer.margin(), pitch = 256 + 2 * margin;
    const play::Layout& l = play::kLayout[gpu2d::two_screens() ? play::kTwoScreens : 0];
    std::vector<unsigned char> out(size_t(kW) * kH * 3);
    for (int screen = 1; screen >= 0; screen--) {
        const int e = (screen == 0) == (d.lines.screen_swap[0] != 0) ? 0 : 1;
        const bool whole = screen == 1 && d.wide && l.over;
        const play::Rect r = screen ? l.bottom : l.top;
        const float opacity = screen ? 1.0f : l.top_opacity;
        const int from = whole ? 0 : margin, across = whole ? pitch : 256;
        for (int y = 0; y < r.h; y++)
            for (int x = 0; x < r.w; x++) {
                const uint32_t c = px[size_t(e * 192 + y * 192 / r.h) * pitch + from + x * across / r.w];
                unsigned char* to = &out[(size_t(r.y + y) * kW + r.x + x) * 3];
                for (int k = 0; k < 3; k++)
                    to[k] = static_cast<unsigned char>(to[k] * (1 - opacity) + ((c >> (16 - 8 * k)) & 0xFF) * opacity);
            }
    }
    char name[32];
    std::snprintf(name, sizeof name, "-shot-%05lu.ppm", n);
    if (FILE* o = std::fopen((prefix + name).c_str(), "wb")) {
        std::fprintf(o, "P6 %d %d 255\n", kW, kH);
        std::fwrite(out.data(), 1, out.size(), o);
        std::fclose(o);
    }
}

}  // namespace desktop
