# Building from source

Most players want the builder instead (see the [README](../README.md)): it does all of this for you, with nothing to
install. This page is for working on the port itself.

Everything below is done on Linux (WSL2 on Windows works). As with the builder, you need your own dump of the USA
release, unpatched (SHA-1 `4c8f52dd719918bbcd46e73a8bae8628139c1b85`). What you build contains the game: do not share
it.

## What you need

- git, CMake 3.20 or newer, Ninja, Python 3.8 or newer, a C++20 compiler (g++ or clang) for the desktop parts.
- [VitaSDK](https://vitasdk.org). The released builder is made with the snapshot `sdk-snapshot-20261128.981.1` of
  [vitasdk/autobuilds](https://github.com/vitasdk/autobuilds/releases); other snapshots work too, but compile to a
  slightly different program. `VITASDK` set, and `$VITASDK/bin` on the `PATH`.
- These VitaSDK packages, with `vdpm`: `vitaGL vitashark SceShaccCgExt mathneon`.
- What upstream's desktop build needs (see `upstream/phantom-tracks/games/ph/scripts/README-LINUX.md`).

## 1. The source and your ROM

```sh
git clone --recursive https://github.com/trampitax/phantom-vita.git
cd phantom-vita
mkdir -p source && cp "/path/to/your dump.nds" source/zelda-ph.nds   # (source/ is ignored by git)
```

`upstream/phantom-tracks` is a submodule, pinned to the commit the port is made for. It is used as it is: nothing in
it is changed.

## 2. The game's code, recompiled to C

Upstream's own desktop build turns the ROM's ARM9 code into C (`recomp_generated`):

```sh
(cd upstream/phantom-tracks && python3 games/ph/scripts/build.py build --rom ../../source/zelda-ph.nds)
```

This writes `upstream/phantom-tracks/games/ph/build/linux-release/recomp_generated`, where the Vita build looks for
it. (Elsewhere: `-DPH_GENERATED_DIR=...` below.)

## 3. The Vita build

```sh
cmake -G Ninja -B build-vita -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake
cmake --build build-vita
```

It writes `build-vita/phantom.vpk`. The first build takes long (about an hour and a quarter with 4 compiles at a time):
the recompiled game is some 100 MB of C. Each of its 64 files takes about 350 MB of memory to compile; with less than
8 GB, use fewer jobs (`-j2`).

On the way, `tools/arm9_opt.py` rewrites the recompiled C so that it runs faster on the Vita's CPU (the same program,
checked function by function), and `tools/arm7_gen.py` translates the ARM7's program, taken from the same ROM, to C.
Both are options (`PH_ARM9_OPT`, and `PH_ROM` empty for none: then the ARM7 is interpreted, more slowly).

## 4. The builder

What players download is made from the Vita build: everything of ours, already compiled, plus a toolchain, the
recompiler and (on Windows) Python. Nothing in it comes from the ROM.

```sh
cmake --build build-vita --target ph_kit          # build-vita/kit (tools/make_kit.py)
python3 tools/make_builder.py linux   OUT_DIR     # or: windows OUT_DIR
```

`make_builder.py` downloads the pinned VitaSDK snapshot for that system and the Windows embeddable Python into
`~/toolchains/cache`, and checks them against their SHA-256. The Windows recompiler is cross-compiled with
[llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (the path is at the top of the script).

The builder's Python package is in `builder/phantom_builder`; it can be run from the source too:

```sh
PYTHONPATH=builder python3 -m phantom_builder check source/zelda-ph.nds
```

## The desktop build (for testing)

The same engine built for the PC, without a window: it plays from scripts and save states and writes what it
measured, and can compare our GPU drawing with melonDS's own pictures. It is what the measurements in
[PLAN.md](PLAN.md) were taken with.

```sh
cmake -G Ninja -B build-desktop/bench
cmake --build build-desktop/bench
build-desktop/bench/ph_bench --rom source/zelda-ph.nds --frames 3000 --set play=1 --out run
```

The options are described at the top of `src/bench/bench_main.cpp`.
