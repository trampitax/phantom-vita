// The Cg shaders, compiled on the console (SceShaccCg): about half a minute of it. What comes out is kept on the card, one file
// a shader, named by its source's hash, and taken from there the next times.
#pragma once

#include <string>

namespace shader_cache {

// The shader, from the card or compiled (and then kept); 0 if it does not compile. The present thread's.
unsigned get(bool vertex, const std::string& source);

// Whether any has had to be compiled since the start. Any thread.
bool compiling();

// What was taken from the card has drawn: it may be trusted. (Until this is called a file says that it is being tried: found at a
// start, the last one ended before, and everything kept is thrown away.)
void good();

std::string report();

}  // namespace shader_cache
