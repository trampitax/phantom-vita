#include "arm7.hpp"
#include "../play/profile.hpp"

#include "core.hpp"

namespace arm7 {

namespace {

// ---- the compiled program's pieces, by address ----

constexpr u64 kCheckEvery = 8 * 560190;  // eight frames, in the ARM7's cycles
constexpr u32 kWram = 0x037F8000u, kWramWords = 0x18000 / 4, kBiosWords = 0x4000 / 4;
struct Entry {
    u16 piece;  // plus one; 0: none, or not what is in memory
    u16 entry;
} g_at[kBiosWords + kWramWords];  // what is entered at each address
bool g_use = true;
int g_in_memory = 0;  // how many pieces were the memory's, the last time
struct {
    const NDS* nds = nullptr;
    const u8* mem = nullptr;
    u32 mask = 0;
    u64 time = 0;
} g_checked;  // when the pieces were last compared with the memory

INLINE u32 slot(u32 pc) {
    if (pc - kWram < kWramWords * 4) return kBiosWords + (pc - kWram) / 4;
    return pc < 0x4000 ? pc / 4 : 0;  // (0: the reset vector, never run)
}

// Compares each piece's code with the memory, now and then: the program is copied there at the start, and stays.
COLD void check_pieces(Machine& m) {
    g_in_memory = 0;
    for (int p = 0; p < kPieceCount; p++) {
        bool same = true;
        for (const u32* c = kPieces[p].code; same && c[1]; c += 2 + c[1]) {
            const u32 at = c[0];
            const Region& r = m.map[at >> 23];
            const u8* const mem = at < 0x4000 ? m.nds.GetARM7BIOS().data() + at : r.mem + (at & r.mask);
            same = std::memcmp(mem, c + 2, 4 * c[1]) == 0;
        }
        g_in_memory += same;
        const u32* e = kPieces[p].entries;
        for (u32 i = 1; i <= e[0]; i++) g_at[slot(e[i])] = {u16(same ? p + 1 : 0), u16(i - 1)};
    }
    g_checked = {&m.nds, m.nds.SWRAM_ARM7.Mem, m.nds.SWRAM_ARM7.Mask, m.nds.ARM7Timestamp};
}

// Until the target, or a halt.
void run(Machine& m) {
    NDS& nds = m.nds;
    ARMv4& cpu = m.cpu;
    if (g_use && (nds.ARM7Timestamp - g_checked.time >= kCheckEvery || g_checked.nds != &nds || g_checked.mem != nds.SWRAM_ARM7.Mem ||
                  g_checked.mask != nds.SWRAM_ARM7.Mask))  // (time gone back, by a state loaded, is a long time too)
        check_pieces(m);
    Core<false> c(m);
    c.changed = true;  // (an IRQ may wait since before)
    do {
        if (__builtin_expect(c.cpsr & kThumb, 0)) {
            const u32 pc = c.R[15] - 2;
            c.R[15] += 2;
            c.theirs(nds.ARM7Read16(pc));
        } else {
            u32 pc = c.R[15] - 4;
            Entry at = g_use && !c.changed ? g_at[slot(pc)] : Entry{};
            if (at.piece && c.code_n == 1 && c.code_s == 1 && !c.code_main) {
                // From piece to piece, for as long as they have something for where the last one left. (They never go over to
                // Thumb, and whatever has a piece has all timings 1.)
                State s{c.cpsr, 0, c.left, c.code_at};
                do {
                    const s32 before = s.left;
                    c.changed = kPieces[at.piece - 1].run(m, s, at.entry);
                    if (s.left == before) break;  // (the interpreter's, or `changed`)
                    at = g_at[slot(c.R[15] - 4)];
                } while (!c.changed && s.left > 0 && at.piece);
                if (c.changed || s.left != c.left) {
                    c.cpsr = s.cpsr, c.cycles = s.cycles, c.left = s.left, c.code_at = s.code_at;
                    c.load_timings();
                    c.code_region = ~0u;
                    if (!c.changed && c.left <= 0) break;
                    pc = c.R[15] - 4;
                }
            }
            if (!c.changed) {
                c.R[15] = pc + 8;
                if (__builtin_expect(pc >> 23 != c.code_region, 0)) c.find_code(pc);
                const u32 i = __builtin_expect(c.code != nullptr, 1) ? load<u32>(c.code + (pc & c.code_mask))
                                                                     : nds.ARM7Read32(pc);
                const u32 cond = i >> 28;
                if (cond != 0xE && !c.passes(cond)) c.cycles += c.code_s;
                else if (__builtin_expect(!c.arm(i), 0)) c.theirs(i);
            }
        }
        if (c.changed) {
            c.changed = false;
            if (nds.ARM7Target != m.target) {
                c.left += s32(nds.ARM7Target - m.target);
                m.target = nds.ARM7Target;
            }
            if (cpu.Halted) {
                if (cpu.Halted == 1 && c.left > 0) c.left = 0;
                break;  // (with the instruction's cycles still to be counted, as melonDS leaves them)
            }
            if (cpu.IRQ && !(c.cpsr & 0x80)) {
                c.save_state();
                cpu.TriggerIRQ();
                c.load_state();
            }
        }
        c.left -= c.cycles;
        c.cycles = 0;
    } while (c.left > 0);
    c.save_state();
    // what melonDS has fetched by now (the next two instructions)
    if (c.cpsr & kThumb) {
        cpu.NextInstr[0] = nds.ARM7Read16(c.R[15] - 2);
        cpu.NextInstr[1] = nds.ARM7Read16(c.R[15]);
    } else {
        const u32 pc = c.R[15] - 4;
        c.find_code(pc);
        if (c.code && (pc + 4) >> 23 == c.code_region) {
            cpu.NextInstr[0] = load<u32>(c.code + (pc & c.code_mask));
            cpu.NextInstr[1] = load<u32>(c.code + ((pc + 4) & c.code_mask));
        } else {
            cpu.NextInstr[0] = nds.ARM7Read32(pc);
            cpu.NextInstr[1] = nds.ARM7Read32(pc + 4);
        }
    }
}

}  // namespace

void use_compiled(bool on) { g_use = on && kPieceCount > 0; }
int compiled_pieces() { return kPieceCount; }
int pieces_in_memory() { return g_in_memory; }

void execute(ARMv4& cpu) {
    NDS& nds = cpu.NDS;
    if (cpu.Halted) {
        if (cpu.Halted == 2) {
            cpu.Halted = 0;
        } else if (nds.HaltInterrupted(1)) {
            cpu.Halted = 0;
            if (nds.IME[1] & 1) cpu.TriggerIRQ();
        } else {
            nds.ARM7Timestamp = nds.ARM7Target;
            return;
        }
    }
    if (nds.ARM7Timestamp >= nds.ARM7Target) return;
    Machine m(cpu);
    const profile::Phase phase("the ARM7 (sound, touch, the system's other half)");
    run(m);
    if (cpu.Halted == 2) cpu.Halted = 0;
}

}  // namespace arm7
