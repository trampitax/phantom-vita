// The ARM7's instructions, shared by the interpreter (arm7.cpp) and the program compiled beforehand (tools/arm7_gen.py).
#pragma once

#include <cstdint>
#include <cstring>

#include "ARM.h"
#include "ARMInterpreter.h"
#include "NDS.h"

namespace arm7 {

using melonDS::ARMv4;
using melonDS::NDS;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

#define INLINE __attribute__((always_inline)) inline
#define COLD __attribute__((noinline, cold))

constexpr u32 kN = 0x80000000u, kZ = 0x40000000u, kC = 0x20000000u, kV = 0x10000000u, kThumb = 0x20u;

INLINE u32 ror(u32 x, u32 s) { return (x >> (s & 31)) | (x << ((32 - s) & 31)); }

template <typename T>
INLINE T load(const u8* p) {
    T v;
    std::memcpy(&v, __builtin_assume_aligned(p, sizeof(T)), sizeof(T));
    return v;
}
template <typename T>
INLINE void store(u8* p, T v) {
    std::memcpy(__builtin_assume_aligned(p, sizeof(T)), &v, sizeof(T));
}

// The memory reached directly, by the address's top bits (addr >> 23): main RAM, the shared WRAM and the ARM7's own.
struct Region {
    u8* mem;
    u32 mask;
};

// What lasts for a slice and is seen by more than the code being run.
struct Machine {
    ARMv4& cpu;
    NDS& nds;
    Region map[8];
    u64 target;

    explicit Machine(ARMv4& c) : cpu(c), nds(c.NDS) {
        for (int i = 0; i < 4; i++) map[i] = {nullptr, 0};
        map[4] = map[5] = {nds.MainRAM, nds.MainRAMMask};
        if (nds.SWRAM_ARM7.Mem) map[6] = {nds.SWRAM_ARM7.Mem, nds.SWRAM_ARM7.Mask};
        else map[6] = {nds.ARM7WRAM, nds.ARM7WRAMSize - 1};
        map[7] = {nds.ARM7WRAM, nds.ARM7WRAMSize - 1};
        target = nds.ARM7Target;
    }

    // An access to anything else: by melonDS, with the time brought up to date.
    template <typename T>
    COLD u32 read_slow(u32 addr, s32 left) {
        nds.ARM7Timestamp = target - s64(left);
        if (sizeof(T) == 1) return nds.ARM7Read8(addr);
        if (sizeof(T) == 2) return nds.ARM7Read16(addr);
        return nds.ARM7Read32(addr);
    }
    template <typename T>
    COLD void write_slow(u32 addr, u32 v, s32 left) {
        nds.ARM7Timestamp = target - s64(left);
        if (sizeof(T) == 1) nds.ARM7Write8(addr, u8(v));
        else if (sizeof(T) == 2) nds.ARM7Write16(addr, u16(v));
        else nds.ARM7Write32(addr, v);
    }
    // For the compiled program: an access outside the WRAM, with the instruction's cycles in bits 32 to 62 (its code being
    // in the WRAM or the BIOS, timings 1), and in bit 63 whether the CPU has something to see to before it goes on.
    bool attention(u32 cpsr) const { return nds.ARM7Target != target || cpu.Halted || (cpu.IRQ && !(cpsr & 0x80)); }
    template <typename T>
    COLD u64 other_load(u32 addr, s32 left, u32 cpsr, int kind) {
        const u32 at = addr & ~u32(sizeof(T) - 1), r = at >> 23;
        const bool direct = r < 8 && map[r].mem;
        const u32 v = direct ? load<T>(map[r].mem + (at & map[r].mask)) : read_slow<T>(at, left);
        const s32 d = nds.ARM7MemTimings[addr >> 15][kind];
        const s32 time = addr >> 24 == 2 ? (d > 2 ? d : 2) : d + 2;
        return v | u64(u32(time)) << 32 | u64(!direct && attention(cpsr)) << 63;
    }
    template <typename T>
    COLD u32 other_store(u32 addr, u32 v, s32 left, u32 cpsr, int kind) {  // (the same, without the value: bits 0-30, 31)
        const u32 at = addr & ~u32(sizeof(T) - 1), r = at >> 23;
        const bool direct = r < 8 && map[r].mem;
        if (direct) store<T>(map[r].mem + (at & map[r].mask), T(v));
        else write_slow<T>(at, v, left);
        const s32 d = nds.ARM7MemTimings[addr >> 15][kind];
        const s32 time = addr >> 24 == 2 ? (d > 1 ? d : 1) : d + 1;
        return u32(time) | u32(!direct && attention(cpsr)) << 31;
    }
    COLD s32 jump_time(u32 addr) const { return nds.ARM7MemTimings[addr >> 15][2] + nds.ARM7MemTimings[addr >> 15][3]; }
    // One instruction by melonDS's function.
    COLD void theirs(u32 i) {
        cpu.CurInstr = i;
        if (cpu.CPSR & kThumb) melonDS::ARMInterpreter::THUMBInstrTable[(i >> 6) & 0x3FF](&cpu);
        else melonDS::ARMInterpreter::ARMInstrTable[((i >> 4) & 0xF) | ((i >> 16) & 0xFF0)](&cpu);
    }
};

// What goes from the interpreter to the compiled code and back.
struct State {
    u32 cpsr;
    s32 cycles;   // the instruction's so far (ARM::Cycles)
    s32 left;     // NDS::ARM7Target - NDS::ARM7Timestamp
    u32 code_at;  // where the last jump went (melonDS's CodeRegion and CodeCycles)
};

// The CPU at work: the instructions, for the interpreter (arm7.cpp) and for the compiled program (tools/arm7_gen.py), which
// calls them with each instruction a constant, so that the compiler does the decoding. An object of it lives on the
// stack and its address goes nowhere: the compiler keeps it in registers. So whatever is called out of line is
// Machine's, and takes what it needs by value.
template <bool kCompiled>
struct Core {
    Machine& m;
    u32* const R;
    u32 cpsr;
    s32 cycles, left;
    u32 code_at;
    bool changed = false;  // an access may have raised an IRQ, halted the CPU or moved the target
    // kCompiled: R[15], which is only stored on the way out; an access was outside the WRAM (more cycles than foreseen);
    // and the flags, each by itself (N and V: bit 31; Z: zero; C: 0 or 1), so that those nobody reads cost nothing.
    u32 pc8 = 0;
    bool far = false;
    u32 fn = 0, fz = 0, fc = 0, fv = 0;

    // the code's timings (ARM::CodeCycles: of the last jump's target, as melonDS takes them), for ARM instructions
    s32 code_n = 1, code_s = 1;
    bool code_main = false;  // ARM::CodeRegion is main RAM
    const u8* code = nullptr;
    u32 code_mask = 0, code_region = ~0u;

    INLINE explicit Core(Machine& machine) : m(machine), R(machine.cpu.R) { load_state(); }
    // (the compiled program is in the WRAM and the BIOS: all timings 1)
    INLINE Core(Machine& machine, const State& s)
        : m(machine), R(machine.cpu.R), cpsr(s.cpsr), cycles(0), left(s.left), code_at(s.code_at) {
        fn = cpsr, fz = ~cpsr & kZ, fc = (cpsr >> 29) & 1, fv = cpsr << 3;
    }
    INLINE void give(State& s) {
        R[15] = pc8;
        s = {flags(), cycles, left, code_at};
    }

    INLINE u32 flags() const {  // the whole CPSR
        if (!kCompiled) return cpsr;
        return (cpsr & 0x0FFFFFFF) | (fn & kN) | (fz == 0 ? kZ : 0) | fc << 29 | (fv >> 31) << 28;
    }
    INLINE bool carry_flag() const { return kCompiled ? fc != 0 : (cpsr & kC) != 0; }

    // From melonDS's own state to ours, and back.
    INLINE void load_state() {
        cpsr = m.cpu.CPSR;
        cycles = m.cpu.Cycles;
        m.target = m.nds.ARM7Target;
        left = s32(m.target - m.nds.ARM7Timestamp);
        code_at = u32(m.cpu.CodeCycles) << 15;
        load_timings();
        code_region = ~0u;
    }
    INLINE void load_timings() {
        const u8* t = m.nds.ARM7MemTimings[code_at >> 15];
        code_n = t[2];
        code_s = t[3];
        code_main = code_at >> 24 == 0x02;
    }
    INLINE void save_state() {
        m.cpu.CPSR = cpsr;
        m.cpu.Cycles = cycles;
        m.cpu.CodeRegion = code_at >> 24;
        m.cpu.CodeCycles = s32(code_at >> 15);
        m.nds.ARM7Timestamp = m.target - s64(left);
    }

    INLINE u32 reg(u32 n) const { return kCompiled && n == 15 ? pc8 : R[n]; }

    // The instructions at addr and after it.
    INLINE void find_code(u32 addr) {
        code_region = addr >> 23;
        if (addr < 0x4000) code = m.nds.GetARM7BIOS().data(), code_mask = 0x3FFF;
        else if (code_region < 8) code = m.map[code_region].mem, code_mask = m.map[code_region].mask;
        else code = nullptr;
        code_mask &= ~3u;
    }

    INLINE void jump(u32 addr) {  // ARMv4::JumpTo, to ARM code
        addr &= ~3u;
        code_at = addr;
        if (kCompiled) {
            pc8 = addr + 4;
            cycles += __builtin_expect(addr >> 24 == 3 || addr < 0x4000, 1) ? 2 : m.jump_time(addr);
            return;
        }
        R[15] = addr + 4;
        load_timings();
        cycles += code_n + code_s;
        if (addr >> 23 != code_region || code_region == 0) find_code(addr);
    }

    // ---- memory -------------------------------------------------------------------------------------------------

    template <typename T>
    INLINE u32 read_slow(u32 addr) {
        changed = true;
        return m.template read_slow<T>(addr, left);
    }
    template <typename T>
    INLINE void write_slow(u32 addr, u32 v) {
        changed = true;
        m.template write_slow<T>(addr, v, left);
    }
    template <typename T>
    INLINE u32 read(u32 addr) {
        addr &= ~u32(sizeof(T) - 1);
        const u32 r = addr >> 23;
        if (__builtin_expect(r < 8 && m.map[r].mem, 1)) return load<T>(m.map[r].mem + (addr & m.map[r].mask));
        return read_slow<T>(addr);
    }
    template <typename T>
    INLINE void write(u32 addr, u32 v) {
        addr &= ~u32(sizeof(T) - 1);
        const u32 r = addr >> 23;
        if (__builtin_expect(r < 8 && m.map[r].mem, 1)) store<T>(m.map[r].mem + (addr & m.map[r].mask), T(v));
        else write_slow<T>(addr, v);
    }
    // an access's cycles: kind 0 8 and 16 bits, 2 32 bits, 3 the next ones of an LDM or STM
    INLINE s32 timing(u32 addr, int kind) const {
        return addr >> 24 == 3 ? 1 : m.nds.ARM7MemTimings[addr >> 15][kind];  // (the WRAM's are all 1)
    }

    static INLINE s32 max(s32 a, s32 b) { return a > b ? a : b; }
    // ARMv4::AddCycles_CDI and _CD: a load's, and a store's, with data's cycles and address
    INLINE void cycles_load(u32 addr, s32 d) {
        s32 c = code_n;
        if (addr >> 24 == 0x02) {
            if (code_main) cycles += c + d;
            else c++, cycles += max(c + d - 3, max(c, d));
        } else if (code_main) {
            d++;
            cycles += max(c + d - 3, max(c, d));
        } else {
            cycles += c + d + 1;
        }
    }
    INLINE void cycles_store(u32 addr, s32 d) {
        const s32 c = code_n;
        if ((addr >> 24 == 0x02) != code_main) cycles += max(c + d - 3, max(c, d));
        else cycles += c + d;
    }

    // A load or a store with its cycles.
    template <typename T>
    INLINE u32 load_timed(u32 addr, int kind) {
        if (kCompiled) {
            if (__builtin_expect(addr >> 24 == 3, 1)) {
                const Region& r = m.map[addr >> 23];
                cycles += 3;
                return load<T>(r.mem + (addr & ~u32(sizeof(T) - 1) & r.mask));
            }
            R[15] = pc8;  // (melonDS looks at it)
            const u64 f = m.template other_load<T>(addr, left, cpsr, kind);
            far = true;
            changed = f >> 63;
            cycles += s32(u32(f >> 32) & 0x7FFFFFFF);
            return u32(f);
        }
        const u32 v = read<T>(addr);
        cycles_load(addr, timing(addr, kind));
        return v;
    }
    template <typename T>
    INLINE void store_timed(u32 addr, u32 v, int kind) {
        if (kCompiled) {
            if (__builtin_expect(addr >> 24 == 3, 1)) {
                const Region& r = m.map[addr >> 23];
                cycles += 2;
                store<T>(r.mem + (addr & ~u32(sizeof(T) - 1) & r.mask), T(v));
                return;
            }
            R[15] = pc8;
            const u32 f = m.template other_store<T>(addr, v, left, cpsr, kind);
            far = true;
            changed = f >> 31;
            cycles += s32(f & 0x7FFFFFFF);
            return;
        }
        write<T>(addr, v);
        cycles_store(addr, timing(addr, kind));
    }

    // ---- the rest of the state -----------------------------------------------------------------------------------

    INLINE void set_nz(u32 v) {
        if (kCompiled) fn = fz = v;
        else cpsr = (cpsr & ~(kN | kZ)) | (v & kN) | (v == 0 ? kZ : 0);
    }
    INLINE void set_c(bool c) {
        if (kCompiled) fc = c;
        else cpsr = c ? cpsr | kC : cpsr & ~kC;
    }
    INLINE void set_nzcv(u32 v, bool c, u32 overflow) {  // overflow: in bit 31
        if (kCompiled) fn = fz = v, fc = c, fv = overflow;
        else cpsr = (cpsr & ~(kN | kZ | kC | kV)) | (v & kN) | (v == 0 ? kZ : 0) | (c ? kC : 0) | ((overflow >> 31) << 28);
    }

    INLINE bool passes(u32 cond) const {
        if (kCompiled) {
            const bool z = fz == 0, ge = s32(fn ^ fv) >= 0;
            switch (cond) {
            case 0x0: return z;
            case 0x1: return !z;
            case 0x2: return fc;
            case 0x3: return !fc;
            case 0x4: return fn >> 31;
            case 0x5: return !(fn >> 31);
            case 0x6: return fv >> 31;
            case 0x7: return !(fv >> 31);
            case 0x8: return fc && !z;
            case 0x9: return !fc || z;
            case 0xA: return ge;
            case 0xB: return !ge;
            case 0xC: return !z && ge;
            case 0xD: return z || !ge;
            case 0xE: return true;
            default: return false;
            }
        }
        return (ARMv4::ConditionTable[cond] >> (cpsr >> 28)) & 1;
    }

    INLINE void theirs(u32 i) {  // (the interpreter's only)
        save_state();
        m.theirs(i);
        load_state();
        changed = true;
    }

    // ---- instructions: false if not one for us (nothing done yet) --------------------------------------------------

    INLINE u32 shift_by_imm(u32 i, u32 x) const {
        const u32 s = (i >> 7) & 0x1F;
        switch ((i >> 5) & 3) {
        case 0: return x << s;
        case 1: return s ? x >> s : 0;
        case 2: return u32(s32(x) >> (s ? s : 31));
        default: return s ? ror(x, s) : (x >> 1) | u32(carry_flag()) << 31;
        }
    }
    INLINE u32 shift_by_imm_carry(u32 i, u32 x, bool& carry) const {
        const u32 s = (i >> 7) & 0x1F;
        switch ((i >> 5) & 3) {
        case 0:
            if (s) carry = (x >> (32 - s)) & 1;
            return x << s;
        case 1:
            carry = (x >> ((s - 1) & 31)) & 1;
            return s ? x >> s : 0;
        case 2:
            carry = (x >> ((s - 1) & 31)) & 1;
            return u32(s32(x) >> (s ? s : 31));
        default:
            if (!s) {
                const u32 r = (x >> 1) | u32(carry_flag()) << 31;
                carry = x & 1;
                return r;
            }
            carry = (x >> (s - 1)) & 1;
            return ror(x, s);
        }
    }
    INLINE u32 shift_by_reg(u32 i, u32 x, u32 s, bool& carry) const {
        if (s == 0) return x;
        switch ((i >> 5) & 3) {
        case 0:
            carry = s <= 32 ? (x >> (32 - s)) & 1 : 0;
            return s < 32 ? x << s : 0;
        case 1:
            carry = s <= 32 ? (x >> (s - 1)) & 1 : 0;
            return s < 32 ? x >> s : 0;
        case 2:
            carry = (x >> (s < 32 ? s - 1 : 31)) & 1;
            return u32(s32(x) >> (s < 32 ? s : 31));
        default:
            carry = (x >> ((s - 1) & 31)) & 1;
            return ror(x, s);
        }
    }

    // A data processing instruction, its second operand worked out (carry: the shifter's).
    INLINE bool alu(u32 i, u32 b, bool carry) {
        const u32 a = reg((i >> 16) & 0xF), rd = (i >> 12) & 0xF;
        const bool c = carry_flag();
        u32 v;
        if (i & (1 << 20)) {
            auto logical = [&](u32 r) {
                if (kCompiled) fn = fz = r, fc = carry;
                else cpsr = (cpsr & ~(kN | kZ | kC)) | (r & kN) | (r == 0 ? kZ : 0) | (carry ? kC : 0);
                return r;
            };
            auto add = [&](u32 x, u32 y, u32 k) {
                const u64 full = u64(x) + y + k;
                const u32 r = u32(full);
                set_nzcv(r, full >> 32, ~(x ^ y) & (x ^ r));
                return r;
            };
            switch ((i >> 21) & 0xF) {
            case 0x0: v = logical(a & b); break;
            case 0x1: v = logical(a ^ b); break;
            case 0x2: v = add(a, ~b, 1); break;
            case 0x3: v = add(b, ~a, 1); break;
            case 0x4: v = add(a, b, 0); break;
            case 0x5: v = add(a, b, c); break;
            case 0x6: v = add(a, ~b, c); break;
            case 0x7: v = add(b, ~a, c); break;
            case 0x8: logical(a & b); return true;
            case 0x9: logical(a ^ b); return true;
            case 0xA: add(a, ~b, 1); return true;
            case 0xB: add(a, b, 0); return true;
            case 0xC: v = logical(a | b); break;
            case 0xD: v = logical(b); break;
            case 0xE: v = logical(a & ~b); break;
            default: v = logical(~b); break;
            }
            R[rd] = v;  // (rd 15, which restores the CPSR, is not for us)
            return true;
        }
        switch ((i >> 21) & 0xF) {
        case 0x0: v = a & b; break;
        case 0x1: v = a ^ b; break;
        case 0x2: v = a - b; break;
        case 0x3: v = b - a; break;
        case 0x4: v = a + b; break;
        case 0x5: v = a + b + c; break;
        case 0x6: v = a - b - !c; break;
        case 0x7: v = b - a - !c; break;
        case 0xC: v = a | b; break;
        case 0xD: v = b; break;
        case 0xE: v = a & ~b; break;
        default: v = ~b; break;  // 0xF (8 to 0xB are others' without the S bit, and sent elsewhere)
        }
        if (__builtin_expect(rd == 15, 0)) jump(v);
        else R[rd] = v;
        return true;
    }

    // BX, MRS and MSR of the CPSR.
    INLINE bool misc(u32 i) {
        if ((i & 0x0FFFFFF0) == 0x012FFF10) {
            const u32 to = reg(i & 0xF);
            if (to & 1) return false;
            jump(to);
            return true;
        }
        if ((i & 0x0FFF0FFF) == 0x010F0000 && (i >> 12 & 0xF) != 15) {
            R[(i >> 12) & 0xF] = flags();
            cycles += code_s;
            return true;
        }
        return false;
    }
    INLINE bool msr(u32 i, u32 v) {  // (both forms, to the CPSR)
        u32 mask = 0;
        if (i & (1 << 16)) mask |= 0x000000FF;
        if (i & (1 << 17)) mask |= 0x0000FF00;
        if (i & (1 << 18)) mask |= 0x00FF0000;
        if (i & (1 << 19)) mask |= 0xFF000000;
        mask &= 0xFFFFFFDF;
        if ((cpsr & 0x1F) == 0x10) mask &= 0xFFFFFF00;
        const u32 was = flags(), to = (was & ~mask) | ((v | 0x10) & mask);
        if ((to ^ was) & 0x1F) return false;  // another mode: other registers
        cpsr = to;
        if (kCompiled) fn = to, fz = ~to & kZ, fc = (to >> 29) & 1, fv = to << 3;
        cycles += code_s;
        changed = kCompiled ? m.cpu.IRQ && !(to & 0x80) : true;  // (IRQs may be let in)
        return true;
    }

    INLINE s32 multiply_cycles(u32 rs, bool is_signed) const {
        if (is_signed) rs ^= u32(s32(rs) >> 31);
        return rs >> 8 == 0 ? 1 : rs >> 16 == 0 ? 2 : rs >> 24 == 0 ? 3 : 4;
    }
    INLINE bool multiply(u32 i) {
        const u32 rm = reg(i & 0xF), rs = reg((i >> 8) & 0xF), hi = (i >> 16) & 0xF, lo = (i >> 12) & 0xF;
        if (hi == 15 || lo == 15) return false;
        if (!(i & (1 << 23))) {
            if (i & (1 << 22)) return false;
            u32 r = rm * rs;
            s32 c = multiply_cycles(rs, true);
            if (i & (1 << 21)) r += R[lo], c++;
            R[hi] = r;
            if (i & (1 << 20)) set_nz(r), set_c(false);
            cycles += code_n + c;
            return true;
        }
        const bool is_signed = i & (1 << 22);
        u64 r = is_signed ? u64(s64(s32(rm)) * s32(rs)) : u64(rm) * rs;
        if (i & (1 << 21)) r += u64(R[lo]) | u64(R[hi]) << 32;
        R[lo] = u32(r);
        R[hi] = u32(r >> 32);
        if (i & (1 << 20)) {
            if (kCompiled) fn = u32(r >> 32), fz = u32(r >> 32) | u32(r), fc = 0;
            else cpsr = (cpsr & ~(kN | kZ | kC)) | (u32(r >> 32) & kN) | (r == 0 ? kZ : 0);
        }
        cycles += code_n + multiply_cycles(rs, is_signed) + 1;
        return true;
    }

    // LDRH, STRH, LDRSB, LDRSH.
    INLINE bool halfword(u32 i) {
        const u32 rn = (i >> 16) & 0xF, rd = (i >> 12) & 0xF, kind = (i >> 5) & 3;
        const bool is_load = i & (1 << 20), pre = i & (1 << 24), back = !pre || (i & (1 << 21));
        if (rd == 15 || (rn == 15 && back) || (!is_load && kind != 1)) return false;
        if (!pre && (i & (1 << 21))) return false;  // (undefined)
        u32 offset = i & (1 << 22) ? (i & 0xF) | ((i >> 4) & 0xF0) : reg(i & 0xF);
        if (!(i & (1 << 23))) offset = 0u - offset;
        const u32 base = reg(rn), addr = pre ? base + offset : base;
        if (is_load) {
            if (back) R[rn] = base + offset;
            u32 v;
            if (kind == 2) v = u32(s32(s8(load_timed<u8>(addr, 0))));
            else {
                v = load_timed<u16>(addr, 0);
                if (kind == 3) v = u32(s32(s16(v)));
            }
            R[rd] = v;
        } else {
            store_timed<u16>(addr, reg(rd), 0);
            if (back) R[rn] = base + offset;
        }
        return true;
    }

    // LDR, STR, LDRB, STRB.
    INLINE bool transfer(u32 i, u32 offset) {
        const u32 rn = (i >> 16) & 0xF, rd = (i >> 12) & 0xF;
        const bool pre = i & (1 << 24), back = !pre || (i & (1 << 21)), byte = i & (1 << 22);
        if ((rn == 15 && back) || (rd == 15 && byte)) return false;
        if (!(i & (1 << 23))) offset = 0u - offset;
        const u32 base = reg(rn), addr = pre ? base + offset : base;
        if (i & (1 << 20)) {
            u32 v;
            if (byte) v = load_timed<u8>(addr, 0);
            else v = ror(load_timed<u32>(addr, 2), (addr & 3) << 3);
            if (back) R[rn] = base + offset;
            if (rd == 15) jump(v);
            else R[rd] = v;
        } else {
            if (byte) store_timed<u8>(addr, reg(rd), 0);
            else store_timed<u32>(addr, reg(rd) + (rd == 15 ? 4 : 0), 2);
            if (back) R[rn] = base + offset;
        }
        return true;
    }

    INLINE bool block(u32 i) {
        const u32 rn = (i >> 16) & 0xF, list = i & 0xFFFF;
        if ((i & (1 << 22)) || list == 0 || rn == 15) return false;
        const u32 old = R[rn], size = 4 * u32(__builtin_popcount(list));
        const bool up = i & (1 << 23), back = i & (1 << 21);
        bool pre = i & (1 << 24);
        u32 at = old;
        if (!up) at -= size, pre = !pre;
        const u32 end = up ? old + size : at;  // what is written back
        if (pre) at += 4;
        const u32 first = at;
        if (kCompiled) {
            // (as below, in the WRAM and without a wrap in it, which is nearly always; if not, the interpreter's)
            const u32 a = first & ~3u, region = a >> 23, in = a & m.map[region & 7].mask;
            if (__builtin_expect(region >> 1 != 3 || (a + size - 1) >> 23 != region ||
                                 in + size > m.map[region & 7].mask + 1, 0)) return false;
            u8* const p = m.map[region & 7].mem + in;
            u32 k = 0;
            if (i & (1 << 20)) {
                const u32 pc = list & 0x8000 ? load<u32>(p + size - 4) : 0;
                if ((list & 0x8000) && pc >> 24 != 3 && pc >= 0x4000) return false;  // (its timings count)
#pragma GCC unroll 16
                for (u32 r = 0; r < 15; r++)
                    if (list & (1u << r)) R[r] = load<u32>(p + k), k += 4;
                if (back && !(list & (1u << rn))) R[rn] = end;
                if (list & 0x8000) jump(pc);
                cycles += s32(size / 4) + 2;
            } else {
                if (!up && back) R[rn] = end;
#pragma GCC unroll 16
                for (u32 r = 0; r < 16; r++)
                    if (list & (1u << r)) {
                        store<u32>(p + k, r != rn ? reg(r) : k == 0 ? old : first + k);
                        k += 4;
                    }
                if (up && back) R[rn] = end;
                cycles += s32(size / 4) + 1;
            }
            return true;
        }
        s32 d = timing(first & ~3u, 2);
        if (i & (1 << 20)) {
            for (u32 l = list & 0x7FFF; l; l &= l - 1, at += 4) {
                R[__builtin_ctz(l)] = read<u32>(at);
                if (at != first) d += timing(at & ~3u, 3);
            }
            u32 pc = 0;
            if (list & 0x8000) {
                pc = read<u32>(at);
                if (at != first) d += timing(at & ~3u, 3);
            }
            if (back && !(list & (1u << rn))) R[rn] = end;
            if (list & 0x8000) jump(pc);
            cycles_load(first, d);  // (after the jump, as melonDS counts it)
        } else {
            if (!up && back) R[rn] = end;
            for (u32 l = list; l; l &= l - 1, at += 4) {
                const u32 r = u32(__builtin_ctz(l));
                // (the base register: as it was if it is the first stored, and the address itself after that)
                write<u32>(at, r != rn ? reg(r) : l == list ? old : at);
                if (at != first) d += timing(at & ~3u, 3);
            }
            if (up && back) R[rn] = end;
            cycles_store(first, d);
        }
        return true;
    }

    INLINE bool arm(u32 i) {
        switch ((i >> 25) & 7) {
        case 0: {
            if ((i & 0x90) == 0x90) {
                if (i & 0x60) return halfword(i);
                return (i & 0x01000000) ? false : multiply(i);
            }
            const bool s = i & (1 << 20);
            if (!s && (i & 0x01800000) == 0x01000000) {
                if ((i & 0x0FF000F0) == 0x01200000) return msr(i, reg(i & 0xF));
                return misc(i);
            }
            if (s && (i & 0xF000) == 0xF000) return false;
            bool carry = carry_flag();
            if (i & 0x10) {
                const u32 rm = i & 0xF;
                const u32 b = shift_by_reg(i, reg(rm) + (rm == 15 ? 4 : 0), reg((i >> 8) & 0xF) & 0xFF, carry);
                cycles += code_n + 1;
                return alu(i, b, carry);
            }
            cycles += code_s;
            if (s) {
                const u32 b = shift_by_imm_carry(i, reg(i & 0xF), carry);
                return alu(i, b, carry);
            }
            return alu(i, shift_by_imm(i, reg(i & 0xF)), carry);
        }
        case 1: {
            const bool s = i & (1 << 20);
            const u32 turn = (i >> 7) & 0x1E, b = ror(i & 0xFF, turn);
            if (!s && (i & 0x01800000) == 0x01000000) return (i & 0x0FF00000) == 0x03200000 ? msr(i, b) : false;
            if (s && (i & 0xF000) == 0xF000) return false;
            cycles += code_s;
            return alu(i, b, turn ? b >> 31 : carry_flag());
        }
        case 2: return transfer(i, i & 0xFFF);
        case 3: return (i & 0x10) ? false : transfer(i, shift_by_imm(i, reg(i & 0xF)));
        case 4: return block(i);
        case 5: {
            const u32 pc = reg(15);
            if (i & (1 << 24)) R[14] = pc - 4;
            jump(pc + u32(s32(i << 8) >> 6));
            return true;
        }
        default: return false;
        }
    }
    // The same, of one kind: the bits of the instruction in `Mask` are `Bits`. The compiler cuts each kind down once, and
    // only what is left goes to every place it is called from (all of arm() in each took it over 20 minutes).
    template <u32 Bits, u32 Mask>
    INLINE bool arm_as(u32 i) {
        return arm((i & ~Mask) | Bits);
    }
};

// ---- the compiled program ----

// Runs from its entry number `entry` on, up to where it knows no further, or cannot finish a block of instructions within
// the slice: the interpreter goes on from there, with one instruction at least if nothing was done. True: an instruction
// left `changed` set: what follows one is still to be done, its cycles too.
using Block = bool (*)(Machine& m, State& s, u32 entry);

// A piece of it: where it can be entered, and the code it was made from, which has to be in memory for it to be used.
struct Piece {
    Block run;
    const u32* entries;  // count of them, then each
    const u32* code;     // {address, count, words...}..., 0
};
extern const Piece kPieces[];
extern const int kPieceCount;

}  // namespace arm7
