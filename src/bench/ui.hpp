// ph_bench's progress display. On the Vita it draws straight into the display's framebuffer (src/vita/ui_vita.cpp):
// the phase, the frame count, a progress bar and both DS screens, and keeps the screen from dimming. Elsewhere the
// calls do nothing (the desktop run prints to stderr).
#pragma once

#include <cstdint>

namespace ui {

struct Progress {
    uint64_t frame = 0, total = 0;
    double elapsed_s = 0;
    double mean_ms = 0, last_ms = 0;  // emulation time per frame: mean so far, and the last frame's
};

#ifdef __vita__
void init();
// The current phase, as one line ("Reading the ROM", "Measuring", an error...).
void status(const char* text);
void progress(const Progress& p);
// The two DS screens (256x192, 0xAARRGGBB each), as the software renderer gives them.
void screens(const uint32_t* top, const uint32_t* bottom);
// Keeps the screen on (the system's idle timers start again).
void keep_awake();
#else
inline void init() {}
inline void status(const char*) {}
inline void progress(const Progress&) {}
inline void screens(const uint32_t*, const uint32_t*) {}
inline void keep_awake() {}
#endif

}  // namespace ui
