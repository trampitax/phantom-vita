#include "gx_trace.hpp"

#include <cstdint>
#include <cstdio>

#include "NDS.h"

namespace gx_trace {

namespace {

std::FILE* g_file = nullptr;
uint64_t g_hash = 14695981039346656037ull, g_runs = 0, g_polys = 0;
uint32_t g_seen = 0, g_bank = 0;  // polygons of the list in progress already in the hash

void one(uint64_t v) { g_hash = (g_hash ^ v) * 1099511628211ull, g_hash ^= g_hash >> 29; }
template <typename T, size_t N>
void all(const T (&a)[N]) {
    for (const T& v : a) one(uint64_t(int64_t(v)));
}
template <typename... T>
void mix(T... v) { (one(uint64_t(int64_t(v))), ...); }

template <typename F>
void queue(const F& f) {
    one(f.Level());
    for (uint32_t i = 0; i < f.Level(); i++) mix(f.Peek(i).Command, f.Peek(i).Param);
}

}  // namespace

bool open(const char* path) { return (g_file = std::fopen(path, "w")) != nullptr; }

void after(melonDS::GPU3D& g) {
    if (!g_file) return;
    mix(g.Timestamp, g.CycleCount, g.VertexPipeline, g.NormalPipeline, g.PolygonPipeline, g.VertexSlotCounter,
        g.VertexSlotsFree, g.GXStat, g.NumPushPopCommands, g.NumTestCommands, g.MatrixMode, g.ClipMatrixDirty,
        g.ProjMatrixStackPointer, g.PosMatrixStackPointer, g.TexMatrixStackPointer, g.NumCommands, g.CurCommand,
        g.ParamCount, g.TotalParams, g.DispCnt, g.PolygonMode, g.UseShininessTable, g.PolygonAttr, g.CurPolygonAttr,
        g.TexParam, g.TexPalette, g.VertexNum, g.VertexNumInPoly, g.NumConsecutivePolygons, g.NumOpaquePolygons,
        g.NumVertices, g.NumPolygons, g.FlushRequest, g.FlushAttributes, g.CurRAMBank, g.ExecParamCount,
        g.LastStripPolygon ? g.LastStripPolygon - g.PolygonRAM : -1);
    mix(g.NDS.IF[0], g.NDS.CPUStop, g.NDS.ARM9Timestamp, g.NDS.ARM9.IRQ);
    queue(g.CmdPIPE);
    queue(g.CmdFIFO);
    queue(g.CmdStallQueue);
    for (uint32_t i = 0; i < g.ExecParamCount; i++) one(g.ExecParams[i]);
    all(g.ProjMatrix);
    all(g.PosMatrix);
    all(g.VecMatrix);
    all(g.TexMatrix);
    all(g.ClipMatrix);
    all(g.Viewport);
    all(g.CurVertex);
    all(g.VertexColor);
    all(g.TexCoords);
    all(g.RawTexCoords);
    all(g.Normal);
    for (int i = 0; i < 4; i++) all(g.LightDirection[i]), all(g.LightColor[i]);
    all(g.SpecRecip);
    all(g.MatDiffuse);
    all(g.MatAmbient);
    all(g.MatSpecular);
    all(g.MatEmission);
    all(g.PosTestResult);
    all(g.VecTestResult);
    for (uint32_t i = 0; i < g.VertexNumInPoly && i < 4; i++) {
        const melonDS::Vertex& v = g.TempVertexBuffer[i];
        all(v.Position);
        all(v.Color);
        all(v.TexCoords);
    }
    if (g_bank != g.CurRAMBank || g_seen > g.NumPolygons) g_seen = 0, g_bank = g.CurRAMBank;
    for (; g_seen < g.NumPolygons; g_seen++, g_polys++) {
        const melonDS::Polygon& p = g.CurPolygonRAM[g_seen];
        mix(p.NumVertices, p.WBuffer, p.Attr, p.TexParam, p.TexPalette, p.Degenerate, p.FacingView, p.Translucent,
            p.IsShadowMask, p.IsShadow, p.Type, p.VTop, p.VBottom, p.YTop, p.YBottom, p.XTop, p.XBottom, p.SortKey);
        for (uint32_t i = 0; i < p.NumVertices; i++) {
            const melonDS::Vertex& v = *p.Vertices[i];
            mix(&v - g.CurVertexRAM, p.FinalZ[i], p.FinalW[i], v.Clipped);
            all(v.Position);
            all(v.Color);
            all(v.TexCoords);
            all(v.FinalPosition);
            all(v.FinalColor);
        }
    }
    if (++g_runs % 1000) return;
    for (int i = 0; i < 32; i++) all(g.PosMatrixStack[i]), all(g.VecMatrixStack[i]);
    all(g.ProjMatrixStack);
    all(g.TexMatrixStack);
    all(g.ShininessTable);
    std::fprintf(g_file, "%llu %016llx time %llu polygons %llu\n", (unsigned long long)g_runs,
                 (unsigned long long)g_hash, (unsigned long long)g.Timestamp, (unsigned long long)g_polys);
    std::fflush(g_file);
}

}  // namespace gx_trace
