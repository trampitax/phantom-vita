#include "gx.hpp"
#include "../play/profile.hpp"

#include "melon_open.hpp"
#include "ring.hpp"
#include "sleep.hpp"
#include "vec.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace melonDS {
extern int FfccWideExtra;
extern bool FfccGxReplaying;
extern void (*FfccGxCommandHook)(void* context, u8 command, u32 param);
}  // namespace melonDS
extern "C" int ffcc_join_screens;

namespace gx {

Counts counts;

static melonDS::NDS* g_running = nullptr;
static bool g_instant = false;   // (the engine takes no time; below, "The engine taking no time")
bool instant() { return g_instant; }
melonDS::NDS* running() { return g_running; }

namespace {

using melonDS::GPU3D;
using melonDS::Polygon;
using melonDS::Vertex;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using Entry = GPU3D::CmdFIFOEntry;

#define INLINE __attribute__((always_inline)) inline
#define COLD __attribute__((noinline, cold))

// How many words each command takes after it (none past 0x7F).
constexpr u8 kParams[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x00
    1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0,  // 0x10
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0,  // 0x20
    1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x30
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x40
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x50
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x60
    3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x70
};

// ---- time (the pipelines, as GPU3D.cpp has them) ----

INLINE void add_cycles(GPU3D& g, s32 num) {
    if (g_instant) return;
    g.CycleCount += num;
    g.VertexPipeline = g.VertexPipeline > num ? g.VertexPipeline - num : 0;
    if (g.PolygonPipeline > 0) {
        if (g.PolygonPipeline > num) {
            g.PolygonPipeline -= num;
            s32 c = g.VertexSlotCounter + num;
            while (c > 9) {
                c -= 9;
                g.VertexSlotsFree >>= 1;
            }
            g.VertexSlotCounter = c;
        } else {
            g.PolygonPipeline = 0;
            g.VertexSlotCounter = 0;
            g.VertexSlotsFree = 1;
        }
    }
}

INLINE void submit_cmd(GPU3D& g) {
    if (g_instant) return;
    if (!(g.VertexSlotsFree & 1)) g.NextVertexSlot();
    else add_cycles(g, 1);
    g.NormalPipeline = 0;
}
INLINE void delayed4(GPU3D& g) {
    if (g_instant) return;
    add_cycles(g, g.NormalPipeline + 1);
    g.NormalPipeline = 0;
}
INLINE void delayed6(GPU3D& g) {
    if (g_instant) return;
    add_cycles(g, g.VertexPipeline > 2 ? g.VertexPipeline - 2 + 1 : g.NormalPipeline + 1);
    g.NormalPipeline = 0;
}
INLINE void delayed8(GPU3D& g) {
    if (g_instant) return;
    add_cycles(g, g.VertexPipeline > 0 ? g.VertexPipeline + 1 : g.NormalPipeline + 1);
    g.NormalPipeline = 0;
}

INLINE void stall_polygons(GPU3D& g, s32 delay, s32 nonstall) {
    if (!g_instant) g.StallPolygonPipeline(delay, nonstall);
}

// What the geometry thread keeps for itself with the engine taking no time, where melonDS's own is the emulation's.
struct Own {
    s32 pos_sp, proj_sp;  // the stack pointers (the emulation's are read in GXSTAT)
    bool overflow;        // DISP3DCNT's bit 13, until the two threads meet
} own;

// ---- matrices ----

// s[0]*r0 + s[1]*r1 + s[2]*r2 (+ s[3]*r3), >> 12
INLINE int32x4_t row3(int32x4_t r0, int32x4_t r1, int32x4_t r2, s32 a, s32 b, s32 c) {
    int64x2_t lo = vmull_n_s32(vget_low_s32(r0), a), hi = vmull_n_s32(vget_high_s32(r0), a);
    lo = vmlal_n_s32(lo, vget_low_s32(r1), b);
    hi = vmlal_n_s32(hi, vget_high_s32(r1), b);
    lo = vmlal_n_s32(lo, vget_low_s32(r2), c);
    hi = vmlal_n_s32(hi, vget_high_s32(r2), c);
    return vcombine_s32(vshrn_n_s64(lo, 12), vshrn_n_s64(hi, 12));
}
INLINE int32x4_t row4(int32x4_t r0, int32x4_t r1, int32x4_t r2, int32x4_t r3, s32 a, s32 b, s32 c, s32 d) {
    int64x2_t lo = vmull_n_s32(vget_low_s32(r0), a), hi = vmull_n_s32(vget_high_s32(r0), a);
    lo = vmlal_n_s32(lo, vget_low_s32(r1), b);
    hi = vmlal_n_s32(hi, vget_high_s32(r1), b);
    lo = vmlal_n_s32(lo, vget_low_s32(r2), c);
    hi = vmlal_n_s32(hi, vget_high_s32(r2), c);
    lo = vmlal_n_s32(lo, vget_low_s32(r3), d);
    hi = vmlal_n_s32(hi, vget_high_s32(r3), d);
    return vcombine_s32(vshrn_n_s64(lo, 12), vshrn_n_s64(hi, 12));
}
// The same with d = 0x1000: r3 is added whole (the bits below it are the others' alone).
INLINE int32x4_t row3_plus(int32x4_t r0, int32x4_t r1, int32x4_t r2, int32x4_t r3, s32 a, s32 b, s32 c) {
    return vaddq_s32(row3(r0, r1, r2, a, b, c), r3);
}

// m = s * m
void mult4x4(s32* m, const s32* s) {
    const int32x4_t r0 = vld1q_s32(m), r1 = vld1q_s32(m + 4), r2 = vld1q_s32(m + 8), r3 = vld1q_s32(m + 12);
    for (int i = 0; i < 16; i += 4) vst1q_s32(m + i, row4(r0, r1, r2, r3, s[i], s[i + 1], s[i + 2], s[i + 3]));
}
void mult4x3(s32* m, const s32* s) {
    const int32x4_t r0 = vld1q_s32(m), r1 = vld1q_s32(m + 4), r2 = vld1q_s32(m + 8), r3 = vld1q_s32(m + 12);
    vst1q_s32(m, row3(r0, r1, r2, s[0], s[1], s[2]));
    vst1q_s32(m + 4, row3(r0, r1, r2, s[3], s[4], s[5]));
    vst1q_s32(m + 8, row3(r0, r1, r2, s[6], s[7], s[8]));
    vst1q_s32(m + 12, row3_plus(r0, r1, r2, r3, s[9], s[10], s[11]));
}
void mult3x3(s32* m, const s32* s) {
    const int32x4_t r0 = vld1q_s32(m), r1 = vld1q_s32(m + 4), r2 = vld1q_s32(m + 8);
    vst1q_s32(m, row3(r0, r1, r2, s[0], s[1], s[2]));
    vst1q_s32(m + 4, row3(r0, r1, r2, s[3], s[4], s[5]));
    vst1q_s32(m + 8, row3(r0, r1, r2, s[6], s[7], s[8]));
}
void scale(s32* m, const s32* s) {
    for (int i = 0; i < 3; i++) {
        const int32x4_t r = vld1q_s32(m + 4 * i);
        vst1q_s32(m + 4 * i, vcombine_s32(vshrn_n_s64(vmull_n_s32(vget_low_s32(r), s[i]), 12),
                                          vshrn_n_s64(vmull_n_s32(vget_high_s32(r), s[i]), 12)));
    }
}
void translate(s32* m, const s32* s) {
    vst1q_s32(m + 12, row3_plus(vld1q_s32(m), vld1q_s32(m + 4), vld1q_s32(m + 8), vld1q_s32(m + 12), s[0], s[1], s[2]));
}
void identity(s32* m) {
    std::memset(m, 0, 64);
    m[0] = m[5] = m[10] = m[15] = 0x1000;
}
void load4x3(s32* m, const s32* s) {
    for (int i = 0; i < 4; i++) {
        m[4 * i] = s[3 * i];
        m[4 * i + 1] = s[3 * i + 1];
        m[4 * i + 2] = s[3 * i + 2];
        m[4 * i + 3] = i == 3 ? 0x1000 : 0;
    }
}
INLINE void copy_matrix(s32* to, const s32* from) { std::memcpy(to, from, 64); }

// set_wide_extra
int g_extra = 0;
struct Wide {
    bool matrix = false;  // the projection now is the wide one
    bool seen = false;    // the list in progress has something drawn in it
    bool done = false;    // the list handed over had
    bool shown = false;   // the emulation's: the list it took last
} wide;

// set_seam (as phantom-tracks' ntr/seam_camera.h ffcc_seam_clip: x' = x / s, y' = (y -/+ cy w) / s)
std::atomic<int> g_seam_k{-1};
std::atomic<int32_t> g_seam_s{0x2000}, g_seam_cy{0x1000};
std::atomic<int> g_seam_version{0};
int g_seam_applied = 0;
// The screen the list being built is for, by turns (0 top, 1 touch): each list's view is moved its own screen's way, so
// that both are the one picture. g_seam_flip (seam_wrong) turns the turns round; g_seam_shown: the list last handed over.
int g_seam_half = 0;
std::atomic<int> g_seam_flip{0}, g_seam_shown{-1};
std::atomic<int> g_seam_handed{-1};
std::atomic<bool> g_seam_narrowed{false};  // the one camera's last perspective narrowed (update_clip)

INLINE int seam_half() { return g_seam_half ^ g_seam_flip.load(std::memory_order_relaxed); }

INLINE void seam_clip(s32* m) {
    const int on = g_seam_k.load(std::memory_order_relaxed);
    if (on < 0) return;
    const int k = seam_half();
    const s64 s = std::max<s32>(g_seam_s.load(std::memory_order_relaxed), 0x400);
    const s64 c = k ? s64(g_seam_cy.load(std::memory_order_relaxed)) : -s64(g_seam_cy.load(std::memory_order_relaxed));
    for (int r = 0; r < 4; r++) {
        s32* row = m + r * 4;
        row[0] = s32((s64(row[0]) * 4096) / s);
        row[1] = s32((s64(row[1]) * 4096 - c * s64(row[3])) / s);
    }
}

INLINE void update_clip(GPU3D& g) {
    const int version = g_seam_version.load(std::memory_order_relaxed);
    if (!g.ClipMatrixDirty && version == g_seam_applied) return;
    g.ClipMatrixDirty = false;
    g_seam_applied = version;
    if (g_extra) {
        // (x scale to y scale: height to width. Orthographic ones, whose W comes from no coordinate, stay as they are)
        const s64 across = s64(std::abs(g.ProjMatrix[0])) * (256 + 2 * g_extra), down = s64(std::abs(g.ProjMatrix[5])) * 192;
        wide.matrix = g.ProjMatrix[11] != 0 && std::abs(across - down) * 64 < down;
    }
    copy_matrix(g.ClipMatrix, g.ProjMatrix);
    mult4x4(g.ClipMatrix, g.PosMatrix);
    seam_clip(g.ClipMatrix);
    // The one camera in a wide picture: it fills the picture's width (project: `whole`). When the game did not widen this
    // projection for it (a boss's camera need not be one the widescreen hook widens), x narrowed so the DS's 256
    // pixels stay 256 and the margins show more of the scene, nothing stretched (phantom-tracks' ffcc_seam_narrow_x).
    if (g_extra && g_seam_k.load(std::memory_order_relaxed) >= 0 && !wide.matrix) {
        for (int r = 0; r < 4; r++) g.ClipMatrix[r * 4] = s32(s64(g.ClipMatrix[r * 4]) * 256 / (256 + 2 * g_extra));
        if (g.ProjMatrix[11] != 0) g_seam_narrowed = true;
    } else if (g.ProjMatrix[11] != 0) {
        g_seam_narrowed = false;
    }
}

// ---- vertices ----

// Outside which planes of the view volume a vertex is.
enum Out : u32 { kXp = 1, kXm = 2, kYp = 4, kYm = 8, kZp = 16, kZm = 32 };

// A vertex of the polygon being built (GPU3D::TempVertexBuffer, whose colours are 5 bits each before clipping).
struct Vtx {
    s32 pos[4];
    u8 color[4];
    s16 tex[2];
    u32 out;
    u32 pad;
};

INLINE u32 outside(const s32* p) {
    const s32 w = p[3], m = s32(0u - u32(w));
    return (p[0] > w ? kXp : 0) | (p[0] < m ? kXm : 0) | (p[1] > w ? kYp : 0) | (p[1] < m ? kYm : 0) |
           (p[2] > w ? kZp : 0) | (p[2] < m ? kZm : 0);
}

struct State {
    Vtx v[4];
    // The lights' products with the material's colours, worked out again when either changes.
    bool lights_stale;
    int lights;
    u32 base[3];  // emission and the lights' ambient part
    struct Light {
        int i;
        s32 diffuse[3], specular[3];
        bool shines;
    } light[4];
} st;

// Only the vertices the polygon in progress has so far mean anything.
INLINE void load_state(const GPU3D& g) {
    for (u32 i = 0; i < g.VertexNumInPoly; i++) {
        const Vertex& f = g.TempVertexBuffer[i];
        Vtx& t = st.v[i];
        std::memcpy(t.pos, f.Position, 16);
        for (int c = 0; c < 3; c++) t.color[c] = u8(f.Color[c] >> 12);
        t.tex[0] = f.TexCoords[0];
        t.tex[1] = f.TexCoords[1];
        t.out = outside(t.pos);
    }
    st.lights_stale = true;
}

INLINE void expand(Vertex& to, const Vtx& f) {
    std::memcpy(to.Position, f.pos, 16);
    for (int c = 0; c < 3; c++) to.Color[c] = (s32(f.color[c]) << 12) + 0xFFF;
    to.TexCoords[0] = f.tex[0];
    to.TexCoords[1] = f.tex[1];
    to.Clipped = false;
}

INLINE void save_state(GPU3D& g) {
    for (u32 i = 0; i < g.VertexNumInPoly; i++) expand(g.TempVertexBuffer[i], st.v[i]);
}

// ---- clipping (GPU3D.cpp's, for polygons that cross a plane) ----

// n / d, where a double holds n exactly (else by the slow way): the quotient is then exact once truncated.
INLINE s64 divide(s64 n, s32 d) {
    const s32 hi = s32(n >> 32);
    if (hi < (1 << 20) && hi >= -(1 << 20)) {
        const double q = (double(hi) * 4294967296.0 + double(u32(n))) / double(d);
        if (q < 2147483000.0 && q > -2147483000.0) return s32(q);
    }
    return n / d;
}

template <int comp, s32 plane>
void clip_segment(Vertex* out, const Vertex* in, const Vertex* to) {
    const s64 num = s64(in->Position[3]) - (plane * in->Position[comp]);
    const s32 den = s32(num - (s64(to->Position[3]) - (plane * to->Position[comp])));
    const auto mix = [&](auto a, auto b) { return a + divide((b - a) * num, den); };
    if (comp != 0) out->Position[0] = s32(mix(in->Position[0], to->Position[0]));
    if (comp != 1) out->Position[1] = s32(mix(in->Position[1], to->Position[1]));
    if (comp != 2) out->Position[2] = s32(mix(in->Position[2], to->Position[2]));
    out->Position[3] = s32(mix(in->Position[3], to->Position[3]));
    out->Position[comp] = plane * out->Position[3];
    for (int c = 0; c < 3; c++) out->Color[c] = s32(mix(in->Color[c], to->Color[c]));
    for (int c = 0; c < 2; c++) out->TexCoords[c] = s16(mix(in->TexCoords[c], to->TexCoords[c]));
    out->Clipped = true;
}

template <int comp, s32 plane>
int clip_side(const Vertex* from, Vertex* to, int n, int start) {
    const auto out = [](const Vertex& v) {
        return plane > 0 ? v.Position[comp] > v.Position[3] : v.Position[comp] < s32(0u - u32(v.Position[3]));
    };
    int c = start;
    for (int i = start; i < n; i++) {
        const Vertex& v = from[i];
        if (!out(v)) {
            to[c++] = v;
            continue;
        }
        const Vertex& prev = from[i > 0 ? i - 1 : n - 1];
        if (!out(prev)) clip_segment<comp, plane>(&to[c++], &v, &prev);
        const Vertex& next = from[i + 1 < n ? i + 1 : 0];
        if (!out(next)) clip_segment<comp, plane>(&to[c++], &v, &next);
    }
    return c;
}

template <int comp>
int clip_plane(const GPU3D& g, Vertex* v, int n, int start) {
    Vertex temp[10];
    if (start == 2) {
        temp[0] = v[0];
        temp[1] = v[1];
    }
    if (comp == 2 && !(g.CurPolygonAttr & (1 << 12)))
        for (int i = start; i < n; i++)
            if (v[i].Position[2] > v[i].Position[3]) return 0;
    n = clip_side<comp, 1>(v, temp, n, start);
    n = clip_side<comp, -1>(temp, v, n, start);
    for (int i = 0; i < n; i++)
        for (int c = 0; c < 3; c++) v[i].Color[c] = (v[i].Color[c] & ~0xFFF) + 0xFFF;
    return n;
}

// ---- polygons ----

// A vertex's place on the screen in 256ths of a pixel, in HiresPosition, which nothing else here uses: FinalPosition is the DS's, whole
// pixels, cut down; this is where it would have been, always within that pixel (the DS's divider loses a bit at times).
INLINE void fine(Vertex& v, double x, double y) {
    const auto within = [](s32 pixel, double at) {
        const s32 part = s32(at * 256.0) - pixel * 256;
        return pixel * 256 + (part < 0 ? 0 : part > 255 ? 255 : part);
    };
    v.HiresPosition[0] = within(v.FinalPosition[0], x);
    v.HiresPosition[1] = within(v.FinalPosition[1], y);
}
INLINE void move_x(Vertex& v, s32 x) { v.FinalPosition[0] = x, v.HiresPosition[0] = x * 256; }

// A vertex's place on the screen and its depth (Z-buffering), from its position (W already cut to 24 bits).
INLINE void project(const GPU3D& g, Vertex& v, s32& depth) {
    const s32 x = v.Position[0], y = v.Position[1], z = v.Position[2], w = v.Position[3];
    if (w == 0) {
        v.FinalPosition[0] = v.FinalPosition[1] = 0;
        v.HiresPosition[0] = v.HiresPosition[1] = 0;
        depth = 0x7FFE00;
        return;
    }
    u32 px = u32(x) + u32(w), py = u32(w) - u32(y);
    const double r = 1.0 / double(w);
    const double across = double(px), along = double(py);
    // Below, n * r is within 2^-30 of n / w, which is a whole number or at least 2^-24 short of the next one: with
    // 2^-28 added, cutting the fraction off gives the integer division's result.
    constexpr double kBias = 1.0 / double(1 << 28);
    if (w <= 0xFFFF) {
        // (inside the view volume: px and py are at most 2 * w)
        if (px <= 0x1FFFE && py <= 0x1FFFE) {
            px = u32(double(px * g.Viewport[4]) * (r * 0.5) + kBias);
            py = u32(double(py * g.Viewport[5]) * (r * 0.5) + kBias);
        } else {
            px = px * g.Viewport[4] / (u32(w) << 1);
            py = py * g.Viewport[5] / (u32(w) << 1);
        }
    } else {
        // The DS's divider is 32 bits wide: both sides lose a bit. (An odd W so becomes W - 1: one subtraction.)
        const u32 den = (u32(w) >> 1) << 1;
        const u32 nx = (px >> 1) * g.Viewport[4], ny = (py >> 1) * g.Viewport[5];
        px = u32(double(nx) * r + kBias);
        py = u32(double(ny) * r + kBias);
        if (den != u32(w)) {
            while (nx - px * den >= den) px++;
            while (ny - py * den >= den) py++;
        }
    }
    v.FinalPosition[0] = s32((px + g.Viewport[0]) & 0x1FF);
    v.FinalPosition[1] = s32((py + g.Viewport[3]) & 0xFF);
    const double fx = across * g.Viewport[4] * (r * 0.5) + double(g.Viewport[0]);
    const double fy = along * g.Viewport[5] * (r * 0.5) + double(g.Viewport[3]);
    if (!g_extra) {
        fine(v, fx, fy);
    } else {
        const bool whole = (wide.matrix || g_seam_k.load(std::memory_order_relaxed) >= 0) && g.Viewport[0] <= 16 && g.Viewport[2] >= 240;
        if (whole) {
            wide.seen = true;
            const double wx = across * (256 + 2 * g_extra) * (r * 0.5);
            v.FinalPosition[0] = s32(u32(wx + kBias) & 0x1FF);
            fine(v, wx, fy);
        } else {
            // (flat and without a texture, the black round the circle a place opens from: what ends at the DS screen's edge
            // goes on to the picture's)
            const s32 x = v.FinalPosition[0];
            const bool plain = ((g.TexParam >> 26) & 7) == 0 && g.ProjMatrix[11] == 0;
            v.FinalPosition[0] = (x + g_extra) & 0x1FF;
            fine(v, fx + g_extra, fy);
            if (plain && x == 0) move_x(v, 0);
            else if (plain && x == 256) move_x(v, 256 + 2 * g_extra);
        }
    }

    s32 q;
    if (z <= w && z >= -w) {
        q = s32(double(z < 0 ? -z : z) * (r * 16384.0) + kBias);
        if (z < 0) q = -q;
        q = (q + 0x3FFF) * 0x200;
    } else {
        q = s32((s64(z) * 0x4000 / w + 0x3FFF) * 0x200);
    }
    depth = q < 0 ? 0 : q > 0xFFFFFF ? 0xFFFFFF : q;
}

INLINE s32 final_color(s32 c) { return c ? (c << 4) + 0xF : 0; }

// Whether the clipper would leave nothing (of a polygon with no vertex taken over from the one before it): its passes
// go Z, Y, X, the positive side first, and only vertices no earlier pass has cut are known to stay as they are.
INLINE bool all_outside(u32 any, u32 all, u32 attr) {
    if (any & kZp) return !(attr & (1 << 12)) || (all & kZp);
    if (any & kZm) return all & kZm;
    if (any & kYp) return all & kYp;
    if (any & kYm) return all & kYm;
    if (any & kXp) return all & kXp;
    return all & kXm;
}

// Whether the polygon is culled, and which side it shows.
INLINE bool culled(const GPU3D& g, bool& facing) {
    const s32 *a = st.v[0].pos, *b = st.v[1].pos, *c = st.v[2].pos;
    const s32 ax = a[0] - b[0], ay = a[1] - b[1], aw = a[3] - b[3];
    const s32 cx = c[0] - b[0], cy = c[1] - b[1], cw = c[3] - b[3];
    s64 nx = s64(ay) * cw - s64(aw) * cy;
    s64 ny = s64(aw) * cx - s64(ax) * cw;
    s64 nz = s64(ax) * cy - s64(ay) * cx;
    // Cut by 4 bits at a time until all three fit in 32.
    const u64 bits = u64(nx ^ (nx >> 63)) | u64(ny ^ (ny >> 63)) | u64(nz ^ (nz >> 63));
    if (bits >> 31) {
        const int cut = (64 - __builtin_clzll(bits) - 31 + 3) & ~3;
        nx >>= cut;
        ny >>= cut;
        nz >>= cut;
    }
    const s64 dot = s64(b[0]) * s32(nx) + s64(b[1]) * s32(ny) + s64(b[3]) * s32(nz);
    facing = dot <= 0;
    if (dot < 0) return !(g.CurPolygonAttr & (1 << 7));
    if (dot > 0) return !(g.CurPolygonAttr & (1 << 6));
    return false;
}

void submit_polygon(GPU3D& g) {
    const u32 attr = g.CurPolygonAttr;
    int n = g.PolygonMode & 1 ? 4 : 3;
    counts.polygons++;

    // (only one vertex slot is taken unless the polygon makes it through)
    g.PolygonPipeline = 8;
    g.VertexSlotCounter = 1;
    g.VertexSlotsFree = 0b11110;

    // In a strip the first two vertices are those of the polygon before, if it was neither culled nor clipped.
    Polygon* const last = g.LastStripPolygon;
    g.LastStripPolygon = nullptr;
    Vertex* shared[2] = {};
    int id0 = 0, id1 = 0, start = 0;
    if (g.PolygonMode >= 2 && last && last->NumVertices == u32(n)) {
        if (g.PolygonMode == 3) id0 = 3, id1 = 2;
        else if (g.NumConsecutivePolygons & 1) id0 = 2, id1 = 1;
        else id0 = 0, id1 = 2;
        shared[0] = last->Vertices[id0];
        shared[1] = last->Vertices[id1];
        if (!shared[0]->Clipped && !shared[1]->Clipped) start = 2;
    }

    u32 any = st.v[2].out, all = st.v[2].out;
    if (n == 4) any |= st.v[3].out, all &= st.v[3].out;
    if (start == 0) {
        any |= st.v[0].out | st.v[1].out;
        all &= st.v[0].out & st.v[1].out;
        if (any && all_outside(any, all, attr)) {
            counts.outside++;
            return;
        }
    }
    bool facing;
    if (culled(g, facing)) {
        counts.culled++;
        return;
    }

    const s32* pos[4] = {start ? shared[0]->Position : st.v[0].pos, start ? shared[1]->Position : st.v[1].pos,
                         st.v[2].pos, st.v[3].pos};
    const auto same = [&](int a, int b) {
        return pos[a][0] == pos[b][0] && pos[a][1] == pos[b][1] && pos[a][2] == pos[b][2] && pos[a][3] == pos[b][3];
    };
    const bool line = n == 3 && (same(0, 1) || same(0, 2) || same(1, 2));

    Vertex clipped[10];  // (used only if a plane cuts the polygon)
    const bool cut = any != 0;
    if (cut) {
        counts.clipped++;
        for (int i = 0; i < start; i++) clipped[i] = *shared[i];
        for (int i = start; i < n; i++) expand(clipped[i], st.v[i]);
        n = clip_plane<2>(g, clipped, n, start);
        n = clip_plane<1>(g, clipped, n, start);
        n = clip_plane<0>(g, clipped, n, start);
        if (n == 0) return;
    } else {
        counts.inside++;
    }

    if (g.NumPolygons >= 2048 || g.NumVertices + n > 6144) {
        if (g_instant) own.overflow = true;
        else g.DispCnt |= 1 << 13;
        return;
    }

    // The polygon's vertices, made where they will stay: a polygon rejected below does not move NumVertices.
    const bool keep_shared = start && n == (g.PolygonMode & 1 ? 4 : 3);  // (the two are used where they are)
    Vertex* next = &g.CurVertexRAM[g.NumVertices];
    __builtin_prefetch(next + 4, 1);
    __builtin_prefetch(reinterpret_cast<char*>(next + 4) + 32, 1);
    Vertex* vs[10];
    s32 depth[10];
    for (int i = 0; i < start; i++) {
        if (keep_shared) {
            vs[i] = shared[i];
        } else {
            *next = *shared[i];
            vs[i] = next++;
        }
        // (the depth is the vertex's alone, unless W-buffered)
        depth[i] = last->FinalZ[i ? id1 : id0];
        if (last->WBuffer) {
            Vertex again = *vs[i];
            project(g, again, depth[i]);
        }
    }
    for (int i = start; i < n; i++) {
        Vertex& v = *next;
        vs[i] = next++;
        if (cut) {
            const Vertex& c = clipped[i];
            std::memcpy(v.Position, c.Position, 16);
            for (int k = 0; k < 3; k++) {
                v.Color[k] = c.Color[k];
                v.FinalColor[k] = final_color(c.Color[k] >> 12);
            }
            v.TexCoords[0] = c.TexCoords[0];
            v.TexCoords[1] = c.TexCoords[1];
            v.Clipped = c.Clipped;
        } else {
            const Vtx& c = st.v[i];
            expand(v, c);
            for (int k = 0; k < 3; k++) v.FinalColor[k] = final_color(c.color[k]);
        }
        v.Position[3] &= 0x00FFFFFF;
        project(g, v, depth[i]);
    }

    // Flat and as wide as the DS's screen, with a texture too (the dark lines over the game at a pause): as wide as the picture.
    if (g_extra && g.ProjMatrix[11] == 0) {
        bool left = false, right = false;
        for (int i = 0; i < n; i++) {
            left |= vs[i]->FinalPosition[0] <= g_extra;
            right |= vs[i]->FinalPosition[0] >= 256 + g_extra;
        }
        if (left && right)
            for (int i = 0; i < n; i++) {
                const s32 x = vs[i]->FinalPosition[0];
                if (x == g_extra) move_x(*vs[i], 0);
                else if (x == 256 + g_extra) move_x(*vs[i], 256 + 2 * g_extra);
            }
    }

    // All on one dot of the screen and far enough: not drawn, unless the attributes ask for it.
    if (!(attr & (1 << 13))) {
        bool gone = true;
        for (int i = 0; i < n && gone; i++)
            gone = vs[i]->FinalPosition[0] == vs[0]->FinalPosition[0] &&
                   vs[i]->FinalPosition[1] == vs[0]->FinalPosition[1] && u32(vs[i]->Position[3]) > g.ZeroDotWLimit;
        if (gone) return;
    }

    g.VertexSlotCounter = 1;
    if (n == 4) {
        g.PolygonPipeline = 35;
        g.VertexSlotsFree = g.PolygonMode & 2 ? 0b11100 : 0b11110;
    } else {
        g.PolygonPipeline = 26;
        g.VertexSlotsFree = g.PolygonMode & 2 ? 0b1000 : 0b1110;
    }

    Polygon* const p = &g.CurPolygonRAM[g.NumPolygons++];
    g.NumVertices = u32(next - g.CurVertexRAM);
    p->NumVertices = n;
    p->Attr = attr;
    p->TexParam = g.TexParam;
    p->TexPalette = g.TexPalette;
    p->FacingView = facing;
    const u32 format = (g.TexParam >> 26) & 7, alpha = (attr >> 16) & 0x1F;
    p->Translucent = format == 1 || format == 6 || (alpha > 0 && alpha < 31);
    p->IsShadowMask = (attr & 0x3F000030) == 0x30;
    p->IsShadow = (attr & 0x30) == 0x30 && !p->IsShadowMask;
    if (!p->Translucent) g.NumOpaquePolygons++;
    p->Type = line;

    // Its first and last line, and how far W can be shifted to fill 16 bits.
    u32 top = 0, bottom = 0, ws = 0;
    s32 ytop = 192, ybot = 0, xtop = 256, xbot = 0;
    bool degenerate = false;
    for (int i = 0; i < n; i++) {
        const Vertex* v = vs[i];
        p->Vertices[i] = vs[i];
        const s32 x = v->FinalPosition[0], y = v->FinalPosition[1], w = v->Position[3];
        if (y < ytop) {
            xtop = x;
            ytop = y;
            top = i;
        }
        if (y > ybot || (y == ybot && x > xbot)) {
            xbot = x;
            ybot = y;
            bottom = i;
        }
        degenerate |= w == 0;
        ws |= u32(w);
    }
    p->VTop = top;
    p->VBottom = bottom;
    p->YTop = ytop;
    p->YBottom = ybot;
    p->XTop = xtop;
    p->XBottom = xbot;
    p->Degenerate = degenerate || ybot > 192;
    p->SortKey = (ybot << 8) | ytop | (p->Translucent ? 0x10000 : 0);
    const bool wbuffer = g.FlushAttributes & 2;
    p->WBuffer = wbuffer;

    const u32 wsize = ws ? (32 - __builtin_clz(ws) + 3) & ~3 : 0;
    for (int i = 0; i < n; i++) {
        const s32 full = vs[i]->Position[3];
        s32 w, z;
        if (wsize < 16) {
            w = full << (16 - wsize);
            z = full;
        } else {
            w = full >> (wsize - 16);
            z = w << (wsize - 16);
        }
        if (!wbuffer) z = depth[i];
        p->FinalZ[i] = z;
        p->FinalW[i] = w;
    }

    if (g.PolygonMode >= 2) g.LastStripPolygon = p;
}

void submit_vertex(GPU3D& g) {
    update_clip(g);
    Vtx& v = st.v[g.VertexNumInPoly];
    const s32 x = g.CurVertex[0], y = g.CurVertex[1], z = g.CurVertex[2];
    const s32* m = g.ClipMatrix;
    vst1q_s32(v.pos, row3_plus(vld1q_s32(m), vld1q_s32(m + 4), vld1q_s32(m + 8), vld1q_s32(m + 12), x, y, z));
    v.color[0] = g.VertexColor[0];
    v.color[1] = g.VertexColor[1];
    v.color[2] = g.VertexColor[2];
    if ((g.TexParam >> 30) == 3) {
        const s32* t = g.TexMatrix;
        v.tex[0] = s16(((s64(x) * t[0] + s64(y) * t[4] + s64(z) * t[8]) >> 24) + g.RawTexCoords[0]);
        v.tex[1] = s16(((s64(x) * t[1] + s64(y) * t[5] + s64(z) * t[9]) >> 24) + g.RawTexCoords[1]);
    } else {
        v.tex[0] = g.TexCoords[0];
        v.tex[1] = g.TexCoords[1];
    }
    v.out = outside(v.pos);

    g.VertexNum++;
    const u32 in = ++g.VertexNumInPoly;
    switch (g.PolygonMode) {
    case 0:
    case 1:
        if (in == 3 + g.PolygonMode) {
            g.VertexNumInPoly = 0;
            submit_polygon(g);
            g.NumConsecutivePolygons++;
        }
        break;
    case 2:
        if (g.NumConsecutivePolygons & 1) {
            std::swap(st.v[0], st.v[1]);
            g.VertexNumInPoly = 2;
            submit_polygon(g);
            g.NumConsecutivePolygons++;
            st.v[1] = st.v[2];
        } else if (in == 3) {
            g.VertexNumInPoly = 2;
            submit_polygon(g);
            g.NumConsecutivePolygons++;
            st.v[0] = st.v[1];
            st.v[1] = st.v[2];
        }
        break;
    case 3:
        if (in == 4) {
            std::swap(st.v[2], st.v[3]);
            g.VertexNumInPoly = 2;
            submit_polygon(g);
            g.NumConsecutivePolygons++;
            st.v[0] = st.v[3];
            st.v[1] = st.v[2];
        }
        break;
    }
    g.VertexPipeline = 7;
    add_cycles(g, 3);
}

// ---- lighting ----

COLD void update_lights(const GPU3D& g) {
    st.lights_stale = false;
    st.lights = 0;
    for (int c = 0; c < 3; c++) st.base[c] = u32(g.MatEmission[c]) << 14;
    for (int i = 0; i < 4; i++) {
        if (!(g.CurPolygonAttr & (1 << i))) continue;
        State::Light& l = st.light[st.lights++];
        l.i = i;
        l.shines = false;
        for (int c = 0; c < 3; c++) {
            l.diffuse[c] = g.MatDiffuse[c] * g.LightColor[i][c];
            l.specular[c] = g.MatSpecular[c] * g.LightColor[i][c];
            l.shines |= l.specular[c] != 0;
            st.base[c] += u32((g.MatAmbient[c] << 9) * g.LightColor[i][c]);
        }
    }
}

void lighting(GPU3D& g) {
    const s32 nx = g.Normal[0], ny = g.Normal[1], nz = g.Normal[2];
    if ((g.TexParam >> 30) == 2) {
        const s32* t = g.TexMatrix;
        g.TexCoords[0] = s16(g.RawTexCoords[0] + ((s64(nx) * t[0] + s64(ny) * t[4] + s64(nz) * t[8]) >> 21));
        g.TexCoords[1] = s16(g.RawTexCoords[1] + ((s64(nx) * t[1] + s64(ny) * t[5] + s64(nz) * t[9]) >> 21));
    }
    if (st.lights_stale) update_lights(g);

    const s32* m = g.VecMatrix;
    const s32 tx = ((nx * m[0] + ny * m[4] + nz * m[8]) << 9) >> 21;
    const s32 ty = ((nx * m[1] + ny * m[5] + nz * m[9]) << 9) >> 21;
    const s32 tz = ((nx * m[2] + ny * m[6] + nz * m[10]) << 9) >> 21;

    u32 r = st.base[0], gr = st.base[1], b = st.base[2];
    for (int k = 0; k < st.lights; k++) {
        const State::Light& l = st.light[k];
        const s16* d = g.LightDirection[l.i];
        s32 dot = ((d[0] * tx) >> 9) + ((d[1] * ty) >> 9) + ((d[2] * tz) >> 9);
        s32 shine = 0;
        if (dot > 0) {
            const s32 diffuse = (dot << 21) >> 21;
            r += u32(l.diffuse[0] * diffuse) & 0xFFFFF;
            gr += u32(l.diffuse[1] * diffuse) & 0xFFFFF;
            b += u32(l.diffuse[2] * diffuse) & 0xFFFFF;
            if (!l.shines) continue;
            dot = ((dot + tz) << 21) >> 21;
            dot = ((dot * dot) >> 10) & 0x3FF;
            shine = ((dot * g.SpecRecip[l.i]) >> 8) - (1 << 9);
            if (shine < 0) {
                shine = 0;
            } else {
                shine = (shine << 18) >> 18;
                shine = shine < 0 ? 0 : shine > 0x1FF ? 0x1FF : shine;
            }
        }
        if (!l.shines) continue;
        if (g.UseShininessTable) shine = g.ShininessTable[shine >> 2] << 1;
        r += u32(l.specular[0] * shine);
        gr += u32(l.specular[1] * shine);
        b += u32(l.specular[2] * shine);
    }
    g.VertexColor[0] = u8(std::min<u32>(r >> 14, 31));
    g.VertexColor[1] = u8(std::min<u32>(gr >> 14, 31));
    g.VertexColor[2] = u8(std::min<u32>(b >> 14, 31));
    g.NormalPipeline = 7;
    add_cycles(g, st.lights ? st.lights : 1);
}

// Three 10-bit signed numbers.
INLINE void signed10(u32 v, s16* to) {
    to[0] = s16(s32(v << 22) >> 22);
    to[1] = s16(s32(v << 12) >> 22);
    to[2] = s16(s32(v << 2) >> 22);
}

// ---- commands ----

void light_direction(GPU3D& g, u32 v) {
    stall_polygons(g, 8 + 1, 2);
    const u32 l = v >> 30;
    s16 d[3];
    signed10(v, d);
    const s32* m = g.VecMatrix;
    const s32 x = d[0] * m[0] + d[1] * m[4] + d[2] * m[8];
    const s32 y = d[0] * m[1] + d[1] * m[5] + d[2] * m[9];
    const s32 z = d[0] * m[2] + d[1] * m[6] + d[2] * m[10];
    g.LightDirection[l][0] = s16((-(x >> 12) << 21) >> 21);
    g.LightDirection[l][1] = s16((-(y >> 12) << 21) >> 21);
    g.LightDirection[l][2] = s16((-(z >> 12) << 21) >> 21);
    const s32 den = -((z << 9) >> 21) + (1 << 9);
    g.SpecRecip[l] = den == 0 ? 0 : (1 << 18) / den;
    add_cycles(g, 5);
}

void viewport(GPU3D& g, u32 v) {
    delayed8(g);
    g.Viewport[0] = v & 0xFF;
    g.Viewport[1] = (191 - ((v >> 8) & 0xFF)) & 0xFF;
    g.Viewport[2] = (v >> 16) & 0xFF;
    g.Viewport[3] = (191 - (v >> 24)) & 0xFF;
    g.Viewport[4] = (g.Viewport[2] - g.Viewport[0] + 1) & 0x1FF;
    g.Viewport[5] = (g.Viewport[1] - g.Viewport[3] + 1) & 0xFF;
}

void matrix_stack(GPU3D& g, u32 cmd, u32 param) {
    delayed4(g);
    const u32 mode = g.MatrixMode;
    if (!g_instant && (cmd == 0x11 || cmd == 0x12)) g.NumPushPopCommands--;
    const auto error = [&g] { if (!g_instant) g.GXStat |= 1 << 15; };  // (else the emulation's: shadow())
    if (mode == 0 || mode == 3) {
        s32* m = mode ? g.TexMatrix : g.ProjMatrix;
        s32* stack = mode ? g.TexMatrixStack : g.ProjMatrixStack;
        s32& sp = mode ? g.TexMatrixStackPointer : g_instant ? own.proj_sp : g.ProjMatrixStackPointer;
        if (cmd == 0x11) {
            if (sp > 0) error();
            sp = (sp + 1) & 1;
        } else if (cmd == 0x12) {
            if (sp == 0) error();
            sp = (sp - 1) & 1;
        }
        if (cmd == 0x11 || cmd == 0x13) {
            copy_matrix(stack, m);
            add_cycles(g, 16);
        } else {
            copy_matrix(m, stack);
            if (mode == 0) g.ClipMatrixDirty = true;
            add_cycles(g, mode ? 17 : 35);
        }
        return;
    }
    s32& pos_sp = g_instant ? own.pos_sp : g.PosMatrixStackPointer;
    u32 at;
    if (cmd == 0x11) {
        at = pos_sp;
        pos_sp = (at + 1) & 0x3F;
    } else if (cmd == 0x12) {
        pos_sp = (pos_sp - (s32(param << 26) >> 26)) & 0x3F;
        at = pos_sp;
    } else {
        at = param & 0x1F;
    }
    if (at > 30) error();
    at &= 0x1F;
    if (cmd == 0x11 || cmd == 0x13) {
        copy_matrix(g.PosMatrixStack[at], g.PosMatrix);
        copy_matrix(g.VecMatrixStack[at], g.VecMatrix);
        add_cycles(g, 16);
    } else {
        copy_matrix(g.PosMatrix, g.PosMatrixStack[at]);
        copy_matrix(g.VecMatrix, g.VecMatrixStack[at]);
        g.ClipMatrixDirty = true;
        add_cycles(g, 35);
    }
}

// Commands 0x16-0x1C, with all their parameters.
void matrix(GPU3D& g, u32 cmd, const s32* s) {
    const u32 mode = g.MatrixMode;
    void (*f)(s32*, const s32*);
    s32 words;
    switch (cmd) {
    case 0x16: f = copy_matrix, words = 0; break;
    case 0x17: f = load4x3, words = 0; break;
    case 0x18: f = mult4x4, words = 16; break;
    case 0x19: f = mult4x3, words = 12; break;
    case 0x1A: f = mult3x3, words = 9; break;
    case 0x1B: f = scale, words = 3; break;
    default: f = translate, words = 3; break;
    }
    s32 cycles;
    if (mode == 3) {
        f(g.TexMatrix, s);
        cycles = cmd == 0x16 ? 10 : cmd == 0x17 ? 7 : 33 - words;
    } else {
        cycles = words ? 35 - words : 18;
        if (mode == 0) {
            f(g.ProjMatrix, s);
        } else {
            f(g.PosMatrix, s);
            if (mode == 2 && cmd != 0x1B) {  // (a scale leaves the vector matrix as it is)
                f(g.VecMatrix, s);
                if (words) cycles += 30;
            }
        }
        g.ClipMatrixDirty = true;
    }
    add_cycles(g, cycles);
}

// A command's first word of several: the wait before it.
INLINE void first_word(GPU3D& g, u32 cmd) {
    switch (cmd) {
    case 0x23: submit_cmd(g); break;
    case 0x34:
    case 0x71: delayed8(g); break;
    case 0x70: stall_polygons(g, 10 + 1, 0); break;
    default: delayed4(g); break;
    }
}

// A command with all its parameters (two or more).
INLINE void long_command(GPU3D& g, u32 cmd, const u32* p) {
    switch (cmd) {
    case 0x16 ... 0x1C: matrix(g, cmd, reinterpret_cast<const s32*>(p)); break;
    case 0x23:
        g.CurVertex[0] = s16(p[0]);
        g.CurVertex[1] = s16(p[0] >> 16);
        g.CurVertex[2] = s16(p[1]);
        submit_vertex(g);
        break;
    case 0x34:
        for (int i = 0; i < 128; i++) g.ShininessTable[i] = u8(p[i >> 2] >> (8 * (i & 3)));
        break;
    case 0x71:
        if (!g_instant) g.NumTestCommands -= 2;
        g.CurVertex[0] = s16(p[0]);
        g.CurVertex[1] = s16(p[0] >> 16);
        g.CurVertex[2] = s16(p[1]);
        g.PosTest();
        break;
    case 0x70:
        if (!g_instant) g.NumTestCommands -= 3;
        g.BoxTest(p);
        break;
    }
}

// A command of one word.
INLINE void short_command(GPU3D& g, u32 cmd, u32 v) {
    switch (cmd) {
    case 0x10:
        delayed4(g);
        g.MatrixMode = v & 3;
        break;
    case 0x11:
    case 0x12:
    case 0x13:
    case 0x14: matrix_stack(g, cmd, v); break;
    case 0x15:
        delayed4(g);
        if (g.MatrixMode == 3) {
            identity(g.TexMatrix);
            break;
        }
        if (g.MatrixMode == 0) {
            identity(g.ProjMatrix);
        } else {
            identity(g.PosMatrix);
            if (g.MatrixMode == 2) identity(g.VecMatrix);
        }
        g.ClipMatrixDirty = true;
        add_cycles(g, 18);
        break;
    case 0x20:
        delayed6(g);
        g.VertexColor[0] = v & 0x1F;
        g.VertexColor[1] = (v >> 5) & 0x1F;
        g.VertexColor[2] = (v >> 10) & 0x1F;
        break;
    case 0x21:
        delayed4(g);
        signed10(v, g.Normal);
        lighting(g);
        break;
    case 0x22: {
        delayed4(g);
        const s32 s = s16(v), t = s16(v >> 16);
        g.RawTexCoords[0] = s16(s);
        g.RawTexCoords[1] = s16(t);
        if ((g.TexParam >> 30) == 1) {
            const s32* m = g.TexMatrix;
            g.TexCoords[0] = s16((s * m[0] + t * m[4] + m[8] + m[12]) >> 12);
            g.TexCoords[1] = s16((s * m[1] + t * m[5] + m[9] + m[13]) >> 12);
        } else {
            g.TexCoords[0] = s16(s);
            g.TexCoords[1] = s16(t);
        }
        break;
    }
    case 0x24:
        submit_cmd(g);
        g.CurVertex[0] = s16((v & 0x000003FF) << 6);
        g.CurVertex[1] = s16((v & 0x000FFC00) >> 4);
        g.CurVertex[2] = s16((v & 0x3FF00000) >> 14);
        submit_vertex(g);
        break;
    case 0x25:
        submit_cmd(g);
        g.CurVertex[0] = s16(v);
        g.CurVertex[1] = s16(v >> 16);
        submit_vertex(g);
        break;
    case 0x26:
        submit_cmd(g);
        g.CurVertex[0] = s16(v);
        g.CurVertex[2] = s16(v >> 16);
        submit_vertex(g);
        break;
    case 0x27:
        submit_cmd(g);
        g.CurVertex[1] = s16(v);
        g.CurVertex[2] = s16(v >> 16);
        submit_vertex(g);
        break;
    case 0x28: {
        submit_cmd(g);
        s16 d[3];
        signed10(v, d);
        for (int i = 0; i < 3; i++) g.CurVertex[i] = s16(g.CurVertex[i] + d[i]);
        submit_vertex(g);
        break;
    }
    case 0x29:
        delayed8(g);
        g.PolygonAttr = v;
        break;
    case 0x2A:
        delayed8(g);
        g.TexParam = v;
        break;
    case 0x2B:
        delayed8(g);
        g.TexPalette = v & 0x1FFF;
        break;
    case 0x30:
        delayed6(g);
        for (int c = 0; c < 3; c++) {
            g.MatDiffuse[c] = (v >> (5 * c)) & 0x1F;
            g.MatAmbient[c] = (v >> (16 + 5 * c)) & 0x1F;
            if (v & 0x8000) g.VertexColor[c] = g.MatDiffuse[c];
        }
        st.lights_stale = true;
        add_cycles(g, 3);
        break;
    case 0x31:
        delayed6(g);
        for (int c = 0; c < 3; c++) {
            g.MatSpecular[c] = (v >> (5 * c)) & 0x1F;
            g.MatEmission[c] = (v >> (16 + 5 * c)) & 0x1F;
        }
        g.UseShininessTable = (v & 0x8000) != 0;
        st.lights_stale = true;
        add_cycles(g, 3);
        break;
    case 0x32: light_direction(g, v); break;
    case 0x33:
        delayed8(g);
        for (int c = 0; c < 3; c++) g.LightColor[v >> 30][c] = (v >> (5 * c)) & 0x1F;
        st.lights_stale = true;
        add_cycles(g, 1);
        break;
    case 0x40:
        stall_polygons(g, 1, 0);
        g.PolygonMode = v & 3;
        g.VertexNum = 0;
        g.VertexNumInPoly = 0;
        g.NumConsecutivePolygons = 0;
        g.LastStripPolygon = nullptr;
        if ((g.CurPolygonAttr ^ g.PolygonAttr) & 0xF) st.lights_stale = true;
        g.CurPolygonAttr = g.PolygonAttr;
        break;
    case 0x41: delayed8(g); break;
    case 0x50:
        delayed4(g);
        g.FlushAttributes = v & 3;
        wide.done = wide.seen, wide.seen = false;
        // (the next list is the other screen's: its view moved the other way)
        g_seam_handed = g_seam_k.load(std::memory_order_relaxed) >= 0 ? seam_half() : -1;
        g_seam_half ^= 1;
        g.ClipMatrixDirty = true;
        if (g_instant) break;
        g.FlushRequest = 1;
        g.CycleCount = 325;
        g.VertexPipeline = 0;
        g.NormalPipeline = 0;
        g.PolygonPipeline = 0;
        g.VertexSlotCounter = 0;
        g.VertexSlotsFree = 1;
        break;
    case 0x60: viewport(g, v); break;
    case 0x72:
        delayed6(g);
        if (!g_instant) g.NumTestCommands--;
        g.VecTest(v);
        break;
    default: delayed4(g); break;
    }
}

// ---- the queue: the pipe (4 words), the FIFO (256) and the writes that found it full (the stall queue) ----

struct Queue {
    GPU3D& g;
    const u32 pipe, fifo, stalled;  // words in each at the start
    u32 taken = 0;                  // and read since

    explicit Queue(GPU3D& gpu)
        : g(gpu), pipe(gpu.CmdPIPE.NumOccupied), fifo(gpu.CmdFIFO.NumOccupied), stalled(gpu.CmdStallQueue.NumOccupied) {}

    template <typename Fifo>
    static INLINE const Entry* in(const Fifo& f, u32 i, u32 count, u32& run) {
        constexpr u32 size = sizeof f.Entries / sizeof f.Entries[0];
        u32 at = f.ReadPos + i;
        if (at >= size) at -= size;
        run = std::min(size - at, count - i);
        return &f.Entries[at];
    }
    // Word i (of those there at the start), and how many lie one after the other from it.
    INLINE const Entry* at(u32 i, u32& run) const {
        if (i < pipe) return in(g.CmdPIPE, i, pipe, run);
        i -= pipe;
        if (i < fifo) return in(g.CmdFIFO, i, fifo, run);
        i -= fifo;
        if (i < stalled) return in(g.CmdStallQueue, i, stalled, run);
        run = 0;
        return nullptr;
    }

    // Brings the three to what reading `taken` words one by one leaves: each read that finds two words or less in the
    // pipe moves two there from the FIFO, whose room the stalled writes then take.
    void finish() {
        if (!taken) return;
        u32 p = pipe, f = fifo, s = stalled, left = taken;
        bool moved = false;
        if (s == 0 && p >= 3) {
            const u32 pairs = std::min(left, f) / 2;  // (two reads: the pipe as it was)
            left -= 2 * pairs;
            f -= 2 * pairs;
            moved = pairs != 0;
        }
        while (left--) {
            if (--p > 2) continue;
            const u32 n = std::min(f, 2u);
            p += n;
            f -= n;
            while (s && f < 256) {
                s--;
                if (f == 0 && p < 4) p++;
                else f++;
            }
            moved = true;
        }
        Entry head[4];
        u32 run;
        for (u32 i = 0; i < p; i++) head[i] = *at(taken + i, run);
        auto& F = g.CmdFIFO;
        auto& S = g.CmdStallQueue;
        const u32 first = taken + p;  // the first word the FIFO keeps
        for (u32 i = std::max(first, pipe + fifo); i < first + f; i++)
            F.Entries[(F.ReadPos + i - pipe) % 256] = *at(i, run);
        if (first > pipe) F.ReadPos = (F.ReadPos + first - pipe) % 256;
        F.NumOccupied = f;
        F.WritePos = (F.ReadPos + f) % 256;
        if (stalled) {
            S.ReadPos = (S.ReadPos + stalled - s) % 64;
            S.NumOccupied = s;
            if (s == 0) g.NDS.GXFIFOUnstall();
        }
        g.CmdPIPE.ReadPos = 0;
        g.CmdPIPE.WritePos = p % 4;
        g.CmdPIPE.NumOccupied = p;
        for (u32 i = 0; i < p; i++) g.CmdPIPE.Entries[i] = head[i];
        if (moved) {
            g.CheckFIFODMA();
            g.CheckFIFOIRQ();
        }
    }
};

INLINE void clear_busy(GPU3D& g) {
    if (!(g.GXStat & ((1 << 14) | 1))) return;
    if (g.NumPushPopCommands == 0) g.GXStat &= ~(1 << 14);
    if (g.NumTestCommands == 0) g.GXStat &= ~1;
}

// Whether a stalled write is a matrix push or pop, or a test: those count, and set GXSTAT's bits, once in the FIFO.
bool stall_counts(const GPU3D& g) {
    const auto& s = g.CmdStallQueue;
    for (u32 i = 0; i < s.NumOccupied; i++) {
        const u32 c = s.Entries[(s.ReadPos + i) % 64].Command;
        if (c == 0x11 || c == 0x12 || (c >= 0x70 && c <= 0x72)) return true;
    }
    return false;
}

void execute(GPU3D& g) {
    if (!g.CmdStallQueue.IsEmpty()) {
        counts.stall_runs++;
        if (stall_counts(g)) {
            while (g.CycleCount <= 0 && !g.CmdStallQueue.IsEmpty() && !g.CmdPIPE.IsEmpty()) {
                clear_busy(g);
                g.ExecuteCommand();
                counts.theirs++;
            }
            if (g.CycleCount > 0) return;
        }
    }

    load_state(g);
    Queue q(g);
    u32 run = 0;
    const Entry* e = q.at(0, run);
    u32 at = 0;  // of e in the queue
    while (g.CycleCount <= 0) {
        if (run == 0) {
            e = q.at(at, run);
            if (run == 0) break;
        }
        clear_busy(g);
        const u32 cmd = e->Command;
        const u32 need = kParams[cmd];
        if (need <= 1) {
            const u32 v = e->Param;
            e++, at++, run--;
            short_command(g, cmd, v);
            continue;
        }
        // A command of several words, one cycle each after the first: all at once if they are all here, one after the
        // other, and the time lasts until the last one.
        if (g.ExecParamCount == 0) {
            first_word(g, cmd);
            if (run >= need && g.CycleCount + s32(need) - 2 <= 0) {
                u32 p[32], other = 0;
                for (u32 i = 0; i < need; i++) {
                    p[i] = e[i].Param;
                    other |= e[i].Command ^ cmd;
                }
                if (!other) {
                    e += need, at += need, run -= need;
                    add_cycles(g, need - 1);
                    clear_busy(g);
                    long_command(g, cmd, p);
                    continue;
                }
            }
            g.ExecParams[g.ExecParamCount++] = e->Param;
            e++, at++, run--;
            continue;
        }
        g.ExecParams[g.ExecParamCount++] = e->Param;
        e++, at++, run--;
        add_cycles(g, 1);
        if (g.ExecParamCount >= need) {
            g.ExecParamCount = 0;
            long_command(g, cmd, g.ExecParams);
        }
    }
    q.taken = at;
    q.finish();
    save_state(g);
}

INLINE void fifo_write(GPU3D& g, u32 cmd, u32 val) {
    Entry e;
    e._contents = 0;
    e.Command = u8(cmd);
    e.Param = val;
    auto& f = g.CmdFIFO;
    if (f.NumOccupied - 1 < 255) {  // neither empty nor full
        f.Entries[f.WritePos] = e;
        f.WritePos = (f.WritePos + 1) % 256;
        f.NumOccupied++;
        g.GXStat |= 1 << 27;
        if (cmd == 0x11 || cmd == 0x12) {
            g.GXStat |= 1 << 14;
            g.NumPushPopCommands++;
        } else if (cmd >= 0x70 && cmd <= 0x72) {
            g.GXStat |= 1;
            g.NumTestCommands++;
        }
        return;
    }
    g.CmdFIFOWrite(e);
}

// ---- the engine taking no time ----
//
// A command goes out of the emulation as soon as it is written, so its queue is empty, save after a SwapBuffers: the
// words behind it wait in melonDS's queue until the VBlank. What the game can see at once (GXSTAT: the stacks' levels
// and their error, the queue) the emulation works out itself, in shadow(); everything else is the geometry thread's
// (the matrices, the lights, the vertices and polygons of the list in progress), with two bits of melonDS's state kept
// apart in `own`. The two meet (meet()) when the emulation needs the rest: at the VBlank that takes a finished list, at
// a test command, when the game reads a result or a matrix, and for a save state. So what comes out does not depend
// on how fast either runs.

// The emulation's side.
struct Shadow {
    bool valid = false;  // it and the thread's state are what melonDS's say
    u32 words = 0;       // of the command in progress
    u32 mode = 0;
    s32 tex_sp = 0;
} shade;

// The emulation's own position, vector and projection matrices. The game draws, and asks for the matrix it has come to (it makes the
// projection the identity and reads the clip matrix), some ten times in a frame it draws in: with the thread's, each time waited until
// all that was queued before, thousands of vertices, was done. The sea asks for the vector matrix too, 60 words of it in a picture. The
// matrix commands are put by here, and worked out when the game asks.
struct Matrices {
    static constexpr u32 kKept = 4096;
    s32 pos[16], vec[16], proj[16], pos_stack[32][16], vec_stack[32][16], proj_stack[16], clip[16];
    s32 pos_sp, proj_sp;
    u32 mode, words;
    s32 params[16];
    bool known = false, clip_known;
    u32 count;
    Entry kept[kKept];

    void adopt(const GPU3D& g) {
        copy_matrix(pos, g.PosMatrix);
        copy_matrix(vec, g.VecMatrix);
        copy_matrix(proj, g.ProjMatrix);
        std::memcpy(pos_stack, g.PosMatrixStack, sizeof pos_stack);
        std::memcpy(vec_stack, g.VecMatrixStack, sizeof vec_stack);
        copy_matrix(proj_stack, g.ProjMatrixStack);
        pos_sp = g.PosMatrixStackPointer;
        proj_sp = g.ProjMatrixStackPointer;
        mode = g.MatrixMode;
        words = 0;
        known = g.ExecParamCount == 0;  // (halfway through a command, which is not said: not until the next time)
        clip_known = false;
        count = 0;
    }
    INLINE void keep(const Entry& e) {
        kept[count++] = e;
        if (count == kKept) work();
    }
    void apply(u32 cmd, s32* m) {
        switch (cmd) {
        case 0x15: identity(m); break;
        case 0x16: copy_matrix(m, params); break;
        case 0x17: load4x3(m, params); break;
        case 0x18: mult4x4(m, params); break;
        case 0x19: mult4x3(m, params); break;
        case 0x1A: mult3x3(m, params); break;
        case 0x1B: scale(m, params); break;
        case 0x1C: translate(m, params); break;
        }
    }
    void one(u32 cmd, s32 v) {
        const u32 need = kParams[cmd];
        if (need > 1) {
            params[words++] = v;
            if (words < need) return;
            words = 0;
        }
        if (cmd == 0x10) {
            mode = v & 3;
            return;
        }
        if (mode == 3) return;  // (the texture's)
        clip_known = false;
        s32* const m = mode ? pos : proj;
        switch (cmd) {
        case 0x11 ... 0x14: {  // (as matrix_stack)
            s32* at = proj_stack;
            if (mode == 0) {
                if (cmd <= 0x12) proj_sp ^= 1;
            } else {
                u32 i = u32(v) & 0x1F;
                if (cmd == 0x11) i = pos_sp, pos_sp = (pos_sp + 1) & 0x3F;
                else if (cmd == 0x12) i = pos_sp = (pos_sp - (s32(u32(v) << 26) >> 26)) & 0x3F;
                at = pos_stack[i & 0x1F];
                if (cmd & 1) copy_matrix(vec_stack[i & 0x1F], vec);
                else copy_matrix(vec, vec_stack[i & 0x1F]);
            }
            if (cmd & 1) copy_matrix(at, m);
            else copy_matrix(m, at);
            break;
        }
        default:
            apply(cmd, m);
            if (mode == 2 && cmd != 0x1B) apply(cmd, vec);  // (a scale leaves the vector matrix as it is)
        }
    }
    void work() {
        for (u32 i = 0; i < count; i++) one(kept[i].Command, s32(kept[i].Param));
        count = 0;
    }
    const s32* clip_matrix() {
        work();
        if (!clip_known) {
            clip_known = true;
            copy_matrix(clip, proj);
            mult4x4(clip, pos);
        }
        return clip;
    }
} matrices;

bool g_threaded = false;
Ring<Entry, 16384>* g_ring = nullptr;
GPU3D* g_engine = nullptr;

// A word of a command, on the geometry thread (or in place).
INLINE void work(GPU3D& g, const Entry& e) {
    const u32 cmd = e.Command, need = kParams[cmd];
    if (need <= 1) return short_command(g, cmd, e.Param);
    g.ExecParams[g.ExecParamCount++] = e.Param;
    if (g.ExecParamCount < need) return;
    g.ExecParamCount = 0;
    long_command(g, cmd, g.ExecParams);
}

[[noreturn]] void thread_loop() {
    g_ring->work([](const Entry& e) { work(*g_engine, e); });
}

void start_thread() {
    // (never destroyed: the thread waits on it to the end of the program)
    using Queue = Ring<Entry, 16384>;
    alignas(Queue) static unsigned char at[sizeof(Queue)];
    g_ring = new (at) Queue;
#ifdef __vita__
    const SceUID t = sceKernelCreateThread(
        "geometry", [](SceSize, void*) -> int { thread_loop(); }, 0x10000100, 64 * 1024, 0, 0, nullptr);
    const int r = t < 0 ? t : sceKernelStartThread(t, 0, nullptr);
    if (r < 0) {
        std::fprintf(stderr, "gx: cannot start the geometry thread (0x%08x); working without it\n", unsigned(r));
        g_threaded = false;
    }
#else
    std::thread(thread_loop).detach();
#endif
}

void meet(GPU3D& g) {
    if (!shade.valid) return;
    if (g_threaded) {
        const profile::Phase phase("waiting for the geometry thread");
        const auto t0 = std::chrono::steady_clock::now();
        if (g_ring->wait()) counts.waits++;
        counts.waits_us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    if (own.overflow) g.DispCnt |= 1 << 13;
    own.overflow = false;
}

// The thread's state from melonDS's. (The thread has nothing to do.)
COLD void adopt(GPU3D& g) {
    load_state(g);
    own = {g.PosMatrixStackPointer, g.ProjMatrixStackPointer, false};
    shade = {true, g.ExecParamCount, g.MatrixMode, g.TexMatrixStackPointer};
    g.VertexPipeline = g.NormalPipeline = g.PolygonPipeline = g.VertexSlotCounter = 0;
    g.VertexSlotsFree = 1;
    matrices.adopt(g);
    g_engine = &g;
    if (g_threaded && !g_ring) start_thread();
}

// And back.
void give_back(GPU3D& g) {
    if (!shade.valid) return;
    meet(g);
    save_state(g);
    shade.valid = false;
}

// What a command does to GXSTAT, and when the two must meet.
COLD void test(GPU3D& g) {
    meet(g);  // (melonDS's BoxTest writes GXSTAT, and all three count cycles)
    g.CycleCount = 0;
}
void shadow(GPU3D& g, u32 cmd, u32 v) {
    switch (cmd) {
    case 0x10: shade.mode = v & 3; break;
    case 0x11 ... 0x14: {
        bool error;
        if (shade.mode == 0 || shade.mode == 3) {
            s32& sp = shade.mode ? shade.tex_sp : g.ProjMatrixStackPointer;
            error = (cmd == 0x11 && sp > 0) || (cmd == 0x12 && sp == 0);
            if (cmd <= 0x12) sp ^= 1;
        } else {
            s32& sp = g.PosMatrixStackPointer;
            u32 at = v & 0x1F;
            if (cmd == 0x11) at = sp, sp = (sp + 1) & 0x3F;
            else if (cmd == 0x12) at = sp = (sp - (s32(v << 26) >> 26)) & 0x3F;
            error = at > 30;
        }
        if (error) g.GXStat |= 1 << 15;
        break;
    }
    case 0x50:
        g.FlushRequest = 1;
        g.CycleCount = 325;  // (how far an ARM9 stopped at the full queue moves on at a time, until the VBlank)
        if (g_threaded) g_ring->flush();
        break;
    case 0x70 ... 0x72: test(g); break;
    }
}

INLINE void feed(GPU3D& g, const Entry& e) {
    if (g_threaded) g_ring->put(e);
    else work(g, e);
    const u32 cmd = e.Command, need = kParams[cmd];
    if (cmd - 0x10 < 0xD) matrices.keep(e);
    if (need > 1) {
        if (++shade.words < need) return;
        shade.words = 0;
    }
    if (cmd - 0x10 < 5 || cmd - 0x50 < 0x23) shadow(g, cmd, e.Param);
}

// The words that waited behind a SwapBuffers, up to the next one.
void drain(GPU3D& g) {
    while (!g.FlushRequest && !g.CmdPIPE.IsEmpty()) {
        const Entry e = g.CmdFIFORead();
        if (e.Command == 0x11 || e.Command == 0x12) g.NumPushPopCommands--;
        else if (e.Command >= 0x70 && e.Command <= 0x72) g.NumTestCommands--;
        feed(g, e);
    }
    if (g.CmdPIPE.IsEmpty()) g.GXStat &= ~(1u << 27);
    clear_busy(g);
}

void run_instant(GPU3D& g) {
    g.Timestamp = g.NDS.ARM9Timestamp >> g.NDS.ARM9ClockShift;
    if (!g.GeometryEnabled) return;
    if (!shade.valid) adopt(g);
    if (!g.FlushRequest) {
        g.CycleCount = 0;
        if (!g.CmdPIPE.IsEmpty() || (g.GXStat & (1 << 27))) drain(g);
    }
    if (g_threaded) g_ring->show();
}

INLINE void write_instant(GPU3D& g, u32 cmd, u32 val) {
    Entry e;
    e._contents = u64(u8(cmd)) << 32 | val;  // (Param, then Command: in two writes, the whole read back would wait for both)
    if (!shade.valid || (!g.FlushRequest && !g.CmdPIPE.IsEmpty())) run_instant(g);
    if (g.FlushRequest) return g.CmdFIFOWrite(e);
    feed(g, e);
    if (g.GXStat >> 30) g.CheckFIFOIRQ();
}

}  // namespace

void set_wide_extra(int extra) { g_extra = extra; }
void set_seam(int k, int32_t s, int32_t cy) {
    if (k == g_seam_k.load() && s == g_seam_s.load() && cy == g_seam_cy.load()) return;
    g_seam_s = s, g_seam_cy = cy, g_seam_k = k;
    g_seam_version++;
}
int seam_screen() { return g_seam_k.load(); }
int seam_list() { return g_seam_shown.load(); }
void seam_wrong() { g_seam_flip ^= 1; }
bool seam_narrowed() { return g_seam_narrowed.load(std::memory_order_relaxed); }
bool wide_list() { return wide.shown; }

void set_instant(bool on, bool threaded) {
    g_instant = on;
    g_threaded = threaded;
}

void before_access(melonDS::NDS& n, u32 addr) {
    if (g_instant && addr - 0x04000604u < 0xA0) meet(n.GPU.GPU3D);
}
bool read_matrix(melonDS::NDS& n, u32 addr, u32& v) {
    const u32 at = (addr - 0x04000640u) >> 2;  // (16 words the clip matrix, then 9 the vector one's)
    if (at >= 25 || !g_instant || !shade.valid || !matrices.known) return false;
    if (at < 16) {
        v = u32(matrices.clip_matrix()[at]);
    } else {
        matrices.work();
        v = u32(matrices.vec[(at - 16) / 3 * 4 + (at - 16) % 3]);
    }
    counts.matrix_reads++;
#ifdef PH_CHECK_CLIP
    GPU3D& g = n.GPU.GPU3D;
    meet(g);
    update_clip(g);
    if (std::memcmp(g.ClipMatrix, matrices.clip_matrix(), 64) || std::memcmp(g.VecMatrix, matrices.vec, 64)) counts.matrix_wrong++;
#else
    (void)n;
#endif
    return true;
}
void before_status_write(melonDS::NDS& n) {
    if (g_instant) give_back(n.GPU.GPU3D);
}

}  // namespace gx

// What melonDS does with the list in progress and the state as a whole (linked with -Wl,--wrap).
extern "C" {
void __real__ZN7melonDS5GPU3D6VBlankEv(melonDS::GPU3D*);
void __wrap__ZN7melonDS5GPU3D6VBlankEv(melonDS::GPU3D* g) {
    if (gx::g_instant && g->FlushRequest) gx::meet(*g);
    if (g->FlushRequest) gx::wide.shown = gx::wide.done, gx::g_seam_shown = gx::g_seam_handed.load();
    __real__ZN7melonDS5GPU3D6VBlankEv(g);
}
void __real__ZN7melonDS5GPU3D5ResetEv(melonDS::GPU3D*);
void __wrap__ZN7melonDS5GPU3D5ResetEv(melonDS::GPU3D* g) {
    if (gx::g_instant) gx::give_back(*g);
    __real__ZN7melonDS5GPU3D5ResetEv(g);
}
void __real__ZN7melonDS5GPU3D11DoSavestateEPNS_9SavestateE(melonDS::GPU3D*, melonDS::Savestate*);
void __wrap__ZN7melonDS5GPU3D11DoSavestateEPNS_9SavestateE(melonDS::GPU3D* g, melonDS::Savestate* file) {
    if (gx::g_instant) gx::give_back(*g);
    __real__ZN7melonDS5GPU3D11DoSavestateEPNS_9SavestateE(g, file);
}
}

namespace gx {

void sync(GPU3D& g) {
    if (g_instant) meet(g);
}

// (an engine that starts taking no time, or stops, does so between runs)
GPU3D* engine(melonDS::NDS& n) { return &n.GPU.GPU3D; }

bool run(GPU3D& g) {
    if (melonDS::FfccWideExtra || melonDS::FfccGxReplaying || melonDS::FfccGxCommandHook || ffcc_join_screens) {
        if (g_instant) {
            give_back(g);
            g_instant = false;
        }
        return false;
    }
    g_running = &g.NDS;
    if (g_instant) return run_instant(g), true;
    const u64 now = g.NDS.ARM9Timestamp >> g.NDS.ARM9ClockShift;
    if (!g.GeometryEnabled || g.FlushRequest || (g.CmdPIPE.IsEmpty() && !(g.GXStat & (1 << 27)))) {
        g.Timestamp = now;
        return true;
    }
    counts.runs++;
    g.CycleCount -= s32(now - g.Timestamp);
    g.Timestamp = now;
    if (g.CycleCount <= 0 && !g.CmdPIPE.IsEmpty()) execute(g);
    if (g.CycleCount <= 0 && g.CmdPIPE.IsEmpty()) {
        if (g.GXStat & (1 << 27)) g.FinishWork(-g.CycleCount);
        else g.CycleCount = 0;
        clear_busy(g);
    }
    return true;
}

// Whether a word that comes now is taken at once, with nothing to see to after it.
INLINE bool takes_now(const melonDS::NDS& n, const GPU3D& g) {
    if (!g_instant || !shade.valid || !g.GeometryEnabled || g.FlushRequest || !g.CmdPIPE.IsEmpty() ||
        (n.CPUStop & (melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall)))
        return false;
    // (its interrupt at a queue half empty, or empty: raised already, as the game leaves it, it stays so)
    const u32 irq = g.GXStat >> 30;
    return !irq || (irq != 3 && (n.IF[0] >> melonDS::IRQ_GXFIFO & 1));
}

bool write_list(const Word* words, int count) {
    melonDS::NDS* const n = running();
    if (!n || !takes_now(*n, n->GPU.GPU3D)) return false;
    for (int i = 0; i < count; i++) {
        Entry e;
        e._contents = u64((words[i].addr - 0x04000400u) >> 2) << 32 | words[i].value;
        feed(n->GPU.GPU3D, e);
    }
    return true;
}

bool write_now(melonDS::NDS& n, u32 addr, u32 val) {
    GPU3D& g = n.GPU.GPU3D;
    if (!takes_now(n, g)) return false;
    const auto give = [&g](u32 cmd, u32 v) {
        Entry e;
        e._contents = u64(cmd) << 32 | v;
        feed(g, e);
    };
    const u32 cmd = (addr - 0x04000400u) >> 2;
    if (cmd >= 0x10) {
        if (cmd >= 0x50) return false;
        give(cmd, val);
        return true;
    }
    // Packed, as in write(): no command from 0x50 on (the end of a list, the tests) in the word of them.
    const u32 word = g.NumCommands == 0 ? val : g.CurCommand;
    if ((word | (word + 0x30303030u)) & 0x80808080u) return false;
    if (g.NumCommands == 0) {
        g.NumCommands = 4;
        g.CurCommand = val;
        g.ParamCount = 0;
        g.TotalParams = kParams[val & 0xFF];
        if (g.TotalParams > 0) return true;
    } else {
        g.ParamCount++;
    }
    for (;;) {
        if ((g.CurCommand & 0xFF) || (g.NumCommands == 4 && g.CurCommand == 0)) give(g.CurCommand & 0xFF, val);
        if (g.ParamCount >= g.TotalParams) {
            g.CurCommand >>= 8;
            if (--g.NumCommands == 0) break;
            g.ParamCount = 0;
            g.TotalParams = kParams[g.CurCommand & 0xFF];
        }
        if (g.ParamCount < g.TotalParams) break;
    }
    return true;
}

void write(melonDS::NDS& n, u32 addr, u32 val) {
    GPU3D& g = n.GPU.GPU3D;
    if (!g.GeometryEnabled) return;
    addr &= ~3u;
    if (addr >= 0x04000440) {
        if (g_instant) write_instant(g, (addr & 0x1FC) >> 2, val);
        else fifo_write(g, (addr & 0x1FC) >> 2, val);
        return;
    }
    // Packed: four commands in a word, then their parameters.
    if (g.NumCommands == 0) {
        g.NumCommands = 4;
        g.CurCommand = val;
        g.ParamCount = 0;
        g.TotalParams = kParams[val & 0xFF];
        if (g.TotalParams > 0) return;
    } else {
        g.ParamCount++;
    }
    for (;;) {
        if ((g.CurCommand & 0xFF) || (g.NumCommands == 4 && g.CurCommand == 0)) {
            if (g_instant) write_instant(g, g.CurCommand & 0xFF, val);
            else fifo_write(g, g.CurCommand & 0xFF, val);
        }
        if (g.ParamCount >= g.TotalParams) {
            g.CurCommand >>= 8;
            if (--g.NumCommands == 0) break;
            g.ParamCount = 0;
            g.TotalParams = kParams[g.CurCommand & 0xFF];
        }
        if (g.ParamCount < g.TotalParams) break;
    }
}

// As the loop in run_dma below goes on, while the words are packed commands for an engine that takes them all at once: what
// both look at kept at hand, and the FIFO's IRQ, the same after every word, raised once. Up to the transfer's last word
// but one, the time given, or a command that may hold the queue.
static void packed_dma(melonDS::DMA& d) {
    melonDS::NDS& n = d.NDS;
    GPU3D& g = n.GPU.GPU3D;
    const u32 at = d.CurSrcAddr & n.MainRAMMask & ~3u, most = d.IterCount - 1;
    if (!g.GeometryEnabled || !shade.valid || g.FlushRequest || !g.CmdPIPE.IsEmpty() || !g.CmdFIFO.IsEmpty() ||
        at + 4 * most > n.MainRAMMask + 1)
        return;
    const u8* from = n.MainRAM + at;
    const u64 target = n.ARM9Target;
    const int shift = n.ARM9ClockShift;
    u64 time = n.ARM9Timestamp;
    u32 commands = g.NumCommands, command = g.CurCommand, count = g.ParamCount, total = g.TotalParams;
    u32 done = 0;
    bool leave = false;
    const auto give = [&](u32 v) {
        const u32 cmd = command & 0xFF;
        if (!cmd && !(commands == 4 && command == 0)) return;
        if (leave || cmd >= 0x50) {
            leave = true;
            n.ARM9Timestamp = time;
            write_instant(g, cmd, v);
            return;
        }
        Entry e;
        e._contents = u64(cmd) << 32 | v;
        feed(g, e);
    };
    while (done < most && !leave) {
        u32 cycles = d.MRAMBurstTable[d.MRAMBurstCount];
        if (cycles) d.MRAMBurstCount++;
        else cycles = d.UnitTimings9_32(false);
        time += u64(cycles) << shift;
        u32 v;
        std::memcpy(&v, from + 4 * done++, 4);
        if (commands == 0) {
            commands = 4;
            command = v;
            count = 0;
            total = kParams[v & 0xFF];
        } else {
            count++;
        }
        while (count || !total) {  // (else a word of commands whose first waits for its parameter)
            give(v);
            if (count >= total) {
                command >>= 8;
                if (--commands == 0) break;
                count = 0;
                total = kParams[command & 0xFF];
            }
            if (count < total) break;
        }
        if (time >= target) break;
    }
    n.ARM9Timestamp = time;
    g.NumCommands = commands;
    g.CurCommand = command;
    g.ParamCount = count;
    g.TotalParams = total;
    d.CurSrcAddr += 4 * done;
    d.IterCount -= done;
    d.RemCount -= done;
    if (g.GXStat >> 30 && !leave) g.CheckFIFOIRQ();
}

bool run_dma(melonDS::DMA& d) {
    const profile::Phase phase("DMA into the geometry FIFO (the display lists' words to the 3D)");
    melonDS::NDS& n = d.NDS;
    if (!d.Running || d.CPU != 0 || !(d.Cnt & (1 << 26)) || d.IterCount < 3 || d.DstAddrInc != 0 || d.SrcAddrInc <= 0 ||
        (d.CurDstAddr & ~0x3Fu) != 0x04000400 || d.CurSrcAddr >> 24 != 2 || (d.CurSrcAddr + 4 * d.IterCount) >> 24 != 2)
        return false;
    if (n.ARM9Timestamp >= n.ARM9Target) return true;
    d.Executing = true;
    bool first = d.Running == 2;
    d.Running = 1;
    const bool packed = g_instant && (d.CurDstAddr & ~0x3Fu) == 0x04000400;
    while (d.IterCount > 1 && !d.Stall) {
        if (packed && !first) {
            packed_dma(d);
            if (d.IterCount <= 1 || d.Stall || n.ARM9Timestamp >= n.ARM9Target) break;
        }
        // (the bursts' times, which UnitTimings9_32 lays out in a table at the start of each)
        u32 cycles = first ? 0 : d.MRAMBurstTable[d.MRAMBurstCount];
        if (cycles) d.MRAMBurstCount++;
        else cycles = d.UnitTimings9_32(first);
        n.ARM9Timestamp += u64(cycles) << n.ARM9ClockShift;
        u32 v;
        std::memcpy(&v, n.MainRAM + (d.CurSrcAddr & n.MainRAMMask & ~3u), 4);
        write(n, d.CurDstAddr, v);
        // (what it looks at stays the same from one word to the next)
        if (first) arm7::after_arm9_write(n, d.CurDstAddr);
        first = false;
        d.CurSrcAddr += 4;
        d.IterCount--;
        d.RemCount--;
        if (n.ARM9Timestamp >= n.ARM9Target) break;
    }
    if (d.Stall || n.ARM9Timestamp >= n.ARM9Target) {
        d.Executing = false;
        d.Stall = false;
        return true;
    }
    d.Run9();  // the last word, and the end of the transfer
    return true;
}

}  // namespace gx
