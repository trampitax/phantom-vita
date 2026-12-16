// Where an emulated frame's time goes, measured without changing upstream.
//
// The link wraps (-Wl,--wrap, CMakeLists.txt) the melonDS functions that the runtime's scheduler and memory handlers
// call (upstream runtime.cpp), and the wrappers time them:
//   arm7    ARMv4::Execute<Interpreter>: the ARM7, run in short slices (by src/arm7 in its place)
//   gx      GPU3D::Run: the geometry engine working through the GX command FIFO (by src/gx in its place)
//   timers  NDS::RunTimers
//   dma     DMA::Run
//   system  NDS::RunSystem: melonDS's scheduler events (scanlines, so the 2D rendering too; sound, RTC, IRQs)
//   io9     NDS::ARM9Read/Write/IORead/IOWrite 8/16/32 as the runtime calls them: the ARM9's I/O and slow memory
// Each part counts its own time only: a wrapped call made inside another (DMA reading memory, the scheduler running
// the geometry engine) is taken out of the outer one. What none of them covers is the recompiled ARM9 code and the
// runtime around it.
//
// Reading the clock costs about as much as a short call (a system call on the Vita), so one outermost call in
// `sample_every` is timed, with the calls inside it, and its time counts `sample_every` times. Every call is counted.
#pragma once

#include <cstdint>

namespace melonDS {
class ARMv4;
class GPU3D;
class SPU;
}

namespace bench {

enum Part { kArm7, kGx, kTimers, kDma, kSystem, kIo9, kParts };
extern const char* const kPartNames[kParts];

// Who runs the ARM7: src/arm7, or melonDS's interpreter; and what to call after each of its slices (or null).
void probes_arm7(bool ours, void (*after)(melonDS::ARMv4&));

// The same for the geometry engine: src/gx, or melonDS's.
void probes_gx(bool ours, void (*after)(melonDS::GPU3D&));

// The same for the sound mixer: src/spu, or melonDS's.
void probes_spu(bool ours, bool threaded, void (*after)(melonDS::SPU&));

// 0: off (the wrappers only forward the call); N: time one call in N.
void probes_timing(int sample_every);

struct Probes {
    double ms[kParts] = {};        // estimated time in each part since the last take
    uint32_t calls[kParts] = {};   // outermost calls since the last take
    double wait3d_ms = 0;          // the Vita: time the emulation spent waiting for the 3D render thread (else 0)
    uint32_t fiber_switches = 0;   // the Vita: guest thread switches (else 0)
};

// Everything since the last call to it (all zero when off).
Probes probes_take();

}  // namespace bench
