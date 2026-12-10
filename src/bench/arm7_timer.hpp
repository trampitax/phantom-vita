// How long melonDS's ARM7 interpreter runs per frame.
//
// The runtime's scheduler (upstream runtime.cpp, RuntimeImpl::advance) runs the ARM7 in many short slices a frame
// through melonDS::ARMv4::Execute<Interpreter>. The link wraps that call (-Wl,--wrap, see CMakeLists.txt), so it is
// timed without changing upstream. Reading the clock costs about as much as a short slice, so only one call in
// `sample_every` is timed and the total is scaled up by the number of calls; every call is counted.
#pragma once

#include <cstdint>

namespace bench {

// 0: off (the wrapper only forwards the call); N: time one call in N.
void arm7_timing(int sample_every);

struct Arm7Frame {
    double ms = 0;       // estimated time in the ARM7 interpreter since the last take
    uint32_t calls = 0;  // ARM7 slices since the last take
};

// The time and calls since the last call to it (all zero when off).
Arm7Frame arm7_take();

}  // namespace bench
