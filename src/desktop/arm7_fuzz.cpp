// Checks src/arm7 against melonDS's interpreter: two consoles in the same state run the same random code, one by each,
// and everything the CPU can change is compared after every slice (one instruction, or many).
//
//   arm7_fuzz [rounds] [seed]
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include "ARM.h"
#include "Args.h"
#include "NDS.h"
#include "arm7.hpp"

using namespace melonDS;

namespace {

std::mt19937 g_rng;
u32 rnd() { return g_rng(); }
u32 rnd(u32 n) { return g_rng() % n; }

constexpr u32 kCodeAt = 0x037FF000, kCodeSize = 0x2000;  // (across the border of the shared WRAM and the ARM7's)
constexpr u32 kDataAt[] = {0x03804000, 0x037F8000, 0x02200000, 0x02FFF800, 0x0380F000};

u32 instruction() {
    u32 i = rnd();
    const u32 cond = rnd(4) ? 0xE0000000u : rnd(15) << 28;
    i &= 0x0FFFFFFF;
    switch (rnd(14)) {
    case 0: case 1: i = (i & 0x01FFFFFF) | 0x02000000; break;                   // data processing, immediate
    case 2: case 3: i = (i & 0x01FFFF6F) | (rnd(2) ? 0x10 : 0); if (i & 0x10) i &= ~0x80u; break;  // and registers
    case 4: i = (i & 0x00FFFF0F) | 0x90; break;                                 // multiplications
    case 5: i = (i & 0x01FFFF0F) | 0x90 | (1 + rnd(3)) << 5; break;             // halfwords
    case 6: case 7: i = (i & 0x01FFFFFF) | 0x04000000; break;                   // LDR, STR
    case 8: i = (i & 0x01FFFFEF) | 0x06000000; break;
    case 9: case 10: i = (i & 0x01FFFFFF) | 0x08000000; if (rnd(8)) i &= ~0x00400000u; if (rnd(3)) i &= ~0x8000u; break;
    case 11: i = (i & 0x01000000) | 0x0A000000 | ((rnd(128) - 64) & 0xFFFFFF); break;  // branches
    case 12: {
        const u32 some[] = {0x012FFF10 | rnd(16), 0x010F0000 | rnd(16) << 12, 0x0129F000 | rnd(16), 0x0328F000 | rnd(4096),
                            0x0321F000 | 0x1F | rnd(4) << 6, 0x014F0000 | rnd(16) << 12, 0x01000090 | rnd(16) << 12 | rnd(16) << 16 | rnd(16)};
        i = some[rnd(7)];
        break;
    }
    default: break;  // anything
    }
    // seldom the PC as a destination, or the stream would be all jumps
    if (((i >> 12) & 0xF) == 15 && rnd(4)) i &= ~0x8000u;
    return cond | i;
}

// Instructions that write the PC without a jump (unpredictable on the hardware; in melonDS what was fetched before still
// runs, which src/arm7 does not keep), and LDM and STM of nothing: no program has them.
bool odd(u32 i) {
    const u32 rn = (i >> 16) & 0xF, rd = (i >> 12) & 0xF, kind = (i >> 25) & 7;
    // (EORS by LSR #16 to #31: melonDS's table has ROR there, entry 0x03A; ours shifts, as the hardware does)
    if ((i & 0x0FF000F0) == 0x003000A0) return true;
    const bool post = !(i & (1 << 24)), back = post || (i & (1 << 21));
    if (kind == 0 && (i & 0x90) == 0x90) {
        if (!(i & 0x60)) return rn == 15 || rd == 15;
        return rd >= 14 || (rn == 15 && back);
    }
    if (kind == 0 && (i & 0x01900000) == 0x01000000) return rd == 15 && (i & 0x0FFFFFF0) != 0x012FFF10 && !(i & 0x00200000);
    if (kind == 2 || (kind == 3 && !(i & 0x10))) return (rn == 15 && back) || (rd == 15 && (i & 0x00500000) == 0x00500000);
    if (kind == 4) return rn == 15 || !(i & 0xFFFF);  // (no registers: melonDS counts the last access's cycles)
    return false;
}

struct Pair {
    std::unique_ptr<NDS> a, b;
    Pair() {
        NDSArgs x, y;
        x.JIT = y.JIT = std::nullopt;
        a = std::make_unique<NDS>(std::move(x));
        b = std::make_unique<NDS>(std::move(y));
        for (NDS* n : {a.get(), b.get()}) {
            n->Reset();
            n->MapSharedWRAM(3);
            n->CurCPU = 1;
        }
    }
    template <typename F>
    void both(F f) {
        f(*a);
        f(*b);
    }
};

const char* differs(NDS& a, NDS& b) {
    ARMv4 &p = a.ARM7, &q = b.ARM7;
    if (std::memcmp(p.R, q.R, sizeof p.R)) return "registers";
    if (p.CPSR != q.CPSR) return "CPSR";
    if (a.ARM7Timestamp != b.ARM7Timestamp) return "timestamp";
    if (p.Cycles != q.Cycles) return "cycles";
    if (p.Halted != q.Halted || p.IRQ != q.IRQ) return "halt or IRQ";
    if (std::memcmp(p.R_FIQ, q.R_FIQ, sizeof p.R_FIQ) || std::memcmp(p.R_SVC, q.R_SVC, sizeof p.R_SVC) ||
        std::memcmp(p.R_ABT, q.R_ABT, sizeof p.R_ABT) || std::memcmp(p.R_IRQ, q.R_IRQ, sizeof p.R_IRQ) ||
        std::memcmp(p.R_UND, q.R_UND, sizeof p.R_UND))
        return "banked registers";
    if (p.CodeRegion != q.CodeRegion || p.CodeCycles != q.CodeCycles) return "code region";
    return nullptr;
}
const char* memory_differs(NDS& a, NDS& b) {
    if (std::memcmp(a.ARM7WRAM, b.ARM7WRAM, a.ARM7WRAMSize)) return "ARM7 WRAM";
    if (std::memcmp(a.SharedWRAM, b.SharedWRAM, a.SharedWRAMSize)) return "shared WRAM";
    if (std::memcmp(a.MainRAM, b.MainRAM, 0x400000)) return "main RAM";
    return nullptr;
}

// The code at the PC was written over after melonDS fetched it (by a store just before it, or the mirrors of the RAM):
// the one case where the two may part, as src/arm7 fetches an instruction when it runs it.
bool stale(NDS& n) {
    const ARMv4& c = n.ARM7;
    const u32 at = c.R[15];
    if (at >= 0x4000 && at >> 24 != 2 && at >> 24 != 3) return false;
    if (c.CPSR & 0x20) return c.NextInstr[0] != n.ARM7Read16(at - 2) || c.NextInstr[1] != n.ARM7Read16(at);
    return c.NextInstr[0] != n.ARM7Read32(at - 4) || c.NextInstr[1] != n.ARM7Read32(at);
}

// A console's state, to go back to.
struct Saved {
    std::vector<u8> wram, shared, ram;
    u32 cpsr, r[16], fiq[8], svc[3], abt[3], irq[3], und[3], next[2], region;
    s32 code_cycles, cycles;
    u8 halted, irq_line;
    u64 time;
    void take(NDS& n) {
        const ARMv4& c = n.ARM7;
        wram.assign(n.ARM7WRAM, n.ARM7WRAM + n.ARM7WRAMSize);
        shared.assign(n.SharedWRAM, n.SharedWRAM + n.SharedWRAMSize);
        ram.assign(n.MainRAM, n.MainRAM + 0x400000);
        cpsr = c.CPSR, region = c.CodeRegion, code_cycles = c.CodeCycles, cycles = c.Cycles, halted = c.Halted;
        irq_line = c.IRQ, time = n.ARM7Timestamp;
        auto get = [](auto& to, const auto& from) { std::memcpy(to, from, sizeof to); };
        get(r, c.R), get(fiq, c.R_FIQ), get(svc, c.R_SVC), get(abt, c.R_ABT), get(irq, c.R_IRQ), get(und, c.R_UND);
        get(next, c.NextInstr);
    }
    void give(NDS& n) const {
        ARMv4& c = n.ARM7;
        std::copy(wram.begin(), wram.end(), n.ARM7WRAM);
        std::copy(shared.begin(), shared.end(), n.SharedWRAM);
        std::copy(ram.begin(), ram.end(), n.MainRAM);
        c.CPSR = cpsr, c.CodeRegion = region, c.CodeCycles = code_cycles, c.Cycles = cycles, c.Halted = halted;
        c.IRQ = irq_line, n.ARM7Timestamp = time;
        auto put = [](auto& to, const auto& from) { std::memcpy(to, from, sizeof to); };
        put(c.R, r), put(c.R_FIQ, fiq), put(c.R_SVC, svc), put(c.R_ABT, abt), put(c.R_IRQ, irq), put(c.R_UND, und);
        put(c.NextInstr, next);
    }
};

}  // namespace

int main(int argc, char** argv) {
    const u32 rounds = argc > 1 ? u32(std::atoi(argv[1])) : 20000;
    g_rng.seed(argc > 2 ? u32(std::atoi(argv[2])) : 1);
    Pair p;
    const bool one_by_one = std::getenv("ARM7_FUZZ_STEP") != nullptr;
    u64 steps = 0, skipped = 0;
    Saved saved;
    for (u32 round = 0; round < rounds; round++) {
        for (u32 k = 0; k < kCodeSize / 4; k++) {
            if (round && rnd(4)) continue;  // (a part changes each round)
            u32 i = instruction();
            while (odd(i)) i = instruction();
            p.both([&](NDS& n) { n.ARM7Write32(kCodeAt + k * 4, i); });
        }
        u32 regs[16];
        for (u32 r = 0; r < 15; r++)
            regs[r] = rnd(3) ? kDataAt[rnd(5)] + rnd(0x400) * (rnd(4) ? 4 : 1) : rnd(4) ? rnd(300) : rnd();
        // (never at the I/O registers: each console would go its way, with its own time)
        for (u32 r = 0; r < 15; r++)
            if (regs[r] >> 24 == 4) regs[r] = 0;
        const u32 pc = kCodeAt + rnd(kCodeSize / 4) * 4, flags = rnd() & 0xF0000000u;
        const u32 modes[] = {0x1F, 0x1F, 0x13, 0x12, 0x10};
        const u32 mode = modes[rnd(5)];
        const bool irq = rnd(8) == 0;
        p.both([&](NDS& n) {
            ARMv4& c = n.ARM7;
            c.Halted = 0;
            c.Cycles = 0;
            c.UpdateMode(c.CPSR, mode);
            c.CPSR = flags | mode | (irq ? 0 : 0x80);
            std::memcpy(c.R, regs, sizeof(u32) * 15);
            c.JumpTo(pc);
            c.Cycles = 0;
            c.IRQ = irq;
        });
        // a slice of many instructions that ends otherwise is run again one at a time, to tell where they part
        u32 again = 0;
        for (u32 s = 0; s < (one_by_one ? 600u : 60u) || again; s++) {
            const u32 len = one_by_one || again || rnd(3) ? 1 : 1 + rnd(300);
            u32 before[16], i = 0;
            std::memcpy(before, p.a->ARM7.R, sizeof before);
            const u32 cpsr = p.a->ARM7.CPSR, at = before[15] - (cpsr & 0x20 ? 2 : 4);
            if (at >> 24 == 2 || at >> 24 == 3) i = cpsr & 0x20 ? p.a->ARM7Read16(at) : p.a->ARM7Read32(at);
            else if (at < 0x4000) std::memcpy(&i, p.a->GetARM7BIOS().data() + (at & 0x3FFC), 4);
            else break;  // (off into nowhere)
            if ((at & (cpsr & 0x20 ? 1 : 3)) || (at >= 0x3FF0 && at < 0x4000)) break;  // (nor here)
            const bool unknown = cpsr & 0x20 ? (i & 0xF0FF) == 0xC000 || (i & 0xF7FF) == 0xB400 || (i & 0xF7FF) == 0xBC00 : odd(i);
            if (stale(*p.a) || unknown) {  // (data run as code, too)
                skipped++;
                break;
            }
            if (len > 1) saved.take(*p.a);
            p.both([&](NDS& n) { n.ARM7Target = n.ARM7Timestamp + len; });
            p.a->ARM7.Execute<CPUExecuteMode::Interpreter>();
            arm7::execute(p.b->ARM7);
            steps++;
            const char* what = differs(*p.a, *p.b);
            if (!what && (len > 1 || again || s % 20 == 19)) what = memory_differs(*p.a, *p.b);
            if (what && len > 1) {
                p.both([&](NDS& n) { saved.give(n); });
                again = 300;
                s = 0;
                continue;
            }
            if (again) again--;
            if (what) {
                std::fprintf(stderr, "round %u step %u: %s differ; from %08X: %08X, CPSR %08X\n", round, s, what, at, i,
                             cpsr);
                for (int r = 0; r < 16; r++)
                    std::fprintf(stderr, "  r%-2d %08X -> theirs %08X ours %08X%s\n", r, before[r], p.a->ARM7.R[r],
                                 p.b->ARM7.R[r], p.a->ARM7.R[r] != p.b->ARM7.R[r] ? "  <--" : "");
                std::fprintf(stderr, "  CPSR theirs %08X ours %08X; time %llu %llu; cycles %d %d; halted %d %d\n",
                             p.a->ARM7.CPSR, p.b->ARM7.CPSR, (unsigned long long)p.a->ARM7Timestamp,
                             (unsigned long long)p.b->ARM7Timestamp, p.a->ARM7.Cycles, p.b->ARM7.Cycles,
                             p.a->ARM7.Halted, p.b->ARM7.Halted);
                return 1;
            }
            if (p.a->ARM7.Halted) break;
        }
        if (const char* what = memory_differs(*p.a, *p.b)) {
            std::fprintf(stderr, "round %u: %s differ\n", round, what);
            return 1;
        }
    }
    std::fprintf(stderr, "arm7_fuzz: %u rounds, %llu slices: no difference (%llu given up: code that wrote over itself, or no code)\n", rounds,
                 (unsigned long long)steps, (unsigned long long)skipped);
    return 0;
}
