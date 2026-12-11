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
    l.bg_mosaic_w = u.BGMosaicSize[0];
    l.bg_mosaic_h = u.BGMosaicSize[1];
    l.obj_mosaic_w = u.OBJMosaicSize[0];
    l.obj_mosaic_h = u.OBJMosaicSize[1];
    l.bg_mosaic_y = u.BGMosaicY;
    l.obj_mosaic_y = u.OBJMosaicY;
    l.eva = u.EVA;
    l.evb = u.EVB;
    l.evy = u.EVY;
    l.blendcnt = u.BlendCnt;
    l.master_brightness = master_brightness;
}

// Hands every call to melonDS's software renderer, recording each line on the way.
class Renderer final : public melonDS::Renderer {
public:
    explicit Renderer(melonDS::NDS& nds) : melonDS::Renderer(nds.GPU), soft_(std::make_unique<melonDS::SoftRenderer>(nds)) {}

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
            f.recorded++;
            g_stats.lines++;
        }
        soft_->DrawScanline(line);
    }
    void DrawSprites(melonDS::u32 line) override { soft_->DrawSprites(line); }

    void Start3DRendering() override { soft_->Start3DRendering(); }
    void Finish3DRendering() override { soft_->Finish3DRendering(); }
    void Restart3DRendering() override { soft_->Restart3DRendering(); }

    void VBlank() override { soft_->VBlank(); }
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
            g_back ^= 1;
            g_have_last = true;
        }
        g_frames[g_back].recorded = 0;
        soft_->SwapBuffers();
    }

private:
    std::unique_ptr<melonDS::SoftRenderer> soft_;
};

}  // namespace

void set_mode(Mode mode) { g_mode = mode; }
Stats stats() { return g_stats; }
const FrameLines* last_frame() { return g_have_last ? &g_frames[g_back ^ 1] : nullptr; }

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
