// The geometry engine, run faster than by melonDS and with the same result, cycle by cycle: what GPU3D::Run does, and
// the writes to the command FIFO (through the linker's --wrap, see src/bench/probes.cpp).
//
// A frame in which Phantom Hourglass draws sends some 23,000 words of commands through the FIFO: 6,600 vertices (2,500
// polygons, seven in ten outside the view), 6,500 texture coordinates, 3,900 normals, 200 matrix products. melonDS
// took ~24 ms for them on the Vita, and the ARM9's side of it ~12 ms more. What differs here:
//   - the commands are read where they lie in the FIFO, and the FIFO, its IRQ and its DMA brought up to date once at
//     the end of the run, not at every second word (nothing sees them in between);
//   - matrix products and vertices go through NEON;
//   - the Cortex-A9 has no integer division: one floating-point reciprocal a vertex, corrected to be exact, stands
//     for the five divisions of the viewport and the depth;
//   - a polygon all outside one plane, or all inside, skips the clipper, and vertices are not copied from one buffer
//     to the next (melonDS: up to ten copies of 64 bytes each);
//   - the products of light and material colours are kept between normals.
// The state stays in melonDS's GPU3D, in its form, so either can run the next command (melonDS's own code still does
// where it reads the state by itself, and for what upstream adds: widescreen, joined screens, the command hook).
//
// Vertex::HiresPosition, which only melonDS's OpenGL renderers read (none is used here), holds something of ours instead: the
// place on the screen in 256ths of a pixel, where FinalPosition has it in whole ones (for a picture finer than the DS's).
#pragma once

#include <cstdint>

namespace melonDS {
class DMA;
class GPU3D;
class NDS;
}

namespace gx {

// The engine taking no time, its work done on a thread of its own (or in place). Not melonDS's timing: a command is done
// the moment it is written, so the ARM9 never waits for the engine, save after a SwapBuffers, which holds the queue
// until the VBlank as on the DS. The polygons that come of the same commands are the same, whether threaded or not.
// Set before the runtime is created.
void set_instant(bool on, bool threaded);
bool instant();
// Until the thread has done all it was given: the state and the list in progress can be read.
void sync(melonDS::GPU3D& g);
// Before melonDS's code reads one of the engine's registers, and before it writes GXSTAT or the 1-dot depth.
void before_access(melonDS::NDS& n, uint32_t addr);
void before_status_write(melonDS::NDS& n);
// The clip matrix's words and the vector matrix's, if `addr` (a multiple of 4) is one: from the emulation's own copy, without waiting for the thread.
// (Built with PH_CHECK_CLIP, each read waits all the same and the two are compared.)
bool read_matrix(melonDS::NDS& n, uint32_t addr, uint32_t& v);

// What GPU3D::Run does. False, and nothing done: one of upstream's additions is on, which only melonDS's code knows.
bool run(melonDS::GPU3D& g);

// An address of the command FIFO (0x04000400-0x040005CB), which write() takes.
inline bool is_command(uint32_t addr) { return addr - 0x04000400u < 0x1CCu; }
// What NDS::ARM9Write32 does for one.
void write(melonDS::NDS& n, uint32_t addr, uint32_t val);
// The same, if the engine takes the word at once and nothing else has anything to see to because of it, which is nearly always. False:
// not done.
bool write_now(melonDS::NDS& n, uint32_t addr, uint32_t val);

// What DMA::Run does for one that feeds the FIFO from main RAM (nine words in ten come this way): all but its last
// word without the general memory functions. False, and nothing done, for any other.
bool run_dma(melonDS::DMA& d);

// (for callers that see neither class whole)
melonDS::GPU3D* engine(melonDS::NDS& n);

// The wide picture (src/gpu2d/wide.hpp): `extra` pixels more on each side, the DS's 256 in the middle, for what is drawn in a
// projection made that much wider (known by its proportions) over the whole screen. Set before the runtime is created.
void set_wide_extra(int extra);
// Whether the list last shown had any such.
bool wide_list();

// The one camera (a scene the DS splits over both screens shown as one picture; phantom-tracks' "One camera", after
// LinkFarore's PH-PC-Recomp): the clip matrix moved so that screen `k`'s view (0 top, 1 touch) is widened `s` times and
// moved `cy` screen heights towards the other screen (20.12 both), taking in both. k -1: off. At any time; the next
// matrix built has it.
void set_seam(int k, int32_t s, int32_t cy);
int seam_screen();
// The screen the list last handed over (to be drawn now) was built for: 0 top, 1 touch, -1 the one camera off. When the
// picture turns out on the other screen, seam_wrong: the turns go the other way round.
int seam_list();
void seam_wrong();
// In a wide picture: whether the one camera's scene was narrowed to it (the game's projection not widened: its 256 pixels
// are the picture's middle 256), else the game's own widened view fills the picture.
bool seam_narrowed();

// Several, all from 0x04000440 to 0x0400053C and none a matrix's, if it takes them at once. False: none done.
struct Word {
    uint32_t addr, value;
};
bool write_list(const Word* words, int count);

// What the commands came to since the start (for choosing what to make faster).
struct Counts {
    uint64_t runs = 0, stall_runs = 0, theirs = 0;  // with words in the stall queue; left to melonDS's ExecuteCommand
    uint64_t polygons = 0, outside = 0, culled = 0, inside = 0, clipped = 0;
    uint64_t waits = 0;  // of the emulation for the geometry thread
    uint64_t waits_us = 0;  // what its waits took of the emulation
    uint64_t matrix_reads = 0, matrix_wrong = 0;  // words of the clip and vector matrices read; unlike the thread's (PH_CHECK_CLIP)
};
extern Counts counts;

// ---- the recompiled game's accesses to the geometry engine, the divider and the square root (bus.cpp) ----

// Puts ours before the runtime's slow memory functions in the table the game calls through (ntr_host): the FIFO's
// writes, GXSTAT and the divider's and square root's control registers go straight to melonDS's state.
//
// With `skip_waits`, a loop that only waits for one of them (the game has some thirty, 3 to 11 cycles a turn, and went
// round them ~27,000 times in a frame that draws) is taken to the turn in which what it reads changes, or the
// runtime's next event comes: the same cycle, without the turns between. Such a loop is known by two turns alike: the
// same read, the same number of cycles apart, with the same registers.
void install_bus(bool skip_waits);

// The console whose geometry engine ran last (null before the first run).
melonDS::NDS* running();

struct BusCounts {
    uint64_t waits = 0, turns = 0;  // loops cut short, and turns not taken
    uint64_t maths = 0;             // divisions and square roots waited for
};
extern BusCounts bus_counts;

}  // namespace gx
