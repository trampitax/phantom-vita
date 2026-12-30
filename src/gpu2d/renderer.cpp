// Our melonDS renderer: records each scanline's 2D state (see renderer.hpp).
#include "renderer.hpp"
#include "../play/profile.hpp"

#include <cstring>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

#include "GPU.h"
#include "gx.hpp"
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
bool g_record_3d = false;
bool g_gpu_3d = false;     // Mode::Gpu: the 3D drawn on the GPU (set_gpu_3d)
uint32_t g_tex_version = 1, g_pal_version = 1;  // set_gpu_3d: the flattened texture VRAM's contents, each change
gpu3d::Frame g_3d_recorded;  // the frame melonDS's 3D renderer is drawing (or drew last)
gpu3d::Frame g_3d[2];        // Mode::Frames: the one each g_data's out3d came from
int g_data_back = 0;
bool g_have_data = false;
Sink g_sink;               // Mode::Gpu: where each frame's data goes
ObjLine g_obj[2][192];     // each line's sprite records, as last drawn (a frame's line 0 comes before it starts)
bool g_data_ready = false; // g_data[g_data_back] holds the frame being finished

// FrameData::captured, shows_capture: looked at as each frame's lines end.
struct Capture {
    uint32_t now = 0, shown = 0;
    int bank = -1;  // where the last frame's went
    int in_a_row = 0, holds = 0;  // two_screens
    void look(const melonDS::GPU& gpu) {
        // (bank C as engine B's BGs, or D as its sprites: BG 3 and the sprites, and no other layer)
        shown = bank >= 2 && (gpu.VRAMCNT[bank] & 0x87) == 0x84 && !(gpu.GPU2D_B.DispCnt & 0x0700) &&
                (gpu.GPU2D_B.DispCnt & 0x1800);
        // (256x192, and source A alone, engine A's layers with the 3D)
        const uint32_t cnt = gpu.CaptureCnt;
        now = gpu.CaptureEnable && ((cnt >> 20) & 3) == 3 && ((cnt >> 29) & 3) == 0 && !(cnt & (1u << 24));
        bank = now ? int((cnt >> 16) & 3) : -1;
        in_a_row = now ? in_a_row + 1 : 0;
        holds = in_a_row >= 3 ? 30 : holds ? holds - 1 : 0;
    }
} g_capture;

// set_wide_pictures, wide_layout
struct WideNow {
    bool pictures = false, layout = false, message = false;
    bool now = false, flat = false;
    HudMoves moves;
    Hud hud;
    void look(const melonDS::GPU& gpu, const uint8_t* oam, bool a_on_top) {
        // (with BG 0 the 3D, and shown)
        const uint32_t cnt = gpu.GPU2D_A.DispCnt;
        now = pictures && layout && !a_on_top && gx::wide_list() && (cnt & 0x108) == 0x108 && ((cnt >> 16) & 3) == 1;
        // (a layer besides the 3D: a message, the pause's buttons, at their places in the middle)
        flat = message || (cnt & 0xE00);
        if (now) hud = moves.step(oam, flat), flat |= hud.sheet;
    }
} g_wide;
bool g_paused = false;
uint8_t g_bottom_oam[1024];

// What changes at most once a frame, as melonDS's OpenGL renderer takes it: the VRAM banks mapped to each region,
// flattened (MakeVRAMFlat_*Coherent rebuilds what changed since the last call), then copied. Taken when VBlank starts:
// what the frame's lines were drawn with (a game changes them during VBlank, for the next frame).
// The flattened VRAM regions a FrameData holds, each copied into it only when it changed since that FrameData last
// had it: the sink hands out a few FrameData in turn (present_gl.cpp: three), so each remembers the version of each
// region it holds. (Copying all of them every frame, 1.1 MiB, cost the emulation thread a few ms.)
uint32_t g_region_version[kRegions] = {1, 1, 1, 1, 1, 1, 1, 1};
bool g_engine_b = true;  // set_engine_b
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
    // (only ours reads the dirty state in Mode::Gpu; with melonDS's software 2D drawing too, it takes it first)
    const bool always = g_mode != Mode::Gpu;
    // Engine B's, while nothing composes it (set_engine_b), or while it shows nothing but the picture captured the frame
    // before, for a few frames now (the composer shows its own copy of that one, Composer::captures; the game rewrites it
    // every frame, in a bank swapped each time): not flattened, nor copied. Once wanted again, flattened whole (its
    // tracking reset: its banks' dirty marks may have been cleared by others meanwhile), its version a new one.
    static bool b_was_unseen = false;
    const bool b_unseen = !always && (!g_engine_b || (g_capture.shown && g_capture.in_a_row >= 3));
    if (!b_unseen && b_was_unseen) {
        gpu.VRAMDirty_BBG.Reset(), gpu.VRAMDirty_BOBJ.Reset();
        gpu.VRAMDirty_BBGExtPal.Reset(), gpu.VRAMDirty_BOBJExtPal.Reset();
    }
    b_was_unseen = b_unseen;
    bool changed[kRegions] = {};
    auto abg = gpu.VRAMDirty_ABG.DeriveState(gpu.VRAMMap_ABG, gpu);
    changed[kBgA] = gpu.MakeVRAMFlat_ABGCoherent(abg);
    auto aobj = gpu.VRAMDirty_AOBJ.DeriveState(gpu.VRAMMap_AOBJ, gpu);
    changed[kObjA] = gpu.MakeVRAMFlat_AOBJCoherent(aobj);
    auto abgx = gpu.VRAMDirty_ABGExtPal.DeriveState(gpu.VRAMMap_ABGExtPal, gpu);
    changed[kBgExtA] = gpu.MakeVRAMFlat_ABGExtPalCoherent(abgx);
    auto aobjx = gpu.VRAMDirty_AOBJExtPal.DeriveState(&gpu.VRAMMap_AOBJExtPal, gpu);
    changed[kObjExtA] = gpu.MakeVRAMFlat_AOBJExtPalCoherent(aobjx);
    if (!b_unseen) {
        auto bbg = gpu.VRAMDirty_BBG.DeriveState(gpu.VRAMMap_BBG, gpu);
        changed[kBgB] = gpu.MakeVRAMFlat_BBGCoherent(bbg);
        auto bobj = gpu.VRAMDirty_BOBJ.DeriveState(gpu.VRAMMap_BOBJ, gpu);
        changed[kObjB] = gpu.MakeVRAMFlat_BOBJCoherent(bobj);
        auto bbgx = gpu.VRAMDirty_BBGExtPal.DeriveState(gpu.VRAMMap_BBGExtPal, gpu);
        changed[kBgExtB] = gpu.MakeVRAMFlat_BBGExtPalCoherent(bbgx);
        auto bobjx = gpu.VRAMDirty_BOBJExtPal.DeriveState(&gpu.VRAMMap_BOBJExtPal, gpu);
        changed[kObjExtB] = gpu.MakeVRAMFlat_BOBJExtPalCoherent(bobjx);
    }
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
    // (with melonDS's software 2D drawing too, a region counts as changed when its contents are not those last seen:
    // FrameData::version's promise)
    static std::vector<uint8_t> seen[kRegions];
    Held& h = held(d);
    for (int r = 0; r < kRegions; r++) {
        if (always) {
            const auto* src = static_cast<const uint8_t*>(copies[r].src);
            changed[r] = seen[r].size() != copies[r].size || std::memcmp(seen[r].data(), src, copies[r].size) != 0;
            if (changed[r]) seen[r].assign(src, src + copies[r].size);
        }
        if (changed[r]) g_region_version[r]++;
        d.version[r] = g_region_version[r];
        if (h.version[r] == g_region_version[r]) continue;
        // (engine B's while unseen: copied when it is wanted again, its version still not this frame's)
        if (!always && !g_engine_b && (r == kBgB || r == kObjB || r == kBgExtB || r == kObjExtB)) continue;
        std::memcpy(copies[r].dst, copies[r].src, copies[r].size);
        h.version[r] = g_region_version[r];
        g_stats.region_copies++;
    }
}

// The 3D frame melonDS's renderer is handed (Start3DRendering), as frame3d.hpp keeps it.
void record_3d(const melonDS::GPU3D& g, gpu3d::Frame& f) {
    f.dispcnt = g.RenderDispCnt;
    f.alpha_ref = g.RenderAlphaRef;
    f.clear_attr1 = g.RenderClearAttr1;
    f.clear_attr2 = g.RenderClearAttr2;
    std::memcpy(f.toon, g.RenderToonTable, sizeof f.toon);
    std::memcpy(f.edge, g.RenderEdgeTable, sizeof f.edge);
    f.fog_color = g.RenderFogColor;
    f.fog_offset = g.RenderFogOffset;
    f.fog_shift = g.RenderFogShift;
    std::memcpy(f.fog_density, g.RenderFogDensityTable, sizeof f.fog_density);
    f.half = int8_t(gx::seam_list());
    f.polys.clear();
    f.verts.clear();
    for (melonDS::u32 i = 0; i < g.RenderNumPolygons; i++) {
        const melonDS::Polygon* p = g.RenderPolygonRAM[i];
        gpu3d::Polygon q;
        q.attr = p->Attr;
        q.texparam = p->TexParam;
        q.texpal = p->TexPalette;
        q.first = uint32_t(f.verts.size());
        q.count = p->NumVertices;
        q.wbuffer = p->WBuffer;
        q.translucent = p->Translucent;
        q.shadow_mask = p->IsShadowMask;
        q.shadow = p->IsShadow;
        q.facing = p->FacingView;
        q.line = p->Type == 1;
        q.degenerate = p->Degenerate;
        for (melonDS::u32 j = 0; j < p->NumVertices; j++) {
            const melonDS::Vertex* v = p->Vertices[j];
            // (made by melonDS's own code, which keeps something else there: the middle of the pixel)
            const auto part = [v](int c) {
                const int32_t d = v->HiresPosition[c] - v->FinalPosition[c] * 256;
                return uint8_t(d >= 0 && d < 256 ? d : 128);
            };
            f.verts.push_back({v->FinalPosition[0], v->FinalPosition[1], uint32_t(p->FinalZ[j]), uint32_t(p->FinalW[j]),
                               v->FinalColor[0], v->FinalColor[1], v->FinalColor[2], v->TexCoords[0],
                               v->TexCoords[1], part(0), part(1),
                               {v->Position[0], v->Position[1], v->Position[2], v->Position[3]}});
        }
        f.polys.push_back(q);
    }
    f.recorded++;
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
        const profile::Phase phase("the 2D's lines recorded (each line's registers)");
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

    void Start3DRendering() override {
        if (gpu_3d()) {
            // as SoftRenderer3D::RenderFrame: the flattened texture VRAM brought up to date (it stays so until the
            // next frame: nothing else flattens it), then the frame recorded
            auto tex = GPU.VRAMDirty_Texture.DeriveState(GPU.VRAMMap_Texture, GPU);
            auto pal = GPU.VRAMDirty_TexPal.DeriveState(GPU.VRAMMap_TexPal, GPU);
            if (GPU.MakeVRAMFlat_TextureCoherent(tex)) g_tex_version++;
            if (GPU.MakeVRAMFlat_TexPalCoherent(pal)) g_pal_version++;
            g_stats.frames_3d++;
            // The game makes a new 3D picture every second or third frame: between them it is the same one (as far as
            // melonDS knows, and where that could be out of date, the 3D switched off, the counts differ).
            const melonDS::GPU3D& g = GPU.GPU3D;
            const gpu3d::Frame& have = g_3d_recorded;
            // (and one with nothing in it is the one before if that was empty too: the menus)
            const bool empty = !g.RenderNumPolygons && have.polys.empty();
            if ((g.RenderFrameIdentical || empty) && have.recorded && have.polys.size() == g.RenderNumPolygons &&
                have.dispcnt == g.RenderDispCnt && have.clear_attr1 == g.RenderClearAttr1 &&
                have.clear_attr2 == g.RenderClearAttr2) {
                g_stats.same_3d++;
                return;
            }
            record_3d(g, g_3d_recorded);
            return;
        }
        soft_->Start3DRendering();  // (melonDS's renderer brings the flattened texture VRAM up to date first)
        if (g_record_3d) {
            record_3d(GPU.GPU3D, g_3d_recorded);
            g_3d_recorded.tex.assign(GPU.VRAMFlat_Texture, GPU.VRAMFlat_Texture + sizeof GPU.VRAMFlat_Texture);
            g_3d_recorded.texpal.assign(GPU.VRAMFlat_TexPal, GPU.VRAMFlat_TexPal + sizeof GPU.VRAMFlat_TexPal);
        }
    }
    void Finish3DRendering() override {
        if (gpu_3d()) return;  // (melonDS's 3D thread was never started on a frame: nothing to wait for)
        const auto t0 = std::chrono::steady_clock::now();
        soft_->Finish3DRendering();
        g_stats.wait_finish_us += us_since(t0);
    }
    void Restart3DRendering() override {
        if (!gpu_3d()) soft_->Restart3DRendering();
    }

    // The start of VBlank (VCOUNT 192): the frame's lines are drawn; Mode::Frames and Mode::Gpu take what they were
    // drawn with.
    void VBlank() override {
        const profile::Phase phase("a frame's data taken at VBlank (the VRAM, the 3D list) for the display");
        g_capture.look(GPU);
        g_data_ready = false;
        const bool whole = g_frames[g_back].recorded >= 192;
        if (g_mode == Mode::Frames && whole) {
            fill(g_data[g_data_back]);
            // (melonDS drew the out3d just taken from the frame recorded at the last Start3DRendering)
            if (g_record_3d) g_3d[g_data_back] = g_3d_recorded;
            g_data_ready = true;
        } else if (g_mode == Mode::Gpu) {
            gpu3d::Frame* top = whole && gpu_3d() && g_sink.top3d && g_3d_recorded.half == 0
                                    ? g_sink.top3d(g_sink.user, g_frames[g_back].screen_swap[0] ? 0 : 1)
                                    : nullptr;
            if (top) {
                take_3d_into(top);
                g_sink.publish_top(g_sink.user);
            } else if (whole) {
                if (FrameData* d = g_sink.acquire ? g_sink.acquire(g_sink.user) : nullptr) {
                    fill(*d);
                    d->frame = g_stats.frames + 1;
                    g_sink.publish(g_sink.user);
                }
            } else if (!gpu_3d()) {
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
        d.gpu3d = gpu_3d() ? 1 : 0;
        d.captured = g_capture.now;
        d.shows_capture = g_capture.shown;
        g_wide.look(GPU, d.oam, d.lines.screen_swap[0] != 0);
        d.wide = g_wide.now;
        g_paused = sheet_over(d.oam);
        std::memcpy(g_bottom_oam, d.oam + (d.lines.screen_swap[0] ? 1024 : 0), sizeof g_bottom_oam);
        if (d.wide) d.hud = g_wide.hud;
        d.render3d_xpos = GPU.GPU3D.GetRenderXPos();
        d.render3d_abort = GPU.GPU3D.AbortFrame ? 1 : 0;
        if (gpu_3d()) take_3d(d);
        else read_3d(d.out3d);
        g_stats.fill_us += us_since(t0);
    }

    static bool gpu_3d() { return g_gpu_3d && g_mode == Mode::Gpu; }

    // set_gpu_3d: the 3D frame the frame's lines were drawn with (recorded at the last Start3DRendering, VCOUNT 215
    // of the frame before), to the sink's frame that goes with d; its texture VRAM only if changed since that frame
    // last had it. (fill reads the X scroll and the abort, as GetLine would.)
    void take_3d(FrameData& d) {
        (void)d;
        if (gpu3d::Frame* f = g_sink.frame3d ? g_sink.frame3d(g_sink.user) : nullptr) take_3d_into(f);
    }
    void take_3d_into(gpu3d::Frame* f) {
        if (f->recorded != g_3d_recorded.recorded) {  // (else it holds this one already)
            f->dispcnt = g_3d_recorded.dispcnt;
            f->alpha_ref = g_3d_recorded.alpha_ref;
            f->clear_attr1 = g_3d_recorded.clear_attr1;
            f->clear_attr2 = g_3d_recorded.clear_attr2;
            std::memcpy(f->toon, g_3d_recorded.toon, sizeof f->toon);
            std::memcpy(f->edge, g_3d_recorded.edge, sizeof f->edge);
            f->fog_color = g_3d_recorded.fog_color;
            f->fog_offset = g_3d_recorded.fog_offset;
            f->fog_shift = g_3d_recorded.fog_shift;
            std::memcpy(f->fog_density, g_3d_recorded.fog_density, sizeof f->fog_density);
            f->polys = g_3d_recorded.polys;
            f->verts = g_3d_recorded.verts;
            f->half = g_3d_recorded.half;
            f->recorded = g_3d_recorded.recorded;
        }
        if (f->tex_version != g_tex_version || f->tex.size() != sizeof GPU.VRAMFlat_Texture) {
            f->tex.assign(GPU.VRAMFlat_Texture, GPU.VRAMFlat_Texture + sizeof GPU.VRAMFlat_Texture);
            f->tex_version = g_tex_version;
            g_stats.tex_copies++;
        }
        if (f->pal_version != g_pal_version || f->texpal.size() != sizeof GPU.VRAMFlat_TexPal) {
            f->texpal.assign(GPU.VRAMFlat_TexPal, GPU.VRAMFlat_TexPal + sizeof GPU.VRAMFlat_TexPal);
            f->pal_version = g_pal_version;
            g_stats.tex_copies++;
        }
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
void set_wide_pictures(bool on) { g_wide.pictures = on; }
void set_engine_b(bool wanted) { g_engine_b = wanted; }
void wide_layout(bool on, bool message) { g_wide.layout = on, g_wide.message = message; }
const Hud* wide_hud() { return g_wide.now ? &g_wide.hud : nullptr; }
bool wide_flat() { return g_wide.flat; }
bool paused() { return g_paused; }
const uint8_t* bottom_sprites() { return g_bottom_oam; }
bool two_screens() { return g_capture.holds > 0; }
Stats stats() { return g_stats; }
const FrameLines* last_frame() { return g_have_last ? &g_frames[g_back ^ 1] : nullptr; }
const FrameData* last_data() { return g_have_data ? &g_data[g_data_back ^ 1] : nullptr; }
void set_record_3d(bool on) { g_record_3d = on; }
void set_gpu_3d(bool on) { g_gpu_3d = on; }
const gpu3d::Frame* last_3d() {
    return g_have_data && g_record_3d && g_3d[g_data_back ^ 1].recorded ? &g_3d[g_data_back ^ 1] : nullptr;
}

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
