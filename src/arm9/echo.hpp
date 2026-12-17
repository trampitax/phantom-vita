// The echo some places have (the Temple of the Ocean King's lobby is one), worked out by the ARM9 in fewer, larger parts.
//
// The game has the DS record its own sound into a buffer of 512 samples that is played again as it fills, and turns what was
// just recorded into its echo before its turn to be heard comes. It does so in 32 parts of 16 samples, so the ARM7's alarm
// goes off and sends the ARM9 a message a thousand times a second: 17 interrupts of each CPU in every refresh, for a filter
// that keeps its own history and gives the same samples whatever the size of the parts. In 4 parts of 128 samples it has
// 384 samples (23 ms) to be done before they are heard.
#pragma once

namespace arm9 {

// How many parts; 0: the game's own 32. For the next time that an echo starts.
void set_echo_parts(int parts);

}  // namespace arm9
