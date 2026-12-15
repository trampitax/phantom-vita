#include "arm7.hpp"

#include <cstdint>
#include <cstring>

#include "ARM.h"
#include "ARMInterpreter.h"
#include "NDS.h"

namespace arm7 {

namespace {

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

struct Core {
    ARMv4& cpu;
    NDS& nds;
    u32* const R;
    Region map[8];

    u32 cpsr;
    s32 cycles;  // the instruction's so far (ARM::Cycles)
    s32 left;    // NDS::ARM7Target - NDS::ARM7Timestamp
    u64 target;
    bool changed = false;  // an access may have raised an IRQ, halted the CPU or moved the target

    // the code's timings (ARM::CodeCycles: of the last jump's target, as melonDS takes them), for ARM instructions
    s32 code_n, code_s;
    bool code_main;  // ARM::CodeRegion is main RAM
    const u8* code = nullptr;
    u32 code_mask = 0, code_region = ~0u;

    explicit Core(ARMv4& c) : cpu(c), nds(c.NDS), R(c.R) {
        for (int i = 0; i < 4; i++) map[i] = {nullptr, 0};
        map[4] = map[5] = {nds.MainRAM, nds.MainRAMMask};
        if (nds.SWRAM_ARM7.Mem) map[6] = {nds.SWRAM_ARM7.Mem, nds.SWRAM_ARM7.Mask};
        else map[6] = {nds.ARM7WRAM, nds.ARM7WRAMSize - 1};
        map[7] = {nds.ARM7WRAM, nds.ARM7WRAMSize - 1};
        load_state();
    }

    // From melonDS's own state to ours, and back.
    INLINE void load_state() {
        cpsr = cpu.CPSR;
        cycles = cpu.Cycles;
        target = nds.ARM7Target;
        left = s32(target - nds.ARM7Timestamp);
        load_timings();
        code_region = ~0u;
    }
    INLINE void load_timings() {
        const u8* t = nds.ARM7MemTimings[cpu.CodeCycles];
        code_n = t[2];
        code_s = t[3];
        code_main = cpu.CodeRegion == 0x02;
    }
    INLINE void save_state() {
        cpu.CPSR = cpsr;
        cpu.Cycles = cycles;
        nds.ARM7Timestamp = target - s64(left);
    }

    // The instructions at addr and after it.
    INLINE void find_code(u32 addr) {
        code_region = addr >> 23;
        if (addr < 0x4000) code = nds.GetARM7BIOS().data(), code_mask = 0x3FFF;
        else if (code_region < 8) code = map[code_region].mem, code_mask = map[code_region].mask;
        else code = nullptr;
        code_mask &= ~3u;
    }

    INLINE void jump(u32 addr) {  // ARMv4::JumpTo, to ARM code
        addr &= ~3u;
        R[15] = addr + 4;
        cpu.CodeRegion = addr >> 24;
        cpu.CodeCycles = addr >> 15;
        load_timings();
        cycles += code_n + code_s;
        if (addr >> 23 != code_region || code_region == 0) find_code(addr);
    }

    // ---- memory -------------------------------------------------------------------------------------------------

    template <typename T>
    COLD u32 read_slow(u32 addr) {
        nds.ARM7Timestamp = target - s64(left);
        changed = true;
        if (sizeof(T) == 1) return nds.ARM7Read8(addr);
        if (sizeof(T) == 2) return nds.ARM7Read16(addr);
        return nds.ARM7Read32(addr);
    }
    template <typename T>
    COLD void write_slow(u32 addr, u32 v) {
        nds.ARM7Timestamp = target - s64(left);
        changed = true;
        if (sizeof(T) == 1) nds.ARM7Write8(addr, u8(v));
        else if (sizeof(T) == 2) nds.ARM7Write16(addr, u16(v));
        else nds.ARM7Write32(addr, v);
    }
    template <typename T>
    INLINE u32 read(u32 addr) {
        addr &= ~u32(sizeof(T) - 1);
        const u32 r = addr >> 23;
        if (__builtin_expect(r < 8 && map[r].mem, 1)) return load<T>(map[r].mem + (addr & map[r].mask));
        return read_slow<T>(addr);
    }
    template <typename T>
    INLINE void write(u32 addr, u32 v) {
        addr &= ~u32(sizeof(T) - 1);
        const u32 r = addr >> 23;
        if (__builtin_expect(r < 8 && map[r].mem, 1)) store<T>(map[r].mem + (addr & map[r].mask), T(v));
        else write_slow<T>(addr, v);
    }
    // an access's cycles: kind 0 8 and 16 bits, 2 32 bits, 3 the next ones of an LDM or STM
    INLINE s32 timing(u32 addr, int kind) const { return nds.ARM7MemTimings[addr >> 15][kind]; }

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

    // ---- the rest of the state -----------------------------------------------------------------------------------

    INLINE void set_nz(u32 v) { cpsr = (cpsr & ~(kN | kZ)) | (v & kN) | (v == 0 ? kZ : 0); }
    INLINE void set_c(bool c) { cpsr = c ? cpsr | kC : cpsr & ~kC; }
    INLINE void set_nzcv(u32 v, bool c, u32 overflow) {  // overflow: in bit 31
        cpsr = (cpsr & ~(kN | kZ | kC | kV)) | (v & kN) | (v == 0 ? kZ : 0) | (c ? kC : 0) | ((overflow >> 31) << 28);
    }

    INLINE bool passes(u32 cond) const { return (ARMv4::ConditionTable[cond] >> (cpsr >> 28)) & 1; }

    // One instruction by melonDS's function.
    COLD void theirs(u32 i) {
        save_state();
        cpu.CurInstr = i;
        if (cpsr & kThumb) melonDS::ARMInterpreter::THUMBInstrTable[(i >> 6) & 0x3FF](&cpu);
        else melonDS::ARMInterpreter::ARMInstrTable[((i >> 4) & 0xF) | ((i >> 16) & 0xFF0)](&cpu);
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
        default: return s ? ror(x, s) : (x >> 1) | ((cpsr & kC) << 2);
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
                const u32 r = (x >> 1) | ((cpsr & kC) << 2);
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
        const u32 a = R[(i >> 16) & 0xF], rd = (i >> 12) & 0xF;
        const bool c = cpsr & kC;
        u32 v;
        if (i & (1 << 20)) {
            auto logical = [&](u32 r) {
                cpsr = (cpsr & ~(kN | kZ | kC)) | (r & kN) | (r == 0 ? kZ : 0) | (carry ? kC : 0);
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
            const u32 to = R[i & 0xF];
            if (to & 1) return false;
            jump(to);
            return true;
        }
        if ((i & 0x0FFF0FFF) == 0x010F0000 && (i >> 12 & 0xF) != 15) {
            R[(i >> 12) & 0xF] = cpsr;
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
        const u32 to = (cpsr & ~mask) | ((v | 0x10) & mask);
        if ((to ^ cpsr) & 0x1F) return false;  // another mode: other registers
        cpsr = to;
        cycles += code_s;
        changed = true;  // (IRQs may be let in)
        return true;
    }

    INLINE s32 multiply_cycles(u32 rs, bool is_signed) const {
        if (is_signed) rs ^= u32(s32(rs) >> 31);
        return rs >> 8 == 0 ? 1 : rs >> 16 == 0 ? 2 : rs >> 24 == 0 ? 3 : 4;
    }
    INLINE bool multiply(u32 i) {
        const u32 rm = R[i & 0xF], rs = R[(i >> 8) & 0xF], hi = (i >> 16) & 0xF, lo = (i >> 12) & 0xF;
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
        if (i & (1 << 20)) cpsr = (cpsr & ~(kN | kZ | kC)) | (u32(r >> 32) & kN) | (r == 0 ? kZ : 0);
        cycles += code_n + multiply_cycles(rs, is_signed) + 1;
        return true;
    }

    // LDRH, STRH, LDRSB, LDRSH.
    INLINE bool halfword(u32 i) {
        const u32 rn = (i >> 16) & 0xF, rd = (i >> 12) & 0xF, kind = (i >> 5) & 3;
        const bool is_load = i & (1 << 20), pre = i & (1 << 24), back = !pre || (i & (1 << 21));
        if (rd == 15 || (rn == 15 && back) || (!is_load && kind != 1)) return false;
        if (!pre && (i & (1 << 21))) return false;  // (undefined)
        u32 offset = i & (1 << 22) ? (i & 0xF) | ((i >> 4) & 0xF0) : R[i & 0xF];
        if (!(i & (1 << 23))) offset = 0u - offset;
        const u32 base = R[rn], addr = pre ? base + offset : base;
        if (is_load) {
            if (back) R[rn] = base + offset;
            u32 v;
            if (kind == 2) v = u32(s32(s8(read<u8>(addr))));
            else {
                v = read<u16>(addr);
                if (kind == 3) v = u32(s32(s16(v)));
            }
            R[rd] = v;
            cycles_load(addr, timing(addr, 0));
        } else {
            write<u16>(addr, R[rd]);
            if (back) R[rn] = base + offset;
            cycles_store(addr, timing(addr, 0));
        }
        return true;
    }

    // LDR, STR, LDRB, STRB.
    INLINE bool transfer(u32 i, u32 offset) {
        const u32 rn = (i >> 16) & 0xF, rd = (i >> 12) & 0xF;
        const bool pre = i & (1 << 24), back = !pre || (i & (1 << 21)), byte = i & (1 << 22);
        if ((rn == 15 && back) || (rd == 15 && byte)) return false;
        if (!(i & (1 << 23))) offset = 0u - offset;
        const u32 base = R[rn], addr = pre ? base + offset : base;
        if (i & (1 << 20)) {
            u32 v;
            if (byte) v = read<u8>(addr);
            else v = ror(read<u32>(addr), (addr & 3) << 3);
            if (back) R[rn] = base + offset;
            cycles_load(addr, timing(addr, byte ? 0 : 2));
            if (rd == 15) jump(v);
            else R[rd] = v;
        } else {
            if (byte) write<u8>(addr, R[rd]);
            else write<u32>(addr, R[rd] + (rd == 15 ? 4 : 0));
            if (back) R[rn] = base + offset;
            cycles_store(addr, timing(addr, byte ? 0 : 2));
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
                write<u32>(at, r != rn ? R[r] : l == list ? old : at);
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
                if ((i & 0x0FF000F0) == 0x01200000) return msr(i, R[i & 0xF]);
                return misc(i);
            }
            if (s && (i & 0xF000) == 0xF000) return false;
            bool carry = cpsr & kC;
            if (i & 0x10) {
                const u32 rm = i & 0xF;
                const u32 b = shift_by_reg(i, R[rm] + (rm == 15 ? 4 : 0), R[(i >> 8) & 0xF] & 0xFF, carry);
                cycles += code_n + 1;
                return alu(i, b, carry);
            }
            cycles += code_s;
            if (s) {
                const u32 b = shift_by_imm_carry(i, R[i & 0xF], carry);
                return alu(i, b, carry);
            }
            return alu(i, shift_by_imm(i, R[i & 0xF]), carry);
        }
        case 1: {
            const bool s = i & (1 << 20);
            const u32 turn = (i >> 7) & 0x1E, b = ror(i & 0xFF, turn);
            if (!s && (i & 0x01800000) == 0x01000000) return (i & 0x0FF00000) == 0x03200000 ? msr(i, b) : false;
            if (s && (i & 0xF000) == 0xF000) return false;
            cycles += code_s;
            return alu(i, b, turn ? b >> 31 : (cpsr & kC) != 0);
        }
        case 2: return transfer(i, i & 0xFFF);
        case 3: return (i & 0x10) ? false : transfer(i, shift_by_imm(i, R[i & 0xF]));
        case 4: return block(i);
        case 5: {
            const u32 pc = R[15];
            if (i & (1 << 24)) R[14] = pc - 4;
            jump(pc + u32(s32(i << 8) >> 6));
            return true;
        }
        default: return false;
        }
    }

    // Until the target, or a halt.
    void run() {
        changed = true;  // (an IRQ may wait since before)
        do {
            if (__builtin_expect(cpsr & kThumb, 0)) {
                const u32 pc = R[15] - 2;
                R[15] += 2;
                theirs(nds.ARM7Read16(pc));
            } else {
                const u32 pc = R[15] - 4;
                R[15] = pc + 8;
                if (__builtin_expect(pc >> 23 != code_region, 0)) find_code(pc);
                const u32 i = __builtin_expect(code != nullptr, 1) ? load<u32>(code + (pc & code_mask))
                                                                   : nds.ARM7Read32(pc);
                const u32 cond = i >> 28;
                if (cond != 0xE && !passes(cond)) cycles += code_s;
                else if (__builtin_expect(!arm(i), 0)) theirs(i);
            }
            if (changed) {
                changed = false;
                if (nds.ARM7Target != target) {
                    left += s32(nds.ARM7Target - target);
                    target = nds.ARM7Target;
                }
                if (cpu.Halted) {
                    if (cpu.Halted == 1 && left > 0) left = 0;
                    break;  // (with the instruction's cycles still to be counted, as melonDS leaves them)
                }
                if (cpu.IRQ && !(cpsr & 0x80)) {
                    save_state();
                    cpu.TriggerIRQ();
                    load_state();
                }
            }
            left -= cycles;
            cycles = 0;
        } while (left > 0);
        save_state();
        // what melonDS has fetched by now (the next two instructions)
        if (cpsr & kThumb) {
            cpu.NextInstr[0] = nds.ARM7Read16(R[15] - 2);
            cpu.NextInstr[1] = nds.ARM7Read16(R[15]);
        } else {
            const u32 pc = R[15] - 4;
            find_code(pc);
            if (code && (pc + 4) >> 23 == code_region) {
                cpu.NextInstr[0] = load<u32>(code + (pc & code_mask));
                cpu.NextInstr[1] = load<u32>(code + ((pc + 4) & code_mask));
            } else {
                cpu.NextInstr[0] = nds.ARM7Read32(pc);
                cpu.NextInstr[1] = nds.ARM7Read32(pc + 4);
            }
        }
    }
};

}  // namespace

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
    Core core(cpu);
    core.run();
    if (cpu.Halted == 2) cpu.Halted = 0;
}

}  // namespace arm7
