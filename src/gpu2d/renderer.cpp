// Our melonDS renderer: records each scanline's 2D state (see renderer.hpp).
#include "renderer.hpp"

#include <cstring>
#include <memory>

#include "GPU.h"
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
uint32_t g_3d[192 * 256];  // Mode::Frames: the 3D lines of the frame being recorded
ObjLine g_obj[2][192];     // each line's sprite records, as last drawn (a frame's line 0 comes before it starts)
bool g_data_ready = false; // g_data[g_data_back] holds the frame being finished

// What changes at most once a frame, as melonDS's OpenGL renderer takes it: the VRAM banks mapped to each region,
// flattened (MakeVRAMFlat_*Coherent rebuilds what changed since the last call), then copied. Taken when VBlank starts:
// what the frame's lines were drawn with (a game changes them during VBlank, for the next frame).
void take(melonDS::GPU& gpu, FrameData& d) {
    auto abg = gpu.VRAMDirty_ABG.DeriveState(gpu.VRAMMap_ABG, gpu);
    gpu.MakeVRAMFlat_ABGCoherent(abg);
    auto bbg = gpu.VRAMDirty_BBG.DeriveState(gpu.VRAMMap_BBG, gpu);
    gpu.MakeVRAMFlat_BBGCoherent(bbg);
    auto aobj = gpu.VRAMDirty_AOBJ.DeriveState(gpu.VRAMMap_AOBJ, gpu);
    gpu.MakeVRAMFlat_AOBJCoherent(aobj);
    auto bobj = gpu.VRAMDirty_BOBJ.DeriveState(gpu.VRAMMap_BOBJ, gpu);
    gpu.MakeVRAMFlat_BOBJCoherent(bobj);
    auto abgx = gpu.VRAMDirty_ABGExtPal.DeriveState(gpu.VRAMMap_ABGExtPal, gpu);
    gpu.MakeVRAMFlat_ABGExtPalCoherent(abgx);
    auto bbgx = gpu.VRAMDirty_BBGExtPal.DeriveState(gpu.VRAMMap_BBGExtPal, gpu);
    gpu.MakeVRAMFlat_BBGExtPalCoherent(bbgx);
    auto aobjx = gpu.VRAMDirty_AOBJExtPal.DeriveState(&gpu.VRAMMap_AOBJExtPal, gpu);
    gpu.MakeVRAMFlat_AOBJExtPalCoherent(aobjx);
    auto bobjx = gpu.VRAMDirty_BOBJExtPal.DeriveState(&gpu.VRAMMap_BOBJExtPal, gpu);
    gpu.MakeVRAMFlat_BOBJExtPalCoherent(bobjx);
    std::memcpy(d.palette, gpu.Palette, sizeof d.palette);
    std::memcpy(d.oam, gpu.OAM, sizeof d.oam);
    std::memcpy(d.bg_a, gpu.VRAMFlat_ABG, sizeof d.bg_a);
    std::memcpy(d.bg_b, gpu.VRAMFlat_BBG, sizeof d.bg_b);
    std::memcpy(d.obj_a, gpu.VRAMFlat_AOBJ, sizeof d.obj_a);
    std::memcpy(d.obj_b, gpu.VRAMFlat_BOBJ, sizeof d.obj_b);
    std::memcpy(d.bg_ext_a, gpu.VRAMFlat_ABGExtPal, sizeof d.bg_ext_a);
    std::memcpy(d.bg_ext_b, gpu.VRAMFlat_BBGExtPal, sizeof d.bg_ext_b);
    std::memcpy(d.obj_ext_a, gpu.VRAMFlat_AOBJExtPal, sizeof d.obj_ext_a);
    std::memcpy(d.obj_ext_b, gpu.VRAMFlat_BOBJExtPal, sizeof d.obj_ext_b);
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
        soft_->DrawScanline(line);
        // The 3D line the software renderer has just composed with. Asking again is only safe with the 3D on this
        // thread (threaded, GetLine waits for the render thread to finish one more line): the bench sees to that.
        if (v < 192 && g_mode == Mode::Frames)
            std::memcpy(&g_3d[v * 256], soft_->rend3d().GetLine(int(v)), 256 * sizeof(uint32_t));
    }
    void DrawSprites(melonDS::u32 line) override {
        if (line < 192) {
            record_obj(g_obj[0][line], GPU.GPU2D_A);
            record_obj(g_obj[1][line], GPU.GPU2D_B);
        }
        soft_->DrawSprites(line);
    }

    void Start3DRendering() override { soft_->Start3DRendering(); }
    void Finish3DRendering() override { soft_->Finish3DRendering(); }
    void Restart3DRendering() override { soft_->Restart3DRendering(); }

    // The start of VBlank (VCOUNT 192): the frame's lines are drawn; Mode::Frames takes what they were drawn with.
    void VBlank() override {
        g_data_ready = false;
        if (g_mode == Mode::Frames && g_frames[g_back].recorded >= 192) {
            FrameData& d = g_data[g_data_back];
            d.lines = g_frames[g_back];
            std::memcpy(d.lines.obj_a, g_obj[0], sizeof d.lines.obj_a);
            std::memcpy(d.lines.obj_b, g_obj[1], sizeof d.lines.obj_b);
            take(GPU, d);
            std::memcpy(d.out3d, g_3d, sizeof d.out3d);
            g_data_ready = true;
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
    std::unique_ptr<Soft> soft_;
};

}  // namespace

void set_mode(Mode mode) { g_mode = mode; }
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
