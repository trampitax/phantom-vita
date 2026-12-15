// The DS's memories at aligned addresses.
//
// melonDS keeps them as plain arrays of bytes one after another in ARMJIT_Memory, wherever the members before them end:
// on the Vita that was 2 bytes past a multiple of 4. LDR and STR work there (slower), LDRD, STRD, LDM and STM fault, and
// the recompiled game (fast.h) is compiled with them. So the pointers melonDS and the runtime go by are moved, as soon
// as the console is made and before anything has read them, to aligned places over the same arrays.
#include "melon_open.hpp"

#include <cstdio>
#include <cstdlib>

#include "NDS.h"
#include "memory.hpp"

namespace {

constexpr uintptr_t kAlign = 64;
bool g_aligned = false;

void align_memories(melonDS::NDS& n) {
    auto& m = n.JIT.Memory;
    uint8_t* const begin = m.MainRAM.data();
    uint8_t* const end = m.NWRAM_A.data() + m.NWRAM_A.size();  // (the NWRAMs are the DSi's: free here)
    uint8_t* p = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(begin) + kAlign - 1) & ~(kAlign - 1));
    const auto take = [&p](size_t size) { uint8_t* const at = p; p += size; return at; };
    // main RAM whole, 16 MB, though the DS has 4: save states write and read all of it
    n.MainRAM = take(m.MainRAM.size());
    n.ARM7WRAM = take(m.ARM7WRAM.size());
    n.SharedWRAM = take(m.SharedWRAM.size());
    n.ARM9.DTCM = take(m.DTCM.size());
    if (p > end || reinterpret_cast<uintptr_t>(n.ARM9.ITCM) % 4 != 0) {
        std::fprintf(stderr, "arm9: the DS's memories cannot be aligned\n");
        std::abort();
    }
    std::fprintf(stderr, "arm9: the DS's memories at multiples of %u (main RAM moved by %u bytes)\n", unsigned(kAlign),
                 unsigned(n.MainRAM - begin));
    g_aligned = true;
}

}  // namespace

bool arm9::memories_aligned() { return g_aligned; }

// NDS::NDS(NDSArgs&&, int, void*), linked with -Wl,--wrap. Its two names are one function in melonDS; which of them the
// runtime calls is the compiler's choice, and only a name that is wrapped comes through here.
#define WRAP_CONSTRUCTOR(sym)                                                                                      \
    extern "C" void __real_##sym(melonDS::NDS*, melonDS::NDSArgs&&, int, void*);                                   \
    extern "C" void __wrap_##sym(melonDS::NDS* n, melonDS::NDSArgs&& args, int type, void* user) {                 \
        __real_##sym(n, std::move(args), type, user);                                                              \
        align_memories(*n);                                                                                        \
    }
WRAP_CONSTRUCTOR(_ZN7melonDS3NDSC1EONS_7NDSArgsEiPv)
WRAP_CONSTRUCTOR(_ZN7melonDS3NDSC2EONS_7NDSArgsEiPv)
