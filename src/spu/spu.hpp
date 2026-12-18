// The DS's sound mixer, run faster than by melonDS and with the same result: what SPU::Mix does.
//
// melonDS makes one output sample at a time, 548 a frame, and for each goes over the 16 channels, idle ones too,
// loading and storing each one's state: ~6 ms a frame on the Vita. Upstream's spu_batch already asks for 32 samples at
// a time; here each channel makes its 32 in one go, with its state in registers, and the idle ones are passed over.
// The channels only meet in the sum, except through sound capture, which writes the mix to memory that channels may
// play: with it on, a block ends at each such write.
//
// The state stays in melonDS's SPU, in its form. Samples are added to its band-limited resampler (blip_buf) with NEON.
#pragma once

#include <cstdint>

namespace melonDS {
class NDS;
class SPU;
}

namespace spu {

// Takes the sound's events of this console, once and for all; `after`, if any, is called after each. With `ours` off
// melonDS still mixes (for comparing).
//
// With `threaded` each mix is done on a thread of its own, with the same result. What it needs of the DS's memory (the
// next bytes of each channel's sound) is copied when the event comes; the rest is the SPU's own, and everything of
// melonDS's that touches it waits for the mix first (finish(), through the linker's --wrap). A mix the thread has not
// begun by then is done there and then by who needs it.
//
// Not so the game's sound program, which looks at the channels and sets them while a mix is in hand: what it writes is put by
// until the mix is done, and it is told a channel's control as it will be then, if that can be said beforehand (the mix changes
// nothing of it but the bit that a sound has ended). And a mix that comes with the one before still in hand, the program having
// written nothing since, is not waited for either: it is made together with the next.
void install(melonDS::NDS& n, bool ours, bool threaded, void (*after)(melonDS::SPU&));

// Until the mix that was given to the thread is done, and the program's writes after it; and what is owed too.
void settle();
void finish();
// The same, if what the capture units record may be in it.
void finish_recorded();

struct Counts {
    uint64_t mixes = 0, given = 0;       // of them, given to the thread
    uint64_t taken_back = 0, waits = 0;  // not begun when needed; begun and not done yet
    uint64_t taken_back_us = 0, waits_us = 0;  // what those two took of the emulation
    uint64_t owed = 0;                   // left for the next one
    uint64_t put_by = 0, told = 0;       // writes put by, and reads answered, with a mix in hand
    uint64_t unforeseen = 0;             // reads of memory the copy had not foreseen (should be none)
};
extern Counts counts;

}  // namespace spu
