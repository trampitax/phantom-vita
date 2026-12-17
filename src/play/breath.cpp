// The right stick's blowing, as the game hears it. It listens in two ways: how loud the last 128 samples are (a shout: the recording
// the engine plays it passes), and a library's detector of somebody blowing, which looks at the wave's shape: how often it
// crosses the middle, how those crossings are spread, the peaks. The recording passes it by chance, a moment now and then,
// where it must three times in a row: of the two candles before the Temple of Fire one might go out, the other never. So
// while the stick blows, the detector answers what it does to the strongest breath.
#include "ntr/recomp.h"
#include "ntr/runtime.hpp"

extern "C" {

// The detector, once a refresh: how strong, 0 to 255.
void __real_fn_main_02015740(NtrCpu* c);
void __wrap_fn_main_02015740(NtrCpu* c) {
    __real_fn_main_02015740(c);
    if (ntr::mic_sample_active()) c->r[0] = 255;
}

// The haggling by shouting (overlay 28) hears both, and takes half the points from who blows: there it is a shout.
void __real_fn_ov028_02170140(NtrCpu* c);
void __wrap_fn_ov028_02170140(NtrCpu* c) {
    if (ntr::mic_sample_active()) ntr_wr8(c, 0x020EEC01, 0);  // (what the detector answered)
    __real_fn_ov028_02170140(c);
}

}
