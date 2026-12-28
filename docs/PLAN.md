# Plan

Upstream pinned at phantom-tracks `67b1341` (2026-12-09).

## What upstream gives us

Read from `upstream/phantom-tracks/engine`:

| Piece | Where | Vita impact |
|---|---|---|
| Recompiled game code | generated C11, `ntr/recomp.h` | Portable. Guest memory goes through a 4 KiB page table (`read_pages`/`write_pages`), so host pointer width does not matter. Flags live in `uint32_t` fields and cycles in `int64_t`: fine on AArch64, costlier on ARMv7. |
| Game module | a freestanding shared library; its one export, `ntr_game_load`, gets the host's services and hooks by table | Link it statically and call `ntr_game_load` directly: the simplest start. Loading it at run time is possible later (VitaSDK has `libdl`, and eidos-vita already uses it), which would let one VPK serve a game module built separately. |
| Fibers | `runtime/src/fiber.cpp`: Win32 fibers, ARM64 assembly, `ucontext` otherwise | Try the Vita's own `SceFiber` (`psp2/fiber.h`) first; write an ARMv7 context switch (r4-r11, sp, lr, d8-d15) only if it falls short. |
| NitroSDK replacements | `runtime/src/nitro.cpp` (thread switch, IRQ dispatch) | Should work unchanged. |
| ARM7, sound, 2D, 3D, timers, DMA | melonDS submodule, patched by string replacement in `third_party/CMakeLists.txt` | ARM7 runs on melonDS's interpreter: the biggest CPU cost upstream measures (below). Most patches touch the GL renderers we will not use. |
| Renderer | melonDS OpenGL / Compute renderers; on Android under OpenGL ES 3.2 via `frontend/src/gles_compat.cpp` | vitaGL has no ES 3.2 features (integer textures, UBOs, `texelFetch`, compute), so melonDS's GL renderers cannot run on it. Use melonDS's software renderer first, then GPU renderers on vitaGL with Cg shaders, as DSVita does. |
| Front end | SDL + OpenGL; holds the game-specific input logic (controller pointer, item aiming, choices with the D-pad) | Keep that logic; take the platform layer (vitaGL, audio, memory, VPK) from eidos-vita. |

## What upstream has measured

`games/ph/docs/PROFILE-2026-11-25.md`, share of the app's CPU on a Moto G Stylus 2025:

| Part | Share |
|---|---:|
| melonDS ARM7 interpreter | 26-31% |
| Recompiled ARM9 game code | 16% |
| Renderer (2D, 3D) + 3D geometry | ~13% |
| Timers, DMA, scheduler, runtime glue, memcpy | ~15% |

The same phone runs Spirit Tracks unpaced at ~95 fps with the software renderer at 1x: about 10 ms a frame, nearly all
on one thread. A 444 MHz Cortex-A9 is roughly 10-20x slower per core, so the unchanged engine would need 100-200 ms a
frame on the Vita. Even split across the three cores an application gets, the recompiled ARM9 code alone is close to
the 16.7 ms budget.

**Expectation:** the unchanged engine runs on the Vita, but well under full speed. 60 fps means replacing the ARM7
interpreter and the renderers, not tuning them. That is the core of this project, not its polish.

Note: the Vita is ARM, so a JIT (as in DSVita) runs ARM9 code almost as is. The recompiled C pays for flags in memory,
page-table lookups and cycle counting, so on this host it is not obviously faster than a good JIT.

## What we take from where

| Project | Licence | What we take |
|---|---|---|
| [zeldaret/ph](https://github.com/zeldaret/ph) | CC0-1.0 | Function bounds (phantom-tracks already uses them); names and structures for hooks and improvements |
| [phantom-tracks](https://github.com/dguillot-gh/phantom-tracks) | GPL-3.0 | Recompiled ARM9, runtime, NitroSDK replacements, controller logic, improvements (widescreen, HD text, achievements) |
| [melonDS](https://github.com/melonDS-emu/melonDS) | GPL-3.0 | Timers, DMA, IPC, SPU mixing: whatever we do not replace |
| [DSVita](https://github.com/Grarak/DSVita) | GPL-3.0 | ARM7 HLE (`src/core/hle/`: Nitro sound driver, mic, touch, RTC), 2D and 3D renderers on the GPU (vitaGL + Cg shaders, texture cache) |
| [eidos](https://github.com/Project-Holon/eidos) (Project Holon) | MIT | Vita platform layer: VitaSDK CMake, VPK, vitaGL setup, extended memory, audio, two screens, touch, clocks |
| [vitaGL](https://github.com/Rinnegatamante/vitaGL) | LGPL-3.0 | OpenGL on GXM: presentation and the GPU renderers |

All of them can go into a GPL-3.0 program. Keep MIT copyright notices, and check the licence of anything taken from
DSVita's own third-party code (vixl, rcheevos, soundtouch, kubridge) when we take it.

### DSVita notes

- Its compatibility list says PH and ST run with ARM7 emulation set to HLE: the piece that costs most upstream
  already works for this game on the Vita.
- Known gaps it lists: some z-fighting, no fog, no scanline rendering. Check what PH needs.
- It is written in Rust, and its HLE talks to its own core, not to melonDS. Plan: port the pieces we need to C/C++,
  one at a time, crediting DSVita, rather than mixing a (patched) Rust toolchain into the build.

## Phases

| # | Goal | Done when |
|---|---|---|
| 0 | Build and play phantom-tracks on Windows or Linux with our own ROM | It plays past the intro (done 2026-12-10, Linux) |
| 0.5 | Measure before porting (below) | Which pieces we write, port from DSVita or keep from melonDS, written here |
| 1 | Desktop build with the game module linked statically and the software renderer | Same result as phase 0 |
| 2 | Vita build: VitaSDK toolchain, fibers, software renderer, platform layer from eidos-vita | Boots to the title screen on hardware |
| 3 | Profile on hardware: frame time split between recompiled code, ARM7, 2D, 3D, sound | A profile on real hardware |
| 4 | Replace what costs too much: DSVita's ARM7 HLE, its 2D and 3D renderers on vitaGL, threads for 2D/3D/sound, ARMv7-friendlier generated code | 60 fps in the overworld and dungeons |
| 5 | Polish: controls, screen layouts, saves, settings; then upstream's improvements that cost CPU or GPU (widescreen on the top screen, 2x 3D) | Finishable |

### Phase 0.5: measure first

Phases 1 and 2 cost a lot before phase 3 can say whether the approach works. Cheaper checks first:

1. Play PH on DSVita on our Vita, ARM7 emulation set to HLE: where we start from, with every piece optimised.
2. On the PC build from phase 0: milliseconds per frame for each part (upstream's `perf_log` and the
   `FfccRenderNs` patch), software renderer, in the overworld, a dungeon and at sea.
3. On the Vita: build only melonDS's core (ARM7 interpreter, SPU, software 2D and 3D) in eidos-vita's skeleton and
   time it.

The question is not whether to go on but how: which pieces we write, which we port from DSVita and which we keep
from melonDS. A port is worth it even if PH runs well on DSVita, for what an emulator cannot easily do: controller
play, HD text, widescreen, achievements.

## Measurements

### 2026-12-10, PC, phantom-tracks `67b1341` as is

Ryzen 5 3500U (Zen+, 4 cores / 8 threads) under WSL2. WSLg gives OpenGL through llvmpipe, so drawing and the swap
also run on the CPU. Software renderer 1x, settings as they came: ARM9 at 4x the DS's clock, 60 fps interpolation on.
Two minutes of play from the intro to just before the sword.

| Part | Average | Worst in a second |
|---|---:|---:|
| game (recompiled ARM9 + ARM7 + the rest of melonDS) | 9.4 ms | up to 36 ms |
| render (melonDS software 2D + 3D) | 3.0 ms | up to 15 ms |
| draw + swap (llvmpipe, CPU) | ~6 ms | |
| fps | 54 | 47 at worst |

Scaled to a 444 MHz Cortex-A9 (roughly 20x slower per core than this Ryzen at boost): game ~190 ms and render ~60 ms a
frame, about 4 fps. It confirms the estimate above. Rough: WSL, llvmpipe competing for the CPU, the ARM9 overclock and
the interpolation all inflate it, and the ARM7 is not separated from the game code (no `perf` in this WSL).
The recompiled game code is ~30 MB of x86-64 text (`libph_game.so`), the runtime ~8 MB: memory is no problem.

### 2026-12-10, Vita, DSVita 0.9.4

PH played on real hardware at the stock 444 MHz (checked with PSVshell), ARM7 emulation set to HLE: about 60 fps,
smooth, no graphics, sound, mic or touch problems seen up to just before the sword. With Framelimit at 100% the game
still felt about 2x too fast: not checked further, as we will not use DSVita's frame pacing. So a Vita can run PH at full speed with
DSVita's pieces: ARM9 through its JIT, ARM7 through HLE, 2D and 3D on the GPU through vitaGL.

What that leaves open for us: everything but the ARM9 can come from DSVita, so the question becomes whether the
recompiled C for the ARM9 (plus the runtime and what we keep of melonDS) is as fast on the Vita as DSVita's JIT. The
PC measurement above does not separate it; phase 0.5 step 3 has to.

### 2026-12-10, Vita, ph_bench (phantom-tracks `67b1341` unchanged, linked statically)

The first full run on hardware: 444 MHz, the game's C at -O2 (GCC 15), melonDS's software renderer with its 3D thread,
ARM9 at 4x, the PC's save state near the sword and bench/walk.txt (Link walking), 1800 frames.

| ms per frame | mean | p50 | p95 | max |
|---|---:|---:|---:|---:|
| emulation | 133.2 | 113.0 | 182.8 | 273.2 |
| of it, melonDS rendering (2D + 3D) | 42.9 | 43.0 | 44.4 | 50.3 |
| the rest (recompiled ARM9, ARM7 interpreter, timers, DMA, sound) | 90.2 | 69.5 | 139.6 | 225.5 |

- 7.0 frames/s: 8x short of the DS's 59.8. Steady over the whole run (131-135 ms in every 300-frame window).
- The ARM9 runs entirely recompiled: about 117 instructions a frame go through the interpreter.
- The same bench on the PC (Ryzen 5 3500U) took 7.4 ms: the Vita is about 18x slower, as estimated.
- Rendering alone (43 ms) is 2.6 frames' worth of time: a GPU renderer (DSVita's approach) is not optional.
- "The rest" is bimodal (1216 frames at ~68 ms, 584 at ~136 ms). It is not yet split between ARM7 and ARM9.

Getting there took four fixes, now in CMakeLists.txt and src/vita/: libstdc++ reaches pthread through weak references
that the linker turns into nops unless forced in (-Wl,-u: pthread_cancel, pthread_once, pthread_cond_*); melonDS's
semaphores and mutexes on the kernel's objects (VitaSDK's pthread waits by polling); fibers as kernel threads handing
a baton (a stack switch of our own was stopped by the kernel when it blocked on a foreign stack, stop reason 0x10006;
SceFiber was dropped before the pthread cause was found, and may be worth trying again).

### 2026-12-10, PC, ph_bench: the ARM7 and upstream's speed-ups

The ARM7 timer (src/bench/arm7_timer.cpp, a link-time wrapper on melonDS's ARM7 interpreter) and upstream's speed-ups
as bench settings; 600 frames each, same scene. The PC is noisy (the baseline ran 7-9 ms): read the ARM7 column.

| settings | emulation | the rest | of it ARM7 | ARM7 calls a frame |
|---|---:|---:|---:|---:|
| melonDS's behaviour (64-cycle sync) | 8.9 | 6.8 | 4.2-4.5 | 9800 |
| mic_fast | 5.9 | 3.7 | 1.5 | 9600 |
| spi_instant, rtc_batch=64, spu_batch=32, sync_cycles=256 (each alone) | 6.7-7.1 | 5.1-5.2 | 3.2-3.5 | 3600-9600 |
| all of them (not cpu_speed) | 4.3 | 2.6 | 1.0 | 2800 |

- The ARM7 is about 60 % of "the rest" on the PC; mic_fast alone takes away two thirds of it.
- Timing every call costs nothing visible on the PC; on the Vita each clock read is a system call, hence the
  one-in-16 sampling (bench/cfg/03 checks what timing every call costs there).
- The Vita runs: below.

### 2026-12-10, Vita, ph_bench: the ARM7 and upstream's speed-ups

Same scene as the first Vita run, 1800 frames each, bench/cfg/01..11 (logs kept locally, not in the repo).

| run | settings | wall | emulation | render | the rest | of it ARM7 | all else | frames/s |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| 01 | melonDS's behaviour | 144.6 | 134.3 | 43.0 | 91.3 | | | 6.9 |
| 02 | ARM7 timer, 1 call in 16 | 146.6 | 135.9 | 43.3 | 92.7 | 57.4 | 35.3 | 6.8 |
| 03 | ARM7 timer, every call | 159.9 | 149.6 | 43.1 | 106.5 | 56.4 | 50.2 | 6.3 |
| 04 | mic_fast | 106.7 | 96.2 | 42.1 | 54.1 | 20.8 | 33.2 | 9.4 |
| 05 | spi_instant | 133.9 | 123.1 | 43.0 | 80.1 | 45.6 | 34.5 | 7.5 |
| 06 | rtc_batch=64 | 145.2 | 134.9 | 43.1 | 91.8 | 57.0 | 34.8 | 6.9 |
| 07 | spu_batch=32 | 144.3 | 133.9 | 43.0 | 90.9 | 57.1 | 33.8 | 6.9 |
| 08 | sync_cycles=256 | 140.4 | 130.3 | 43.0 | 87.2 | 55.2 | 32.1 | 7.1 |
| 09 | cpu_speed=1 | 145.5 | 134.6 | 43.3 | 91.3 | 57.9 | 33.4 | 6.9 |
| 10 | mic_fast, spi_instant, both batches, sync 256 | 95.7 | 85.2 | 41.9 | 43.3 | 14.5 | 28.7 | 10.4 |
| 11 | as 10, no timer | 96.1 | 84.9 | 42.0 | 42.9 | | | 10.4 |

- The ARM7 interpreter was 57 ms a frame, 62 % of "the rest". mic_fast takes 36 ms of it, spi_instant 11 ms,
  sync_cycles=256 2-4 ms; the batches nothing measurable. All together: 6.9 to 10.4 frames/s.
- The one-in-16 sampling costs 1.6 ms and agrees with timing every call (57.4 against 56.4 ms); every call costs 15 ms.
- cpu_speed=1 leaves the mean as it is (it moves ARM9 work between frames: lighter heavy frames, heavier light ones).
- Exactly one frame in three is heavy: in run 11, 22 ms of "the rest" on two frames, 86 ms on the third. The extra
  ~64 ms sits in "all else" (recompiled ARM9, melonDS's geometry engine, timers, DMA): not split yet.
- Wall minus emulation is about 10 ms on every frame on the Vita (nothing on the PC): time spent outside the runtime's
  emulation timer, not found yet.

### 2026-12-10, PC: the game's own frame rate

Upstream's probe (`fps_probe=1` in the bench) on the same scene: the game makes a new 3D frame on one VBlank in three,
every time (20 frames/s on the DS), and the ARM9 only works on that frame (busy 1-2 tenths of it at 4x, halted the
rest). Upstream's notes say both games draw their 3D at 30 frames/s, with some scenes at 20 (docs/ENGINE-PLAN.md
39a, games/ph/docs/WISHLIST.md). No published measurement was found. So:

- The DS shows 59.8 frames/s, of which one in three (here) or two (30-frame scenes) is a new picture. Full speed is
  59.8 emulated frames a second; the picture then changes 20 or 30 times a second, as on the DS.
- The bench's frames/s are emulated DS frames: 10.4 is 17 % of full speed, 3.5 new pictures a second in this scene.
- The heavy frame in three on the Vita is the game's own work: its ARM9 code, the geometry it sends, the I/O.

### 2026-12-10, Vita, ph_bench: every part of a frame

Runs 12-14: upstream's speed-ups on (the bench's defaults from now on), 1800 frames. Run 13 (nothing timed): 87.5 ms
emulation, 97.9 ms wall, 10.2 frames/s. Means per frame in run 12, by part (one call in 16 timed; the parts were
then each over-counted by the clock's own cost, about 6 ms a frame in all, since taken out):

| part | light frames (2 in 3) | heavy frame (1 in 3, the game's tick) |
|---|---:|---:|
| render on the emulation thread (2D, and composing the 3D) | 41.9 | 42.1 |
| of it, waiting for the 3D thread | 1.7 | 1.7 |
| ARM7 | 13.8 | 15.9 |
| geometry engine (GPU3D::Run) | 2.3 | 26.2 |
| ARM9 I/O (mostly the GX FIFO, it seems) | 0.1 | 33.2 |
| scheduler, without the render | 9.6 | 13.4 |
| timers | 5.4 | 6.8 |
| DMA | 0.0 | 1.1 |
| recompiled ARM9 and the runtime (what is left) | ~0 | ~9 |

- The 2D is the biggest part: 42 ms on every frame, on the emulation thread.
- The 3D rasteriser costs about 104 ms per new picture (run 14 draws it on the emulation thread: 146 ms render on
  heavy frames) but runs on its own core and is hidden at this speed. At full speed it would have 50 ms per picture:
  too slow as well.
- The game's tick costs ~75 ms more than a light frame, and 60 of them are the geometry: melonDS's geometry engine and
  the GX command writes. The recompiled game code itself is cheap (~9 ms a tick).
- The ~10 ms outside the emulation was upstream's perf log: its line for every frame over 10 ms, written to the memory
  card each frame. The bench turns it off now (perf_log=0). Two guest thread switches a frame: the fibers cost
  nothing measurable.

Runs 15-16, with the perf log off and the clock's cost taken out of the probes: 86.7 ms emulation, 87.4 ms wall,
11.4 frames/s (run 16, nothing timed). The calibrated split moves time from the I/O to what is left: on the heavy
frame the geometry engine is 24.2 ms, the ARM9 I/O 12.0 ms and the recompiled ARM9 with the runtime ~33 ms (2.5 ms
on light frames); timers 2-2.5 ms a frame. The game's tick is then about 60 ms of geometry, I/O and game code
together, as before, with more of it in the game code and the runtime's memory access than the first split said.

### 2026-12-11, Vita, GPU step 1: the display through vitaGL

Runs 17 (vitaGL) and 18 (framebuffer), same scene, nothing timed: 11.1 and 11.3 frames/s. Through vitaGL every frame
reaches the screen (1800 of 1800); the emulation thread pays 1.4 ms a frame for it (the copy into the triple buffer:
0.9 ms more than the framebuffer's blit of one frame in 15), emulation 0.8 ms more (the present thread's memory
traffic). The present thread spent 6.2 ms a pass uploading with glTexSubImage2D, and a band of another picture showed
now and then on the bottom screen: the textures were rewritten while the GPU still drew from them. Since then the
thread waits for the GPU (glFinish) before writing, and writes the textures in place (linear layout, a row copy).

Getting there: vglInit's result is no success flag (false at 960x544), and Cg shaders must be created as
GL_CG_*_SHADER_EXT (as GL_*_SHADER vitaGL reads them as GLSL and compiles them at link time, which crashed).

Run 17.2 (in place writes, waiting for the GPU): 11.1 frames/s; per pass 0.40 ms waiting for the GPU, 0.89 ms
upload, 0.29 ms draw and swap, on the present thread. The blue band stayed. Run 19, the same with the 3D drawn on the
emulation thread (threaded=0): no band, 8.1 frames/s (render 76.5 ms). So the band comes from melonDS's threaded 3D on
the Vita, not from vitaGL: the emulation thread composes 3D lines the 3D thread has not drawn yet (still the clear
colour), now and then. Suspect: a frame on which GetLine does not wait (GPU3D.AbortFrame) leaves the scanline count
ahead. Not fixed: in GPU step 2 the 2D composes on the GPU from the whole finished 3D frame, without that count.

## GPU step 2: the 2D on the GPU (design, 2026-12-11)

Goal: melonDS's software 2D (42 ms a frame on the Vita) no longer runs; the GPU composes both screens. Expected:
~88 to ~48 ms a frame, about 20 emulated frames/s, once all of it is on the GPU (not before: a half-done 2D still
costs the CPU its 42 ms).

How it plugs in, without changing upstream:
- **Our own melonDS renderer** (a `melonDS::Renderer` subclass, in this repo). The runtime installs its software
  renderer with `GPU::SetRenderer`; the link wraps that call (as the probes do) and installs ours instead.
- **Per scanline, ours only records** the 2D state each engine draws that line with (`GPU2D::Unit`: DISPCNT, BG
  control and scroll, the affine reference points as they advance, windows, mosaic, blending, master brightness).
  A few hundred bytes a line; no pixel work.
- **At the end of the frame** it takes what the GPU needs: the flattened VRAM melonDS already keeps per region
  (`MakeVRAMFlat_*Coherent`, as its OpenGL renderer does: BG A 512 KiB, OBJ A 256 KiB, BG B and OBJ B 128 KiB,
  the extended palettes), the palettes and OAM, the 192 line records, and the finished 3D frame (the software 3D
  stays, threaded: read whole, which also ends the blue band of runs 17 and 17.2). The present thread uploads them
  in place and draws.
- **Display capture** (the game copying the screen into VRAM) needs the pixels on the CPU: a frame with capture on is
  drawn by melonDS's software renderer as today (ours keeps one inside and hands it the frame). The bench's scene
  never captures (fps probe: 0 captures in 60 frames).
- **The GPU side**, per screen, in passes as DSVita's renderer does: sprites into an off-screen buffer (with their
  priority and window bits), then one full-screen pass composing the four BG layers (text, affine, extended,
  bitmap), the sprites, the 3D, windows, blending and master brightness. Line ranges with the same state are drawn
  with one quad.
- **Shaders written once**, in a subset shared by Cg (vitaGL on the Vita) and GLSL ES 3.00 (the PC), through a few
  macros, so the two cannot drift apart.
- **Checked on the PC first**: the bench runs both renderers on the same frames (EGL, no window, OpenGL ES 3) and
  compares every pixel with melonDS's; only when the scene matches does a Vita build follow.

Order: (1) the renderer in place, recording, still drawing through melonDS's (no change on screen; measures the
recording); (2) the PC harness and the comparison; (3) BG text layers, then sprites, affine and extended layers,
windows, blending, brightness, 3D; (4) the Vita build.

DSVita (GPL-3.0) is the reference for the GPU passes and their Cg; the code here is written for melonDS's state and
this runtime, with DSVita credited where its approach is followed.

### Progress, 2026-12-11: (1) to (3) done on the PC

- (1) `src/gpu2d/renderer.cpp`: ours records every line (`EngineLine`), and each line's sprite state when melonDS
  draws that line's sprites, a line ahead (`ObjLine`). Recording costs nothing measurable (PC, 602 frames).
- What the lines were drawn with is taken when VBlank starts (`Renderer::VBlank`, VCOUNT 192), not at the frame's
  end: `FinishFrame` comes after line 262, once the game has already changed VRAM and OAM for the next frame.
- (2) `gpu2d=2` on the desktop: a surfaceless EGL context (`src/desktop/gl_headless.cpp`) runs our composition
  (`src/gpu2d/compose.cpp`, GLSL ES 3.00 in `compose_shader.hpp`) on every frame and compares it with melonDS's
  picture (`src/desktop/gpu2d_check.cpp`). It needs the 3D on the emulation's thread (threaded=0), as it asks melonDS
  for each 3D line again; the Vita will read the 3D frame whole instead.
- (3) Composed: the backdrop, text, affine, extended (tiles, 256-colour and direct bitmaps) and large BGs, BG mosaic,
  sprites (normal, rotscale, bitmap; a quad each, the depth test keeping the pixel melonDS keeps), the OBJ window and
  windows 0 and 1, the 3D layer, colour effects, master brightness, the screens' power and swap. Not yet: engine A's
  VRAM and FIFO display modes, display capture, and sprite mosaic exactly (counted when a frame uses them).
- Result: every pixel of every frame equal to melonDS's, both screens: the bench scene (300 frames, 3D world, HUD,
  map), and from boot without a state (6600 frames: logos, the intro's water, title, file selection, naming
  keyboard, Wi-Fi setup).

### Progress, 2026-12-14: (4) built, not yet run on the Vita

- Steps 1 to 5 of the plan below are in: `gpu2d=3` (`Mode::Gpu`), the 3D read whole at VBlank through `GetLine`,
  32-bit reads, one shader source for GLSL ES and Cg (`compose_shader.hpp`), the composition on the present thread
  (`present::set_compose`). The PC harness stays exact (600 frames of the bench scene, 3600 from boot); on the PC
  `gpu2d=3` takes the render from 1.88 to 0.68 ms a frame.
- Not known until a Vita run: whether the Cg compiles (its error goes to the log, and the run goes on without
  screens), its speed, and which way up vitaGL keeps render targets (`gpu2d_flip`, configs 20 and 21).

### Plan for (4): the Vita build

Goal: melonDS's software 2D stops drawing; the present thread composes both screens. Expected about 20 DS frames/s
(from 11.1, run 17.2). Steps, in order, each one checked before the next:

1. **The renderer draws nothing in a new mode** (`Mode::Gpu`): `DrawScanline` only records, `DrawSprites` only
   records, and no `soft_->DrawScanline`. melonDS's 3D renderer stays (threaded); the 2D renderer still needs a 3D
   renderer to own, so ours keeps `Soft` for that and for display capture (a frame with `GPU.CaptureEnable` is handed
   to `soft_` whole, as the design says). `GetFramebuffers` returns false only if the runtime copes (it takes the GL
   path then: check `runtime.cpp:452`); otherwise keep returning a framebuffer the present thread ignores.
2. **The 3D frame whole**, at VBlank, instead of `GetLine` per line: `SoftRenderer3D::ColorBuffer` rows
   (`ScanlineWidth` 258, `FirstPixelOffset` 259) with `GPU3D.RenderXPos` scrolling as `GetLine` applies it; with the
   threaded renderer, wait for it to finish first (`Finish3DRendering` at VCOUNT 192 already does). Check on the PC
   that the harness stays exact with threaded=1 then. This ends the blue band (runs 17, 17.2).
3. **Wider reads.** The PC shader reads one byte per fetch (`rd8`); on the Vita each fetch is costly. Upload VRAM and
   palettes as 16-bit texels and the line records as RGBA8 rows (one texel = 4 bytes), and give the shader `rd16`
   and `rd32` that fetch once. Check on the PC first (the harness must stay exact), then measure.
4. **Cg.** The shaders go through a few macros (`uint`/`uvec`, `texelFetch` versus point-sampled `tex2D` at texel
   centres, `gl_FragCoord`, `flat` varyings, the sprite id as a float attribute) so one source builds as GLSL ES 3.00
   and as Cg. Created with `GL_CG_VERTEX_SHADER_EXT` / `GL_CG_FRAGMENT_SHADER_EXT` (as `present_gl.cpp`; created as
   GLSL, linking crashed in SceGxm). To check first, on a small test shader: integer bit operations and unsigned
   wraparound in psp2 Cg (DSVita uses them: see its shaders in `~/projects/ref/DSVita`), integer vertex attributes,
   `gl_VertexID` (likely absent: draw the full-screen triangle from a vertex buffer), depth test on an FBO, and how
   a 1024-wide texture of ~1300 rows uploads in place (`vglGetGxmTexture`, as `present_gl.cpp`).
5. **On the present thread.** The emulation thread hands over a `FrameData` (triple buffer, as the screens today);
   the present thread writes it into the textures in place after `glFinish`, runs the sprite pass and the
   composition into a 256x384 target, and draws that to the screen (A or B on top per `screen_swap`; one swap per
   frame is enough in practice, lines with mixed swap are rare). The copy of ~1.3 MB a frame: DMA or memcpy, measure.
6. **Bench config 20** (gpu2d=3, the Vita mode) and a run: report render ms, present-thread ms per pass, fps.

Risks: Cg integer speed (DSVita's renderer shows it works); the composition shader's length (split the BG kinds
into variants per BG mode if the compiler struggles); VRAM changed mid-frame (raster effects through VRAM, not seen
in the scenes tried).

## Where a frame goes with the 2D on the GPU (2026-12-15)

Run 24 (config 24: gpu2d=3, every part timed one call in 16), ms a frame, means: scheduler (melonDS's events, with
taking the frame's data at VBlank) 19.7, waiting for the 3D thread 15.2, ARM7 13.0, recompiled ARM9 and runtime
10.0, geometry 8.3 (~28 on the game's tick), ARM9 I/O 4.2, timers and DMA 2.2, the 2D itself ~3; 13.2 frames/s.
The 3D wait is melonDS's own (`FinishRendering` at VCOUNT 192): the rasteriser takes ~100 ms a picture on its core.
Before the blue-rectangle fix the counts' drift let the emulation run past it, which is why runs 20.2-22 were faster
(16.1 frames/s) with a wrong 3D now and then.

Run 24.1, VRAM regions copied only when changed (0.03 of 8 a frame): scheduler 14.1, taking the data 2.9 ms (the
3D copied pixel by pixel, a row at a time since), 14.2 frames/s timed.

## GPU step 3: the 3D on the GPU (plan)

Why: the 3D thread's ~100 ms a picture makes the emulation wait ~15 ms a frame, and holds a core. Expected: the wait
gone (~56 ms a frame, ~17-18 frames/s), and a core free for later work (the ARM7).

As step 2 did, without changing upstream:
1. **Record, not draw.** Our `Renderer3D` (in place of `SoftRenderer3D`, in Mode::Gpu) takes, at `RenderFrame`
   (VCOUNT 215): the polygon and vertex RAM (`GPU3D.RenderPolygonRAM`, `RenderVertexRAM`, counts), the render
   state (DISP3DCNT, clear colour/depth/attributes, alpha test, fog, toon and edge tables, the 3D X scroll), and the
   flattened texture and texture palette VRAM (`MakeVRAMFlat_TextureCoherent`, `_TexPalCoherent`, copied only when
   changed, as the 2D's). `FinishRendering` and `GetLine` wait for nothing; the merge pass reads the 3D layer from
   the 3D pass's picture instead of `out3d`.
2. **The PC first.** A 3D pass in the shared GLSL/Cg source: polygons as triangles (melonDS's vertex positions,
   already transformed: 2D screen coordinates, depth, w), textures decoded in the shader from the VRAM block (the 7
   formats), the depth test (Z or W buffer), alpha test and blending; then per-pixel effects in a pass of their own:
   edge marking, fog, toon/highlight, anti-aliasing last (or never). References: melonDS's `GPU3D_OpenGL.cpp` and
   its shaders (GL 3.x), DSVita's `src/core/graphics/gpu_3d` (vitaGL).
3. **Checked against melonDS's software 3D,** as step 2: the desktop harness compares the 3D layer. Exact is not
   to be had (melonDS's own GL renderer is not), so the check counts pixels that differ by more than a small
   amount, and dumps pictures; the target is "looks the same" in the bench's scenes and menus.
4. **The Vita.** The same programs in Cg (step 2's rules: floor() before every float made an integer, no
   arrays, `row`/`line`), compiled at start with the others; the 3D picture into a target the merge reads.

Open: how far polygon counts reach on the Vita's GPU (DSVita manages), shadow polygons (polygon ID tests), and the
game's display capture of the 3D (if Phantom Hourglass uses it, as the touch screen's effects might: the fps probe
saw none).

Progress (December 2026):
- The desktop (gpu2d=2 gpu3d=1, walk 300 frames): 57.6% of the 3D layer's pixels the same as melonDS's, 14.8% off
  by 1-2, 27.6% off by more; to the eye the same picture (the differences are texels: melonDS's Interpolator
  approximates perspective with 9- and 8-bit factors). Drawn: textures (7 formats), Z/W depth, alpha test,
  translucency with the polygon ID rule, toon/highlight, edge marking with anti-aliasing's half blend of the edge.
  Not yet: fog, shadows, lines, anti-aliasing of polygon edges, the clear bitmap (none used in the bench's scenes
  and menus but anti-aliasing, on in every frame).
- gpu2d=2 gpu3d=2: the composition takes its 3D layer from the GPU's picture (with the X scroll): the composed
  frames look the same as melonDS's.
- The Vita (gpu2d=3 gpu3d=2, bench/cfg/25-gpu3d.cfg): `Renderer3D` is not a class of its own: our renderer skips
  melonDS's software 3D (Start3DRendering records and flattens the texture VRAM itself; Finish and Restart do
  nothing), and the frame goes to the sink with the FrameData (the texture VRAM copied only when changed since that
  slot had it). The present thread draws it (gpu3d::Renderer, shaders in the shared GLSL/Cg source:
  src/gpu3d/render3d_shader.hpp) before the composition. Draws are batched: consecutive opaque polygons with the
  same depth test share one, translucent ones with the same ID, depth test and depth writes.

What it cost on the Vita (runs 25-27, 2026-12-15). The emulation went from 14.6 to 18.8 frames/s, but the GPU could
not keep up: 484 of 1801 frames shown (~5 a second). One frame in 16 timed with a glFinish after each part, ms:

| run | set-up | polygons | IDs | final | 2D composition | shown |
|---|---|---|---|---|---|---|
| 25.1 | 5.5 | 84.2 | 34.6 | 11.1 | 67.3 | 484 |
| 26, untextured | 4.9 | 27.6 | 13.4 | 11.2 | 67.4 | 824 |
| 27, no edge marking | 5.9 | 85.5 | 0.6 | 2.5 | 66.9 | 612 |

So decoding VRAM in the fragment shader is too slow for this GPU, in the 3D and in the 2D composition alike (run
24.2, with only the 2D on the GPU, showed 1253 of 1801: ~10 a second). The 3D since: textures decoded on the CPU
(src/gpu3d/texture3d.cpp), again only when the texture VRAM changes (14 times in 1800 frames), and sampled as any
other; no integers in the shaders; `discard` only for polygons whose texture needs it; W-buffering through the
vertices' depth (1 - near / w) rather than a depth written by the fragment; the ID pass a small program of its own.
On the desktop the picture is as close to melonDS's as before (57.8% of pixels the same in the walk, 61.2% in
bench/menus.txt). Next, the same for the 2D composition.
Run 25.2: black screens. The console's compiler gave "fatal internal error" on the final pass with edge marking alone
(the other ten programs compiled, ~0.3 s each), and one program failing left no picture at all. Written without
branches since; and if it fails again, edge marking without the blend, or none (the log says which).

Run 25.3, with the new 3D: the picture right; 3D set-up and textures 2.0 ms, polygons 2.5, IDs 1.7, final 3.4 (~135
before); 1192 of 1801 frames shown (12.4 a second), 18.7 emulated. The 2D composition, 63.5 ms, is what is left.

### The 2D composition made for the Vita's GPU

src/gpu2d/fast.{hpp,cpp} and layers.{hpp,cpp}, in place of the first way (compose.cpp's shaders) wherever a frame
allows. The CPU (the present thread) draws each BG whole into a texture, again only when its VRAM or a colour it uses
changes (FrameData::version), and each engine's sprites into a picture of the screen when OAM or theirs change. The
GPU places the BGs on their layers (a rectangle for lines scrolled alike, one a line for affine BGs), and merges them
in rectangles of one state (priorities, windows, effects, brightness: uniforms worked out on the CPU), without
integers. Left to the first way, whole frames at a time: the OBJ window, BG mosaic, the VRAM and FIFO display modes.

On the desktop (gpu2d=2): every pixel the same as melonDS's over the walk (300 frames), bench/menus.txt (1500) and the
game's start without a state (3000); no frame needed the first way; BGs drawn 3 times in the walk, 437 in the start.
If the console's compiler refuses its shaders, the first way is used (the log says so). gpu2d_fast=0 asks for it.

Run 28.1, the first with it on the Vita: 1801 of 1801 frames shown (1191 before), none by the first way; the 2D
composition 9.3 ms of GPU (63.8 before), the CPU's layers 2.3 ms a frame on the present thread, 377 rectangles in 6
draws; the whole picture about 18.6 ms, 3D and 2D. 19.1 frames/s emulated: the GPU no longer holds anything back, the
emulation thread does (52 ms a frame: ARM9 and runtime 13.1, ARM7 12.7, scheduler 8.4, geometry 8.3, ARM9 I/O 4.1).

### The ARM7, and the stops between the CPUs

What the ARM7 does in this scene (counted on the PC): about 22,000 instructions a frame, 99.5 % ARM (not Thumb), over
some 3,500 addresses, the sound driver most of it: no few hot routines to replace. On the Vita that took 12.7 ms, ~570 ns
an instruction. It runs in slices of ~95 instructions with everything else in between, so each finds the caches cold.
DSVita's way (its HLE of the ARM7: a sound driver of its own, 2,458 lines) was left aside for two steps that keep the
console as it is (the sound driver, the microphone, save states):

- **src/arm7/arm7.cpp** (`arm7_fast`): our interpreter in place of melonDS's. RAM reached directly, the common
  instructions decoded in place, the rare ones by melonDS's functions. Exact: the ARM7's registers, time and memory,
  hashed after every slice (`arm7_trace=1`), are the same as melonDS's over the walk (600 frames), the menus (1500) and
  the start (3000); `arm7_fuzz` runs random code on both. (It found a fault in melonDS: its table has ROR for EORS
  with LSR #16 to #31, entry 0x03A. Ours shifts.) PC: a busy slice takes 0.65 of the time.
- **src/arm7/sleep.cpp** (`arm7_sleep`): the ARM7 is halted in ~2600 of the ~2800 stops a frame. While it is, the ARM9
  runs to the next event or timer overflow instead of 256 cycles at a time (1024 with the geometry engine at work).
  1172 stops a frame instead of 2806. This one moves the timing a little: one frame in 20 compared over the same three
  scripts, 288 pictures, all the same.

Run 29, both on the Vita: 21.4 frames/s (19.1 in run 28.1), every frame shown. ARM7 8.4 ms a frame (12.7), timers 0.9
(2.0), scheduler 7.9 (8.4), 1189 stops. A frame is now 46.5 ms: 21 ms in two of three, 99 ms in the third, in which the
game works out its next picture: geometry engine 24.0, ARM9 I/O 12.2 (the GX commands going in, most likely), ARM7 9.4,
scheduler ~9, the ARM9 and runtime ~39.

### The geometry engine, and the waits (2026-12-15)

Counted on the PC, a frame that draws (one in three): 23,000 words through the command FIFO, 6,600 vertices, 2,500
polygons (72 % outside the view, 9 % culled, 12 % whole, 7 % clipped), 3,900 normals, 200 matrix products. Nine words in
ten come by DMA. And the ARM9 goes round ~27,000 turns of loops that only wait: for the divider and the square root
(~25,000 reads of DIVCNT and SQRTCNT) and for the geometry engine (~4,000 reads of GXSTAT), each read through the
runtime's slow memory path. (The runtime's ARM9 is four times as fast as the DS's, cpu_speed=4: it waits more.)

- **src/gx/gx.cpp** (`gx_fast`): what GPU3D::Run does, the FIFO's writes and the DMA that feeds it, on melonDS's own
  state. Commands read in place, the FIFO and its IRQ brought up to date once a run, NEON for matrices and vertices, one
  floating-point reciprocal a vertex for five integer divisions (the Cortex-A9 has none), no clipper for polygons all
  inside or all outside, the lights' products kept between normals. Exact: the engine's whole state, its queue and
  every polygon and vertex, hashed after each run (`gx_trace=1`, with `skip_waits=0` so that both make the same runs),
  are the same as melonDS's over the walk (600 frames, 1.5 million runs), the menus (1500) and the start (3000). The
  NEON code is checked there through plain-C stand-ins (vec.hpp), not as ARM code.
- **src/gx/bus.cpp** (`skip_waits`): our functions in the table through which the recompiled game reaches memory
  (`ntr_host`). A waiting loop is taken straight to the turn in which what it reads changes, or the next event comes.
  Exact: the ARM7's trace is the same with and without, over the same three scripts.

The 2D check is still exact on every frame, the 3D one gives the figures it gave. PC, the walk, gpu2d=3 gpu3d=2: 4.15 ms
a frame of emulation before, 1.92 after.

Run 30, on the Vita: 27.3 frames/s (21.4 in run 29), every frame shown. Frames that draw 68 ms (99), the others 21.5 as
before:

| part, ms | light frames (2 in 3) | heavy frame (1 in 3) | the three together |
|---|---:|---:|---:|
| ARM9 and runtime | 1.3 | 30.1 | 32.6 |
| ARM7 | 8.0 | 9.4 | 25.5 |
| scheduler, without the render | 7.4 | 8.8 | 23.6 |
| geometry engine | 0.3 | 12.0 | 12.6 |
| render | 3.4 | 3.5 | 10.3 |
| timers, DMA, ARM9 I/O | 0.7 | 4.1 | 5.5 |
| all | 21.5 | 68.1 | 111 |

The DS does those three frames, one new picture in this scene, in 50 ms: 27.3 frames/s is 46 % of full speed, 9 new
pictures a second of the DS's 20 (of 30 where the game draws on one frame in two). What every frame pays (ARM7, scheduler,
render) is now more than half of the total.

### The scheduler: the sound, and the repeated 3D (2026-12-15)

What melonDS's scheduler runs, timed by event on the PC: the sound mix 61 %, the screens' lines 36 % (the recording of
the 2D and the 3D in them), RTC, divider and square root 3 %. In the game some 8 channels sound at once, all ADPCM; sound
capture is on only in the intro.

- **src/spu/spu.cpp** (`spu_fast`): what SPU::Mix does, each channel's 32 samples in one go instead of 16 channels for
  every sample, idle channels passed over, the resampler's 16 additions with NEON. With capture on, a block ends at each
  write to memory (channels may play it). Exact: every channel's state, the capture's memory and the output, hashed after
  each mix (`spu_trace=1`), the same as melonDS's over the walk, the menus and the start (with capture); and the ARM7's
  trace too.
- **The 3D picture again**: the game makes a new one every second or third frame. In between, the frame's polygons are
  no longer recorded and copied, nor drawn by the GPU: its last picture is still there. (melonDS's RenderFrameIdentical;
  1,300 such frames of the walk and the menus compared whole, all the same.)
- `timing=0` now turns off the render timers too (~800 clock reads a frame).

Runs 31 and 32 (`logs/results/bench-31-result.txt`, `bench-32-result.txt`; 1800 frames of the walk):

| | run 30 | run 31 | run 32 (`timing=0`) |
|---|---|---|---|
| frames/s | 27.3 | 28.7 | 35.2 |
| scheduler, ms a frame | 7.86 | 6.63 | not timed |

The bench's own clock reads (`timing=16`) cost ~6.4 ms a frame: compare timed runs only with timed runs. 603 of 1801 3D
pictures were drawn, the rest kept. Run 31's picture flickered a little (see the faults below).

### The sound played (2026-12-15)

Up to run 32 the bench mixed the game's sound and threw it away: the runtime hands the samples to `Host::on_audio`, and
the bench's host had none. Now `src/vita/sound_vita.cpp` plays them (`sound`, on by default), on a thread of its own, from
a queue (`src/bench/sound_queue.hpp`). While the game runs below full speed there are too few samples: the queue plays
them more slowly instead of leaving holes, so the sound is slow and low in pitch, and right only at full speed. With the
frame times of runs 31 and 32 on the PC: one gap, at the very start, at 0.48 and 0.59 of full speed on average; at full
speed no gap. Run 33, with the sound: 35.6 frames/s (run 32 without: 35.2), one gap, no samples dropped. `sound_dump=1` (desktop) writes the samples to a file.

### The recompiled ARM9 code (2026-12-15)

Run 35 (sound, and the shadow right) gave 35.3 frames/s. In the frame that draws, the ARM9's own code and the runtime are
the largest part (30 of 68 ms in run 30). What made upstream's C slow, as compiled for the Vita: the guest's registers and
flags live in memory, and any guest store may alias them, so they are loaded and stored again at almost every instruction;
each compare works out four flags, which hardly ever are all used; a memory access is a page lookup, often through a call,
and a push of ten registers makes ten; a computed call looks its target up in a hash map, a jump twice.

- **tools/arm9_opt.py** rewrites the generated C when it is built (`PH_ARM9_OPT`, on by default; upstream's files stay as
  they are). Registers and flags become locals, stored to the NtrCpu only before something that looks at it and loaded
  again only if still needed; cycles are gathered in a local; pushes and pops look their page up once (`src/arm9/fast.h`).
  Over the whole game (24,609 functions), flags cross a call in few places: 28 functions return theirs (floating point),
  and there they are stored. Two places seem to look at the carry after a computed call, which no compiler's code does:
  taken not to. Loops that may be waiting for the hardware still store every register before they read (`src/gx/bus.cpp`
  compares them).
- **src/arm9/calls.cpp** (`arm9_calls`): the runtime's lookup on a flat table, with the same checks of which overlay is in
  memory.

Exact, on the PC: the traces of the geometry engine and of the sound over the walk (1800 frames), the menus (1500) and the
start (3000), and the ARM7's over 300 frames of the walk, are the same as the binary before. The PC gains little (10-20 % of
that part, and noisy: it has large caches and renames memory); the ARM code of the functions used most is about as long
as before, with far fewer loads and stores on the way through. What it gives on the Vita is for run 36 to say.

**On the Vita (runs 36, 37).** 37.6 frames/s (run 35: 35.3), 26.6 ms a frame in place of 28.3; 38 to 41 was expected. Timed,
"ARM9+runtime" went from 10.6 to 8.9 ms a frame (run 31 to 37), the other parts as they were. Refreshes still go by threes: one of
53.9 ms, where the game draws, and two of 13.4; 80.7 ms against the 50.2 of full speed. Parts of the long one, timed (61.3 ms):
ARM9 21, geometry 12.3, scheduler 11.3 (with what it calls), ARM7 8.9, 2D recording 3.5, ARM9 I/O 2.1.

### The geometry engine on a thread of its own (2026-12-16)

`gx_instant=2` (the default since run 40). The engine's work (12.3 ms of the refresh that draws, run 37)
goes to another core. In its way: how long melonDS's engine takes over a polygon depends on whether the polygon is kept, so with
its timing each thread would wait for the other at every one. So the engine here takes no time: a command is done when it is
written, the ARM9 never waits, and only a SwapBuffers holds the queue until the VBlank. Not melonDS's timing any more.

- The emulation parses the writes, puts the commands in a queue (`src/gx/ring.hpp`) and keeps what GXSTAT shows (the
  stacks' levels, their error). The thread has the matrices, lights, vertices and polygons (`src/gx/gx.cpp`).
- They meet at the VBlank that takes a finished list, at a test command, when the game reads a result or a matrix (it reads the
  clip matrix some 6 times a picture), and for a save state. What comes out does not depend on either's speed.
- The ARM9's stops are no longer held short while the geometry engine works (`src/arm7/sleep.cpp`).

On the PC: every finished 3D picture the same, polygon by polygon and in the same frame, as with melonDS's timing: 600 (walk), 501
(menus), 1732 (boot). Of the sound's samples 1 % differ: one effect starts a little sooner. With and without the thread
(`gx_instant` 2 and 1) the same pictures at the same cycle and the same sound, six runs over. `gx_trace` writes each
picture's hash to `<out>.gx.pic`. The geometry in the emulation's thread: 0.27 to 0.07 ms a frame; waits ~26 us a picture.
Configs 38 and 39 (timed).

**On the Vita (runs 38, 39).** 43.8 frames/s (run 36: 37.6), 22.8 ms a frame in place of 26.6; polygons counted as on the PC. The
refresh that draws went from 53.9 to 42.4 ms, the two others are as they were (13.3): 69.1 ms by threes, against 50.2 at full speed.
Timed, the geometry went from 4.2 to 0.55 ms a frame, with the rest unchanged: ARM9+runtime 9.0, ARM7 8.1, scheduler 6.7, 2D recording
3.0.

### The sound mixed on a thread of its own (2026-12-16)

`spu_thread` (on by default since run 40). The mix is most of the scheduler's time, and little waits for it: the ARM7's
reads and writes of the sound registers, the next mix, the frame's end. `src/spu/spu.cpp` gives each mix (32 samples, some 17 a
frame) to another thread, and melonDS's functions that touch the SPU wait for it first (`--wrap`).

- **Memory**: the channels read it 16 bytes at a time, in an order their state settles beforehand. So the emulation copies
  the bytes a mix may read when its event comes, and what the game writes meanwhile changes nothing. No read went past
  the copy in the walk, the menus and the start (the count is in the report; such a read would go to memory).
- **A mix not begun when it is needed** is done by who needs it, so the thread never holds the emulation up for longer than the
  mix itself. Sound capture writes to memory: those mixes stay where they were.
- **Waking the thread** costs more than the mix on the PC (scheduler 0.2 to 0.6 ms a frame), which says little about the Vita's
  kernel. So there are two ways: 1 wakes it for each mix, 2 has it look for one every 100 us.

Exact: the SPU's state after each mix (`spu_trace`) and, with the thread really running alongside, every sample that comes
out (`sound_dump`), the same as without it, over the same three scripts. Configs 40 (woken), 41 (looks), 42 (40, timed).

**On the Vita (runs 40 to 42).** Woken for each mix (1): 47.1 frames/s, 21.2 ms a frame (run 38: 43.8, 22.8). Looking for work
(2): 44.7; half the mixes were needed before it had looked. So it is woken, and the other way is gone. The refreshes by
threes: 40.7 + 2 x 11.8 = 63.6 ms, against 50.2 at full speed. Timed, the scheduler went from 6.65 to 5.04 ms a frame, the rest as it was: ARM9+runtime 9.0, ARM7 8.0, 2D
recording 3.05. 13,057 of the 30,060 mixes were still being made when something needed them.

### The ARM7's program compiled beforehand (2026-12-16)

`arm7_compiled` (on by default). The ARM7 is 8 ms of every Vita frame, and nearly all of it is decoding: some 26,000 instructions a
frame, each with a branch the CPU cannot foresee. But it runs one program all game, copied from the ROM to the WRAM at the
start. `tools/arm7_gen.py` takes it from the player's ROM when building (`PH_ROM`; without one it is interpreted), with the BIOS
(melonDS's own), follows its branches and writes it as C++: 14,685 instructions in 1,110 pieces. The output holds the game's code and
stays in the build folder.

- **The same code for both.** `src/arm7/core.hpp` has the instructions, taken out of the interpreter; a piece calls them with the
  instruction a constant, and the compiler does the decoding.
- **Time is looked at once a block**, only entered with time for all of it; what is left of a slice is interpreted. Looking
  after each instruction, as the first version did, took the compiler over 11 minutes and 4.6 GB for one file.
- **Each kind of instruction cut down once** (`Core::arm_as`). With the whole decoder inlined at each place, the Vita's compiler had
  finished none of the eight files after 19 minutes; now its build takes 4.
- **A piece is used only if its code is what is in memory**, looked at every eight frames, and when the WRAM is mapped
  anew. The report says how many are in use.
- **A trap**: the first version looked when `NDS::NumFrames` changed, which this runtime never moves. It looked once, before the
  program was there, and 95 % went on being interpreted with every comparison passing. Count what runs, not only whether
  it is right.

Of the instructions run in the walk, 92 % are compiled; the rest are the slices' ends, and what changes the CPU's mode.
Exact: the ARM7's state after each slice, the sound and the 3D pictures are those of melonDS's interpreter (`arm7_fast=0`) over the walk
(1800 frames), the menus (1500) and the start (3000). On the PC the ARM7 goes from 0.64 to 0.44 ms a frame, timed. Configs 43, and
44 (timed).

`arm7_fuzz` had a hole: a long slice that ended otherwise is run again one instruction at a time to tell where, and the round could
end before getting there. It now goes on to the end, and compares the memory after each long slice. Every case so far (3000
rounds, seed 3) is code that wrote over itself or data run as code, which are left out on purpose.

**On the Vita (runs 43, 44).** 56.4 frames/s, 17.7 ms a frame (run 40: 47.1, 21.2). Timed, the ARM7 went from 8.0 to 4.4 ms, the rest
as it was. The refreshes by threes: 36.2 + 8.7 + 8.3 = 53.2 ms against 50.2; 116 of the 600 threes fit, and the 95th percentile
is 58.6, so full speed that holds takes some 8 ms less a three, not 3. One long stop, 270 ms over two refreshes near the
end, with 20 times the ARM7 slices and much DMA and I/O: it looks like the game loading something. Next in
size, timed, in the refresh that draws: ARM9+runtime (some 21 ms), scheduler 9.2, ARM7 5.0.

**2D recording: not worth it.** Its 3 ms in run 42 are mostly the bench's own clock, read some 770 times a frame when timing; what it
really takes was put at 0.6 to 0.8 ms. Left as it is.

### The game played (2026-12-16)

`phantom.vpk` (title PHVT00001) is the bench's own program with `play.txt` in its package, which makes it run `src/play` in place
of the measurements. It is for finding what runs slowly in the whole game, not only in the bench's 30 seconds.

- **Controls**: upstream's hooks in the game (`ph_pad_hooks.cpp`) give the stick and the buttons Link's moves, as on its other
  platforms; the touch screen is the DS's bottom one, wherever the layout has it. The right stick stands in for what the Vita lacks
  (up: blow; down: close the DS) and for the layout and a mark in the log. The pointer, the choices with the D-pad and the item aiming
  by stick of upstream's front end are not here: those are touched.
- **Speed**: 59.8261 refreshes a second (`pacer.hpp`). The refresh the game draws in may come late, and those after it catch up; more
  than 60 ms behind is lost, and counted.
- **The save**: `ux0:data/phantom-vita/play/azee.sav`, taken the first time from the bench's `azee.sav`, which is left alone. Written by
  a thread of its own a moment after the game stops writing, beside the old one (`.bak`).
- **The log**: `play-NN-result-seconds.csv`'s line a second has the place, the speed, the worst three refreshes and Link's position, and a
  mark writes out the last 600 refreshes. `play-NN-result.txt` (only when left by Start + Select) sums up each map.
- **Settings**: `ux0:data/phantom-vita/play.cfg` takes the bench's, and `layout` (0 to 2), `language` (the console's if not given) and
  `pace`.

Checked on the PC (`--set play=1`, `bench/play.txt`): Link walks by the stick, the speed holds at 1.000, and a save made from nothing is
written and read back.

**The first session on the Vita** (`play-03`, 2026-12-16; 149 s, Mercay Island): 48 refreshes a second on average on the island (median
47.7; the slowest tenth of the seconds under 44.2), no crash. The first seconds there ran at 16.8 ms a refresh, as in the bench, and from
the 43rd on at 19 to 22 with no more polygons. On the PC the same happens after closing the DS's lid (the right stick down), +12 % for
good: the DS's sleep leaves `CPUStop_Wakeup` set, which only melonDS's `RunFrame` clears, and `arm7_sleep` does nothing while any stop
is set. `src/arm7/sleep.cpp` now clears it. That the lid was closed in that session is deduced, not logged; the log now has a `#` line
for each use of the right stick. Besides that, a refresh costs 1.3 ms more for every 100 polygons sent (51.8 a second at 650-700,
45.0 above 850), and entering a place stops the game for up to 1.5 s.

The screen's text is now the refreshes a second, as FPS (60: full speed).

**The second session** (`play-04`, 605 s, no crash; median refreshes a second): Mercay's first map 53 (47.7 before the lid's fix), map 1 (the
cave's outside) 55.6, map 10 59.8, map 19 55.5, Mountain Passage 49. Outside the cave the refresh that draws takes about 43 ms and the
other two 7 each: 57 against the 50.2 of full speed.

**The controls** (`src/play/moves.cpp`, `docs/CONTROLS.md`), from that session's complaint. The game looks at the buttons 20 times a second,
and for the sword not at all during a stroke, so upstream's hooks lost most presses: a press is now kept 20 refreshes. A throw was
ignored with the stick held, and went 30 pixels: the distance touched is the distance thrown, now 80. Barrels and pots are not in the game's list
of actors, so what Link stands against is known by his not getting on. Seen on the PC with pictures (`PH_PLAY_SHOTS`), the sword with the
player's own save. Not seen in the game: the items aimed by stick (upstream's `item_aim`), as that save has none.

**The code's order** (`tools/order_ld.py`, `tools/play_order.txt`; about 1 refresh a second more, see below). Of 29 MB of code, a refresh outside the cave
runs 1684 functions (1.9 MB), which lay all over it. They are now first and together (90 % within 1.8 MB), then those of a walk and of a session. The
list was taken on the desktop by a breakpoint on every function. Building the game with each function apart took 50 minutes; a new order is only a link.
Also `gx::write` made each command in two halves and read it back whole, which waits for both. To compare with `play-04`: outside the cave, map 1, 17.7 ms a refresh.

**The third session** (`play-05`, 178 s, no crash; the code in order): Mountain Passage 49.5 refreshes a second, map 1 56.5. At the same spots as
`play-04` 3 to 5 % less a refresh. Only 56,246 of its 146,083 sound mixes had gone to the sound's thread: the rest were refused, for the DS's
capture units (the game's echo, in the cave) or for high notes. The player also saw dark lines in the textures for seconds at a time.

**After it, measured in the fourth session below:**

- *Every sound mix on its thread* (`src/spu/spu.cpp`). What the capture units write is kept and put in memory when the emulation takes the mix;
  what a mix may read was reckoned five times over, which refused the high notes. 100 % of the mixes on the PC, the sound the same byte for byte.
- *The matrix the game reads back* (`src/gx/gx.cpp`, `Matrices`). Ten times in a drawing the game makes the projection the identity and reads the clip
  matrix, to get its own position matrix, and each time the emulation waited until the geometry thread had done all that was queued. It now keeps
  its own copy of those matrices. On the PC, over 14,000 refreshes, 16 waits where there were 49,677; 657,568 words compared, none different
  (`PH_CHECK_CLIP`).
- *The display lists sent by DMA taken in one go* (`packed_dma`): some 23,000 words a drawing, one by one before. 7 to 13 % less emulation on
  the PC.
- *The targets of computed calls last used* in a small table before the large one (`src/arm9/calls.cpp`): within the noise on the PC.

The polygons of every picture and their times, the ARM7's and the sound's traces are the same as before over two walks with the player's save.
`play-NN-result.txt` now also says how long the emulation waited for the sound.

**The fourth session** (`play-06`, 297 s, no crash): Mountain Passage at a median of 59.6 refreshes a second (49.5 before), the slowest tenth of the
seconds under 54.9; its second map 58.6, under 52.8. The emulation waited for the sound 0.09 ms a refresh, for the geometry 1566 times in all. The first
seconds of a place (1 to 1.5 s) are still lost.

**Blocks and levers by stick** (`Moves::in_hand`, `src/play/moves.cpp`). The number of what Link does is the second word of the object at `0x027E0FD0`: 6 a lever in
hand, 7 a block in hand (its actor at `+0xE0` of the object at `0x027E0FD4`; none while a lever comes out), 8 pushing, 9 pulling. The game then looks only at its
arrows, so the stick touches them: 33 pixels behind Link, 60 ahead of him. Tried on the PC with the player's save: a block pulled and pushed across and up and down,
four steps on end with circle held, let go; a lever pulled.

**The fifth session** (`play-07`, 546 s, no crash; very likely the build before the intro's fix). Median refreshes a second: Mountain Passage 59.5 and 59.2,
Mercay's map 3 59.8, map 17, the shop, 48.4. In the shop's own scene, and on the title, the game draws in every refresh, not in one of
three: it has 3D on both screens, captured (see "The intro flickered black" below), and each refresh takes 20 to 22 ms. Entering a place still stops the
game for 1.4 to 3.9 s. The save of that session (`play-07-azee.sav`) starts in front of the shop.

**The whole display** (`src/play/pad.hpp`, `kLayout`). The first layout is now the bottom screen over all 960x544, stretched (a third wider
than it should be, until the 3D is drawn wide), and the top one, the map, over its upper right corner at 60 % opacity. The text
(the refreshes a second) lies over the picture too, as strips of the panel. While the game has 3D on both screens
(`gpu2d::two_screens`) both are shown at the same size in its place: in the shop the words are on the top one. On the PC, from the log's
`# screens` lines: both through the title, the whole display once in the game, both again in the shop's scene. Not yet run on the Vita.
Next: the real wide picture, by upstream's way (PH-PORT.md, "Widescreen test").

**The wide picture.** In the layout over the whole display the game is seen wider instead of stretched: 336 x 192 (1.75; the
display is 1.765), 40 pixels more on each side (`src/gpu2d/wide.hpp`).

- The game's own projection and culling are made wide by upstream's `ph::set_wide_extra`, on while that layout is shown. Our geometry
  engine (`src/gx`) knows the wide projection by its proportions and gives positions over 336; whatever else is drawn (the title, flat
  pictures) keeps the DS's 256 in the middle. Flat pieces that reach the DS screen's edge, the black round the circle a place opens from,
  go on to the new one.
- The 3D and the 2D pictures are 336 wide always; which part is shown is decided frame by frame (`FrameData::wide`). Menus, the map and
  the title are still the DS's 256, stretched.
- The 2D lies in the middle. Sprites along the top or bottom at a side (hearts, Menu) go out to it; small ones in the middle go as the
  3D under them does, unless a message or the pause is up. The pause's dark lines, sprites all over the screen, are repeated in the margins.
- Touches (`wide_touch`): the world itself takes them squeezed into 256, as the game projects it; what is 2D, where it is drawn.
- melonDS cannot draw such a picture, so none of it is checked against it. `--set play=1 --set gpu2d=3 --set gpu3d=2 --set wide=1 --set
  shots=N` on the PC writes the display as the Vita would show it (`src/desktop/shots.cpp`). Looked at so: the village, the shop, a
  message, the pause, the map, the collection. Without it engine A is exact as before.
- On the Vita `wide=0` in `play.cfg` goes back to the stretched picture.

**The map was opaque on the Vita.** It was blended over the game by the GPU; why that did nothing there was not found. Both screens are in
one texture, so the shader that draws the map now reads what is under it and mixes the two.

**The start.** Some half a minute with nothing but a logo: the shaders compiling. Now a loading screen is up from the first moment
(`src/vita/ui_vita.cpp`), on a framebuffer of its own until vitaGL shows its first picture (vitaGL's logo is left out, by `--wrap`), and
the compiled shaders are kept on the card (`src/vita/shader_cache.cpp`, `ux0:data/phantom-vita/shaders/`), by their source's hash. If
a start ends before they have drawn some seconds of the game, the next one throws them away and compiles again. Not yet run on the Vita.

Both seen on the Vita (play-08, play-09): the map transparent, Mercay at full speed, the pictures made ready in 0.2 s the second time
(29.1 s the first). The title and its menus run at 32 to 40.

**Our own options** (`src/play/settings.cpp`): the map, its opacity, the layout, wide or stretched, the FPS. The window opens over the game
while the pause's sheet of sprites is up (`gpu2d::sheet_over`) or the course is the title's, or none after it. It is drawn by the CPU on the
panel, shown through `present::set_strips`, and takes its buttons and fingers from the game until they are let go. Kept in
`ux0:data/phantom-vita/options.txt`, which is read after `play.cfg` and wins over its `layout`. `wide=0` in `play.cfg` still makes the
wide pictures impossible, and the option then does nothing. The PC's `shots=N` shows the window too, with `finger x,y` in a script. Not
yet run on the Vita.

**A finer picture, 1: where the vertices are.** The DS puts every vertex at a whole pixel. At twice its resolution that would leave sharp
edges that jump two pixels at a time. `gx.cpp` now keeps the place in 256ths as well (in melonDS's `Vertex::HiresPosition`, unused here), always
within the DS's own pixel; it is recorded with the frame (`gpu3d::Vertex::part_x`, `part_y`) and used when `Renderer::set_fine` is on. It is
off, and the picture then the same byte for byte. Over 2 million vertices 342 lay outside the DS's pixel, none by more than two
256ths, and the parts are spread evenly.

**A finer picture, 2: the 3D at twice the size.** `gpu3d::Renderer::set_scale(2)`: 672 x 384 (its own set of pictures, about 5 MiB, made when first
asked for; the programs are the same, the final one told the size by a uniform). The vertices are then the fine ones. The outline is one
pixel of the finer picture, half the DS's: kept as thick as the DS's it covered Link's ears and boots. Textures stay the DS's, nearest. Nothing asks
for it yet; at 1 the picture is the same byte for byte.

**A finer picture, 3: the 2D over it.** `gpu2d::Composer::set_scale(2)`, to go with the renderer's. Only engine A's half of the composition is
finer: 672 x 384 of it, with engine B's 192 lines at the DS's size below (`Composer::area` says where each is), as B has no 3D of its own and
is the small map most of the time. BG 0, the 3D's layer, gets a picture twice as fine; the others and the sprites stay as they are, read with
nearest texels, so their pixels are 2 x 2 squares. The merge's shader is the same. What the first way has to compose comes out at the DS's size, with
the 3D cut down to it. On display, a picture finer than its place gets plain bilinear. Looked at on the PC: the village, the shop, a message, the pause,
the map, the circle between places, the title; at 1 the same byte for byte. Nothing asks for it yet.

**A finer picture, 4: the option.** "Resolution: x1 / x2" in our options window (`Settings::fine`, x1 at first, x2 since play-11), at once, also
while paused. `PlayHost::input` decides each refresh: at double only in the layouts that show the game large (`Layout::large`), and not in a
scene across both screens (`gpu2d::two_screens`: the title, the shop's counter), where the 3D is drawn at every refresh. The present
thread changes the size between two pictures (`follow_scale`); if there is no room it stays at normal and the log says so. To measure it: the
report has a line for each size (the wait for the GPU after each picture; one picture in 97 timed part by part, `gpu_profile`), and the log's
line a second ends with the pictures shown and the size. The FPS counter is the game's speed: if the GPU falls behind, the game keeps its
speed and fewer pictures are shown, which only that column tells. On the PC: `--set fine=1`. Not yet run on the Vita.

**A finer picture, 5: checked on the PC.** Five runs (the village, the shop, a message, the menu bar, the pause, the map), a picture in 20, made
by the build before any of this, by this one at x1 and by this one at x2: at x1 all 750 the same byte for byte; at x2 each set beside x1's in
squares of 32 pixels, to find what moved or was missing. That found a fault older than this, at x1 only: a tile of the ground
missing for one picture of the game, the water under it seen (twice in 100 pictures walking). A polygon cut at the picture's edge had two corners
on one whole pixel, and with that triangle of no area in the draw llvmpipe left out the whole polygon. Such triangles are no longer sent.
Whether the Vita's GPU ever did the same is not known. The comparison with melonDS gives the same numbers as before.

**A finer picture, 6: to be run on the Vita.** To learn from that run: whether x2 starts at all (the log's "present: the 3D at 2x from now", with the
memory left), the report's line for each size, and the pictures shown a second in the same place at x1 and x2. If x2 is too slow: x1.5, or
the outlines' pass made lighter.

**A finer picture, 7: the first run at x2 (play-10), and what it led to.** The same walk through Mercay at both sizes: the game's speed the same, 41
pictures shown a second at x1, 22 at x2; the GPU some 27 and 48 ms a picture, most of it in the full-screen passes (at x2 the 3D's final
pass 10.9 ms, the 2D's composition 23.4), the polygons 4. Video memory down to 4.4 MiB. Since then:

- A frame that is the one before again in all that shows (`gpu2d::Same`) is neither composed nor shown. The game makes a picture every third
  refresh: in the village 200 frames of 300 are such. The GPU has the 50 ms for each new one. (An empty 3D picture after another no longer
  counts as new: the menus.)
- The 3D's picture is read by the merge itself, not copied into BG 0's first; a BG with nothing on any line shown gets no picture.
- Lines where a BG's picture or the sprites have nothing are known (`Picture::blank`), and where one layer at most is left, most of the
  village's picture, a lighter shader merges (`ONE`).
- Edge marking away from the picture's edge has a program without the edge's tests (`INSIDE`).
- vitaGL's video memory 80 MiB, not 56.
- To see it: the log's `shown` counts new pictures, 20 a second being all the game makes, and `missed` its 3D pictures never shown.

On the PC the pictures are the same byte for byte at both sizes. Not yet run on the Vita.

**A finer picture, 8: x2 keeps up (play-11).** At x2 every 3D picture the game made was shown, on Mercay and in the Temple of the Ocean King:
20 a second at full speed, none missed (22 shown before, repeats among them, with the game's own lost), the wait for the GPU 0.7 ms a picture.
Parts timed: 22 ms the 3D, 20 the composition, of the 50 there are. Video memory 30 MiB free when last logged. The only pictures missed, 206, are the
title's, at x1, where there is one a refresh.
What is slow now is the emulation, at either size: the temple at 80-100% of full speed (18-20 ms a refresh of the 16.7 there are),
the title's second part at 55% (29 ms), and the stops of 1-3 s on entering places.

**The temple's echo (after play-11).** In the Temple of the Ocean King the refreshes without a drawing took ~9.7 ms on the Vita against 5.4 to 7.2 on
Mercay, with the same logic. The difference is its echo: the game records its own sound (the DS's capture units) into a buffer of 512 samples played
again as it fills, and filters it in 32 parts of 16 samples (overlay 14, `0x021530a0`). Each part is an alarm of the ARM7 and a message to the ARM9:
17 more interrupts of each CPU a refresh. The filter keeps its own history, so it can be given larger parts: 4 of 128
(`src/arm9/echo.cpp`, `echo_parts`, 0 the game's 32). The library's other user, the surround sound, asks for 2 itself.
- On the PC, standing and walking in the temple: 4.9 ms per three refreshes before, 4.0 after (Mercay 4.35). On the Vita (play-12): 15.3 ms a refresh,
  20 pictures/s, 97% of full speed with the loads (99.5% without), and the echo sounds right.
- The sound: of 64 s in the temple, at rest the samples are the game's or within 8 of them (of thousands), at the same time. The sounds of passing
  the messages start up to a refresh or two apart, as they also do with the game's own 32 parts and only the CPUs' stops changed
  (`arm7_sleep=0`). With 8 parts not even that; with 2 the sound does differ, some samples late: not fewer than 4.
- On the PC a profile shows the sound thread's wake-up (`pthread_cond_signal`) as a quarter of the refresh: that is WSL's cost, not the Vita's.

**The sea (after play-13).** On the Vita the open sea ran at 74%: 22 ms a refresh, ~15 pictures/s. On the PC it takes 5.1 to 6 ms per three refreshes
against a village's 4.65. What it has more of, and what was done:
- Waits for the geometry thread: the game reads the geometry engine's vector matrix ~60 words a picture. The emulation's own copy of the matrices
  answers those too now (`gx::read_matrix`): 1341 waits become 21. Checked against melonDS's at 1.25 million words: none wrong (`PH_CHECK_CLIP`).
- Waits for the sound's mix: more channels play. While a mix is in hand the sound program's register writes are put by, in order, and its reads of
  a channel's control are answered when the answer is certain (`src/spu`). The sound is the same byte by byte in two sea runs and one of the temple.
- The waves, worked out in overlay 15 (`fn_ov015_02129838`, 160 us a refresh on the PC): as they were then (see below).
- On the Vita (play-14): the sea at 80% (median of the seconds; 74% before), Cannon Island 92% (90%), the Isle of Ember 91 to 93%.
- On the Vita (play-17, play-18): the sea at 75 to 78% (median of the seconds), the Temple of Fire 87 to 100% by map. Map 2 falls to 73% in one
  corner (x -4 to -7, z 13 to 15; the refresh that draws goes from 33 to 47 ms), not looked into.

**The sea again (after play-18).** Counted in instructions on the PC (a sample every 250,000 of them, between two refreshes of the same run; the
clock there is mostly WSL's thread wake-ups): 15.8 million a picture (three refreshes) in the emulation's thread at sea, 11.1 on land, the sound's mix apart.
Of the sea's, 5.3 were the ARM7's, with more sounds to look after, and only 1.5 the waves.
- The ARM7's compiled blocks stopped short of a slice's end, and the interpreter did the rest one by one: 8300 instructions a picture, as dear as all
  the compiled ones. Now a block that has begun is finished, some tens of cycles past the end. And the pieces follow one another without the interpreter's
  state being put back between them.
- On the Vita 42% of the mixes were waited for, 0.14 ms each (play-15). By what the PC shows, two in three are first needed by the next mix, which comes
  too soon when the game is idle. Such a one is now left for the next (`owed`, `src/spu`), up to 96 samples. The sound is the same, byte by byte.
- The game's single writes to the geometry engine, ~9000 a picture at sea, took the long way because of an interrupt raised already: `gx::write_now`.
- The sea's mesh in native code (`src/arm9/waves.cpp`), a strip at a time; `tools/arm9_opt.py` puts the call into the game's loop.
- The DS's divider and square root, waited for ~480 times a picture at sea: each wait stopped the CPU's run for the scheduler to bring the result. Now
  the result is worked out when it is asked for (`src/gx/bus.cpp`, with `skip_waits`).
- The 3D pictures are the same, one by one, over 2678 at sea and 2090 on land.
- Tried and left: the ARM7 to run on alone while the ARM9 waits for an interrupt. Loading a place then calls a function not there yet: the game needs the
  two CPUs closer together than a scanline.
- After: 13.0 million at sea (18% fewer) and 9.6 on land (14% fewer). Not yet run on the Vita.

**Save states** (`play/keeper.cpp`, `PlayHost::states`). The engine's (upstream's savestate.cpp): 5 MB each; one made on the Vita should load on the PC (to be seen).
Taking one needs 24 + ~32 MB for a moment and loading one 24 + ~52: asked of the heap first (256 MB now, 240 before), and refused if there is no room.
The game writes nothing when it saves and nothing changed, so after loading a state its "Save complete" does not always mean the card has it.
Which file is played: the byte at 0x027E0D6A. On the PC: saved, loaded in the same session, from the title with another save, and saved in the
game after it. On the Vita (play-15): one saved and loaded twice, 118 to 123 MB in use and room to spare; it loads on the PC.

**The ship's controls** (`src/play/sea.cpp`, docs/CONTROLS.md). The buttons touch the game's own for the player; which there are, and whether the
engine is at Go, is read off the bottom screen's sprites. The camera is the game's: a stylus held away from the middle sets how fast it turns
(`fn_ov000_0209d3d0`), the update takes it (`fn_ov000_0209d274`), and the stick sets the same before it. In the wide picture Go and Stop go out to
the side. Tried on the PC, save the cannon (the save has none yet).

## Faults seen on the Vita, and what ended them

Kept so a fault that comes back is recognised. Runs are the bench's (`logs/results/`).

**The bubble's background missing, with its files right.** The first version installed had none, and installing over it did not bring it, not even
with the version and the LiveArea's `content-rev` raised. What did: deleting the bubble, restarting the console and installing again. The game's
folder in `ux0:data` is not the application's, and stays.

**A blue rectangle (or band) flashing on the bottom screen** (runs 17, 17.2; again 20.2 to 23). The bottom screen
holds the 3D; blue is its clear colour. Cause: melonDS's threaded software 3D hands over lines it has not drawn yet.
Its waits count semaphore posts: `SoftRenderer3D::FinishRendering` (VCOUNT 192) skips its wait on a frame with
`GPU3D.AbortFrame`, so that frame's "done" stays posted and the next frame's wait returns while the 3D thread is still
drawing; the per-line count (`Sema_ScanlineCount`, taken by `GetLine`) drifts the same way. Not a vitaGL fault:
gone with `threaded=0` (run 19), and writing the frame's data by glTexSubImage2D instead of in place changed nothing
(run 23). Fix (`src/gpu2d/renderer.cpp`, `read_3d`): at VBlank wait for the 3D thread's own `RenderThreadRendering`
flag, reset its counts with `SetupRenderThread()`, and read `ColorBuffer` directly (X scroll as `GetLine` applies
it). The two private members are reached with an explicit template instantiation, upstream unchanged. Checked on the
PC: the harness exact with `threaded=1` (1500 frames of menus). With melonDS's software 2D drawing (gpu2d 0 or 1) the
old way stays, and so may the band.

**2D pixelated, text unreadable, sprites with holes or other sprites' pieces** (runs 20.2 to 22.3). psp2 Cg turns
a float into an integer to the nearest; GLSL truncates. The pixel from its varying (x + 0.5) came out as x + 1 now
and then, and a sprite's number from `v_id + 0.5` as the next sprite's. Fix: every float made an integer goes
through `floor()` first (`PIX`, the ids in `compose_shader.hpp`). A half-pixel shift of the geometry (run 22.1) and
dropping the depth test for back-to-front drawing (run 22.3) were wrong guesses; the second stays (harmless, one
buffer less).

**Dark lines over the boulders, outlines in the light of a cave's way out** (seen in `play-05`; found on the PC with `gpu2d=2 gpu3d=2`, our 3D next to
melonDS's; the fix not yet seen on the Vita). Two faults in `src/gpu3d`. The first line of a texture falls right on its edge, and the GPU's interpolation
could come out just short of it: in a texture that repeats, that is its last line, the boulder's dark foot drawn above it, for as long as it stayed at that place
on the screen. The coordinates are now half a sixteenth of a texel further in (of 0, 0.5, 1 and 2, the nearest to melonDS's picture). And edge marking
outlined what a texture cuts out, where the DS marks only a polygon's own edges. What looks like broken textures in the 3D at a change of place (the old
place drawn with the new one's textures) is the game's own, and hidden by its fade.

**Link's shadow flickers** (seen from run 31 on, first taken for the whole picture). The shadow lies flat on the ground and
asks for the "equal" depth test (polygon attribute bit 14), which on the DS passes within a margin: 0xFF either side with
W-buffering, 0x200 with Z-buffering. Ours was less-or-equal with no margin, so rounding decided pixel by pixel, differently
in each picture. Fix (`src/gpu3d/render3d.cpp`): such a polygon is drawn nearer by the margin. Over the walk's 1800 frames
on the PC, pixels clearly off from melonDS's around those polygons went from 37 % to 13 %. Not done: further in front than
the margin melonDS draws nothing, and we do. A wrong guess first: the 3D pictures kept or timed. Run 34 (`gpu3d_check`)
set 395 of them beside a full draw, on the Vita: not one pixel different.

**Crash right after "recompiled functions ... running"** (first run of config 36; dump: thread `ntr_fiber`, in
`fn_main_02000950`, at an LDRD). melonDS's memories are arrays of bytes with nothing to align them; on the Vita main RAM and
the DTCM lay 2 bytes past a multiple of 4. LDR and STR work there, LDRD, STRD, LDM and STM fault, and GCC makes those
out of `fast.h`'s accesses (the runtime's own copy with memcpy, which is why earlier runs did not crash). x86 never faults, so the
PC could not show it. Fix (`src/arm9/memory.cpp`): the console's pointers to its memories are moved to multiples of 64 as
soon as it is made, within the same arrays (the last part over the DSi's, unused). Both names of the constructor (C1, C2) have
to be wrapped: the Vita's runtime calls C1. The log says "the DS's memories at multiples of 64", and the bench does not start
without it. The same gx, spu and arm7 traces on the PC; runs 36 and 37 ended
well on the Vita.

**How these were found:** config 22 (`gpu2d_dumps`, `gpu2d_dump_every`) writes frames as the Vita composed them,
data and every pass's picture (`bench-NN-gpu2d-FFFFF.bin`); `build-desktop/bench/gpu2d_replay FILE.bin` composes
the same data on the PC and prints, pass by pass, the pixels that differ. The Vita's output being deterministic, a
fault that shows in no dumped frame (as the blue rectangle) is a timing one, not the shader's.

**The fast 2D composition not used** (run 28: its programs compiled, then "GL error while setting up"). vitaGL's
glPixelStorei knows only GL_UNPACK_ROW_LENGTH; any other name, GL_UNPACK_ALIGNMENT too, sets GL_INVALID_ENUM. The
other uses of it came after the last glGetError, and went unseen. Removed everywhere (4 is GL's default). The run's
numbers are the first way's again: 18.7 frames/s emulated, 1191 of 1801 shown, 63.8 ms the 2D composition.

**Cg's other traps** (runs 20 to 20.1): `row` and `line` are keywords; newlib has no `%zu`; vitaGL's
`glGetShaderInfoLog` is empty for Cg (the errors come through vitashark's log callback); one large program takes the
compiler over 15 s and the heap the emulation needs (split into small programs, compiled before the game starts).

**The game's start never got past its first refresh (play-01, play-02).** 231 ms a refresh for ever, no crash: the game's
start waited in a loop. `GPU::CaptureEnable` of melonDS is neither given a value when made nor reset. Fresh memory is zeros on the
PC; on the Vita the shader compiler had used it before. The bench never showed it: it loads a state over the start, and the state brings
the value. Reproduced on the PC with `MALLOC_PERTURB_=165`, narrowed to that one byte by dirtying parts of the block. Now the whole
console's memory is cleared before it is made (`src/arm9/memory.cpp`). Worth repeating with new code: the start and the walk under
`MALLOC_PERTURB_` of 1, 90, 165 and 254 give the same traces as without.

**The intro flickered black (play-06).** The DS draws 3D for one screen a frame. To have it on both, the intro gives engine A
(the 3D) the other screen every frame and captures its picture into VRAM bank C or D; the next frame engine B shows that bank on the
screen A has left, as a bitmap BG or as bitmap sprites. melonDS's software renderer makes that capture, and with the 2D and 3D on the GPU it
draws nothing: the banks stayed black, so each screen was black every other frame. Now the composer keeps A's last picture for each
screen and shows it in place of B's lines when B shows the bank just captured (`FrameData::captured`, `shows_capture`;
`Composer::captures`). Frames the display skips do no harm: the kept picture is then a little older. On the PC, with the banks
blanked as on the Vita: 88% of B's screen black without it, none with it, also skipping two frames of five; over 4500 frames from the
start into the game engine A is exact and B differs only while captured, by the capture's 5 bits a channel. Not done: captures of other sizes
or blended ones, and captures shown any other way. In a fade B's screen has A's brightness of the frame before. Not yet run on the Vita.

## Upstream policy

`upstream/phantom-tracks` stays an unmodified submodule. Changes the Vita needs before upstream accepts them (or that
upstream will not take) live here as patches applied at configure time, the way upstream patches melonDS. Each one
is a candidate pull request. Upstream moves fast: bump the pin on purpose, not on every commit.

## Open questions

- Is `SceFiber` fast enough for the guest thread switches `nitro.cpp` makes?
- Which melonDS patches does upstream rely on outside the GL renderers, and do they assume a 64-bit host?
- How much of DSVita's ARM7 HLE depends on its own core, and what does it take to drive melonDS's SPU and IPC from it?
- Do the gaps DSVita lists (fog, scanline rendering) matter to PH?
- Can melonDS's software renderer run threaded on the Vita's three usable cores, and how much does that buy?

## Local setup

- ROM: `source/zelda-ph.nds`, USA, SHA-1 `4c8f52dd719918bbcd46e73a8bae8628139c1b85` (the one upstream expects).
  `source/` is git-ignored.
