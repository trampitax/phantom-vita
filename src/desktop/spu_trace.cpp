#include "spu_trace.hpp"

#include <cstdio>

#include "melon_open.hpp"

namespace spu_trace {

namespace {

std::FILE* g_file = nullptr;
uint64_t g_hash = 14695981039346656037ull, g_mixes = 0, g_sounding = 0;

void one(uint64_t v) { g_hash = (g_hash ^ v) * 1099511628211ull, g_hash ^= g_hash >> 29; }
template <typename... T>
void mix(T... v) { (one(uint64_t(int64_t(v))), ...); }
void bytes(const void* p, size_t n) {
    for (size_t i = 0; i < n; i++) one(static_cast<const uint8_t*>(p)[i]);
}

}  // namespace

bool open(const char* path) { return (g_file = std::fopen(path, "w")) != nullptr; }

void after(melonDS::SPU& s) {
    if (!g_file) return;
    for (const melonDS::SPUChannel& c : s.Channels) {
        mix(c.Cnt, c.KeyOn, c.Timer, c.Pos, c.CurSample, c.NoiseVal, c.ADPCMVal, c.ADPCMIndex, c.ADPCMValLoop,
            c.ADPCMIndexLoop, c.ADPCMCurByte, c.FIFOReadPos, c.FIFOWritePos, c.FIFOReadOffset, c.FIFOLevel);
        bytes(c.FIFO, sizeof c.FIFO);
    }
    for (const melonDS::SPUCaptureUnit& u : s.Capture) {
        mix(u.Cnt, u.Timer, u.Pos, u.FIFOReadPos, u.FIFOWritePos, u.FIFOWriteOffset, u.FIFOLevel);
        bytes(u.FIFO, sizeof u.FIFO);
        if (u.Cnt & 0x80)
            for (uint32_t i = 0; i < u.Length && i < 0x4000; i += 4) one(s.NDS.ARM7Read32(u.DstAddr + i));
    }
    mix(s.BlipTimer, s.OutputLastSamples[0], s.OutputLastSamples[1], s.OutputBufferWritePos, s.NDS.Mic.CycleCount,
        s.NDS.SchedList[melonDS::Event_SPU].Timestamp);
    bytes(s.OutputBuffer, s.OutputBufferSize * 4);
    g_sounding += s.OutputLastSamples[0] != 0 || s.OutputLastSamples[1] != 0;
    if (++g_mixes % 50) return;
    std::fprintf(g_file, "%llu %016llx not silent %llu\n", (unsigned long long)g_mixes, (unsigned long long)g_hash,
                 (unsigned long long)g_sounding);
}

}  // namespace spu_trace
