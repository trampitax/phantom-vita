// The recompiled game's computed calls and jumps, run faster than by the runtime and with the same result.
//
// The runtime looks each target up in a hash map of vectors (a jump twice), then checks that the overlay it belongs to is
// the one in memory. Here the map is a flat table; the checks stay. What is not a plain recompiled function (code for the
// interpreter, a suspended thread's token, an error) goes on to the runtime.
#pragma once

#include "ntr/recomp.h"
#include "ntr/runtime.hpp"

namespace arm9 {

// Once the game code is loaded, before it runs.
void install(const ntr::GameCode& code);

}  // namespace arm9
