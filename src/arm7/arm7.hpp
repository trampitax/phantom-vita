// The ARM7, run faster than by melonDS's interpreter and with the same result, cycle by cycle: ARMv4::Execute's
// replacement (through the linker's --wrap, see src/bench/probes.cpp).
//
// Phantom Hourglass's ARM7 runs about 22,000 instructions a frame (nearly all ARM, not Thumb; the sound driver, over
// some 3,500 addresses), which took melonDS's interpreter ~12.7 ms a frame on the Vita: each instruction fetch and
// memory access goes through virtual calls and a switch over the address, each instruction through a table of 4096
// functions. Here fetches and accesses to RAM are direct, and the common instructions are decoded in place. Whatever
// is rare (Thumb, SWI, mode changes, coprocessors, SWP, LDM/STM of user registers) still goes to melonDS's functions.
#pragma once

namespace melonDS {
class ARMv4;
}

namespace arm7 {

// What ARMv4::Execute<Interpreter> does: runs until NDS::ARM7Timestamp reaches NDS::ARM7Target, or the CPU halts.
void execute(melonDS::ARMv4& cpu);

// The game's ARM7 program compiled beforehand (tools/arm7_gen.py, from the ROM, when the build has one), in place of the
// interpreter wherever what is in memory is that program; the same result, cycle by cycle. On unless switched off.
void use_compiled(bool on);
int compiled_pieces();  // how many there are (0: built without a ROM)
int pieces_in_memory();  // and how many of them were the program in memory, the last time that was looked at

}  // namespace arm7
