// The game's sound on the Vita's speakers: a thread of its own feeds the audio port from a queue
// (src/bench/sound_queue.hpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace sound {

// Opens the port and starts the thread; false (and the log says why) if it cannot: write then does nothing.
bool start();
// Stereo samples at 48 kHz, from the emulation thread; returns at once.
void write(const int16_t* samples, size_t frames);
// What it did, as a report line.
std::string report();

}  // namespace sound
