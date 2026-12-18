#include <algorithm>
#include <cstdint>
#include <cstring>

#include "gx.hpp"
#include "melon_open.hpp"
#include "ntr/recomp.h"
#include "sleep.hpp"

extern "C" {
extern NtrHostApi ntr_host;  // the recompiled game's (func_table.c), filled in when it was loaded
}

namespace gx {

BusCounts bus_counts;

namespace {

NtrHostApi g_runtime;  // the runtime's functions, for all the rest
bool g_skip = false;

constexpr uint32_t kGxStat = 0x04000600, kDivCnt = 0x04000280, kSqrtCnt = 0x040002B0;
// GXSTAT's bits that a loop may see change and go on: the FIFO's level and the matrix stacks'. (The game's loops wait
// for bits 14, 25 or 27.)
constexpr uint32_t kGxStatLevels = 0x01FF3F00;

// The last reads of a register that code waits on.
struct Last {
    uint32_t addr = 0, value = 0, before = 0;  // what it gave, and the read before it
    int64_t cycles = 0;
    int32_t turn = 0;  // cycles between the last two
    uint32_t r[15] = {};
} last;

// Whether this read is one more turn of a loop that does nothing but wait. (A register may hold what was read.)
inline bool waiting(const NtrCpu* c, uint32_t addr) {
    const int64_t since = c->cycles - last.cycles;
    const bool again = addr == last.addr && since > 0 && since < 32;
    bool same = again && int32_t(since) == last.turn;
    for (int i = 0; i < 15 && same; i++)
        same = c->r[i] == last.r[i] || (last.r[i] == last.before && c->r[i] == last.value);
    last.turn = again ? int32_t(since) : 0;
    if (!same) {
        last.addr = addr;
        std::memcpy(last.r, c->r, sizeof last.r);
    }
    return same;
}
inline uint32_t seen(const NtrCpu* c, uint32_t value) {
    last.before = last.value;
    last.value = value;
    last.cycles = c->cycles;
    return value;
}

inline uint32_t gxstat(const melonDS::GPU3D& g) {
    const uint32_t level = g.CmdFIFO.Level();
    return g.GXStat | ((g.PosMatrixStackPointer & 0x1F) << 8) | ((g.ProjMatrixStackPointer & 1) << 13) | (level << 16) |
           (level < 128 ? 1u << 25 : 0) | (level == 0 ? 1u << 26 : 0);
}

uint32_t read_gxstat(NtrCpu* c, melonDS::NDS& n) {
    melonDS::GPU3D& g = n.GPU.GPU3D;
    const bool wait = g_skip && waiting(c, kGxStat);
    n.ARM9Timestamp = uint64_t(c->cycles);
    g.Run();
    uint32_t v = gxstat(g);
    if (wait && !((v ^ last.value) & ~kGxStatLevels)) {
        // Turn by turn, without the turns in which the engine is still busy with the same command.
        const uint32_t from = v;
        const int32_t turn = last.turn;
        uint64_t turns = 0;
        for (;;) {
            const int64_t left = (c->next_event - 1 - c->cycles) / turn;
            if (c->next_event - 1 <= c->cycles || left <= 0) break;
            // (the first turn at or past the cycle in which the engine takes its next command)
            const int64_t due = (int64_t(g.Timestamp) + g.CycleCount) << n.ARM9ClockShift;
            const int64_t busy = g.CycleCount > 0 ? (due - c->cycles + turn - 1) / turn : 1;
            const int64_t k = std::min(left, std::max<int64_t>(busy, 1));
            turns += uint64_t(k);
            c->cycles += k * turn;
            n.ARM9Timestamp = uint64_t(c->cycles);
            g.Run();
            v = gxstat(g);
            if ((v ^ from) & ~kGxStatLevels) break;
        }
        bus_counts.waits += turns != 0;
        bus_counts.turns += turns;
    }
    return seen(c, v);
}

// The divider and the square root. melonDS has each done by an event some 13 to 34 cycles after the last of the writes that set it
// up, for which the whole console stopped: ~160 times a refresh. Here the event is put in its place without bringing the
// stop forward, and who asks whether it is done, or for the result, is taken to its time, and it is done then. If nobody
// asks it comes at the next stop.
void start(melonDS::NDS& n, uint32_t event, int32_t delay) {
    melonDS::SchedEvent& e = n.SchedList[event];
    e.Timestamp = (n.ARM9Timestamp >> n.ARM9ClockShift) + delay;
    e.FuncID = 0;
    e.Param = 0;
    n.SchedListMask |= 1u << event;
}
bool write_math(NtrCpu* c, melonDS::NDS& n, uint32_t a, uint32_t v) {
    switch (a) {
    case kDivCnt: n.DivCnt = uint16_t(v); break;
    case kDivCnt + 0x10: n.DivNumerator[0] = v; break;
    case kDivCnt + 0x14: n.DivNumerator[1] = v; break;
    case kDivCnt + 0x18: n.DivDenominator[0] = v; break;
    case kDivCnt + 0x1C: n.DivDenominator[1] = v; break;
    case kSqrtCnt: n.SqrtCnt = uint16_t(v); break;
    case kSqrtCnt + 8: n.SqrtVal[0] = v; break;
    case kSqrtCnt + 12: n.SqrtVal[1] = v; break;
    default: return false;
    }
    n.ARM9Timestamp = uint64_t(c->cycles);
    if (a < kSqrtCnt) n.DivCnt |= 0x8000, start(n, melonDS::Event_Div, n.DivCnt & 3 ? 34 : 18);
    else n.SqrtCnt |= 0x8000, start(n, melonDS::Event_Sqrt, 13);
    return true;
}
uint32_t read_busy(NtrCpu* c, melonDS::NDS& n, uint32_t addr) {
    const uint32_t event = addr == kDivCnt ? melonDS::Event_Div : melonDS::Event_Sqrt;
    if (g_skip && (n.SchedListMask >> event & 1)) {
        melonDS::SchedEvent& e = n.SchedList[event];
        c->cycles = std::max<int64_t>(c->cycles, int64_t(e.Timestamp << n.ARM9ClockShift));
        n.SchedListMask &= ~(1u << event);
        e.Funcs[e.FuncID](e.That, e.Param);
        bus_counts.maths++;
    }
    n.ARM9Timestamp = uint64_t(c->cycles);
    return addr == kDivCnt ? n.DivCnt : n.SqrtCnt;
}

uint32_t read32(NtrCpu* c, uint32_t a) {
    if (a == kGxStat && running()) return read_gxstat(c, *running());
    if (g_skip && a - kDivCnt < 0x40 && running()) {  // (the results too, should anyone take them without asking)
        if (a < kSqrtCnt) read_busy(c, *running(), kDivCnt);
        else read_busy(c, *running(), kSqrtCnt);
    }
    return g_runtime.read32_slow(c, a);
}

uint32_t read16(NtrCpu* c, uint32_t a) {
    if ((a == kDivCnt || a == kSqrtCnt) && running()) return read_busy(c, *running(), a);
    return g_runtime.read16_slow(c, a);
}

void write32(NtrCpu* c, uint32_t a, uint32_t v) {
    melonDS::NDS* n = running();
    if (n && a - 0x04000400u < 0x200 && write_now(*n, a, v)) return;
    if (n && g_skip && a - kDivCnt < 0x40 && write_math(c, *n, a, v)) return;
    // (a word can hold four commands; one that finds the FIFO full stalls the ARM9, which is the runtime's to see to)
    if (!is_command(a) || !n || n->GPU.GPU3D.CmdFIFO.Level() > 250 ||
        (n->CPUStop & (melonDS::CPUStop_DMA9 | melonDS::CPUStop_GXStall))) {
        g_runtime.write32_slow(c, a, v);
        return;
    }
    n->ARM9Timestamp = uint64_t(c->cycles);
    write(*n, a, v);
    arm7::after_arm9_write(*n, a);
    c->next_event = std::min<int64_t>(c->next_event, int64_t(n->ARM9Target));
}

void write16(NtrCpu* c, uint32_t a, uint32_t v) {
    melonDS::NDS* n = running();
    if (n && g_skip && (a == kDivCnt || a == kSqrtCnt)) write_math(c, *n, a, v);
    else g_runtime.write16_slow(c, a, v);
}

}  // namespace

void install_bus(bool skip_waits) {
    g_skip = skip_waits;
    g_runtime = ntr_host;
    ntr_host.read32_slow = read32;
    ntr_host.read16_slow = read16;
    ntr_host.write32_slow = write32;
    ntr_host.write16_slow = write16;
}

}  // namespace gx
