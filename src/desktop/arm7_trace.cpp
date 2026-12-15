#include "arm7_trace.hpp"

#include <cstdint>
#include <cstdio>

#include "ARM.h"
#include "NDS.h"

namespace arm7_trace {

namespace {

std::FILE* g_file = nullptr;
uint64_t g_hash = 14695981039346656037ull, g_calls = 0;

void mix(const void* data, size_t words) {
    const uint32_t* p = static_cast<const uint32_t*>(data);
    for (size_t i = 0; i < words; i++) g_hash = (g_hash ^ p[i]) * 1099511628211ull;
}

}  // namespace

bool open(const char* path) { return (g_file = std::fopen(path, "w")) != nullptr; }

void after(melonDS::ARMv4& cpu) {
    if (!g_file) return;
    melonDS::NDS& n = cpu.NDS;
    const uint32_t state[] = {cpu.CPSR, uint32_t(cpu.Cycles), cpu.Halted, uint32_t(n.ARM7Timestamp), n.IF[1], n.IE[1]};
    mix(cpu.R, 16);
    mix(state, sizeof state / 4);
    mix(cpu.NextInstr, 2);
    if (++g_calls % 2000) return;
    mix(n.ARM7WRAM, n.ARM7WRAMSize / 4);
    mix(n.SharedWRAM, n.SharedWRAMSize / 4);
    if (g_calls % 100000 == 0) mix(n.MainRAM, 0x400000 / 4);
    std::fprintf(g_file, "%llu %016llx time %llu pc %08x\n", (unsigned long long)g_calls, (unsigned long long)g_hash,
                 (unsigned long long)n.ARM7Timestamp, cpu.R[15]);
    std::fflush(g_file);
}

}  // namespace arm7_trace
