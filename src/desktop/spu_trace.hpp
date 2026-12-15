// The sound after every mix (each channel's state, the capture units', the resampler's and its output), hashed into a
// file: two runs of the same script, one with src/spu and one with melonDS's mixer (spu_fast=0), must write the same
// file. spu_trace=1 writes <out>.spu.
#pragma once

namespace melonDS {
class SPU;
}

namespace spu_trace {
bool open(const char* path);
void after(melonDS::SPU& s);
}  // namespace spu_trace
