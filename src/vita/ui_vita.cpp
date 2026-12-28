// ph_bench's progress display on the Vita (src/bench/ui.hpp): one 960x544 picture drawn by the CPU with upstream's
// 8x8 public-domain font. Either the display's framebuffer itself, in CDRAM (single-buffered: an update may tear,
// which is fine for a progress screen), or a picture in RAM that the vitaGL present thread uploads when it changes,
// the DS screens then going to the GPU as textures (present_gl.hpp).
#include <psp2/display.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "font8x8_basic.h"
#include "present_gl.hpp"
#include "pad.hpp"
#include "shader_cache.hpp"
#include "ui.hpp"

namespace ui {

namespace {

constexpr int kW = 960, kH = 544, kPitch = 960;
uint32_t* fb = nullptr;  // what the CPU draws into: the framebuffer, or the vitaGL panel
bool gpu = false;        // the DS screens go through vitaGL
std::atomic<bool> dirty{true};  // (vitaGL: the panel changed since the present thread last uploaded it)

// Colours as the display reads them (A8B8G8R8: 0xAABBGGRR in memory order).
constexpr uint32_t kBg = 0xFF201810, kText = 0xFFE0E0E0, kDim = 0xFF909090, kAccent = 0xFF40C0F0, kBar = 0xFF305070;

// The DS screens on the left, the text on the right.
constexpr int kDsX = 40, kDsTopY = 64, kDsBottomY = 64 + 192 + 16;
constexpr int kTextX = 340;
bool playing = false;
bool loading = false;           // the loading screen is up
int play_at = 0;                // the layout
play::MenuView menu;            // our own window, and the choices
char play_lines[4][40] = {};    // the text beside the screens

void fill(int x, int y, int w, int h, uint32_t c) {
    if (!fb) return;
    for (int j = y; j < y + h && j < kH; j++)
        for (int i = x; i < x + w && i < kW; i++) fb[j * kPitch + i] = c;
}

void text(int x, int y, int scale, uint32_t c, const char* s) {
    if (!fb) return;
    for (; *s; s++, x += 8 * scale) {
        const unsigned char ch = static_cast<unsigned char>(*s) & 0x7F;
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++) {
                const uint32_t px = (font8x8_basic[ch][row] >> col) & 1 ? c : kBg;
                for (int sy = 0; sy < scale; sy++)
                    for (int sx = 0; sx < scale; sx++) {
                        const int X = x + col * scale + sx, Y = y + row * scale + sy;
                        if (X < kW && Y < kH) fb[Y * kPitch + X] = px;
                    }
            }
    }
}

// One text line in its own band: cleared first, so a shorter line leaves nothing of the longer one.
void line(int row, int scale, uint32_t c, const char* s) {
    const int y = 64 + row * 28;
    fill(kTextX, y, kW - kTextX, 8 * scale, kBg);
    text(kTextX, y, scale, c, s);
}

void blit(const uint32_t* src, int y0) {
    if (!fb || !src) return;
    for (int y = 0; y < 192; y++) {
        uint32_t* d = fb + (y0 + y) * kPitch + kDsX;
        const uint32_t* s = src + y * 256;
        for (int x = 0; x < 256; x++) {
            const uint32_t p = s[x];  // 0xAARRGGBB -> 0xFFBBGGRR
            d[x] = 0xFF000000u | ((p & 0xFFu) << 16) | (p & 0xFF00u) | ((p >> 16) & 0xFFu);
        }
    }
}

}  // namespace

namespace {

bool init_framebuffer() {
    const unsigned size = (kPitch * kH * 4 + 0x3FFFF) & ~0x3FFFFu;  // (CDRAM blocks: 256 KiB multiples)
    const SceUID block = sceKernelAllocMemBlock("ph_bench_fb", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, size, nullptr);
    if (block < 0) return false;
    void* base = nullptr;
    if (sceKernelGetMemBlockBase(block, &base) < 0) return false;
    fb = static_cast<uint32_t*>(base);
    return true;
}

void show_framebuffer(uint32_t* fb = ui::fb) {
    SceDisplayFrameBuf f{};
    f.size = sizeof f;
    f.base = fb;
    f.pitch = kPitch;
    f.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    f.width = kW;
    f.height = kH;
    sceDisplaySetFrameBuf(&f, SCE_DISPLAY_SETBUF_NEXTFRAME);
}

}  // namespace

void init(bool want_gpu) {
    static uint32_t* panel = static_cast<uint32_t*>(std::malloc(size_t(kPitch) * kH * 4));
    fb = want_gpu ? panel : nullptr;
    if (!fb && !init_framebuffer()) return;
    fill(0, 0, kW, kH, kBg);
    text(40, 20, 3, kAccent, "PH bench");
    text(kDsX, kDsTopY - 14, 1, kDim, "top screen");
    text(kDsX, kDsBottomY - 14, 1, kDim, "bottom screen");
    fill(kDsX, kDsTopY, 256, 192, 0xFF000000);
    fill(kDsX, kDsBottomY, 256, 192, 0xFF000000);
    text(kTextX, 20, 2, kDim, want_gpu ? "display: vitaGL" : "display: framebuffer");
    if (want_gpu) {
        dirty = true;
        gpu = present::start(fb, &dirty);
        if (!gpu) {  // (the reason is in the log) back to the framebuffer, with the same picture
            if (init_framebuffer()) {
                std::memcpy(fb, panel, size_t(kPitch) * kH * 4);
                line(-1, 2, kAccent, "display: vitaGL FAILED, framebuffer");
            }
        }
    }
    if (!gpu) show_framebuffer();
    keep_awake();
}

// ---- the game played ----

namespace {

// ---- the loading screen, from the first moment: the name, a ring of dots that turns, what it does. On a framebuffer of its own
// until the present thread shows its first picture, and on the panel, which is what that shows. ----

uint32_t* early = nullptr;  // that framebuffer
SceUID loading_thread = -1;
std::atomic<bool> loading_stop{false};
bool loading_spanish = false;

void both(void (*draw)(int), int arg) {
    uint32_t* const panel = fb;
    for (uint32_t* to : {early, panel}) {
        fb = to;
        draw(arg);
    }
    fb = panel;
}

void centred(int y, int scale, uint32_t c, const char* s) { text((kW - int(std::strlen(s)) * 8 * scale) / 2, y, scale, c, s); }

void draw_loading(int) {
    fill(0, 0, kW, kH, kBg);
    centred(150, 5, kAccent, "Phantom Vita");
    centred(400, 2, kText, loading_spanish ? "Cargando..." : "Loading...");
}

void draw_first_time(int) {
    centred(440, 2, kDim, loading_spanish ? "Preparando la imagen: solo tarda asi la primera vez"
                                          : "Preparing the picture: only the first time takes this long");
}

void draw_ring(int step) {
    static constexpr int kX[8] = {0, 28, 40, 28, 0, -28, -40, -28}, kY[8] = {-40, -28, 0, 28, 40, 28, 0, -28};
    for (int i = 0; i < 8; i++) {
        const int age = (step - i) & 7;  // 0: the brightest
        const int part = 256 - age * 30;
        uint32_t c = 0xFF000000;
        for (int k = 0; k < 24; k += 8) {
            const int from = (kBg >> k) & 0xFF, to = (kAccent >> k) & 0xFF;
            c |= uint32_t(from + (to - from) * part / 256) << k;
        }
        for (int y = -8; y <= 8; y++) {
            int half = 0;
            while ((half + 1) * (half + 1) + y * y <= 72) half++;
            if (y * y <= 72) fill(kW / 2 + kX[i] - half, 300 + kY[i] + y, half * 2 + 1, 1, c);
        }
    }
}

int loading_main(SceSize, void*) {
    bool said = false;
    for (int step = 0; !loading_stop; step++) {
        if (!said && shader_cache::compiling()) said = true, both(draw_first_time, 0);
        both(draw_ring, step);
        dirty = true;
        keep_awake();
        sceKernelDelayThread(90 * 1000);
    }
    return 0;
}

void play_draw();

void loading_begin(bool spanish) {
    loading_spanish = spanish;
    uint32_t* const panel = fb;
    if (init_framebuffer()) early = fb;
    fb = panel;
    both(draw_loading, 0);
    both(draw_ring, 0);
    if (early) show_framebuffer(early);
    loading = true;
    loading_thread = sceKernelCreateThread("loading", &loading_main, 0x10000100 - 8, 64 * 1024, 0, 0, nullptr);
    if (loading_thread >= 0) sceKernelStartThread(loading_thread, 0, nullptr);
}

void loading_end() {
    loading_stop = true;
    if (loading_thread >= 0) sceKernelWaitThreadEnd(loading_thread, nullptr, nullptr);
    loading = false;
    fill(0, 0, kW, kH, kBg);
    play_draw();
}

void play_draw() {
    const play::Rect& r = play::kLayout[play_at].text;
    const bool wide = r.w > r.h;
    for (int i = 0; i < 4; i++)
        text(wide ? r.x + (i % 2) * 480 : r.x, r.y + (wide ? i / 2 : i) * 28, i == 0 ? 2 : 1, i == 0 ? kText : kDim, play_lines[i]);
    // (over the picture: no more of it than the words)
    present::Strip strips[present::kMostStrips];
    int n = 0;
    for (int i = 0; i < 4 && play::kLayout[play_at].over; i++)
        if (const int letters = int(std::strlen(play_lines[i])))
            strips[n++] = {{r.x - 4, r.y + i * 28 - 4, std::min(letters * (i == 0 ? 16 : 8) + 8, kW - r.x + 4), i == 0 ? 24 : 16}, 0.7f};
    play::draw_menu(fb, menu, play_at);
    if (menu.button) strips[n++] = {play::menu_button(play_at), 1};
    if (menu.open) strips[n++] = {play::kWindow, 1};
    present::set_strips(strips, n);
    if (!wide && !play::kLayout[play_at].over) {
        static const char* const kHelp[] = {"right stick", "  up     blow / shout", "  down   close the DS", "  right  other layout",
                                            "  left   mark as slow", "hold L: item, R uses", "start + select, 2 s:", "  leave"};
        for (int i = 0; i < 8; i++) text(r.x, r.y + 200 + i * 14, 1, kBar, kHelp[i]);
    }
    dirty = true;
}

void place_screens() {
    const play::Layout& l = play::kLayout[play_at];
    const bool one = play_at == play::kOneCamera;  // (the top screen in its picture)
    const float opacity = one ? 0 : !l.over ? 1 : menu.now.map ? float(menu.now.map_opacity) / 100 : 0;
    present::set_screens(l.top, l.bottom, opacity, l.over, menu.fine ? 2 : 1, one);
}

}  // namespace

void play_init(const play::Settings& s, bool spanish) {
    playing = true;
    play_at = s.layout, menu.now = s;
    fb = static_cast<uint32_t*>(std::malloc(size_t(kPitch) * kH * 4));
    if (!fb) return;
    uint32_t* const panel = fb;  // (the loading screen's thread draws through fb, on two pictures)
    loading_begin(spanish);
    place_screens();
    gpu = present::start(panel, &dirty);
    if (!gpu) {
        loading_end();
        if (init_framebuffer()) fill(0, 0, kW, kH, kBg), text(40, 40, 2, kAccent, "vitaGL did not start: see the log");
        show_framebuffer();
    }
    keep_awake();
}

void play_look(int layout, const play::MenuView& view) {
    play_at = layout, menu = view;
    if (!menu.now.fps) play_lines[0][0] = 0;
    if (!loading) fill(0, 0, kW, kH, kBg), play_draw();
    place_screens();
}

void play_marks(const play::Mark* marks, int count) { present::set_marks(marks, count); }

void play_text(int l, const char* s) {
    if (l < 0 || l >= 4 || std::strcmp(play_lines[l], s) == 0) return;
    if (loading) return void(std::snprintf(play_lines[l], sizeof play_lines[l], "%s", s));
    const play::Rect& r = play::kLayout[play_at].text;
    const bool wide = r.w > r.h;
    fill(wide ? r.x + (l % 2) * 480 : r.x, r.y + (wide ? l / 2 : l) * 28, wide ? 464 : r.w, 16, kBg);
    std::snprintf(play_lines[l], sizeof play_lines[l], "%s", s);
    play_draw();
}

std::string report() { return gpu ? present::report() : std::string("display: framebuffer, CPU blit\n"); }

void status(const char* s) {
    if (playing) {
        // (the phases of the start are the log's: the loading screen goes with the game's first refresh, or a failure)
        if (loading && *s && std::strncmp(s, "Failed", 6) && std::strncmp(s, "Stuck", 5)) return;
        if (loading) loading_end();
        return play_text(1, s);
    }
    line(0, 2, kText, s);
    dirty = true;
    keep_awake();
}

void progress(const Progress& p) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "frame %llu / %llu", (unsigned long long)p.frame, (unsigned long long)p.total);
    line(2, 2, kText, buf);
    const double frac = p.total ? double(p.frame) / double(p.total) : 0.0;
    const int bar_w = kW - kTextX - 40;
    fill(kTextX, 64 + 3 * 28, bar_w, 16, kBar);
    fill(kTextX, 64 + 3 * 28, int(bar_w * (frac > 1 ? 1 : frac)), 16, kAccent);
    std::snprintf(buf, sizeof buf, "emulation %.1f ms/frame (last %.1f)", p.mean_ms, p.last_ms);
    line(5, 2, kText, buf);
    std::snprintf(buf, sizeof buf, "%.1f frames/s, real DS: 59.8", p.mean_ms > 0 ? 1000.0 / p.mean_ms : 0.0);
    line(6, 2, kText, buf);
    const double left = p.frame ? p.elapsed_s / double(p.frame) * double(p.total - p.frame) : 0.0;
    std::snprintf(buf, sizeof buf, "elapsed %d s, about %d s left", int(p.elapsed_s), int(left));
    line(7, 2, kDim, buf);
    dirty = true;
    keep_awake();
}

void screens(const uint32_t* top, const uint32_t* bottom) {
    if (gpu) {
        if (top && bottom) present::frame(top, bottom);
        return;
    }
    blit(top, kDsTopY);
    blit(bottom, kDsBottomY);
}

void keep_awake() { sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT); }

}  // namespace ui
