# Plan

Upstream pinned at phantom-tracks `67b1341` (2026-12-09).

## What upstream gives us

Read from `upstream/phantom-tracks/engine`:

| Piece | Where | Vita impact |
|---|---|---|
| Recompiled game code | generated C11, `ntr/recomp.h` | Portable. Guest memory goes through a 4 KiB page table (`read_pages`/`write_pages`), so host pointer width does not matter. |
| Game module | built as a shared library and loaded with `ntr_game_load` | The Vita cannot load it at runtime. Link it statically into the executable; build it on the PC from the user's ROM. |
| Fibers | `runtime/src/fiber.cpp`: Win32 fibers, ARM64 assembly, `ucontext` otherwise | Needs an ARMv7 context switch (r4-r11, sp, lr, d8-d15). |
| NitroSDK replacements | `runtime/src/nitro.cpp` (thread switch, IRQ dispatch) | Should work unchanged. |
| ARM7, sound, 2D, 3D, timers, DMA | melonDS submodule, patched by string replacement in `third_party/CMakeLists.txt` | ARM7 runs on melonDS's interpreter. CPU cost on a 444 MHz Cortex-A9 is the main unknown. |
| Renderer | melonDS OpenGL renderer; on Android, under OpenGL ES 3.2 via `frontend/src/gles_compat.cpp` | The Vita (vitaGL / GXM) has no ES 3.2. Use melonDS's software renderer first, then a GXM renderer. |

## Prior art to reuse

- `~/projects/eidos-vita`: our own Vita port of eidos (Pokémon Black/White). It already runs on real hardware.
  It has the VitaSDK CMake setup, VPK packaging, two-screen layout, touch, and drawing and sound on their own threads.
- [DSVita](https://github.com/Grarak/DSVita): a DS emulator for the Vita, with a 3D renderer that runs on the Vita's GPU.

## Phases

| # | Goal | Done when |
|---|---|---|
| 0 | Build and play phantom-tracks on Windows or Linux with our own ROM | It plays past the intro |
| 1 | Desktop build with the game module linked statically and the software renderer | Same result as phase 0 |
| 2 | Vita build: VitaSDK toolchain, ARMv7 fibers, software renderer, front end from eidos-vita | Boots to the title screen on hardware |
| 3 | Measure: frame time split between recompiled code, ARM7, 2D, 3D, sound | A profile on real hardware |
| 4 | Speed: GXM 3D renderer, threads for 2D/3D/sound, cheaper ARM7 where possible | 60 fps in the overworld and dungeons |
| 5 | Polish: controls, screen layouts, saves, settings | Finishable |

Phase 3 decides whether the project is viable: if melonDS's ARM7 and 2D cost too much on the Vita, those pieces
need replacing, not just tuning.

## Open questions

- How does upstream build the game module on Android (on-device TinyCC/clang)? We need the cross-compiled equivalent.
- Which melonDS patches does upstream rely on, and do they assume a 64-bit host?
- Can melonDS's software renderer keep up with its threaded mode on the Vita's three usable cores?
