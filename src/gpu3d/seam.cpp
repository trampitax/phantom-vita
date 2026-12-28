#include "seam.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace gpu3d {
namespace {

uint64_t key(const Frame& f, const Polygon& p) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    mix(p.attr), mix(p.texparam), mix(p.texpal), mix(p.count);
    for (uint32_t i = 0; i < p.count; i++) {
        const Vertex& v = f.verts[p.first + i];
        mix(uint32_t(uint16_t(v.s)) | uint32_t(uint16_t(v.t)) << 16);
    }
    return h | 1;
}

// Each key with the polygon that has it, or -1 when several do.
std::unordered_map<uint64_t, int> keys(const Frame& f) {
    std::unordered_map<uint64_t, int> m;
    m.reserve(f.polys.size() * 2);
    for (size_t i = 0; i < f.polys.size(); i++) {
        auto [at, fresh] = m.emplace(key(f, f.polys[i]), int(i));
        if (!fresh) at->second = -1;
    }
    return m;
}

double px(const Vertex& v, bool y) { return y ? v.y + v.part_y / 256.0 : v.x + v.part_x / 256.0; }

// a and b for to = a * from + b, by least squares over the pairs kept.
bool line(const std::vector<double>& from, const std::vector<double>& to, const std::vector<char>& keep, double& a, double& b) {
    double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (size_t i = 0; i < from.size(); i++)
        if (keep[i]) n++, sx += from[i], sy += to[i], sxx += from[i] * from[i], sxy += from[i] * to[i];
    const double d = n * sxx - sx * sx;
    if (n < 8 || std::fabs(d) < 1e-9) return false;
    a = (n * sxy - sx * sy) / d, b = (sy - a * sx) / n;
    return true;
}

}  // namespace

void seam_merge(const Frame& touch, const Frame& top, Frame& out, SeamFit& fit) {
    // (all of `touch`; its textures only when they changed: they are large, and the same most frames)
    out.dispcnt = touch.dispcnt, out.alpha_ref = touch.alpha_ref;
    out.clear_attr1 = touch.clear_attr1, out.clear_attr2 = touch.clear_attr2;
    std::memcpy(out.toon, touch.toon, sizeof out.toon), std::memcpy(out.edge, touch.edge, sizeof out.edge);
    out.fog_color = touch.fog_color, out.fog_offset = touch.fog_offset, out.fog_shift = touch.fog_shift;
    std::memcpy(out.fog_density, touch.fog_density, sizeof out.fog_density);
    out.polys = touch.polys, out.verts = touch.verts;
    if (!touch.tex_version || out.tex_version != touch.tex_version || out.tex.size() != touch.tex.size()) out.tex = touch.tex;
    if (!touch.pal_version || out.pal_version != touch.pal_version || out.texpal.size() != touch.texpal.size()) out.texpal = touch.texpal;
    out.tex_version = touch.tex_version, out.pal_version = touch.pal_version, out.recorded = touch.recorded;
    out.half = 1;
    const auto in_touch = keys(touch), in_top = keys(top);
    // The fit: the vertices of the polygons both lists have once.
    std::vector<double> fx, fy, tx, ty;
    int shared = 0;
    for (const auto& [k, i] : in_top) {
        if (i < 0) continue;
        const auto it = in_touch.find(k);
        if (it == in_touch.end() || it->second < 0) continue;
        const Polygon& a = top.polys[size_t(i)];
        const Polygon& b = touch.polys[size_t(it->second)];
        if (a.degenerate || b.degenerate) continue;
        shared++;
        for (uint32_t j = 0; j < a.count; j++) {
            const Vertex& u = top.verts[a.first + j];
            const Vertex& v = touch.verts[b.first + j];
            fx.push_back(px(u, false)), fy.push_back(px(u, true)), tx.push_back(px(v, false)), ty.push_back(px(v, true));
        }
    }
    fit.shared = shared;
    // As LinkFarore's: fit, keep what lands within the median error (1.5 pixels at least), fit again.
    std::vector<char> keep(fx.size(), 1);
    double ax = 1, bx = 0, ay = 1, by = 0;
    bool ok = !fx.empty();
    for (int round = 0; ok && round < 5; round++) {
        ok = line(fx, tx, keep, ax, bx) && line(fy, ty, keep, ay, by);
        if (!ok) break;
        std::vector<double> err(fx.size());
        for (size_t i = 0; i < fx.size(); i++) err[i] = std::hypot(ax * fx[i] + bx - tx[i], ay * fy[i] + by - ty[i]);
        std::vector<double> sorted = err;
        std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() / 2), sorted.end());
        const double limit = std::max(1.5, sorted[sorted.size() / 2]);
        int in = 0;
        for (size_t i = 0; i < fx.size(); i++) in += (keep[i] = err[i] <= limit);
        fit.inliers = in;
    }
    // (a map that keeps the picture's size and moves it no more than a screen: else not one camera)
    const bool good = ok && fit.inliers >= 12 && ax > 0.5 && ax < 2 && ay > 0.5 && ay < 2;
    if (good) fit.ax = ax, fit.bx = bx, fit.ay = ay, fit.by = by;
    fit.good = good;
    fit.added = 0;
    if (!good && !fit.shared) return;
    // What only the top list has, mapped: the opaque ones after the touch list's opaque ones, the translucent at the end.
    std::vector<Polygon> polys;
    polys.reserve(touch.polys.size() + top.polys.size());
    const auto add = [&](bool translucent) {
        for (const Polygon& p : touch.polys)
            if (p.translucent == translucent) polys.push_back(p);
        for (const Polygon& p : top.polys) {
            if (p.translucent != translucent || in_touch.count(key(top, p))) continue;
            Polygon q = p;
            q.first = uint32_t(out.verts.size());
            for (uint32_t j = 0; j < p.count; j++) {
                Vertex v = top.verts[p.first + j];
                const double x = fit.ax * px(v, false) + fit.bx, y = fit.ay * px(v, true) + fit.by;
                v.x = int32_t(std::floor(x)), v.y = int32_t(std::floor(y));
                v.part_x = uint8_t((x - std::floor(x)) * 256), v.part_y = uint8_t((y - std::floor(y)) * 256);
                out.verts.push_back(v);
            }
            polys.push_back(q);
            fit.added++;
        }
    };
    add(false);
    add(true);
    out.polys = std::move(polys);
}

bool seam_on_screen(int half, int screen) {
    static int wrong = 0;
    if (half < 0) return true;
    wrong = half != screen ? wrong + 1 : 0;
    if (wrong < 3) return true;
    wrong = 0;
    return false;
}

}  // namespace gpu3d
