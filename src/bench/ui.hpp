// ph_bench's progress display. On the Vita (src/vita/ui_vita.cpp) it shows the phase, the frame count, a progress
// bar and both DS screens, and keeps the screen from dimming: drawn by the CPU straight into the display's
// framebuffer, or through vitaGL (src/vita/present_gl.cpp) on a thread of its own. Elsewhere the calls do nothing (the
// desktop run prints to stderr).
#pragma once

#include <cstdint>
#include <string>

#include "settings.hpp"

namespace ui {

struct Progress {
    uint64_t frame = 0, total = 0;
    double elapsed_s = 0;
    double mean_ms = 0, last_ms = 0;  // emulation time per frame: mean so far, and the last frame's
};

#ifdef __vita__
// gpu: through vitaGL (falls back to the framebuffer if vitaGL does not start).
void init(bool gpu);
// The same, for the game played (src/play): both screens as play::kLayout says, and a few lines of text beside them.
void play_init(const play::Settings& s, bool spanish);  // shows that it loads, until status("") or a failure's status
// The layout on the display, the choices, and our own window or its button.
void play_look(int layout, const play::MenuView& menu);
void play_text(int line, const char* text);
void play_marks(const play::Mark* marks, int count);  // up to play::kMostMarks
// The current phase, as one line ("Reading the ROM", "Measuring", an error...).
void status(const char* text);
void progress(const Progress& p);
// The two DS screens (256x192, 0xAARRGGBB each), as the software renderer gives them.
void screens(const uint32_t* top, const uint32_t* bottom);
// Keeps the screen on (the system's idle timers start again).
void keep_awake();
// How the display went, as report lines.
std::string report();
#else
inline void init(bool) {}
inline void play_init(const play::Settings&, bool) {}
// (for src/desktop/shots.cpp)
inline int look_layout = 0;
inline play::MenuView look_menu;
inline void play_look(int layout, const play::MenuView& menu) { look_layout = layout, look_menu = menu; }
inline void play_text(int, const char*) {}
inline void play_marks(const play::Mark*, int) {}
inline void status(const char*) {}
inline void progress(const Progress&) {}
inline void screens(const uint32_t*, const uint32_t*) {}
inline void keep_awake() {}
inline std::string report() { return {}; }
#endif

}  // namespace ui
