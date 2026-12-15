// The geometry engine's state after every run of it (time, matrices, queue, and each polygon and vertex made since),
// hashed into a file: two runs of the same script, one with src/gx and one with melonDS's own (gx_fast=0), must write
// the same file. gx_trace=1 writes <out>.gx.
#pragma once

namespace melonDS {
class GPU3D;
}

namespace gx_trace {
bool open(const char* path);
void after(melonDS::GPU3D& g);
}  // namespace gx_trace
