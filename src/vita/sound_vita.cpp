// The Vita's audio output (see sound_vita.hpp).
#include "sound_vita.hpp"

#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>

#include <atomic>
#include <cstdio>

#include "sound_queue.hpp"

namespace sound {

namespace {

constexpr int kGrain = 512;  // samples a call: 10.7 ms
bench::SoundQueue g_queue;
int g_port = -1;
std::atomic<uint32_t> g_errors{0};

int thread_main(SceSize, void*) {
    // (the port reads a grain while the next is made: two, in turn)
    alignas(64) static int16_t grains[2][kGrain * 2];
    for (int i = 0;; i ^= 1) {
        g_queue.read(grains[i], kGrain);
        if (sceAudioOutOutput(g_port, grains[i]) < 0) {  // (waits until the grain before it has played)
            g_errors++;
            sceKernelDelayThread(10 * 1000);
        }
    }
}

}  // namespace

bool start() {
    g_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, kGrain, 48000, SCE_AUDIO_OUT_MODE_STEREO);
    if (g_port < 0) {
        std::fprintf(stderr, "sound: the port did not open: 0x%08x\n", unsigned(g_port));
        return false;
    }
    int volume[2] = {SCE_AUDIO_OUT_MAX_VOL, SCE_AUDIO_OUT_MAX_VOL};
    sceAudioOutSetVolume(g_port, SceAudioOutChannelFlag(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), volume);
    // (above the emulation and the present thread: it works for microseconds, and late is heard)
    const SceUID t = sceKernelCreateThread("sound", &thread_main, 0x10000100 - 32, 16 * 1024, 0, 0, nullptr);
    if (t < 0 || sceKernelStartThread(t, 0, nullptr) < 0) {
        std::fprintf(stderr, "sound: cannot start the thread\n");
        sceAudioOutReleasePort(g_port);
        g_port = -1;
        return false;
    }
    std::fprintf(stderr, "sound: 48000 Hz, %d samples a grain\n", kGrain);
    return true;
}

void write(const int16_t* samples, size_t frames) {
    if (g_port >= 0) g_queue.write(samples, frames);
}

std::string report() {
    if (g_port < 0) return "sound: off\n";
    char buf[240];
    std::snprintf(buf, sizeof buf,
                  "sound: %llu samples queued, %llu dropped (no room), loudest %d of 32767; played at %.2f of full speed on "
                  "average, %llu gaps, %u port errors\n",
                  (unsigned long long)g_queue.written(), (unsigned long long)g_queue.dropped(), g_queue.peak(),
                  g_queue.mean_rate(), (unsigned long long)g_queue.gaps(), unsigned(g_errors.load()));
    return buf;
}

}  // namespace sound
