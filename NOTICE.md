# Notices

Phantom Vita is an unofficial PlayStation Vita port of *The Legend of Zelda: Phantom Hourglass* (Nintendo DS). It
contains **no** game code or data: the game is recompiled on the player's PC from their own copy of the ROM.
*The Legend of Zelda: Phantom Hourglass* is © Nintendo. This project is not affiliated with or endorsed by Nintendo.

The whole program is GPL-3.0 ([LICENSE](LICENSE)). The source is this repository, with its submodule at the commit
it pins; a release's builder is made from the source at that release's tag (see [docs/BUILDING.md](docs/BUILDING.md)).

## Where the code comes from

| Part | Origin | Licence |
|---|---|---|
| `src/`, `tools/`, `builder/`, `vita/`, `CMakeLists.txt`, `art/` | written for this project | GPL-3.0 |
| `upstream/phantom-tracks`: the recompiler (`ntr-recomp`), the runtime, the game's hooks and improvements, the controller logic | [phantom-tracks](https://github.com/dguillot-gh/phantom-tracks) by dguillot-gh and contributors, itself built on [FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp) by JonathanDC64 | GPL-3.0 |
| melonDS (in phantom-tracks: `engine/third_party/melonDS`): the ARM7, sound, timers, DMA, the DS's hardware | [melonDS](https://github.com/melonDS-emu/melonDS) | GPL-3.0 |
| melonDS's bundled code that the program uses: teakra, blip-buf, the FreeBIOS | [teakra](https://github.com/wwylele/teakra) by Weiyi Wang; blip_buf by Shay Green; the BIOS replacement by Gilead Kutnick (build files by Antonio Niño Díaz and Adrian Siekierka) | MIT; LGPL-2.1 or later; BSD-style (CC0 build files): their texts are in melonDS's `src/teakra/LICENSE`, `src/blip-buf/license.txt`, `freebios/` |
| `src/spu/spu.cpp`: blip_buf's internal state, re-declared to drive it from our sound thread | blip_buf, Copyright (C) 2003-2009 Shay Green | LGPL-2.1 or later |
| The HD text: `stb_truetype.h`, and the Inter Bold font embedded in the program | [stb](https://github.com/nothings/stb) by Sean Barrett; [Inter](https://github.com/rsms/inter) by Rasmus Andersson (both in phantom-tracks) | MIT / public domain; SIL OFL 1.1 |
| The menus' 8x8 font (`font8x8_basic.h`, in phantom-tracks) | [font8x8](https://github.com/dhepper/font8x8) by Daniel Hepper | public domain |
| Function bounds and names (in phantom-tracks' `functions.txt`) | the [zeldaret/ph](https://github.com/zeldaret/ph) decompilation project | facts only |

### Linked into the Vita program

| Library | Origin | Licence |
|---|---|---|
| vitaGL | [vitaGL](https://github.com/Rinnegatamante/vitaGL) by Rinnegatamante | LGPL-3.0 |
| vitaShaRK | [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK) by Rinnegatamante | LGPL-3.0 |
| SceShaccCgExt | [SceShaccCgExt](https://github.com/bythos14/SceShaccCgExt) by bythos14 | LGPL-2.1 |
| math-neon | [math-neon](https://github.com/Rinnegatamante/math-neon), after Lachlan Tychsen-Smith | MIT |
| The C and C++ runtimes, the system's stubs | [VitaSDK](https://vitasdk.org): newlib, GCC's libstdc++ and libgcc, vita-headers | newlib's (BSD-style); GPL-3.0 with the GCC Runtime Library Exception; MIT |

These libraries are linked statically. The LGPL lets you use the program with a changed version of them: the builder
links the program on your own PC from its parts (`kit/`), so a changed library can be put in `kit/lib/` and the
program linked again.

### In the builder

| Part | Origin | Licence |
|---|---|---|
| `builder/`, `kit/` (what this project compiled: the parts above) | this project | GPL-3.0, and the licences above |
| `recomp/ntr-recomp` | phantom-tracks' recompiler, compiled by this project | GPL-3.0 |
| `toolchain/`: GCC, binutils and the Vita's tools, unchanged | VitaSDK's build [sdk-snapshot-20261128.981.1](https://github.com/vitasdk/autobuilds/releases/tag/sdk-snapshot-20261128.981.1); its source: [vitasdk/buildscripts](https://github.com/vitasdk/buildscripts), [GCC](https://gcc.gnu.org), [binutils](https://www.gnu.org/software/binutils/), [vita-toolchain](https://github.com/vitasdk/vita-toolchain) | GPL-3.0 (GCC, binutils), with the GCC Runtime Library Exception for its runtimes; MIT (vita-toolchain) |
| `python/` (Windows) | [Python](https://www.python.org) 3.13.17, the embeddable package, unchanged | PSF License (`python/LICENSE.txt`) |

Some parts of the Vita work follow what other projects showed was the way (named in the code where they did):
[DSVita](https://github.com/Grarak/DSVita) by Grarak (GPL-3.0), and [eidos](https://github.com/Project-Holon/eidos) by
Project Holon (MIT). No code was copied from them.

## The toolchain's source

The builder's `toolchain/` is VitaSDK's own build, unchanged. Its source, for that exact build:

- The build: [vitasdk/autobuilds, sdk-snapshot-20261128.981.1](https://github.com/vitasdk/autobuilds/releases/tag/sdk-snapshot-20261128.981.1),
  made by [vitasdk/buildscripts](https://github.com/vitasdk/buildscripts) (which also holds VitaSDK's patches to GCC
  and binutils).
- GCC 15.2.0: [gcc.gnu.org](https://gcc.gnu.org/) (releases at [ftp.gnu.org/gnu/gcc](https://ftp.gnu.org/gnu/gcc/)).
- binutils 2.46.1: [ftp.gnu.org/gnu/binutils](https://ftp.gnu.org/gnu/binutils/).
- VitaSDK's own parts, at the commits the build lists in its `version_info.txt`:
  [vita-toolchain](https://github.com/vitasdk/vita-toolchain/tree/ae84811de62c02322dab23f249683f0926807e11),
  [vita-headers](https://github.com/vitasdk/vita-headers/tree/c00157c2abd6dfa05c126e7f2f4efb29e8431ba6),
  [newlib](https://github.com/vitasdk/newlib/tree/2e428297c0b6aefd830c5a75a7daa7e774562a42),
  [pthread-embedded](https://github.com/vitasdk/pthread-embedded/tree/11d2e5722d98c86f33c908fc47b2cf6e55205db5).
