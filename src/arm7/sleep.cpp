#include "sleep.hpp"

#include <algorithm>

#include "NDS.h"
#include "gx.hpp"

namespace melonDS {
extern int32_t FfccMaxIterationCycles;  // (upstream's patched NDS.cpp: how far NextTarget may go without an event)
}

namespace arm7 {

namespace {

constexpr int32_t kLongest = 4096;
constexpr int32_t kLongestDrawing = 1024;  // with the geometry engine at work

constexpr uint32_t kGeometryIrq = 1u << 21;

bool g_on = false;
bool g_long = false;      // the ARM9 runs to a stop further than the runtime's
bool g_drawing = false;   // and the geometry engine was at work already
int32_t g_normal = 0;     // the runtime's setting (it changes during the boot)
int32_t g_set = -1;       // what we last put in its place

// How long until a timer overflows (IRQs; the next timer counting its overflows), of either CPU's.
int64_t next_overflow(const melonDS::NDS& n) {
    int64_t best = kLongest;
    for (const melonDS::Timer& t : n.Timers) {
        if ((t.Cnt & 0x84) != 0x80) continue;  // stopped, or counting the one before it
        const int64_t left = ((int64_t(1) << 26) - int64_t(t.Counter) + (int64_t(1) << t.CycleShift) - 1) >> t.CycleShift;
        best = std::min(best, left);
    }
    return best;
}

}  // namespace

void set_sleep(bool on) { g_on = on; }

void after_system(melonDS::NDS& n) {
    if (!g_on) return;
    // Left by the DS's sleep (the lid) for melonDS's own RunFrame to clear, which this runtime does not use: with it set,
    // nothing below would run again until the game is started anew.
    if (!(n.CPUStop & melonDS::CPUStop_Sleep)) n.CPUStop &= ~uint32_t(melonDS::CPUStop_Wakeup);
    int32_t& cap = melonDS::FfccMaxIterationCycles;
    if (cap != g_set) g_normal = cap;
    int32_t to = g_normal;
    // (below 256: the boot's handshakes between the CPUs, which the runtime wants in short steps)
    if (g_normal >= 256 && n.ARM7.Halted == 1 && !n.HaltInterrupted(1) && !n.CPUStop) {
        // The geometry engine works through its queue at each stop, and when the ARM9 asks for its state. Only a DMA
        // or an IRQ that waits for room in the queue needs it sooner.
        const uint32_t gx = n.GPU.GPU3D.GXStat;
        g_drawing = gx & (1u << 27);
        if (!g_drawing || (!((gx >> 30) && (n.IE[0] & kGeometryIrq)) && !n.DMAsInMode(0, 0x07)))
            to = int32_t(std::clamp<int64_t>(next_overflow(n), g_normal,
                                             std::max(g_normal, g_drawing ? kLongestDrawing : kLongest)));
    }
    g_long = to > g_normal;
    g_set = cap = to;
}

void after_arm9_write(melonDS::NDS& n, uint32_t addr) {
    if (!g_long) return;
    const uint32_t io = addr - 0x04000000u;
    const bool timer = io >= 0x100 && io < 0x110, dma = io >= 0xB0 && io < 0xE0;
    const bool geometry = (io >= 0x400 && io < 0x600 && !g_drawing && !(gx::instant() && !(n.GPU.GPU3D.GXStat >> 30))) || (io >= 0x600 && io < 0x604);
    const bool irq = io >= 0x210 && io < 0x214 && (n.IE[0] & kGeometryIrq);
    if (!timer && !dma && !geometry && !irq && !n.HaltInterrupted(1)) return;
    g_long = false;
    n.ARM9Target = std::min(n.ARM9Target, n.ARM9Timestamp + (uint64_t(g_normal) << n.ARM9ClockShift));
}

}  // namespace arm7
