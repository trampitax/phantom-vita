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

namespace melonDS {
class NDS;
class SPU;
}

namespace spu {

// Takes the sound's events of this console, once and for all; `after`, if any, is called after each. With `ours` off
// melonDS still mixes (for comparing).
void install(melonDS::NDS& n, bool ours, void (*after)(melonDS::SPU&));

}  // namespace spu
