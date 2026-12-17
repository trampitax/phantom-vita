// The probes: link-time wrappers around melonDS functions, each timing its part (see probes.hpp).
#include "probes.hpp"

#include "arm7.hpp"
#include "gx.hpp"
#include "sleep.hpp"
#include "spu.hpp"

#include <cstdint>

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
extern "C" {
extern unsigned ntr_vita_fiber_switches;  // (src/vita/fiber_vita_threads.cpp)
void bench_vita_wait3d_timing(bool on);   // (src/vita/melon_sync_vita.cpp)
double bench_vita_wait3d_take();
}
#else
#include <chrono>
#endif

namespace bench {
const char* const kPartNames[kParts] = {"ARM7", "geometry", "timers", "DMA", "scheduler", "ARM9 I/O"};
}

namespace {

using bench::kParts;

// A clock in 1/16 microseconds. (The Vita's process clock counts whole microseconds: a short call often reads 0 or
// 1, but the reading's phase is random, so the sum over thousands of calls is right on average.)
inline uint64_t now_x16() {
#ifdef __vita__
    return uint64_t(sceKernelGetProcessTimeWide()) * 16u;
#else
    using namespace std::chrono;
    return uint64_t(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count()) * 16u / 1000u;
#endif
}

uint32_t g_every = 0;  // 0: off
uint64_t g_clock_cost = 0;  // what one timed interval adds by reading the clock (1/16 us), taken out of each
uint32_t g_countdown[kParts] = {};
uint32_t g_calls[kParts] = {};
uint64_t g_est_x16[kParts] = {};  // estimated time (sampled time x g_every), 1/16 us

// The wrapped calls in progress: depth counts them all; while an outermost call is being timed (timing), each level
// keeps its start and the time of the calls made inside it.
struct Level {
    uint64_t t0, inner;
    int part;
};
Level g_stack[16];
int g_depth = 0;
bool g_timing = false;

// Before the call: true if it is timed (then leave() must be given the same answer).
inline bool enter(int part) {
    if (g_every == 0) return false;
    if (g_depth == 0) {
        g_calls[part]++;
        if (g_countdown[part]-- != 0) {
            g_depth++;
            return false;
        }
        g_countdown[part] = g_every - 1;
        g_timing = true;
    } else if (!g_timing || g_depth >= 16) {
        g_depth++;
        return false;
    }
    g_stack[g_depth++] = {now_x16(), 0, part};
    return true;
}

inline void leave(bool timed) {
    if (g_every == 0 && g_depth == 0) return;  // (timing switched on during the call)
    g_depth--;
    if (!timed) return;
    const Level& l = g_stack[g_depth];
    const uint64_t raw = now_x16() - l.t0;
    const uint64_t spent = raw > g_clock_cost ? raw - g_clock_cost : 0;
    g_est_x16[l.part] += (spent - l.inner) * g_every;
    if (g_depth > 0) g_stack[g_depth - 1].inner += spent;
    else g_timing = false;
}

// Times a call for as long as it is in scope.
struct Scope {
    bool timed;
    explicit Scope(int part) : timed(enter(part)) {}
    ~Scope() { leave(timed); }
};

}  // namespace

// The wrappers, by mangled name (the linker's --wrap works on symbol names). Member functions take `this` first.
namespace melonDS {
class ARMv4;
class GPU3D;
class NDS;
class DMA;
}  // namespace melonDS
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;

// (the same, and `then` after it)
#define PROBE_THEN(part, sym, params, args, then)         \
    extern "C" void __real_##sym params;                  \
    extern "C" void __wrap_##sym params {                 \
        {                                                 \
            Scope scope(bench::part);                     \
            __real_##sym args;                            \
        }                                                 \
        then;                                             \
    }

// (and `before_write` first)
#define PROBE_WRITE(part, sym, params, args, then)        \
    extern "C" void __real_##sym params;                  \
    extern "C" void __wrap_##sym params {                 \
        {                                                 \
            Scope scope(bench::part);                     \
            before_write(t, a);                           \
            __real_##sym args;                            \
        }                                                 \
        then;                                             \
    }

#define PROBE(part, ret, sym, params, args)               \
    extern "C" ret __real_##sym params;                   \
    extern "C" ret __wrap_##sym params {                  \
        Scope scope(bench::part);                         \
        return __real_##sym args;                         \
    }

#define PROBE_WRITE32(sym)                                       \
    extern "C" void __real_##sym(melonDS::NDS* t, u32 a, u32 v); \
    extern "C" void __wrap_##sym(melonDS::NDS* t, u32 a, u32 v) {\
        {                                                        \
            Scope scope(bench::kIo9);                            \
            if (g_gx_ours && gx::is_command(a)) gx::write(*t, a, v); \
            else before_write(t, a), __real_##sym(t, a, v);      \
        }                                                        \
        arm7::after_arm9_write(*t, a);                           \
    }

#define PROBE_READ(ret, sym)                              \
    extern "C" ret __real_##sym(melonDS::NDS* t, u32 a);  \
    extern "C" ret __wrap_##sym(melonDS::NDS* t, u32 a) { \
        Scope scope(bench::kIo9);                         \
        before_read(t, a);                                \
        return __real_##sym(t, a);                        \
    }

#define PROBE_READ32(sym)                                 \
    extern "C" u32 __real_##sym(melonDS::NDS* t, u32 a);  \
    extern "C" u32 __wrap_##sym(melonDS::NDS* t, u32 a) { \
        Scope scope(bench::kIo9);                         \
        u32 v;                                            \
        if (gx::read_matrix(*t, a & ~3u, v)) return v;    \
        before_read(t, a);                                \
        return __real_##sym(t, a);                        \
    }

// (the ARM7's run by src/arm7, or by melonDS's interpreter: probes_arm7)
bool g_arm7_ours = true;
void (*g_arm7_after)(melonDS::ARMv4&) = nullptr;
extern "C" void __real__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(melonDS::ARMv4* t);
extern "C" void __wrap__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(melonDS::ARMv4* t) {
    {
        Scope scope(bench::kArm7);
        if (g_arm7_ours) arm7::execute(*t);
        else __real__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(t);
    }
    if (g_arm7_after) g_arm7_after(*t);
}
// (the geometry engine by src/gx, or by melonDS: probes_gx)
bool g_gx_ours = true;
void (*g_gx_after)(melonDS::GPU3D&) = nullptr;
extern "C" void __real__ZN7melonDS5GPU3D3RunEv(melonDS::GPU3D* t);
extern "C" void __wrap__ZN7melonDS5GPU3D3RunEv(melonDS::GPU3D* t) {
    {
        Scope scope(bench::kGx);
        if (!g_gx_ours || !gx::run(*t)) __real__ZN7melonDS5GPU3D3RunEv(t);
    }
    if (g_gx_after) g_gx_after(*t);
}
// Reading GXSTAT makes melonDS run the geometry engine from inside GPU3D.cpp, out of the wrapper's reach: run by ours
// first, it finds nothing left to do.
inline void before_read(melonDS::NDS* t, u32 a) {
    if ((a & ~3u) == 0x04000600u) __wrap__ZN7melonDS5GPU3D3RunEv(gx::engine(*t));
    gx::before_access(*t, a);
}
inline void before_write(melonDS::NDS* t, u32 a) {
    if (a - 0x04000600u < 0x14) gx::before_status_write(*t);
}
PROBE(kTimers, void, _ZN7melonDS3NDS9RunTimersEj, (melonDS::NDS* t, u32 cpu), (t, cpu))
extern "C" void __real__ZN7melonDS3DMA3RunEv(melonDS::DMA* t);
extern "C" void __wrap__ZN7melonDS3DMA3RunEv(melonDS::DMA* t) {
    Scope scope(bench::kDma);
    if (!g_gx_ours || !gx::run_dma(*t)) __real__ZN7melonDS3DMA3RunEv(t);
}
bool g_spu_ours = true;
bool g_spu_threaded = false;
void (*g_spu_after)(melonDS::SPU&) = nullptr;
inline void after_system(melonDS::NDS& n) {
    static melonDS::NDS* known = nullptr;
    if (known != &n) {
        known = &n;
        if (g_spu_ours || g_spu_after) spu::install(n, g_spu_ours, g_spu_threaded, g_spu_after);
    }
    arm7::after_system(n);
}
// (u64 is unsigned long on 64-bit Linux, unsigned long long on the Vita: the mangled names differ.)
#if defined(__LP64__)
PROBE_THEN(kSystem, _ZN7melonDS3NDS9RunSystemEm, (melonDS::NDS* t, unsigned long ts), (t, ts), after_system(*t))
#else
PROBE_THEN(kSystem, _ZN7melonDS3NDS9RunSystemEy, (melonDS::NDS* t, unsigned long long ts), (t, ts), after_system(*t))
#endif
PROBE_READ(u8, _ZN7melonDS3NDS9ARM9Read8Ej)
PROBE_READ(u16, _ZN7melonDS3NDS10ARM9Read16Ej)
PROBE_READ32(_ZN7melonDS3NDS10ARM9Read32Ej)
PROBE_WRITE(kIo9, _ZN7melonDS3NDS10ARM9Write8Ejh, (melonDS::NDS* t, u32 a, u8 v), (t, a, v),
           arm7::after_arm9_write(*t, a))
PROBE_WRITE(kIo9, _ZN7melonDS3NDS11ARM9Write16Ejt, (melonDS::NDS* t, u32 a, u16 v), (t, a, v),
           arm7::after_arm9_write(*t, a))
PROBE_WRITE32(_ZN7melonDS3NDS11ARM9Write32Ejj)
PROBE_READ(u8, _ZN7melonDS3NDS11ARM9IORead8Ej)
PROBE_READ(u16, _ZN7melonDS3NDS12ARM9IORead16Ej)
PROBE_READ32(_ZN7melonDS3NDS12ARM9IORead32Ej)
PROBE_WRITE(kIo9, _ZN7melonDS3NDS12ARM9IOWrite8Ejh, (melonDS::NDS* t, u32 a, u8 v), (t, a, v),
           arm7::after_arm9_write(*t, a))
PROBE_WRITE(kIo9, _ZN7melonDS3NDS13ARM9IOWrite16Ejt, (melonDS::NDS* t, u32 a, u16 v), (t, a, v),
           arm7::after_arm9_write(*t, a))
PROBE_WRITE32(_ZN7melonDS3NDS13ARM9IOWrite32Ejj)

namespace bench {

void probes_arm7(bool ours, void (*after)(melonDS::ARMv4&)) {
    g_arm7_ours = ours;
    g_arm7_after = after;
}

void probes_gx(bool ours, void (*after)(melonDS::GPU3D&)) {
    g_gx_ours = ours;
    g_gx_after = after;
}

void probes_spu(bool ours, bool threaded, void (*after)(melonDS::SPU&)) {
    g_spu_ours = ours;
    g_spu_threaded = threaded;
    g_spu_after = after;
}

void probes_timing(int sample_every) {
    g_every = sample_every > 0 ? uint32_t(sample_every) : 0;
    for (uint32_t& c : g_countdown) c = 0;
    // The clock's own cost: back-to-back reads. (Counted 16 times over, it made the parts add up to more than the
    // frame on the Vita: about 6 ms a frame in run 12.)
    if (g_every) {
        constexpr int kReads = 4096;
        const uint64_t t0 = now_x16();
        for (int i = 0; i < kReads; i++) (void)now_x16();
        g_clock_cost = (now_x16() - t0) / kReads;
    }
#ifdef __vita__
    bench_vita_wait3d_timing(g_every != 0);
#endif
}

Probes probes_take() {
    Probes p;
    for (int i = 0; i < kParts; i++) {
        p.ms[i] = double(g_est_x16[i]) / 16000.0;
        p.calls[i] = g_calls[i];
        g_est_x16[i] = 0;
        g_calls[i] = 0;
    }
#ifdef __vita__
    p.wait3d_ms = bench_vita_wait3d_take();
    p.fiber_switches = ntr_vita_fiber_switches;
    ntr_vita_fiber_switches = 0;
#endif
    return p;
}

}  // namespace bench
