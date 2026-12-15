// Fewer stops while the ARM7 sleeps.
//
// The runtime lets the ARM9 run for at most sync_cycles (256 of the 33 MHz clock) before it brings the rest of the
// console up to it: timers, geometry engine, ARM7, scheduler. The ARM7 is halted in ~2600 of the ~2800 stops of a
// frame, with nothing for it to do, and each stop costs the Vita several microseconds. While it sleeps, the ARM9 may as
// well run to the next event (melonDS's scheduler knows it: a scanline, a sound batch, a transfer's end), or the next
// timer's overflow. What the ARM9 does on the way that others must see soon (an IRQ for the ARM7, geometry commands, a
// timer) brings the stop forward, to where it would have been at most.
#pragma once

#include <cstdint>

namespace melonDS {
class NDS;
}

namespace arm7 {

void set_sleep(bool on);

// After NDS::RunSystem, before the runtime asks NDS::NextTarget for the next stop.
void after_system(melonDS::NDS& nds);
// After a write of the ARM9 that went through melonDS (I/O, VRAM, ...).
void after_arm9_write(melonDS::NDS& nds, uint32_t addr);

}  // namespace arm7
