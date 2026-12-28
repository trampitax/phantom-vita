#include "seam.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <climits>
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

// Each key with the polygon that has it, or -1 when several do: sorted by key, in `m` (kept from one call to the next).
using Keys = std::vector<std::pair<uint64_t, int>>;
void keys(const Frame& f, Keys& m) {
    m.clear();
    for (size_t i = 0; i < f.polys.size(); i++) m.push_back({key(f, f.polys[i]), int(i)});
    std::sort(m.begin(), m.end());
    size_t n = 0;
    for (size_t i = 0; i < m.size(); i++) {
        if (n && m[n - 1].first == m[i].first) m[n - 1].second = -1;
        else m[n++] = m[i];
    }
    m.resize(n);
}
const std::pair<uint64_t, int>* find(const Keys& m, uint64_t k) {
    const auto it = std::lower_bound(m.begin(), m.end(), std::pair<uint64_t, int>{k, INT32_MIN});
    return it != m.end() && it->first == k ? &*it : nullptr;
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
    // (all of `touch` but its textures, which are large: the caller gives `out` those, and their versions)
    out.dispcnt = touch.dispcnt, out.alpha_ref = touch.alpha_ref;
    out.clear_attr1 = touch.clear_attr1, out.clear_attr2 = touch.clear_attr2;
    std::memcpy(out.toon, touch.toon, sizeof out.toon), std::memcpy(out.edge, touch.edge, sizeof out.edge);
    out.fog_color = touch.fog_color, out.fog_offset = touch.fog_offset, out.fog_shift = touch.fog_shift;
    std::memcpy(out.fog_density, touch.fog_density, sizeof out.fog_density);
    out.verts = touch.verts;
    out.recorded = touch.recorded;
    out.half = 1;
    static Keys in_touch, in_top;
    keys(touch, in_touch), keys(top, in_top);
    // The touch list's viewport: pixels from clip / w, over its vertices.
    {
        static std::vector<double> nx, ny, sx, sy;
        static std::vector<char> all;
        nx.clear(), ny.clear(), sx.clear(), sy.clear();
        // (a hundred or so of them: the viewport is the same for all)
        const size_t step = std::max<size_t>(1, touch.verts.size() / 128);
        for (size_t i = 0; i < touch.verts.size(); i += step)
            if (const Vertex& v = touch.verts[i]; v.clip[3] > 0)
                nx.push_back(double(v.clip[0]) / v.clip[3]), ny.push_back(double(v.clip[1]) / v.clip[3]),
                    sx.push_back(px(v, false)), sy.push_back(px(v, true));
        all.assign(nx.size(), 1);
        double ax = 0, bx = 0, ay = 0, by = 0;
        if (line(nx, sx, all, ax, bx) && line(ny, sy, all, ay, by) && std::fabs(ax) > 16 && std::fabs(ay) > 16)
            fit.ax = ax, fit.bx = bx, fit.ay = ay, fit.by = by;
    }
    // The fit: the vertices of the polygons both lists have once, top's clip coordinates to touch's.
    struct Pair {
        double u[4], v[4];
    };
    static std::vector<Pair> pairs;
    pairs.clear();
    int shared = 0;
    for (const auto& [k, i] : in_top) {
        if (i < 0) continue;
        const auto* it = find(in_touch, k);
        if (!it || it->second < 0) continue;
        const Polygon& a = top.polys[size_t(i)];
        const Polygon& b = touch.polys[size_t(it->second)];
        if (a.degenerate || b.degenerate) continue;
        shared++;
        for (uint32_t j = 0; j < a.count; j++) {
            const Vertex& u = top.verts[a.first + j];
            const Vertex& v = touch.verts[b.first + j];
            if (u.clip[3] <= 0 || v.clip[3] <= 0) continue;
            Pair q;
            for (int c = 0; c < 4; c++) q.u[c] = u.clip[c] / 4096.0, q.v[c] = v.clip[c] / 4096.0;
            pairs.push_back(q);
        }
    }
    fit.shared = shared;
    // (a map of 16 numbers needs no more than a couple of hundred of them: every so many kept, across the picture)
    if (pairs.size() > 192) {
        const size_t step = pairs.size() / 160;
        size_t n = 0;
        for (size_t i = 0; i < pairs.size(); i += step) pairs[n++] = pairs[i];
        pairs.resize(n);
    }
    // Where `m` puts a top vertex on the touch list's screen; false behind the camera.
    const auto place = [&fit](const double* m, const double* u, double& x, double& y) {
        const double cx = m[0] * u[0] + m[1] * u[1] + m[2] * u[2] + m[3] * u[3];
        const double cy = m[4] * u[0] + m[5] * u[1] + m[6] * u[2] + m[7] * u[3];
        const double cw = m[12] * u[0] + m[13] * u[1] + m[14] * u[2] + m[15] * u[3];
        if (cw <= 1e-6) return false;
        x = fit.ax * cx / cw + fit.bx, y = fit.ay * cy / cw + fit.by;
        return true;
    };
    // As LinkFarore's: fit, keep what lands within the median error (1.5 pixels at least), fit again (three times: the
    // map is exact, what is off is a polygon matched wrongly, gone at the first cut). Each of the three
    // rows by least squares (its normal equations; a little held towards nothing, for a scene all on one plane).
    static std::vector<char> keep;
    keep.assign(pairs.size(), 1);
    double m[16];
    bool ok = pairs.size() >= 16;
    double median = 0;
    for (int round = 0; ok && round < 3; round++) {
        double ata[4][4] = {}, atb[4][4] = {};
        int n = 0;
        for (size_t i = 0; i < pairs.size(); i++) {
            if (!keep[i]) continue;
            n++;
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) ata[r][c] += pairs[i].u[r] * pairs[i].u[c];
                atb[0][r] += pairs[i].u[r] * pairs[i].v[0];
                atb[1][r] += pairs[i].u[r] * pairs[i].v[1];
                atb[2][r] += pairs[i].u[r] * pairs[i].v[2];
                atb[3][r] += pairs[i].u[r] * pairs[i].v[3];
            }
        }
        if (n < 16) { ok = false; break; }
        const double ridge = 1e-9 * (ata[0][0] + ata[1][1] + ata[2][2] + ata[3][3]);
        for (int r = 0; r < 4; r++) ata[r][r] += ridge;
        for (int row = 0; row < 4 && ok; row++) {
            double a[4][5];
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) a[r][c] = ata[r][c];
                a[r][4] = atb[row][r];
            }
            for (int c = 0; c < 4 && ok; c++) {
                int best = c;
                for (int r = c + 1; r < 4; r++)
                    if (std::fabs(a[r][c]) > std::fabs(a[best][c])) best = r;
                if (std::fabs(a[best][c]) < 1e-12) { ok = false; break; }
                for (int k = 0; k < 5; k++) std::swap(a[c][k], a[best][k]);
                for (int r = 0; r < 4; r++) {
                    if (r == c) continue;
                    const double f = a[r][c] / a[c][c];
                    for (int k = c; k < 5; k++) a[r][k] -= f * a[c][k];
                }
            }
            for (int c = 0; c < 4 && ok; c++) m[row * 4 + c] = a[c][4] / a[c][c];
        }
        if (!ok) break;
        static std::vector<double> err, sorted;
        err.resize(pairs.size());
        for (size_t i = 0; i < pairs.size(); i++) {
            double x = 0, y = 0;
            const double* v = pairs[i].v;
            const double tx = fit.ax * v[0] / v[3] + fit.bx, ty = fit.ay * v[1] / v[3] + fit.by;
            err[i] = place(m, pairs[i].u, x, y) ? (x - tx) * (x - tx) + (y - ty) * (y - ty) : 1e18;  // (squared)
        }
        sorted = err;
        std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() / 2), sorted.end());
        median = std::sqrt(sorted[sorted.size() / 2]);
        const double limit = std::max(1.5, median) * std::max(1.5, median);
        int in = 0;
        for (size_t i = 0; i < pairs.size(); i++) in += (keep[i] = err[i] <= limit);
        fit.inliers = in;
    }
    // (most of the shared vertices within a few pixels: else not one scene)
    const bool good = ok && fit.inliers >= 12 && median < 4;
    if (good) std::memcpy(fit.m, m, sizeof m), fit.error = median;
    fit.good = good;
    fit.added = 0;
    if (!good && !fit.shared) return void(out.polys = touch.polys);
    // What only the top list has, mapped: the opaque ones after the touch list's opaque ones, the translucent at the end.
    // Its depth and w as the geometry engine makes them from the mapped clip coordinates (gx.cpp, project, submit_polygon).
    std::vector<Polygon>& polys = out.polys;
    polys.clear();
    polys.reserve(touch.polys.size() + top.polys.size());
    const auto add = [&](bool translucent) {
        for (const Polygon& p : touch.polys)
            if (p.translucent == translucent) polys.push_back(p);
        for (const Polygon& p : top.polys) {
            if (p.translucent != translucent || find(in_touch, key(top, p))) continue;
            Polygon q = p;
            q.first = uint32_t(out.verts.size());
            bool seen = true;
            uint32_t ws = 0;
            for (uint32_t j = 0; j < p.count && seen; j++) {
                Vertex v = top.verts[p.first + j];
                double u[4], c[4];
                for (int k = 0; k < 4; k++) u[k] = v.clip[k] / 4096.0;
                for (int r = 0; r < 4; r++)
                    c[r] = fit.m[r * 4] * u[0] + fit.m[r * 4 + 1] * u[1] + fit.m[r * 4 + 2] * u[2] + fit.m[r * 4 + 3] * u[3];
                seen = c[3] > 1e-6 && c[3] * 4096 < 0x7FFFFFFF;
                if (!seen) break;
                const double x = fit.ax * c[0] / c[3] + fit.bx, y = fit.ay * c[1] / c[3] + fit.by;
                seen = std::fabs(x) < 4096 && std::fabs(y) < 4096;
                for (int k = 0; k < 4; k++) v.clip[k] = int32_t(std::clamp(c[k] * 4096, -2147483000.0, 2147483000.0));
                v.x = int32_t(std::floor(x)), v.y = int32_t(std::floor(y));
                v.part_x = uint8_t((x - std::floor(x)) * 256), v.part_y = uint8_t((y - std::floor(y)) * 256);
                ws |= uint32_t(v.clip[3]);
                out.verts.push_back(v);
            }
            if (!seen) {
                out.verts.resize(q.first);
                continue;
            }
            const uint32_t wsize = ws ? (32 - __builtin_clz(ws) + 3) & ~3u : 0;
            for (uint32_t j = 0; j < q.count; j++) {
                Vertex& v = out.verts[q.first + j];
                const int32_t full = v.clip[3];
                int32_t w, z;
                if (wsize < 16) w = full << (16 - wsize), z = full;
                else w = full >> (wsize - 16), z = w << (wsize - 16);
                if (!q.wbuffer) {
                    const int64_t d = (int64_t(v.clip[2]) * 0x4000 / full + 0x3FFF) * 0x200;
                    z = int32_t(std::clamp<int64_t>(d, 0, 0xFFFFFF));
                }
                v.z = uint32_t(z), v.w = uint32_t(w);
            }
            polys.push_back(q);
            fit.added++;
        }
    };
    add(false);
    add(true);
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
