#include "echo.hpp"

#include <cstdint>

#include "calls.hpp"
#include "spu.hpp"

namespace arm9 {
namespace {
int g_parts = 4;
}
void set_echo_parts(int parts) { g_parts = parts; }
}  // namespace arm9

// The sound library's "start an effect on what is recorded" (linked with -Wl,--wrap): r0 the buffer, r1 its bytes, r2 the format,
// r3 the rate, and on the stack the number of parts, the function to call for each, and its argument.
extern "C" void __real_fn_main_0201e6b4(NtrCpu* c);
extern "C" void __wrap_fn_main_0201e6b4(NtrCpu* c) {
    constexpr uint32_t kEcho = 0x0215324C;  // (overlay 14)
    const uint32_t sp = c->r[13];
    if (arm9::g_parts && c->r[1] == 0x800 && ntr_rd32(c, sp) == 32 && ntr_rd32(c, sp + 4) == kEcho)
        ntr_wr32(c, sp, uint32_t(arm9::g_parts));
    __real_fn_main_0201e6b4(c);
}

// What the library calls at each part recorded: what the mixing thread recorded is to be in memory by then (src/spu/spu.hpp).
extern "C" void __real_fn_main_0201ede8(NtrCpu* c);
extern "C" void __wrap_fn_main_0201ede8(NtrCpu* c) {
    spu::finish_recorded();
    __real_fn_main_0201ede8(c);
}
