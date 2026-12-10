// The ARM7 timer: a link-time wrapper around melonDS's ARM7 interpreter (see arm7_timer.hpp).
#include "arm7_timer.hpp"

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#else
#include <chrono>
#endif

namespace {

int g_every = 0;            // 0: off
uint32_t g_countdown = 0;   // calls until the next timed one
uint32_t g_calls = 0;       // calls since the last take
uint32_t g_timed = 0;       // timed calls since the last take
uint64_t g_timed_us_x16 = 0;  // their total time, in 1/16 microseconds

// A clock in 1/16 microseconds. (The Vita's process clock counts whole microseconds: one slice often reads 0 or 1,
// but the reading's phase is random, so the sum over thousands of slices is still right on average.)
inline uint64_t now_us_x16() {
#ifdef __vita__
    return uint64_t(sceKernelGetProcessTimeWide()) * 16u;
#else
    using namespace std::chrono;
    return uint64_t(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count()) * 16u / 1000u;
#endif
}

}  // namespace

namespace melonDS {
class ARMv4;
}

// melonDS::ARMv4::Execute<CPUExecuteMode::Interpreter>(), a member function: `this` comes first.
extern "C" void __real__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(melonDS::ARMv4* self);

extern "C" void __wrap__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(melonDS::ARMv4* self) {
    if (g_every == 0) return __real__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(self);
    g_calls++;
    if (g_countdown-- != 0) return __real__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(self);
    g_countdown = uint32_t(g_every - 1);
    const uint64_t t0 = now_us_x16();
    __real__ZN7melonDS5ARMv47ExecuteILNS_14CPUExecuteModeE0EEEvv(self);
    g_timed_us_x16 += now_us_x16() - t0;
    g_timed++;
}

namespace bench {

void arm7_timing(int sample_every) {
    g_every = sample_every > 0 ? sample_every : 0;
    g_countdown = 0;
}

Arm7Frame arm7_take() {
    Arm7Frame f;
    f.calls = g_calls;
    if (g_timed) f.ms = double(g_timed_us_x16) / 16000.0 * double(g_calls) / double(g_timed);
    g_calls = g_timed = 0;
    g_timed_us_x16 = 0;
    return f;
}

}  // namespace bench
