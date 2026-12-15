// Our melonDS renderer: records each scanline's 2D state (see renderer.hpp).
#include "renderer.hpp"

#include <cstring>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>

#include "GPU.h"
#include "GPU3D_Soft.h"
#include "GPU_Soft.h"
#include "NDS.h"

namespace gpu2d {

namespace {

Mode g_mode = Mode::Off;
Stats g_stats;
FrameLines g_frames[2];
int g_back = 0;           // the frame being recorded
bool g_have_last = false;
FrameData g_data[2];      // Mode::Frames
int g_data_back = 0;
bool g_have_data = false;
Sink g_sink;               // Mode::Gpu: where each frame's data goes
ObjLine g_obj[2][192];     // each line's sprite records, as last drawn (a frame's line 0 comes before it starts)
bool g_data_ready = false; // g_data[g_data_back] holds the frame being finished

// What changes at most once a frame, as melonDS's OpenGL renderer takes it: the VRAM banks mapped to each region,
// flattened (MakeVRAMFlat_*Coherent rebuilds what changed since the last call), then copied. Taken when VBlank starts:
// what the frame's lines were drawn with (a game changes them during VBlank, for the next frame).
// The flattened VRAM regions a FrameData holds, each copied into it only when it changed since that FrameData last
// had it: the sink hands out a few FrameData in turn (present_gl.cpp: three), so each remembers the version of each
// region it holds. (Copying all of them every frame, 1.1 MiB, cost the emulation thread a few ms.)
enum Region { kBgA, kBgB, kObjA, kObjB, kBgExtA, kBgExtB, kObjExtA, kObjExtB, kRegions };
uint32_t g_region_version[kRegions] = {1, 1, 1, 1, 1, 1, 1, 1};
struct Held {
    const FrameData* d = nullptr;
    uint32_t version[kRegions] = {};
};
Held g_held[4];
int g_held_next = 0;

Held& held(const FrameData& d) {
    for (Held& h : g_held)
        if (h.d == &d) return h;
    Held& h = g_held[g_held_next++ % 4];
    h = Held{};
    h.d = &d;
    return h;
}

void take(melonDS::GPU& gpu, FrameData& d) {
    bool changed[kRegions];
    auto abg = gpu.VRAMDirty_ABG.DeriveState(gpu.VRAMMap_ABG, gpu);
    changed[kBgA] = gpu.MakeVRAMFlat_ABGCoherent(abg);
    auto bbg = gpu.VRAMDirty_BBG.DeriveState(gpu.VRAMMap_BBG, gpu);
    changed[kBgB] = gpu.MakeVRAMFlat_BBGCoherent(bbg);
    auto aobj = gpu.VRAMDirty_AOBJ.DeriveState(gpu.VRAMMap_AOBJ, gpu);
    changed[kObjA] = gpu.MakeVRAMFlat_AOBJCoherent(aobj);
    auto bobj = gpu.VRAMDirty_BOBJ.DeriveState(gpu.VRAMMap_BOBJ, gpu);
    changed[kObjB] = gpu.MakeVRAMFlat_BOBJCoherent(bobj);
    auto abgx = gpu.VRAMDirty_ABGExtPal.DeriveState(gpu.VRAMMap_ABGExtPal, gpu);
    changed[kBgExtA] = gpu.MakeVRAMFlat_ABGExtPalCoherent(abgx);
    auto bbgx = gpu.VRAMDirty_BBGExtPal.DeriveState(gpu.VRAMMap_BBGExtPal, gpu);
    changed[kBgExtB] = gpu.MakeVRAMFlat_BBGExtPalCoherent(bbgx);
    auto aobjx = gpu.VRAMDirty_AOBJExtPal.DeriveState(&gpu.VRAMMap_AOBJExtPal, gpu);
    changed[kObjExtA] = gpu.MakeVRAMFlat_AOBJExtPalCoherent(aobjx);
    auto bobjx = gpu.VRAMDirty_BOBJExtPal.DeriveState(&gpu.VRAMMap_BOBJExtPal, gpu);
    changed[kObjExtB] = gpu.MakeVRAMFlat_BOBJExtPalCoherent(bobjx);
    std::memcpy(d.palette, gpu.Palette, sizeof d.palette);
    std::memcpy(d.oam, gpu.OAM, sizeof d.oam);

    struct Copy {
        void* dst;
        const void* src;
        size_t size;
    };
    const Copy copies[kRegions] = {
        {d.bg_a, gpu.VRAMFlat_ABG, sizeof d.bg_a},
        {d.bg_b, gpu.VRAMFlat_BBG, sizeof d.bg_b},
        {d.obj_a, gpu.VRAMFlat_AOBJ, sizeof d.obj_a},
        {d.obj_b, gpu.VRAMFlat_BOBJ, sizeof d.obj_b},
        {d.bg_ext_a, gpu.VRAMFlat_ABGExtPal, sizeof d.bg_ext_a},
        {d.bg_ext_b, gpu.VRAMFlat_BBGExtPal, sizeof d.bg_ext_b},
        {d.obj_ext_a, gpu.VRAMFlat_AOBJExtPal, sizeof d.obj_ext_a},
        {d.obj_ext_b, gpu.VRAMFlat_BOBJExtPal, sizeof d.obj_ext_b},
    };
    // (only ours reads the dirty state in Mode::Gpu; with melonDS's software 2D drawing too, it takes it first)
    const bool always = g_mode != Mode::Gpu;
    Held& h = held(d);
    for (int r = 0; r < kRegions; r++) {
        if (changed[r] || always) g_region_version[r]++;
        if (h.version[r] == g_region_version[r]) continue;
        std::memcpy(copies[r].dst, copies[r].src, copies[r].size);
        h.version[r] = g_region_version[r];
        g_stats.region_copies++;
    }
}

void record(EngineLine& l, const melonDS::GPU2D& u, uint16_t master_brightness) {
    l.dispcnt = u.DispCnt;
    for (int i = 0; i < 4; i++) {
        l.bgcnt[i] = u.BGCnt[i];
        l.bg_x[i] = u.BGXPos[i];
        l.bg_y[i] = u.BGYPos[i];
    }
    for (int i = 0; i < 2; i++) {
        l.aff_x[i] = u.BGXRefInternal[i];
        l.aff_y[i] = u.BGYRefInternal[i];
        l.pa[i] = u.BGRotA[i];
        l.pb[i] = u.BGRotB[i];
        l.pc[i] = u.BGRotC[i];
        l.pd[i] = u.BGRotD[i];
    }
    std::memcpy(l.win0, u.Win0Coords, 4);
    std::memcpy(l.win1, u.Win1Coords, 4);
    std::memcpy(l.wincnt, u.WinCnt, 4);
    l.win0_active = u.Win0Active;
    l.win1_active = u.Win1Active;
    l.layer_enable = u.LayerEnable;
    l.obj_enable = u.OBJEnable;
    l.forced_blank = u.ForcedBlank;
    l.powered = u.Enabled;
    l.bg_mosaic_w = u.BGMosaicSize[0];
    l.bg_mosaic_h = u.BGMosaicSize[1];
    l.obj_mosaic_w = u.OBJMosaicSize[0];
    l.obj_mosaic_h = u.OBJMosaicSize[1];
    l.bg_mosaic_y = u.BGMosaicY;
    l.obj_mosaic_y = u.OBJMosaicY;
    l.bg_mosaic_line = u.BGMosaicLine;
    l.eva = u.EVA;
    l.evb = u.EVB;
    l.evy = u.EVY;
    l.blendcnt = u.BlendCnt;
    l.master_brightness = master_brightness;
}

// melonDS's software renderer, with its 3D renderer within reach (a protected member of melonDS::Renderer).
// Two private members of melonDS's software 3D renderer, read without changing upstream: an explicit instantiation
// may name a private member, and hands its pointer out through the friend function it defines.
template <typename Tag, typename Tag::type M>
struct Expose {
    friend typename Tag::type member(Tag) { return M; }
};
// (its layout, private too, as GPU3D_Soft.h has it: rows of 258 pixels, 194 rows, twice; line 0 one row and one
// pixel in)
constexpr int k3dScanlineWidth = 258, k3dNumScanlines = 194, k3dFirstPixelOffset = k3dScanlineWidth + 1;
struct ColorBufferTag {
    using type = melonDS::u32 (melonDS::SoftRenderer3D::*)[k3dScanlineWidth * k3dNumScanlines * 2];
    friend type member(ColorBufferTag);
};
struct RenderingTag {
    using type = std::atomic_bool melonDS::SoftRenderer3D::*;
    friend type member(RenderingTag);
};
template struct Expose<ColorBufferTag, &melonDS::SoftRenderer3D::ColorBuffer>;
template struct Expose<RenderingTag, &melonDS::SoftRenderer3D::RenderThreadRendering>;

uint64_t us_since(std::chrono::steady_clock::time_point t0) {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
}

class Soft : public melonDS::SoftRenderer {
public:
    using melonDS::SoftRenderer::SoftRenderer;
    melonDS::Renderer3D& rend3d() { return *Rend3D; }
};

void record_obj(ObjLine& o, const melonDS::GPU2D& u) {
    o.dispcnt = u.DispCnt;
    o.mosaic_line = u.OBJMosaicLine;
    o.enable = u.OBJEnable;
    o.powered = u.Enabled;
}

// Hands every call to melonDS's software renderer, recording each line on the way.
class Renderer final : public melonDS::Renderer {
public:
    explicit Renderer(melonDS::NDS& nds) : melonDS::Renderer(nds.GPU), soft_(std::make_unique<Soft>(nds)) {}

    bool Init() override { return soft_->Init(); }
    void Reset() override { soft_->Reset(); }
    void Stop() override { soft_->Stop(); }
    void PreSavestate() override { soft_->PreSavestate(); }
    void PostSavestate() override { soft_->PostSavestate(); }
    void SetRenderSettings(melonDS::RendererSettings& s) override { soft_->SetRenderSettings(s); }

    void DrawScanline(melonDS::u32 line) override {
        // (as the software renderer: the line drawn is VCOUNT's, which a game may have written)
        const melonDS::u32 v = GPU.VCount;
        if (v < 192) {
            FrameLines& f = g_frames[g_back];
            record(f.a[v], GPU.GPU2D_A, GPU.MasterBrightnessA);
            record(f.b[v], GPU.GPU2D_B, GPU.MasterBrightnessB);
            f.screen_swap[v] = GPU.ScreenSwap;
            f.screens_on[v] = GPU.ScreensEnabled;
            f.recorded++;
            g_stats.lines++;
        }
        if (g_mode != Mode::Gpu) soft_->DrawScanline(line);
    }
    void DrawSprites(melonDS::u32 line) override {
        if (line < 192) {
            record_obj(g_obj[0][line], GPU.GPU2D_A);
            record_obj(g_obj[1][line], GPU.GPU2D_B);
        }
        if (g_mode != Mode::Gpu) soft_->DrawSprites(line);
    }

    void Start3DRendering() override { soft_->Start3DRendering(); }
    void Finish3DRendering() override {
        const auto t0 = std::chrono::steady_clock::now();
        soft_->Finish3DRendering();
        g_stats.wait_finish_us += us_since(t0);
    }
    void Restart3DRendering() override { soft_->Restart3DRendering(); }

    // The start of VBlank (VCOUNT 192): the frame's lines are drawn; Mode::Frames and Mode::Gpu take what they were
    // drawn with.
    void VBlank() override {
        g_data_ready = false;
        const bool whole = g_frames[g_back].recorded >= 192;
        if (g_mode == Mode::Frames && whole) {
            fill(g_data[g_data_back]);
            g_data_ready = true;
        } else if (g_mode == Mode::Gpu) {
            if (whole) {
                if (FrameData* d = g_sink.acquire ? g_sink.acquire(g_sink.user) : nullptr) {
                    fill(*d);
                    d->frame = g_stats.frames + 1;
                    g_sink.publish(g_sink.user);
                }
            } else {
                read_3d(nullptr);  // (the 3D renderer's lines are taken every frame: see read_3d)
            }
        }
        soft_->VBlank();
    }
    void VBlankEnd() override { soft_->VBlankEnd(); }

    void AllocCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len) override { soft_->AllocCapture(bank, start, len); }
    void SyncVRAMCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len, bool complete) override {
        soft_->SyncVRAMCapture(bank, start, len, complete);
    }

    bool GetFramebuffers(void** top, void** bottom) override { return soft_->GetFramebuffers(top, bottom); }

    // The end of a frame (GPU::FinishFrame): its records become the last frame's.
    void SwapBuffers() override {
        g_stats.frames++;
        if (g_frames[g_back].recorded >= 192) {
            g_stats.whole_frames++;
            if (g_data_ready) {
                g_data[g_data_back].frame = g_stats.frames;
                g_data_back ^= 1;
                g_have_data = true;
            }
            g_back ^= 1;
            g_have_last = true;
        }
        g_data_ready = false;
        g_frames[g_back].recorded = 0;
        soft_->SwapBuffers();
    }

private:
    void fill(FrameData& d) {
        d.lines = g_frames[g_back];
        std::memcpy(d.lines.obj_a, g_obj[0], sizeof d.lines.obj_a);
        std::memcpy(d.lines.obj_b, g_obj[1], sizeof d.lines.obj_b);
        const auto t0 = std::chrono::steady_clock::now();
        take(GPU, d);
        read_3d(d.out3d);
        g_stats.fill_us += us_since(t0);
    }

    // The 3D picture the frame's lines were drawn with, whole. By VBlank melonDS has finished it
    // (Finish3DRendering comes just before), and the next starts at VCOUNT 215. Through GetLine, as the software
    // renderer reads it, line by line: that applies the 3D X scroll and a frame left unfinished (AbortFrame: no 3D),
    // and with the threaded renderer takes exactly the frame's 192 "line done" signals. With melonDS's software 2D
    // drawing too (Mode::Record, Mode::Frames), the bench runs the 3D on this thread, where GetLine waits for nothing.
    //
    // With the 3D on its own thread (Mode::Gpu on the Vita) not through GetLine, but straight from the colour buffer
    // once that thread is idle. melonDS's waits count signals: FinishRendering (VCOUNT 192) does not wait on a frame
    // with AbortFrame set, so that frame's "done" stays posted, and on the next frame it returns at once while the
    // thread is still drawing; the 192 "line done" counts drift the same way. GetLine then hands over lines not drawn
    // yet: the clear colour, the blue rectangle that flashed on the bottom screen (runs 17, 17.2, 20.2-23; gone with
    // threaded=0, run 19). So: wait for the thread's own "rendering" flag, then reset its counts (SetupRenderThread,
    // which with the thread idle only resets them; the next frame starts at VCOUNT 215).
    void read_3d(uint32_t* out) {
        if (g_mode == Mode::Record || g_mode == Mode::Off) return;
        melonDS::Renderer3D& r = soft_->rend3d();
        auto* soft3d = dynamic_cast<melonDS::SoftRenderer3D*>(&r);
        if (g_mode == Mode::Gpu && soft3d && soft3d->IsThreaded()) {
            const std::atomic_bool& rendering = soft3d->*member(RenderingTag{});
            const auto t0 = std::chrono::steady_clock::now();
            while (rendering.load()) std::this_thread::yield();
            g_stats.wait_idle_us += us_since(t0);
            soft3d->SetupRenderThread();
            if (!out) return;
            const melonDS::GPU3D& g3d = GPU.GPU3D;
            if (g3d.AbortFrame) {
                std::memset(out, 0, 192 * 256 * sizeof(uint32_t));
                return;
            }
            const melonDS::u32* buf = soft3d->*member(ColorBufferTag{});
            const int xpos = g3d.GetRenderXPos();
            for (int v = 0; v < 192; v++) {
                const melonDS::u32* raw = buf + v * k3dScanlineWidth + k3dFirstPixelOffset;
                uint32_t* dst = out + v * 256;
                // GetLine's X scroll: xpos 0-255 moves the line left, 256-511 right (whole rows: run 24 spent
                // ~3 ms a frame here pixel by pixel)
                if (xpos == 0) {
                    std::memcpy(dst, raw, 256 * sizeof(uint32_t));
                } else if (xpos & 0x100) {
                    const int gap = 512 - xpos;
                    std::memset(dst, 0, gap * sizeof(uint32_t));
                    std::memcpy(dst + gap, raw, (256 - gap) * sizeof(uint32_t));
                } else {
                    std::memcpy(dst, raw + xpos, (256 - xpos) * sizeof(uint32_t));
                    std::memset(dst + (256 - xpos), 0, xpos * sizeof(uint32_t));
                }
            }
            return;
        }
        for (int v = 0; v < 192; v++) {
            const melonDS::u32* src = r.GetLine(v);
            if (out) std::memcpy(out + v * 256, src, 256 * sizeof(uint32_t));
        }
    }

    std::unique_ptr<Soft> soft_;
};

}  // namespace

void set_mode(Mode mode) { g_mode = mode; }
void set_sink(const Sink& sink) { g_sink = sink; }
Stats stats() { return g_stats; }
const FrameLines* last_frame() { return g_have_last ? &g_frames[g_back ^ 1] : nullptr; }
const FrameData* last_data() { return g_have_data ? &g_data[g_data_back ^ 1] : nullptr; }

}  // namespace gpu2d

// GPU::SetRenderer, as the runtime calls it (linked with -Wl,--wrap): ours in place of melonDS's software renderer.
using RendererPtr = std::unique_ptr<melonDS::Renderer>;
extern "C" void __real__ZN7melonDS3GPU11SetRendererEOSt10unique_ptrINS_8RendererESt14default_deleteIS2_EE(
    melonDS::GPU* gpu, RendererPtr* renderer);

extern "C" void __wrap__ZN7melonDS3GPU11SetRendererEOSt10unique_ptrINS_8RendererESt14default_deleteIS2_EE(
    melonDS::GPU* gpu, RendererPtr* renderer) {
    if (gpu2d::g_mode != gpu2d::Mode::Off && *renderer && dynamic_cast<melonDS::SoftRenderer*>(renderer->get()))
        *renderer = std::make_unique<gpu2d::Renderer>(gpu->NDS);
    __real__ZN7melonDS3GPU11SetRendererEOSt10unique_ptrINS_8RendererESt14default_deleteIS2_EE(gpu, renderer);
}
