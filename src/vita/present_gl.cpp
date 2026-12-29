// The Vita's display through vitaGL, on a thread of its own (see present_gl.hpp).
#include "present_gl.hpp"

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <pthread.h>
#include <vitaGL.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <cstring>
#include <string>
#include <vector>

#include "compose.hpp"
#include "render3d.hpp"
#include "same.hpp"
#include "renderer.hpp"
#include "shader_cache.hpp"
#include "../gpu3d/seam.hpp"
#include "../gx/gx.hpp"

namespace present {

namespace {

constexpr int kW = 960, kH = 544;
constexpr int kDsW = 256, kDsH = 192, kDsPixels = kDsW * kDsH;
// Where the DS screens go: as the framebuffer display has them (src/vita/ui_vita.cpp), so both look the same.
constexpr int kDsX = 40, kDsTopY = 64, kDsBottomY = 64 + 192 + 16;
// set_screens, under a lock: top, bottom
pthread_mutex_t g_rects_mutex = PTHREAD_MUTEX_INITIALIZER;
play::Rect g_rects[2] = {{kDsX, kDsTopY, kDsW, kDsH}, {kDsX, kDsBottomY, kDsW, kDsH}};
float g_top_opacity = 1;
bool g_wide_bottom = false;
Strip g_strips[kMostStrips];  // set_strips
int g_strip_count = 0;
play::Mark g_marks[play::kMostMarks];
int g_mark_count = 0;
bool g_scaled = false;  // (set before start: the shader that blends)

// ---- the triple buffer: the emulation thread writes one slot, the present thread reads another, the third waits ----
struct Slot {
    uint32_t top[kDsPixels], bottom[kDsPixels];
};
Slot g_slots[3];
int g_write = 0, g_read = 1;           // each owned by its thread
std::atomic<int> g_middle{2};          // the waiting slot, | kFresh when it holds a frame not yet shown
constexpr int kFresh = 4;
SceUID g_ready = -1;                   // signalled when a frame is put in the middle

// set_compose: the slots hold each frame's 2D data instead, and the present thread composes it.
bool g_compose = false, g_flip = false;
int g_extra = 0;  // the pictures' margins
bool g_wide_frame = false;  // the frame composed last is a wide one
gpu2d::FrameData* g_data[3] = {};
gpu2d::Composer g_composer;
bool g_composer_ok = false;
// GPU step 3 (set_compose's gpu3d): each slot's 3D frame, drawn by the present thread before the composition
bool g_gpu3d = false;
gpu3d::Frame g_frames3d[3];
// The one camera (set_screens): the top screen's list kept, the touch screen's drawn with what only the top one has
std::atomic<bool> g_one{false};
gpu3d::Frame g_one_merged;
// ...set aside by the emulation thread as it hands frames over (sink_publish; shown, they would not be): the newest of
// them waits in g_tops[g_top_middle & 3], so the display, slower than the game, misses none (a boss left where an old
// list had it)
gpu3d::Frame g_tops[3];
int g_top_write = 0, g_top_read = 2;
std::atomic<int> g_top_middle{1};
gpu3d::SeamFit g_one_fit;
uint64_t g_one_merges = 0, g_one_good = 0, g_one_tops = 0, g_one_us = 0;
gpu3d::Renderer g_r3d;
bool g_r3d_ok = false;
uint64_t g_r3d_us = 0;
unsigned g_r3d_options = 0;
std::atomic<int> g_scale_wanted{1};  // set_screens
bool g_no_fine = false;              // no room for it: not tried again
// What the pictures took, by scale. One frame in g_profile_every is timed with the GPU's time (glFinish).
struct ByScale {
    uint64_t pictures = 0, wait_us = 0, composed = 0, compose_us = 0;
    uint64_t drawn = 0, textures_us = 0, polygons_us = 0, ids_us = 0, final_us = 0;
};
ByScale g_by_scale[2];
gpu2d::Same g_same;  // what is shown; a frame that is it again is neither composed nor shown
uint32_t g_repeats = 0;
std::atomic<uint32_t> g_lost{0};  // the game's 3D pictures that came and went unseen
uint64_t g_last_3d = 0;
std::atomic<bool> g_look_changed{true};  // set_screens, set_strips, set_marks
int g_last_scale = 0;  // the last pass's picture, 0 if it had no new one
int g_profile_every = 0, g_check_every = 0;    // set_gpu3d_tests
bool g_repeat = true;
// set_gpu3d_tests's check, by how the frame's 3D came about: drawn, drawn and timed, kept from the frame before
struct Check {
    uint64_t frames = 0, bad_3d = 0, bad_2d = 0, pixels_3d = 0, pixels_2d = 0;
};
Check g_checks[3];
const char* const kCheckNames[3] = {"drawn", "drawn and timed", "kept"};
int g_top_engine = 0;  // which engine's lines go on the top screen (POWCNT1's swap bit, as line 0 had it)
uint64_t g_compose_us = 0;
int g_dumps_left = 0, g_dump_every = 300;
bool g_in_place = true, g_fast = true;
std::string g_dump_prefix;
std::vector<uint8_t> g_dump_targets;

// A frame as composed, to the card (set_compose's dumps).
void dump_frame(const gpu2d::FrameData& d) {
    glFinish();
    g_composer.read_targets(g_dump_targets);
    char name[32];
    std::snprintf(name, sizeof name, "-%05lu.bin", static_cast<unsigned long>(d.frame));
    const std::string path = g_dump_prefix + name;
    FILE* f = std::fopen(path.c_str(), "wb");
    const bool ok = f && std::fwrite(&d, sizeof d, 1, f) == 1 &&
                    std::fwrite(g_dump_targets.data(), g_dump_targets.size(), 1, f) == 1;
    if (f) std::fclose(f);
    std::fprintf(stderr, "present: frame %lu %s %s\n", static_cast<unsigned long>(d.frame),
                 ok ? "written to" : "could not be written to", path.c_str());
}

// The frame just composed, drawn again from nothing and compared (set_gpu3d_tests). Leaves the new pictures, so what
// is shown after a check is the full draw's.
void check_frame(const gpu2d::FrameData& d, const gpu3d::Frame& f, int kind) {
    static std::vector<uint32_t> first3, first2, again3, again2;
    glFinish();
    g_r3d.read(first3);
    g_composer.read(first2);
    g_r3d.set_profile(false);
    g_r3d.forget();
    g_r3d.draw(f);
    glFinish();
    g_composer.compose(d, g_r3d.texture());
    glFinish();
    g_r3d.read(again3);
    g_composer.read(again2);
    auto differ = [](const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
        uint64_t n = 0;
        for (size_t i = 0; i < a.size(); i++) n += a[i] != b[i];
        return n;
    };
    const uint64_t n3 = differ(first3, again3), n2 = differ(first2, again2);
    Check& c = g_checks[kind];
    c.frames++;
    c.bad_3d += n3 != 0, c.bad_2d += n2 != 0;
    c.pixels_3d += n3, c.pixels_2d += n2;
    static int lines = 0;
    if ((n3 || n2) && lines++ < 40)
        std::fprintf(stderr, "check: frame %lu (3D %s): %lu pixels of the 3D and %lu of the screens differ from a full draw\n",
                     static_cast<unsigned long>(d.frame), kCheckNames[kind], static_cast<unsigned long>(n3),
                     static_cast<unsigned long>(n2));
}

const uint32_t* g_panel = nullptr;
std::atomic<bool>* g_panel_dirty = nullptr;

// ---- what it did ----
std::atomic<uint32_t> g_frames{0}, g_dropped{0};
uint32_t g_passes = 0, g_presents = 0, g_panel_uploads = 0;
uint64_t g_wait_us = 0, g_upload_us = 0, g_draw_us = 0, g_swap_us = 0;
bool g_direct = false;  // the textures are written in place (linear, as checked at start)
std::atomic<bool> g_failed{false}, g_up{false};

// ---- GL ----
GLuint g_tex_panel = 0, g_tex_top = 0, g_tex_bottom = 0, g_tex_mark[2] = {};  // (dark, bright)
// Each texture's memory, when it can be written in place: its rows `stride` bytes apart.
struct Direct {
    uint8_t* data = nullptr;
    unsigned stride = 0;
};
Direct g_dir_panel, g_dir_top, g_dir_bottom;
GLuint g_prog_rgba = 0, g_prog_bgra = 0, g_prog_scaled = 0, g_prog_faded = 0;
GLint g_scaled_rows = -1, g_scaled_by = -1, g_scaled_size = -1, g_scaled_over = -1, g_scaled_under = -1, g_faded_opacity = -1;

// Cg, compiled on the console (vitaGL with libshacccg.suprx, as DSVita needs too). vitaGL takes Cg only as
// GL_CG_*_SHADER_EXT: as GL_*_SHADER it is GLSL for its translator, compiled when the program links, and Cg there
// crashed glLinkProgram (run 17, second try).
const char* kVertex =
    "void main(float2 aPos, float2 aUv, float2 out vUv : TEXCOORD0, float4 out oPos : POSITION) {\n"
    "    oPos = float4(aPos, 0.0, 1.0);\n"
    "    vUv = aUv;\n"
    "}\n";
// The panel is RGBA in memory; melonDS's screens are 0xAARRGGBB, BGRA in memory: swizzled here, not on the CPU.
const char* kFragmentRgba =
    "float4 main(float2 vUv : TEXCOORD0, uniform sampler2D tex) : COLOR {\n"
    "    return float4(tex2D(tex, vUv).rgb, 1.0);\n"
    "}\n";
const char* kFragmentBgra =
    "float4 main(float2 vUv : TEXCOORD0, uniform sampler2D tex) : COLOR {\n"
    "    return float4(tex2D(tex, vUv).bgr, 1.0);\n"
    "}\n";

const char* kFragmentFaded =
    "float4 main(float2 vUv : TEXCOORD0, uniform sampler2D tex, uniform float u_opacity) : COLOR {\n"
    "    return float4(tex2D(tex, vUv).rgb, u_opacity);\n"
    "}\n";

// A screen of the composition larger: a texel stays flat, and only the display's pixel that an edge crosses blends the two.
// `rows`: the screen's first and last texel centres across, then down (the other screen's are next to them). `size`: the
// composition's, in texels. Where one screen lies over the other (over.x: how opaque, below 1), what is under it is worked out here
// from the same texture and the two mixed: `under` says where its place in the texture is, from this one's. (Not by the GPU's
// blending: on the console that left the map opaque.)
const char* kFragmentScaled =
    "float3 screen(sampler2D tex, float2 uv, float2 size, float4 rows, float2 by) {\n"
    "    float2 t = uv * size;\n"
    "    float2 edge = floor(t + 0.5);\n"
    "    t = edge + clamp((t - edge) * by, -0.5, 0.5);\n"
    "    return tex2D(tex, clamp(t, rows.xy, rows.zw) / size).rgb;\n"
    "}\n"
    "float4 main(float2 vUv : TEXCOORD0, uniform sampler2D tex, uniform float4 u_rows, uniform float2 u_by,\n"
    "            uniform float2 u_size, uniform float2 u_over, uniform float4 u_under) : COLOR {\n"
    "    float3 c = screen(tex, vUv, u_size, u_rows, u_by);\n"
    "    float3 below = tex2D(tex, u_under.xy + vUv * u_under.zw).rgb;\n"
    "    return float4(lerp(below, c, u_over.x), 1.0);\n"
    "}\n";

GLuint shader(GLenum type, const char* src) {
    const GLuint s = shader_cache::get(type == GL_VERTEX_SHADER, src);
    if (!s) std::fprintf(stderr, "present: a shader did not compile\n");
    return s;
}

GLuint program(GLuint vs, const char* fragment) {
    const GLuint fs = shader(GL_FRAGMENT_SHADER, fragment);
    if (!vs || !fs) return 0;
    const GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aPos");
    glBindAttribLocation(p, 1, "aUv");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        std::fprintf(stderr, "present: program did not link\n");
        return 0;
    }
    std::fprintf(stderr, "present: program linked\n");
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "tex"), 0);
    return p;
}

GLuint texture(int w, int h) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

// The bound texture's memory, if its layout is linear (so that rows can be copied in as they are).
Direct direct(int w) {
    Direct d;
    const SceGxmTexture* g = vglGetGxmTexture(GL_TEXTURE_2D);
    if (!g) return d;
    const SceGxmTextureType type = sceGxmTextureGetType(g);
    if (type == SCE_GXM_TEXTURE_LINEAR) d.stride = unsigned((w + 7) & ~7) * 4;
    else if (type == SCE_GXM_TEXTURE_LINEAR_STRIDED) d.stride = sceGxmTextureGetStride(g);
    else {
        std::fprintf(stderr, "present: texture layout 0x%08x, not linear: uploads through glTexSubImage2D\n",
                     unsigned(type));
        return d;
    }
    d.data = static_cast<uint8_t*>(sceGxmTextureGetData(g));
    return d;
}

void put(const Direct& d, const uint32_t* src, int w, int h) {
    for (int y = 0; y < h; y++) std::memcpy(d.data + size_t(y) * d.stride, src + size_t(y) * w, size_t(w) * 4);
}

// A textured rectangle, in screen pixels: the texture's rows v_top (at the top) to v_bottom, columns u_left to u_right.
void quad(GLuint prog, GLuint tex, int x, int y, int w, int h, float v_top = 0.0f, float v_bottom = 1.0f,
          float u_left = 0.0f, float u_right = 1.0f) {
    const float x0 = 2.0f * x / kW - 1.0f, x1 = 2.0f * (x + w) / kW - 1.0f;
    const float y0 = 1.0f - 2.0f * y / kH, y1 = 1.0f - 2.0f * (y + h) / kH;
    const float pos[8] = {x0, y0, x1, y0, x0, y1, x1, y1};
    const float uv[8] = {u_left, v_top, u_right, v_top, u_left, v_bottom, u_right, v_bottom};
    glUseProgram(prog);
    glBindTexture(GL_TEXTURE_2D, tex);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, pos);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, uv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// An item's aim over the bottom screen (set_marks).
void draw_marks() {
    play::Mark marks[play::kMostMarks];
    pthread_mutex_lock(&g_rects_mutex);
    const int n = g_mark_count;
    for (int i = 0; i < n; i++) marks[i] = g_marks[i];
    const play::Rect r = g_rects[1];
    pthread_mutex_unlock(&g_rects_mutex);
    for (int i = 0; i < n; i++) {
        const float by_x = float(r.w) / kDsW, by_y = float(r.h) / kDsH, side = marks[i].size * by_y;
        quad(g_prog_rgba, g_tex_mark[marks[i].bright], int(r.x + (marks[i].x + 0.5f) * by_x - side / 2),
             int(r.y + (marks[i].y + 0.5f) * by_y - side / 2), int(side + 0.5f), int(side + 0.5f));
    }
}

// The panel's parts over the screens (set_strips).
void draw_strips() {
    Strip strips[kMostStrips];
    pthread_mutex_lock(&g_rects_mutex);
    const int n = g_strip_count;
    std::copy(g_strips, g_strips + n, strips);
    pthread_mutex_unlock(&g_rects_mutex);
    if (!n || !g_prog_faded) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g_prog_faded);
    for (int i = 0; i < n; i++) {
        const play::Rect& r = strips[i].at;
        glUniform1f(g_faded_opacity, strips[i].opacity);
        quad(g_prog_faded, g_tex_panel, r.x, r.y, r.w, r.h, float(r.y) / kH, float(r.y + r.h) / kH, float(r.x) / kW,
             float(r.x + r.w) / kW);
    }
    glDisable(GL_BLEND);
}

uint64_t now_us() { return sceKernelGetProcessTimeWide(); }

bool init_gl() {
    // Memory: the game's heap is newlib's (already reserved); vitaGL gets its own pools, kept small. Its circular
    // pool (per-frame vertex and uniform data; 32 MiB by default) needs little here.
    // (With the 3D on the GPU, its vertices too: each draw's are copied there, ~50 bytes a vertex, three a triangle,
    // the opaque polygons twice over.)
    vglSetCircularPoolSize((g_gpu3d ? 8 : 2) * 1024 * 1024);
    // (Its result is no success flag: it is true only when the size asked for is beyond the display's, false at
    // 960x544. Taken for a failure, it left vitaGL's start-up logo spinning: run 17.)
    std::fprintf(stderr, "present: starting vitaGL\n");
    // (more video memory with the 3D on the GPU: its textures, some 8 MiB, the BGs' pictures, up to 12, and at twice the DS's size some 11 of
    // pictures to draw into: of 56, play-10 had 4.4 left. Of the console's, 38.9 were then in nobody's use: 24 of those.)
    vglInitWithCustomSizes(0, kW, kH, 8 * 1024 * 1024, (g_gpu3d ? 80 : 24) * 1024 * 1024, 1024 * 1024, 0, SCE_GXM_MULTISAMPLE_NONE);
    std::fprintf(stderr, "present: vitaGL started\n");
    const GLuint vs = shader(GL_VERTEX_SHADER, kVertex);
    g_prog_rgba = program(vs, kFragmentRgba);
    g_prog_bgra = program(vs, kFragmentBgra);
    if (!g_prog_rgba || !g_prog_bgra) return false;
    if (g_scaled && g_compose) {
        g_prog_faded = program(vs, kFragmentFaded);
        if (g_prog_faded) g_faded_opacity = glGetUniformLocation(g_prog_faded, "u_opacity");
        g_prog_scaled = program(vs, kFragmentScaled);
        if (g_prog_scaled) {
            g_scaled_rows = glGetUniformLocation(g_prog_scaled, "u_rows");
            g_scaled_by = glGetUniformLocation(g_prog_scaled, "u_by");
            g_scaled_size = glGetUniformLocation(g_prog_scaled, "u_size");
            g_scaled_over = glGetUniformLocation(g_prog_scaled, "u_over");
            g_scaled_under = glGetUniformLocation(g_prog_scaled, "u_under");
        } else {
            std::fprintf(stderr, "present: the scaled picture's shader failed: nearest pixels instead\n");
        }
    }
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    g_tex_panel = texture(kW, kH);
    g_dir_panel = direct(kW);
    g_tex_top = texture(kDsW, kDsH);
    g_dir_top = direct(kDsW);
    g_tex_bottom = texture(kDsW, kDsH);
    g_dir_bottom = direct(kDsW);
    for (int i = 0; i < 2; i++) {
        uint32_t colour[8 * 8];
        std::fill(std::begin(colour), std::end(colour), i ? 0xFF60E8FFu : 0xFF202020u);
        g_tex_mark[i] = texture(8, 8);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, colour);
    }
    g_direct = g_dir_panel.data && g_dir_top.data && g_dir_bottom.data;
    std::fprintf(stderr, "present: textures written %s (strides %u, %u)\n", g_direct ? "in place" : "by glTexSubImage2D",
                 g_dir_panel.stride, g_dir_top.stride);
    if (g_compose) {
        std::fprintf(stderr, "present: the 2D composition's shaders\n");
        g_composer.set_source_dump("ux0:data/phantom-vita/gpu2d-");
        const uint64_t tc = now_us();
        g_composer_ok = g_composer.init(g_flip, g_in_place, g_fast && g_dumps_left == 0, g_extra);
        // (a dump holds the first way's pictures: composed so, then)
        std::fprintf(stderr, "present: the frame's data written %s\n", g_in_place ? "in place" : "by glTexSubImage2D");
        std::fputs(g_composer.notes().c_str(), stderr);
        if (g_composer_ok && g_gpu3d) {
            const uint64_t t3 = now_us();
            g_r3d.set_source_dump("ux0:data/phantom-vita/gpu3d-");
            g_r3d_ok = g_r3d.init(g_flip, g_extra);
            g_r3d.set_options(g_r3d_options);
            g_r3d.set_repeat(g_repeat);
            std::fputs(g_r3d.notes().c_str(), stderr);
            if (g_r3d_ok) std::fprintf(stderr, "present: 3D on the GPU ready (%.1f s)\n", (now_us() - t3) / 1e6);
            else std::fprintf(stderr, "present: 3D on the GPU failed: %s\n", g_r3d.error().c_str());
            // (without it the composition cannot show the 3D: the sink then hands out no frames)
            g_composer_ok = g_r3d_ok;
        }
        if (g_composer_ok)
            std::fprintf(stderr, "present: 2D composition ready (%.1f s; free: ram %u KiB, cdram %u KiB)\n",
                         (now_us() - tc) / 1e6, unsigned(vglMemFree(VGL_MEM_RAM) / 1024),
                         unsigned(vglMemFree(VGL_MEM_VRAM) / 1024));
        else std::fprintf(stderr, "present: 2D composition failed: %s\n", g_composer.error().c_str());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    glViewport(0, 0, kW, kH);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glClearColor(0, 0, 0, 1);
    std::fprintf(stderr, "present: %s", shader_cache::report().c_str());
    std::fprintf(stderr, "present: vitaGL up (free: ram %u KiB, cdram %u KiB)\n",
                 unsigned(vglMemFree(VGL_MEM_RAM) / 1024), unsigned(vglMemFree(VGL_MEM_VRAM) / 1024));
    return true;
}

// The size set_screens asked for, between two pictures.
void follow_scale() {
    const int scale = g_no_fine ? 1 : g_scale_wanted.load();
    if (scale == g_r3d.scale()) return;
    const uint64_t t = now_us();
    if (!g_r3d.set_scale(scale) || !g_composer.set_scale(scale)) {
        g_no_fine = true;
        g_r3d.set_scale(1), g_composer.set_scale(1);
        std::fprintf(stderr, "present: no finer 3D\n%s%s", g_r3d.notes().c_str(), g_composer.notes().c_str());
        return;
    }
    static int lines = 0;
    if (lines++ < 20)
        std::fprintf(stderr, "present: the 3D at %dx from now (%.1f ms; free: cdram %u KiB)\n", scale, (now_us() - t) / 1000.0,
                     unsigned(vglMemFree(VGL_MEM_VRAM) / 1024));
}

int thread_main(SceSize, void*) {
    if (!init_gl()) {
        // vitaGL owns the display now (its logo spins until a first frame): a red screen says it failed, the log why.
        g_failed = true;
        for (;;) {
            glClearColor(0.6f, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            vglSwapBuffers(GL_FALSE);
            sceKernelDelayThread(100 * 1000);
        }
    }
    g_up = true;
    bool have_frame = false;
    for (;;) {
        SceUInt timeout = 100 * 1000;  // (the panel is redrawn at least ten times a second)
        sceKernelWaitSema(g_ready, 1, &timeout);
        // The GPU may still be drawing the last pass from these textures: they are rewritten only once it is done.
        // (Written while it drew, they showed a band of another picture now and then: run 17, a blue band on the
        // bottom screen.)
        const uint64_t tw = now_us();
        bool new_frame = g_middle.load() & kFresh;
        const gpu3d::Frame* draw3d = nullptr;  // the 3D to draw with the frame
        const bool new_panel = g_panel_dirty->exchange(false);
        const bool new_look = g_look_changed.exchange(false);
        if (new_frame && g_compose) {
            g_read = g_middle.exchange(g_read) & 3;
            draw3d = &g_frames3d[g_read];
            if (g_one && g_composer_ok && g_gpu3d && g_data[g_read]->gpu3d && draw3d->half >= 0) {
                if (draw3d->half == 0) {
                    new_frame = false;  // (one handed over as the one camera began)
                } else {
                    if (g_top_middle.load() & kFresh) g_top_read = g_top_middle.exchange(g_top_read) & 3;
                    const gpu3d::Frame& top = g_tops[g_top_read];
                    if (top.recorded && top.half == 0) {
                        const uint64_t tm = now_us();
                        // (the textures handed to the merged frame, not copied: the slot takes the merged one's, with
                        // their own versions, to be written again as it comes back)
                        gpu3d::Frame& f = g_frames3d[g_read];
                        std::swap(f.tex, g_one_merged.tex), std::swap(f.tex_version, g_one_merged.tex_version);
                        std::swap(f.texpal, g_one_merged.texpal), std::swap(f.pal_version, g_one_merged.pal_version);
                        gpu3d::seam_merge(*draw3d, top, g_one_merged, g_one_fit);
                        g_one_us += now_us() - tm;
                        g_one_merges++;
                        g_one_good += g_one_fit.good;
                        draw3d = &g_one_merged;
                    }
                }
            } else if (g_composer_ok && g_gpu3d && g_repeat && g_dumps_left <= 0) {
                if (!g_no_fine && g_scale_wanted.load() != g_r3d.scale()) g_same.forget();
                const gpu3d::Frame& f = g_frames3d[g_read];
                if (g_same.next(*g_data[g_read], f.recorded, f.tex_version, f.pal_version)) {
                    g_repeats++;
                    new_frame = false;
                } else {
                    if (g_last_3d && f.recorded > g_last_3d + 1) g_lost += uint32_t(f.recorded - g_last_3d - 1);
                    g_last_3d = f.recorded;
                }
            }
            if (!new_frame && !new_panel && !new_look) continue;  // (the display holds it)
        }
        if (new_frame || new_panel) glFinish();
        const uint64_t t0 = now_us();
        if (g_last_scale && (new_frame || new_panel)) g_by_scale[g_last_scale - 1].wait_us += t0 - tw, g_last_scale = 0;
        if (new_frame && g_compose) {
            const gpu2d::FrameData& d = *g_data[g_read];
            if (g_composer_ok) {
                unsigned tex3d = 0;
                const bool profile = g_gpu3d && g_profile_every > 0 && g_presents % unsigned(g_profile_every) == 0;
                const uint64_t kept = g_r3d.stats().repeated;
                const gpu3d::Renderer::Stats s0 = g_r3d.stats();
                if (g_gpu3d && d.gpu3d) {
                    follow_scale();
                    g_r3d.set_profile(profile);
                    const uint64_t t3 = now_us();
                    g_r3d.draw(*draw3d);
                    tex3d = g_r3d.texture();
                    g_r3d_us += now_us() - t3;
                }
                ByScale& by = g_by_scale[g_gpu3d ? g_r3d.scale() - 1 : 0];
                g_last_scale = int(&by - g_by_scale) + 1;
                by.pictures++;
                if (profile) glFinish();
                const uint64_t tc = now_us();
                g_composer.set_engines(g_one ? 1 : 2);
                g_composer.compose(d, tex3d);
                if (profile) {
                    glFinish();
                    const gpu3d::Renderer::Stats& s1 = g_r3d.stats();
                    by.compose_us += now_us() - tc, by.composed++;
                    by.drawn += s1.profiled - s0.profiled, by.textures_us += s1.textures_us - s0.textures_us;
                    by.polygons_us += s1.polygons_us - s0.polygons_us, by.ids_us += s1.ids_us - s0.ids_us;
                    by.final_us += s1.final_us - s0.final_us;
                }
                if (g_check_every > 0 && g_gpu3d && d.gpu3d && g_presents % unsigned(g_check_every) == 0)
                    check_frame(d, g_frames3d[g_read], g_r3d.stats().repeated != kept ? 2 : profile ? 1 : 0);
                if (g_dumps_left > 0 && g_dump_every > 0 && d.frame % uint64_t(g_dump_every) == 0) {
                    g_dumps_left--;
                    dump_frame(d);
                }
                g_top_engine = d.lines.screen_swap[0] ? 0 : 1;
                g_wide_frame = d.wide != 0;
                have_frame = true;
            }
            glViewport(0, 0, kW, kH);
            g_presents++;
            g_compose_us += now_us() - t0;
        } else if (new_frame) {
            g_read = g_middle.exchange(g_read) & 3;
            const Slot& s = g_slots[g_read];
            if (g_direct) {
                put(g_dir_top, s.top, kDsW, kDsH);
                put(g_dir_bottom, s.bottom, kDsW, kDsH);
            } else {
                glBindTexture(GL_TEXTURE_2D, g_tex_top);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kDsW, kDsH, GL_RGBA, GL_UNSIGNED_BYTE, s.top);
                glBindTexture(GL_TEXTURE_2D, g_tex_bottom);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kDsW, kDsH, GL_RGBA, GL_UNSIGNED_BYTE, s.bottom);
            }
            have_frame = true;
            g_presents++;
        }
        if (new_panel) {
            if (g_direct) {
                put(g_dir_panel, g_panel, kW, kH);
            } else {
                glBindTexture(GL_TEXTURE_2D, g_tex_panel);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, g_panel);
            }
            g_panel_uploads++;
        }
        const uint64_t t1 = now_us();
        glClear(GL_COLOR_BUFFER_BIT);
        quad(g_prog_rgba, g_tex_panel, 0, 0, kW, kH);
        if (have_frame && g_compose) {
            // the composition's rows: engine A's lines 0-191, B's 192-383 (GL's way up: row 0 at v = 0)
            // (the bottom screen first: the top one may lie over it)
            pthread_mutex_lock(&g_rects_mutex);
            const play::Rect rects[2] = {g_rects[0], g_rects[1]};
            const float opacity = g_top_opacity;
            const bool wide = g_wide_bottom && g_wide_frame;
            pthread_mutex_unlock(&g_rects_mutex);
            const int margin = g_composer.margin();
            const float across = float(g_composer.width()), down = float(g_composer.height());
            // each screen's part of the texture: left, right, top, bottom; and in texels, left, top, width, height
            float part[2][4], texels[2][4];
            for (int screen = 0; screen < 2; screen++) {
                const int e = screen == 0 ? g_top_engine : 1 - g_top_engine;
                const gpu2d::Composer::Area a = g_composer.area(e);
                const bool whole = screen == 1 && wide;
                float *p = part[screen], *t = texels[screen];
                t[0] = whole ? 0.0f : float(margin * a.scale), t[2] = whole ? float(a.w) : float(kDsW * a.scale);
                t[1] = float(a.y), t[3] = float(a.h);
                p[0] = t[0] / across, p[1] = (t[0] + t[2]) / across;
                p[2] = t[1] / down, p[3] = (t[1] + t[3]) / down;
                if (g_flip) p[2] = 1.0f - p[2], p[3] = 1.0f - p[3], t[1] = down - t[1] - t[3];
            }
            for (int screen = 1; screen >= 0; screen--) {
                const play::Rect r = rects[screen];
                if (screen == 0 && opacity <= 0) continue;  // (the map hidden)
                const float* p = part[screen];
                GLuint prog = g_prog_rgba;
                if (g_prog_scaled) {
                    prog = g_prog_scaled;
                    glUseProgram(prog);
                    const float* t = texels[screen];
                    glUniform4f(g_scaled_rows, t[0] + 0.5f, t[1] + 0.5f, t[0] + t[2] - 0.5f, t[1] + t[3] - 0.5f);
                    // (a picture finer than its place on the display: plain bilinear)
                    glUniform2f(g_scaled_by, std::max(float(r.w) / t[2], 1.0f), std::max(float(r.h) / t[3], 1.0f));
                    glUniform2f(g_scaled_size, across, down);
                    glUniform2f(g_scaled_over, screen == 0 ? opacity : 1.0f, 0.0f);
                    // what is under: from this rectangle's place in the texture to the display's, to the other's
                    const play::Rect& b = rects[1];
                    const float* q = part[1];
                    const float su = r.w / (p[1] - p[0]) / b.w * (q[1] - q[0]), sv = r.h / (p[3] - p[2]) / b.h * (q[3] - q[2]);
                    glUniform4f(g_scaled_under, q[0] + float(r.x - b.x) / b.w * (q[1] - q[0]) - p[0] * su,
                                q[2] + float(r.y - b.y) / b.h * (q[3] - q[2]) - p[2] * sv, su, sv);
                    glBindTexture(GL_TEXTURE_2D, g_composer.texture());
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                }
                quad(prog, g_composer.texture(), r.x, r.y, r.w, r.h, p[2], p[3], p[0], p[1]);
            }
            draw_marks();
            draw_strips();
        } else if (have_frame) {
            quad(g_prog_bgra, g_tex_top, kDsX, kDsTopY, kDsW, kDsH);
            quad(g_prog_bgra, g_tex_bottom, kDsX, kDsBottomY, kDsW, kDsH);
        }
        const uint64_t t2 = now_us();
        vglSwapBuffers(GL_FALSE);
        const uint64_t t3 = now_us();
        g_wait_us += t0 - tw;
        g_upload_us += t1 - t0;
        g_draw_us += t2 - t1;
        g_swap_us += t3 - t2;
        g_passes++;
        if (g_presents == 300) shader_cache::good();  // (some seconds of the game drawn)
    }
}

// The renderer's sink (gpu2d::set_sink), on the emulation thread: the slot it writes, then handed over as frame() does.
gpu2d::FrameData* sink_acquire(void*) { return g_up && g_composer_ok ? g_data[g_write] : nullptr; }
// (the one camera: a top screen's list, set aside)
gpu3d::Frame* sink_top3d(void*, int screen) {
    if (!g_one || !g_up || !g_composer_ok) return nullptr;
    if (!gpu3d::seam_on_screen(0, screen)) gx::seam_wrong();
    return &g_tops[g_top_write];
}
void sink_publish_top(void*) {
    g_top_write = g_top_middle.exchange(g_top_write | kFresh) & 3;
    g_one_tops++;
}
gpu3d::Frame* sink_frame3d(void*) { return &g_frames3d[g_write]; }
void sink_publish(void*) {
    // The one camera: the top screen's list set aside, the frame not shown (engine A's picture is on the top screen).
    if (g_one && g_gpu3d && g_data[g_write]->gpu3d && g_frames3d[g_write].half >= 0) {
        gpu3d::Frame& f = g_frames3d[g_write];
        if (!gpu3d::seam_on_screen(f.half, g_data[g_write]->lines.screen_swap[0] ? 0 : 1)) gx::seam_wrong();
        if (f.half == 0) {
            std::swap(f, g_tops[g_top_write]);  // (the slot keeps the vectors set aside before, to be written again)
            g_top_write = g_top_middle.exchange(g_top_write | kFresh) & 3;
            g_one_tops++;
            return;
        }
    }
    const int old = g_middle.exchange(g_write | kFresh);
    if (old & kFresh) g_dropped++;
    g_write = old & 3;
    g_frames++;
    sceKernelSignalSema(g_ready, 1);
}

}  // namespace

}  // namespace present

// vitaGL's own logo, turning from its start until a first picture: none (ours is on the display: ui_vita.cpp).
extern "C" void __wrap_invoke_splashscreen() {}

namespace present {

void set_compose(bool flip, int dumps, int every, std::string dump_prefix, bool in_place, bool gpu3d,
                 unsigned gpu3d_options, bool fast, bool wide) {
    g_extra = wide && fast && gpu3d ? gpu2d::kWideExtra : 0;
    g_fast = fast;
    g_in_place = in_place;
    g_gpu3d = gpu3d;
    g_r3d_options = gpu3d_options;
    g_compose = true;
    g_flip = flip;
    g_dumps_left = dumps;
    g_dump_every = every;
    g_dump_prefix = std::move(dump_prefix);
    for (auto& d : g_data) d = new gpu2d::FrameData();
    gpu2d::Sink sink;
    sink.acquire = &sink_acquire;
    sink.publish = &sink_publish;
    if (gpu3d) sink.frame3d = &sink_frame3d, sink.top3d = &sink_top3d, sink.publish_top = &sink_publish_top;
    gpu2d::set_sink(sink);
    gpu2d::set_gpu_3d(gpu3d);
}

void set_screens(const play::Rect& top, const play::Rect& bottom, float top_opacity, bool wide, int scale, bool one) {
    g_scale_wanted = scale;
    g_one = one;
    gpu2d::set_engine_b(!one);
    g_look_changed = true;
    sceKernelSignalSema(g_ready, 1);
    pthread_mutex_lock(&g_rects_mutex);
    g_rects[0] = top, g_rects[1] = bottom;
    g_top_opacity = top_opacity, g_wide_bottom = wide;
    pthread_mutex_unlock(&g_rects_mutex);
    g_scaled = true;
}

unsigned shown() { return g_presents; }
unsigned lost() { return g_lost; }

void set_strips(const Strip* strips, int count) {
    pthread_mutex_lock(&g_rects_mutex);
    g_strip_count = std::min(count, kMostStrips);
    std::copy(strips, strips + g_strip_count, g_strips);
    pthread_mutex_unlock(&g_rects_mutex);
    g_look_changed = true;
}

void set_marks(const play::Mark* marks, int count) {
    pthread_mutex_lock(&g_rects_mutex);
    g_mark_count = count < play::kMostMarks ? count : play::kMostMarks;
    for (int i = 0; i < g_mark_count; i++) g_marks[i] = marks[i];
    pthread_mutex_unlock(&g_rects_mutex);
    g_look_changed = true;
}

void set_gpu3d_tests(int profile, bool repeat, int check) {
    g_profile_every = profile;
    g_repeat = repeat;
    g_check_every = check;
}

bool start(const uint32_t* panel, std::atomic<bool>* panel_dirty) {
    g_panel = panel;
    g_panel_dirty = panel_dirty;
    g_ready = sceKernelCreateSema("present", 0, 0, 1, nullptr);
    const SceUID t = sceKernelCreateThread("present", &thread_main, 0x10000100, 256 * 1024, 0, 0, nullptr);
    if (g_ready < 0 || t < 0 || sceKernelStartThread(t, 0, nullptr) < 0) {
        std::fprintf(stderr, "present: cannot start the thread\n");
        return false;
    }
    // vitaGL's start (shaders compiled on the console) takes a moment: wait for the first sign of life or failure.
    // (With the composition, its shaders too: the emulation must not start meanwhile, as the console's compiler
    // takes the memory it needs from the same heap: run 20.1.)
    const int waits = g_compose ? 30000 : 1500;
    for (int i = 0; i < waits && !g_failed && !g_up; i++) sceKernelDelayThread(10 * 1000);
    if (!g_up) std::fprintf(stderr, "present: vitaGL did not come up\n");
    return g_up;
}

void frame(const uint32_t* top, const uint32_t* bottom) {
    if (!g_up) return;
    Slot& s = g_slots[g_write];
    std::memcpy(s.top, top, sizeof s.top);
    std::memcpy(s.bottom, bottom, sizeof s.bottom);
    const int old = g_middle.exchange(g_write | kFresh);
    if (old & kFresh) g_dropped++;  // (the present thread never took the frame before this one)
    g_write = old & 3;
    g_frames++;
    sceKernelSignalSema(g_ready, 1);  // (fails harmlessly when already signalled)
}

std::string report() {
    char buf[600];
    if (!g_up) return "display: vitaGL failed to start (see the log)\n";
    if (g_compose && !g_composer_ok)
        return "display: vitaGL; the 2D composition failed to start (see the log): no DS screens shown\n";
    const double n = g_passes ? double(g_passes) : 1.0;
    std::snprintf(buf, sizeof buf,
                  "display: vitaGL, own thread: %u frames handed over, %u shown, %u replaced before shown; "
                  "%u passes, %u panel uploads\n"
                  "display: per pass, ms: waiting for the GPU %.2f, upload %.2f, draw %.2f, swap %.2f (textures %s)\n",
                  unsigned(g_frames.load()), g_presents, unsigned(g_dropped.load()), g_passes, g_panel_uploads,
                  g_wait_us / n / 1000.0, g_upload_us / n / 1000.0, g_draw_us / n / 1000.0, g_swap_us / n / 1000.0,
                  g_direct ? "written in place" : "glTexSubImage2D");
    std::string r = buf;
    if (g_compose) {
        std::snprintf(buf, sizeof buf,
                      "display: the 2D composed on the GPU (gpu2d); per frame composed, ms: submitting %.2f "
                      "(the frame's data written in, the passes queued; the GPU's own time shows in the next wait)\n",
                      g_presents ? g_compose_us / double(g_presents) / 1000.0 : 0.0);
        r += buf;
    }
    if (g_one_merges || g_one_tops) {
        std::snprintf(buf, sizeof buf,
                      "display: the one camera: %llu top lists kept, %llu merged (%llu fitted well; the last: %d shared, %d "
                      "added, %.2f pixels off), %.2f ms a merge\n",
                      static_cast<unsigned long long>(g_one_tops), static_cast<unsigned long long>(g_one_merges),
                      static_cast<unsigned long long>(g_one_good), g_one_fit.shared, g_one_fit.added, g_one_fit.error,
                      g_one_merges ? g_one_us / double(g_one_merges) / 1000.0 : 0.0);
        r += buf;
    }
    if (g_compose) {
        const gpu2d::FastComposer::Stats& fs = g_composer.fast_stats();
        const double ff = fs.frames ? double(fs.frames) : 1.0;
        std::snprintf(buf, sizeof buf,
                      "display: %u frames the one shown again: nothing done; %u of the game's 3D pictures never shown\n"
                      "display: %llu frames composed the fast way, %llu the first; per fast frame: the CPU's layers "
                      "%.2f ms, %.0f rectangles (%.0f of them light) in %.0f draws; BGs drawn %llu times, sprites %llu\n",
                      g_repeats, unsigned(g_lost.load()), static_cast<unsigned long long>(fs.frames),
                      static_cast<unsigned long long>(g_composer.slow_frames()), fs.layers_us / ff / 1000.0,
                      fs.rectangles / ff, fs.light / ff, fs.draws / ff, static_cast<unsigned long long>(fs.bgs_drawn),
                      static_cast<unsigned long long>(fs.sprites_drawn));
        r += buf;
    }
    if (g_gpu3d && g_r3d_ok) {
        const gpu3d::Renderer::Stats& s3 = g_r3d.stats();
        const uint64_t drawn = s3.frames - s3.repeated;
        const double f3 = drawn ? double(drawn) : 1.0;
        std::snprintf(buf, sizeof buf,
                      "display: the 3D drawn on the GPU (gpu3d=2): %llu frames, %llu of them drawn; per one drawn: %.0f polygons in %.1f "
                      "draws, submitting %.2f ms; textures decoded %llu times, uploaded %llu\n",
                      static_cast<unsigned long long>(s3.frames), static_cast<unsigned long long>(drawn), s3.polygons / f3, s3.draws / f3,
                      g_r3d_us / f3 / 1000.0, static_cast<unsigned long long>(s3.decoded),
                      static_cast<unsigned long long>(s3.uploaded));
        r += buf;
        for (int i = 0; i < 3 && g_check_every > 0; i++) {
            const Check& c = g_checks[i];
            std::snprintf(buf, sizeof buf,
                          "check: 3D %s: %llu frames against a full draw; the 3D differed in %llu (%llu pixels), the "
                          "screens in %llu (%llu pixels)\n",
                          kCheckNames[i], static_cast<unsigned long long>(c.frames),
                          static_cast<unsigned long long>(c.bad_3d), static_cast<unsigned long long>(c.pixels_3d),
                          static_cast<unsigned long long>(c.bad_2d), static_cast<unsigned long long>(c.pixels_2d));
            r += buf;
        }
        for (int i = 0; i < 2; i++) {
            const ByScale& b = g_by_scale[i];
            if (!b.pictures) continue;
            const double p = b.drawn ? double(b.drawn) : 1.0;
            std::snprintf(buf, sizeof buf,
                          "display: the 3D at %dx: %llu pictures, then waiting for the GPU %.2f ms each; some timed to the GPU's end (glFinish), ms: 3D "
                          "set-up and textures %.2f, polygons %.2f, IDs %.2f, final %.2f (%llu drawn); 2D composition %.2f (%llu)\n",
                          i + 1, static_cast<unsigned long long>(b.pictures), b.wait_us / double(b.pictures) / 1000.0, b.textures_us / p / 1000.0,
                          b.polygons_us / p / 1000.0, b.ids_us / p / 1000.0, b.final_us / p / 1000.0,
                          static_cast<unsigned long long>(b.drawn), b.composed ? b.compose_us / double(b.composed) / 1000.0 : 0.0,
                          static_cast<unsigned long long>(b.composed));
            r += buf;
        }
    }
    return r;
}

}  // namespace present
