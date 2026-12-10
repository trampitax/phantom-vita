"""Reads a PS Vita crash dump (.psp2dmp) of one of our programs: every thread, why it stopped, its registers, and the
words on its stack that point into the program's code (a rough backtrace), resolved to functions with the program's
own ELF (the one of that build). Standard library only, plus arm-vita-eabi-addr2line from VitaSDK.

usage: python3 tools/psp2dmp.py DUMP ELF [--program NAME]   (NAME: the module's name, default ph_bench)

Format notes (as vita-parse-core reads it): a gzip'd ELF core; PT_NOTE notes MODULE_INFO, THREAD_INFO and
THREAD_REG_INFO; a crashed thread has a non-zero stop reason.
"""
import gzip
import os
import struct
import subprocess
import sys


def u16(b, o): return struct.unpack_from("<H", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def cstr(b, o): return b[o:b.index(b"\0", o)].decode("latin-1")


def parse(path):
    raw = open(path, "rb").read()
    try:
        raw = gzip.decompress(raw)
    except OSError:
        pass
    assert raw[:4] == b"\x7fELF", "not an ELF core"
    phoff = u32(raw, 0x1C)
    phentsize, phnum = struct.unpack_from("<HH", raw, 0x2A)
    notes, loads = {}, []
    for i in range(phnum):
        p_type, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIIII", raw, phoff + i * phentsize)
        seg = raw[p_offset:p_offset + p_filesz]
        if p_type == 4:  # PT_NOTE
            o = 0
            while o + 12 <= len(seg):
                namesz, descsz, _ = struct.unpack_from("<III", seg, o)
                o += 12
                name = seg[o:o + namesz].rstrip(b"\0").decode("latin-1")
                o += (namesz + 3) & ~3
                notes[name] = seg[o:o + descsz]
                o += (descsz + 3) & ~3
        elif p_type == 1:  # PT_LOAD
            loads.append((p_vaddr, seg))

    modules = []
    d = notes["MODULE_INFO"]
    off = 8
    for _ in range(u32(d, 4)):
        head = d[off:off + 0x50]
        name, nsegs = cstr(head, 0x24), u32(head, 0x4C)
        off += 0x50
        segs = [(s + 1, u32(d, off + 0x14 * s + 8), u32(d, off + 0x14 * s + 12)) for s in range(nsegs)]
        off += 0x14 * nsegs + 0x10
        modules.append((name, segs))

    threads = {}
    d = notes["THREAD_INFO"]
    off = 8
    for _ in range(u32(d, 4)):
        sz = u32(d, off)
        t = d[off:off + sz]
        threads[u32(t, 4)] = {"name": cstr(t, 8), "stop": u32(t, 0x74), "status": u16(t, 0x30)}
        off += sz
    d = notes["THREAD_REG_INFO"]
    off = 8
    for _ in range(u32(d, 4)):
        sz = u32(d, off)
        r = d[off:off + sz]
        threads[u32(r, 4)]["regs"] = [u32(r, 8 + 4 * i) for i in range(16)]
        off += sz
    return modules, threads, loads


def main():
    dump, elf = sys.argv[1], sys.argv[2]
    program = sys.argv[sys.argv.index("--program") + 1] if "--program" in sys.argv else "ph_bench"
    modules, threads, loads = parse(dump)

    def locate(addr):
        for name, segs in modules:
            for num, start, size in segs:
                if start <= addr < start + size:
                    return name, num, addr - start
        return None

    def read(addr, size):
        for vaddr, seg in loads:
            if vaddr <= addr < vaddr + len(seg):
                return seg[addr - vaddr:addr - vaddr + size]
        return None

    # The program's code segment in its ELF (where addr2line wants addresses).
    out = subprocess.run([os.path.expanduser("~/vitasdk/bin/arm-vita-eabi-readelf"), "-lW", elf],
                         capture_output=True, text=True).stdout
    code_vaddr = next(int(l.split()[2], 16) for l in out.splitlines() if l.strip().startswith("LOAD") and "R E" in l)
    a2l = subprocess.Popen([os.path.expanduser("~/vitasdk/bin/arm-vita-eabi-addr2line"), "-e", elf, "-f", "-p", "-C"],
                           stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def where(addr):
        loc = locate(addr)
        if not loc:
            return ""
        if loc[0] == program and loc[1] == 1:
            a2l.stdin.write(hex(code_vaddr + loc[2]) + "\n")
            a2l.stdin.flush()
            return a2l.stdout.readline().strip()
        return f"{loc[0]} seg{loc[1]} +0x{loc[2]:x}"

    for uid, t in threads.items():
        flag = "  <== STOPPED (crashed)" if t["stop"] else ""
        print(f"=== thread {t['name']!r} uid 0x{uid:x} status 0x{t['status']:x} stop 0x{t['stop']:x}{flag}")
        regs = t.get("regs")
        if not regs:
            continue
        for i in (15, 14, 13, 0, 1, 2, 3):
            label = {13: "sp", 14: "lr", 15: "pc"}.get(i, f"r{i}")
            print(f"  {label:3} 0x{regs[i]:08x}  {where(regs[i])}")
        stack = read(regs[13], 0x1000)
        if stack:
            seen, k = set(), 0
            for i in range(0, len(stack) - 3, 4):
                v = u32(stack, i)
                loc = locate(v)
                if loc and loc[0] == program and loc[1] == 1:
                    w = where(v)
                    if w not in seen:
                        seen.add(w)
                        print(f"  sp+0x{i:03x} {w}")
                        k += 1
                        if k >= 20:
                            break


if __name__ == "__main__":
    main()
