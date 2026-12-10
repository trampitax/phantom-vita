// ph_bench's progress display on the Vita (src/bench/ui.hpp): one 960x544 framebuffer in CDRAM, drawn by the CPU
// with upstream's 8x8 public-domain font. Single-buffered: an update may tear, which is fine for a progress screen.
#include <psp2/display.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

#include <cstdio>
#include <cstring>

#include "font8x8_basic.h"
#include "ui.hpp"

namespace ui {

namespace {

constexpr int kW = 960, kH = 544, kPitch = 960;
uint32_t* fb = nullptr;

// Colours as the display reads them (A8B8G8R8: 0xAABBGGRR in memory order).
constexpr uint32_t kBg = 0xFF201810, kText = 0xFFE0E0E0, kDim = 0xFF909090, kAccent = 0xFF40C0F0, kBar = 0xFF305070;

// The DS screens on the left, the text on the right.
constexpr int kDsX = 40, kDsTopY = 64, kDsBottomY = 64 + 192 + 16;
constexpr int kTextX = 340;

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

void init() {
    const unsigned size = (kPitch * kH * 4 + 0x3FFFF) & ~0x3FFFFu;  // (CDRAM blocks: 256 KiB multiples)
    const SceUID block = sceKernelAllocMemBlock("ph_bench_fb", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, size, nullptr);
    if (block < 0) return;
    void* base = nullptr;
    if (sceKernelGetMemBlockBase(block, &base) < 0) return;
    fb = static_cast<uint32_t*>(base);
    fill(0, 0, kW, kH, kBg);
    text(40, 20, 3, kAccent, "PH bench");
    text(kDsX, kDsTopY - 14, 1, kDim, "top screen");
    text(kDsX, kDsBottomY - 14, 1, kDim, "bottom screen");
    fill(kDsX, kDsTopY, 256, 192, 0xFF000000);
    fill(kDsX, kDsBottomY, 256, 192, 0xFF000000);
    SceDisplayFrameBuf f{};
    f.size = sizeof f;
    f.base = fb;
    f.pitch = kPitch;
    f.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    f.width = kW;
    f.height = kH;
    sceDisplaySetFrameBuf(&f, SCE_DISPLAY_SETBUF_NEXTFRAME);
    keep_awake();
}

void status(const char* s) {
    line(0, 2, kText, s);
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
    keep_awake();
}

void screens(const uint32_t* top, const uint32_t* bottom) {
    blit(top, kDsTopY);
    blit(bottom, kDsBottomY);
}

void keep_awake() { sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT); }

}  // namespace ui
