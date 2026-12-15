// The DS's memories at aligned addresses (see memory.cpp).
#pragma once

namespace arm9 {

// Whether the console that was made has them so. If not, the recompiled game would fault on the Vita.
bool memories_aligned();

}  // namespace arm9
