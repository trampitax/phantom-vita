#!/usr/bin/env python3
"""Compiles the game's ARM7 program beforehand: ROM -> C++ (src/arm7/core.hpp's Piece table).

    arm7_gen.py ROM FREEBIOS_DATA_H OUT.cpp...

The program the ARM7 runs all game (the sound driver, the touchscreen, the cartridge's transfers) is copied from the ROM to
the WRAM when it starts, always to the same addresses: the list of what goes where is in the program itself. From there, and
from melonDS's own BIOS, the instructions are followed along their branches, from the starts of functions: those called, and
those whose address lies in a word of the program. Each run of them that branches join is a function in C++ (a piece), with
each instruction a call to the interpreter's own code (core.hpp) with the instruction a constant: the compiler does the
decoding. What is not found here is interpreted, and so is a piece whose code is not what is in memory (arm7.cpp).

The output, in as many files as given (they are slow to compile), holds the game's code: it stays in the build folder. With
"-" for the ROM there are no pieces.
"""
import re
import struct
import sys

HEAD = r'''// Made by tools/arm7_gen.py: do not edit, do not distribute.
#include "core.hpp"

namespace arm7 {

using C = Core<true>;

#define ENTER C c(m, s); switch (entry) {
#define ENTERED default: __builtin_unreachable(); }
#define LEAVE out: c.give(s); return false; changed: c.give(s); return true;
// A block's start: only with time for all of it but its last instruction, `most` cycles at the worst.
#define BLOCK(at, most) c.pc8 = at + 4; if (__builtin_expect(c.left <= most, 0)) goto out;
#define TIME c.left -= c.cycles; c.cycles = 0
// What is not for us (nothing done yet) is the interpreter's.
// (`mask`: the bits that say what kind of instruction it is)
#define DO(at, i, mask) if (__builtin_expect(!c.arm_as<i & mask, mask>(i), 0)) { c.pc8 = at + 4; goto out; }
// In registers only; with memory (`rest`: the cycles still to come in the block, should these be more than foreseen) or
// the CPSR; and those that jump: to a place here, or away.
#define OP(at, i, mask) c.pc8 = at + 8; if (c.passes(i >> 28)) { DO(at, i, mask) } else c.cycles += 1; TIME;
#define MEM(at, i, mask, rest) c.pc8 = at + 8; c.far = false; \
    if (c.passes(i >> 28)) { DO(at, i, mask) if (__builtin_expect(c.changed, 0)) goto changed; } else c.cycles += 1; TIME; \
    if (__builtin_expect(c.far, 0) && c.left <= rest) goto out;
#define GOTO(at, i, mask, to) c.pc8 = at + 8; if (c.passes(i >> 28)) { DO(at, i, mask) TIME; goto to; } else c.cycles += 1; TIME;
#define AWAY(at, i, mask) c.pc8 = at + 8; c.changed = false; \
    if (c.passes(i >> 28)) { DO(at, i, mask) if (c.changed) goto changed; TIME; goto out; } else c.cycles += 1; TIME;

'''


def program(rom):
    """The program's parts as {address: bytes}, as its own start code copies them."""
    offset, _, ram, size = struct.unpack_from('<4I', rom, 0x30)
    image = rom[offset:offset + size]
    # the start code ends in its list's address (start, end of the list; start of the data)
    for at in range(0, 0x400, 4):
        start, end, data = struct.unpack_from('<3I', image, at)
        if ram < start < end <= ram + size and (end - start) % 12 == 0 and end - start <= 120 and ram < data < start:
            break
    else:
        sys.exit('arm7_gen: no list of what the ARM7 program copies where: another game?')
    parts = {}
    for entry in range(start - ram, end - ram, 12):
        to, length, _ = struct.unpack_from('<3I', image, entry)
        parts[to] = image[data - ram:data - ram + length]
        data += length
    return {a: b for a, b in parts.items() if a >> 20 == 0x037 or a >> 20 == 0x038}


def bios(path):
    text = open(path).read()
    body = re.search(r'bios_ntr_arm7\[[^\]]*\]\s*=\s*\{([^}]*)\}', text)
    if not body:
        sys.exit('arm7_gen: no ARM7 BIOS in ' + path)
    data = bytes(int(v, 0) for v in re.findall(r'0x[0-9a-fA-F]+|\d+', body.group(1)))
    return data + bytes(-len(data) % 4)


class Code:
    def __init__(self, parts):
        self.word = {}
        for base, data in parts.items():
            for k in range(0, len(data) - 3, 4):
                self.word[base + k] = struct.unpack_from('<I', data, k)[0]
        self.seen = {}        # address -> kind
        self.entries = set()
        self.joins = []       # (from, to): reached without leaving the piece

    @staticmethod
    def kind(i):
        """(kind, goes on after it, a place to come back to after it)"""
        always = i >> 28 == 14
        if i >> 28 == 15:
            return 'away', False, False
        op = (i >> 25) & 7
        if op == 5:
            return ('call' if i & (1 << 24) else 'goto'), not always, bool(i & (1 << 24))
        if (i & 0x0FFFFFF0) == 0x012FFF10:
            return 'away', not always, False
        if op >= 6:
            return 'away', True, True      # SWI, coprocessors: melonDS's
        if op in (2, 3):
            if op == 3 and i & 0x10:
                return 'away', False, False
            to_pc = i & (1 << 20) and (i >> 12) & 15 == 15
            return ('away', not always, False) if to_pc else ('mem', True, False)
        if op == 4:
            if i & (1 << 22):
                return 'away', not (i & (1 << 20) and i & 0x8000 and always), True
            return ('away', not always, False) if i & (1 << 20) and i & 0x8000 else ('mem', True, False)
        if op == 0 and (i & 0x90) == 0x90:
            return ('mem' if i & 0x60 or i & 0x01000000 else 'op'), True, False
        if (i & 0x01900000) == 0x01000000:
            return 'mem', True, True       # MSR and the like: an IRQ may come in after it
        if (i >> 12) & 15 == 15 and (i >> 23) & 3 != 2:
            return 'away', not always, False
        return 'op', True, False

    def follow(self, start):
        self.entries.add(start)
        todo = [start]
        while todo:
            at = todo.pop()
            while at in self.word and at not in self.seen:
                i = self.word[at]
                kind, on, back = self.kind(i)
                self.seen[at] = kind
                if kind in ('goto', 'call'):
                    to = (at + 8 + ((i & 0xFFFFFF) ^ 0x800000) * 4 - 0x2000000) & 0xFFFFFFFF
                    if to in self.word:
                        self.entries.add(to)
                        todo.append(to)
                        if kind == 'goto':
                            self.joins.append((at, to))
                if kind == 'away' and (i & 0x0DEF0000) == 0x008F0000:  # ADD pc, pc, ...: a table of branches behind
                    k = at + (8 if on else 4)
                    while self.word.get(k, 0) >> 24 == 0xEA:
                        self.entries.add(k)
                        todo.append(k)
                        k += 4
                    # or into a loop written out: the same few instructions over and over
                    k, step = at + 8, 4
                    while step < 32 and self.word.get(k + step) != self.word.get(k):
                        step += 4
                    while step < 32 and k in self.word and self.word[k] == self.word[at + 8]:
                        self.entries.add(k)
                        todo.append(k)
                        k += step
                # a return address made by hand (ADD lr, pc, #n; MOV lr, pc), and a table of addresses (LDR pc, [pc, rm, LSL #2])
                places = []
                if i & 0x0FFFFF00 == 0x028FE000:
                    places.append(at + 8 + (i & 0xFF))
                if i & 0x0FFFFFFF == 0x01A0E00F:
                    places.append(at + 8)
                if i & 0x0FFFFFF0 == 0x079FF100:
                    k = at + 8
                    while self.word.get(k) in self.word or k == at + 8:
                        places.append(self.word.get(k))
                        k += 4
                for to in places:
                    if to in self.word:
                        self.entries.add(to)
                        todo.append(to)
                if back:
                    self.entries.add(at + 4)
                if not on:
                    if back:
                        todo.append(at + 4)
                    break
                if at + 4 in self.word:
                    self.joins.append((at, at + 4))
                at += 4

    def starts_function(self, at):
        """Whether `at`, whose address is in a word of the program, looks like code's beginning."""
        i = self.word[at]
        if at in self.seen or i >> 28 != 14:
            return at in self.seen
        if i >> 16 == 0xE92D:
            return True
        before = self.word.get(at - 4, 0)
        # (after a function's end, or an address or a constant at its end)
        ends = before == 0xE12FFF1E or before >> 24 in (0x02, 0x03, 0x04, 0xEA) or (before & 0xFFFF8000) == 0xE8BD8000
        steps = 0
        while ends and at in self.word and steps < 400:  # (and goes on to a clean end)
            i = self.word[at]
            if i >> 28 == 15 or (i >> 25) & 7 == 6 or (i >> 24) & 15 == 14 or i == 0:
                return False
            kind, on, _ = self.kind(i)
            if not on or at in self.seen:
                return True
            at += 4
            steps += 1
        return False


PIECE = 120  # instructions at most


def pieces(code):
    parent = {a: a for a in code.seen}

    def top(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    for a, b in code.joins:
        if a in parent and b in parent:
            parent[top(a)] = top(b)
    groups = {}
    for a in sorted(code.seen):
        groups.setdefault(top(a), []).append(a)
    # (cut, the long ones: the compiler's time grows faster than they do)
    cut = [g[k:k + PIECE] for g in sorted(groups.values()) for k in range(0, len(g), PIECE)]
    home = {a: k for k, g in enumerate(cut) for a in g}
    code.entries |= {b for a, b in code.joins if a in home and b in home and home[a] != home[b]}
    return cut


def main():
    rom_path, bios_path, *outs = sys.argv[1:]
    texts = []
    table = []
    if rom_path != '-':
        rom = open(rom_path, 'rb').read()
        parts = program(rom)
        wram = Code(parts)
        low = Code({0: bios(bios_path)})
        for at in (0x08, 0x18):
            low.follow(at)
        for code in (wram, low):
            while True:
                known = len(code.seen)
                for word in sorted(set(code.word.values())):
                    if word % 4 == 0 and word in code.word and code.starts_function(word):
                        code.follow(word)
                if code is wram:  # functions called from nowhere known still begin like any other
                    for at, i in code.word.items():
                        if at not in code.seen and (i & 0xFFFFF000) == 0xE92D4000 and code.starts_function(at):
                            code.follow(at)
                if len(code.seen) == known:
                    break
            for group in pieces(code):
                texts.append(emit(code, group, table))
        print(f'arm7_gen: {len(wram.seen)} instructions of the program, {len(low.seen)} of the BIOS, {len(table)} pieces')
    total, done, k = sum(map(len, texts)), 0, 0
    for n, out in enumerate(outs):
        with open(out, 'w') as f:
            f.write(HEAD)
            while k < len(texts) and (done < total * (n + 1) // len(outs) or n == len(outs) - 1):
                f.write(texts[k])
                done += len(texts[k])
                k += 1
            if n == len(outs) - 1:
                f.writelines(f'bool p{t}(Machine&, State&, u32);\nextern const u32 e{t}[], c{t}[];\n' for t in table)
                f.write('const Piece kPieces[] = {\n' + ''.join(f'    {{p{t}, e{t}, c{t}}},\n' for t in table) +
                        ('' if table else '    {nullptr, nullptr, nullptr},\n') + '};\n')
                f.write(f'const int kPieceCount = {len(table)};\n')
            f.write('\n}  // namespace arm7\n')


def most_cycles(i):
    """The most an instruction that does not jump takes, its accesses being to the WRAM."""
    op = (i >> 25) & 7
    load = i >> 20 & 1
    if op == 4:
        return bin(i & 0xFFFF).count('1') + 1 + load
    if op in (2, 3):
        return 2 + load
    if op == 0 and (i & 0x90) == 0x90:
        return 2 + load if i & 0x60 else 7
    return 2 if op == 0 and i & 0x10 else 1


BLOCK_CYCLES = 24  # a block longer than this is cut: what does not fit in a slice is interpreted


def emit(code, group, table):
    text = []
    inside = set(group)
    starts = {a for a in group if a in code.entries or a - 4 not in inside or code.seen[a - 4] in ('goto', 'call', 'away')}
    starts |= {b for a, b in code.joins if b in inside and (b != a + 4 or code.seen[a] == 'goto')}
    rest, start, total = {}, None, 0   # the blocks, and what is left of each after each instruction
    blocks = []
    for a in group:
        if a not in starts and total + most_cycles(code.word[a]) > BLOCK_CYCLES:
            starts.add(a)
        if a in starts:
            blocks.append([])
            total = 0
        blocks[-1].append(a)
        total += most_cycles(code.word[a])
    for block in blocks:
        left = 0
        for a, after in zip(reversed(block), [None] + block[:0:-1]):
            if after is not None and after != block[-1]:
                left += most_cycles(code.word[after])
            rest[a] = left
    first = {block[0]: rest[block[0]] + (most_cycles(code.word[block[0]]) if len(block) > 1 else 0) for block in blocks}
    entries = sorted(starts)
    n = f'{group[0]:08x}'
    table.append(n)
    text.append(f'bool p{n}(Machine& m, State& s, u32 entry) {{\n    ENTER\n')
    text.extend(f'    case {k}: goto L{a:08x};\n' for k, a in enumerate(entries))
    text.append('    ENTERED\n')
    for a in group:
        i = code.word[a]
        kind, on, _ = code.kind(i)
        if a in starts:
            text.append(f'L{a:08x}:\n    BLOCK(0x{a:08X}u, {first[a]})\n')
        mask = 0x0FF000F0 if (i >> 25) & 7 in (0, 3) else 0x0FF00000 if (i >> 25) & 7 != 5 else 0x0F000000
        arg = f'0x{a:08X}u, 0x{i:08X}u, 0x{mask:08X}u'
        if kind == 'op':
            text.append(f'    OP({arg})\n')
        elif kind == 'mem':
            text.append(f'    MEM({arg}, {rest[a]})\n')
        else:
            to = None
            if kind in ('goto', 'call'):
                to = (a + 8 + ((i & 0xFFFFFF) ^ 0x800000) * 4 - 0x2000000) & 0xFFFFFFFF
            text.append(f'    GOTO({arg}, L{to:08x})\n' if to in starts else f'    AWAY({arg})\n')
        if on and a + 4 not in inside:
            text.append('    goto out;\n')
    text.append('    LEAVE\n}\n')
    text.append(f'extern const u32 e{n}[], c{n}[];\nconst u32 e{n}[] = {{{len(entries)}, ' + ', '.join(f'0x{a:08X}' for a in entries) + '};\n')
    runs = []
    for a in group:
        # (cut where the WRAM's banks may be mapped apart)
        if runs and runs[-1][0] + 4 * len(runs[-1][1]) == a and a % 0x4000:
            runs[-1][1].append(code.word[a])
        else:
            runs.append((a, [code.word[a]]))
    text.append(f'const u32 c{n}[] = {{' + ', '.join(
        f'0x{a:08X}, {len(w)}, ' + ', '.join(f'0x{x:08X}' for x in w) for a, w in runs) + ', 0, 0};\n\n')
    return ''.join(text)


main()
