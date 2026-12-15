// The ARM7's state after every slice it runs (registers, time, pending IRQs; its memory every 2000), hashed into a
// file: two runs of the same script, one with src/arm7 and one with melonDS's interpreter (arm7_fast=0), must write
// the same file. arm7_trace=1 writes <out>.arm7.
#pragma once

namespace melonDS {
class ARMv4;
}

namespace arm7_trace {
bool open(const char* path);
void after(melonDS::ARMv4& cpu);
}  // namespace arm7_trace
