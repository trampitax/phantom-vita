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

// A part of the emulator's own work, on the emulation thread, while one of these is in scope: its samples counted to it
// too (the game function on top called into the runtime, which does this meanwhile). Nothing without PH_PROFILE.
#ifdef PH_PROFILE
extern const char* volatile g_phase;
struct Phase {
    const char* was;
    explicit Phase(const char* name) : was(g_phase) { g_phase = name; }
    ~Phase() { g_phase = was; }
    Phase(const Phase&) = delete;
    Phase& operator=(const Phase&) = delete;
};
#else
struct Phase {
    explicit Phase(const char*) {}
};
#endif

}  // namespace profile
