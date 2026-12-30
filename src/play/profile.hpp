// The profiler (PH_PROFILE, profile.cpp): where the emulation thread's time goes in the recompiled game, by function.
// Without PH_PROFILE, all of it does nothing.
#pragma once

#include <string>

namespace profile {

bool on();     // built with PH_PROFILE
void start();  // its sampling thread
void set_gate(bool on);  // the samples from now on counted apart (the one camera)
void set_idle(bool on);  // the emulation waits on purpose (the pacing): samples not counted to a function
std::string report();    // the lines for the log

}  // namespace profile
