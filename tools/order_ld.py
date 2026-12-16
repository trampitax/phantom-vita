#!/usr/bin/env python3
"""order_ld.py LD ORDER OUT: the linker's own script, with the functions of ORDER (a name a line) first and in that order.

The recompiled game is 29 MB of code, of which a few hundred KB run each frame, here and there all over it: every jump
from one to the next is a page the processor has to look up and cache lines shared with code that never runs. Needs
-ffunction-sections.
"""
import re
import subprocess
import sys

ld, order, out = sys.argv[1:]
script = subprocess.run([ld, "--verbose"], capture_output=True, text=True, check=True).stdout.split("=" * 50)[1]
names = []
for line in open(order):
    name = line.strip()
    if not name or name.startswith("#"):
        continue
    names.append(name)
    # (u64 is "unsigned long" on the desktop the list comes from, and "unsigned long long" here)
    if name.startswith(("_Z", "__wrap__Z")) and "m" in name:
        stem, args = re.match(r"(.*E)?(.*)", name).groups()
        if "m" in args:
            names.append((stem or "") + args.replace("m", "y"))
first = "".join(f"    *(.text.{n})\n" for n in dict.fromkeys(names))
at = script.index("    *(.text.unlikely ")
script = script[:at] + first + script[at:]
# Room after the code for the tables vita-elf-create adds ("Cannot allocate ... bytes for SCE data"): else there is only what
# rounding up to the data's address happens to leave.
data = "  . = DATA_SEGMENT_ALIGN ("
assert script.count(data) == 1
open(out, "w").write(script.replace(data, "  . = . + 0x4000;\n" + data))
