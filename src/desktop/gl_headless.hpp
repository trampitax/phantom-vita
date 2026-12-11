// A GLES 3.0 context with no window, for the desktop harness (docs/PLAN.md, GPU step 2): EGL on Mesa's surfaceless
// platform, so it runs with no display (WSL included).
#pragma once

#include <string>

namespace desktop {

// Makes the context current on this thread. False, with error saying why, if there is none to be had.
bool gl_headless_init(std::string& error);
void gl_headless_shutdown();

}  // namespace desktop
