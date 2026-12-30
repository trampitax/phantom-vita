// ph_bench: Phantom Hourglass with no window, timing every frame.
//
// It loads the player's ROM and the recompiled game (linked in statically: ntr_game_load is called directly), boots
// it, optionally loads a save state, plays an input script, and after a number of frames writes how long each part of
// the frames took. The same program runs on the desktop and on the Vita, so both can be compared on the same scene.
//
//   ph_bench --rom R [--state S] [--script T] [--save F] [--frames N] [--out O] [--csv C] [--set key=value]...
//
// Settings (bench.cfg lines on the Vita, --set on the desktop), all key=integer:
//   threaded 1, cpu_speed 4, frames 1800, watchdog 60 (seconds without progress before aborting for a dump);
//   upstream's speed-ups, here on by default (upstream: off; melonDS's behaviour is mic_fast=0 spi_instant=0
//   rtc_batch=1 spu_batch=1 sync_cycles=64): mic_fast 1, spi_instant 1, rtc_batch 64 (1..64), spu_batch 32 (1..32),
//   sync_cycles 256 (16..4096); the Vita runs of 2026-12-10 (docs/PLAN.md) chose them;
//   timing 0 (off) or N: time where the frame goes (probes.hpp), one call in N (arm7_timing: the same, its old name);
//   fps_probe 0|1: upstream's log of how often the game makes a new 3D frame and how busy the ARM9 is;
//   perf_log 0|1: upstream's perf log (off: on the Vita its line for every slow frame costs ~10 ms a frame);
//   gpu_display 1|0: the Vita shows the DS screens through vitaGL, every frame (1), or the CPU framebuffer (0);
//   gpu2d 0|1|2: melonDS's software renderer (0), or ours recording each line's 2D state while melonDS's draws (1);
//   2 (desktop): also takes each frame's data, composes it on the GPU and compares it with melonDS's picture
//   (src/desktop/gpu2d_check.hpp; with the 3D on the emulation's thread, threaded=0, as it asks for each 3D line);
//   gpu2d_dumps 4: with gpu2d=2, pictures of the first frames that differ (next to the result: <out>-NNNNN.ppm);
//   gpu2d_dump_every 0: and of every Nth frame (0: none);
//   3: ours only records, and the Vita's present thread composes the screens on the GPU (melonDS's software 2D draws
//   nothing; docs/PLAN.md, GPU step 2); gpu2d_flip 0|1: the composition's rows the other way up (if vitaGL keeps
//   render targets so: sprites in the wrong places and screens upside down say it does); with 3, gpu2d_dumps frames,
//   one each gpu2d_dump_every (none if 0), go to the card as composed (bench-NN-gpu2d-FFFFF.bin: tools/gpu2d_replay);
//   gpu2d_in_place 1|0: the frame's data written straight into its texture (after glFinish), or by glTexSubImage2D.
//   arm7_fast 1|0: the ARM7 run by src/arm7, or by melonDS's interpreter; the same result either way.
//   arm7_compiled 1|0: with arm7_fast, its program compiled beforehand (tools/arm7_gen.py), or interpreted; the same too.
//   arm7_sleep 1|0: fewer stops of the ARM9 while the ARM7 sleeps (src/arm7/sleep.hpp).
//   echo_parts 4|0..32: the parts the echo of some places is worked out in; 0: the game's 32 (src/arm9/echo.hpp).
//   gx_fast 1|0: the geometry engine by src/gx, or by melonDS; the same result either way.
//   skip_waits 1|0 (with gx_fast): loops that wait for the geometry engine or the divider cut short (src/gx/gx.hpp).
//   spu_fast 1|0: the sound mixed by src/spu, or by melonDS; the same samples either way.
//   spu_thread 1|0 (with spu_fast): on a thread of its own, the same samples too (src/spu/spu.hpp).
//   spu_trace 1 (desktop): the sound after each mix, hashed into <out>.spu (src/desktop/spu_trace.hpp).
//   gx_instant 0|1|2 (with gx_fast): the geometry engine taking no time (src/gx/gx.hpp), which is not melonDS's
//     timing; 1 in place, 2 on a thread of its own, the same result.
//   gx_trace 1 (desktop): the geometry engine's state after each run, hashed into <out>.gx (src/desktop/gx_trace.hpp).
//   arm7_trace 1 (desktop): the ARM7's state after each slice, hashed into <out>.arm7 (src/desktop/arm7_trace.hpp).
//   gpu2d_fast 1|0: the composition made for the Vita's GPU (src/gpu2d/fast.hpp), or the first one (~65 ms of GPU a frame).
//   gpu3d 0|1|2 (GPU step 3): 1 records each 3D frame (with gpu2d=2 the desktop draws it on the GPU and compares
//   its 3D layer with melonDS's); 2 with gpu2d=3: the 3D drawn on the GPU (the Vita's present thread) in place of
//   melonDS's software 3D; 2 with gpu2d=2: the desktop's composition checked with the 3D drawn on the GPU too.
//   gpu3d_options 0: to see what the 3D's GPU time goes to: 1 untextured, 2 no edge marking, 3 both.
//
// On the Vita the paths are fixed, under ux0:data/phantom-vita/: rom.nds, bench.state (optional), bench.txt (optional
// script), azee.sav (optional) and bench.cfg (optional). Each run writes bench-NN-result.txt (summary, with the
// settings), bench-NN-frames.csv (every measured frame) and bench-NN-log.txt (the runtime's log, with its perf lines),
// NN being the first number not used yet, so runs never overwrite each other.
//
// Script lines, a subset of upstream's --input-script (frames counted from the start of the measurement):
//   <frame> press A+Up [frames]    <frame> touch x,y [frames]    <frame> quit
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "ntr/recomp.h"
#include "ntr/rom.hpp"
#include "ntr/runtime.hpp"
#include "ph_hooks.hpp"
#include "calls.hpp"
#include "echo.hpp"
#include "memory.hpp"
#include "probes.hpp"
#include "spu.hpp"
#include "gx.hpp"
#include "arm7.hpp"
#include "sleep.hpp"
#include "renderer.hpp"
#include "ph_temple.hpp"
#include "play_host.hpp"
#include "ui.hpp"
#ifdef PH_GPU2D_HARNESS
#include "gpu2d_check.hpp"
#include "shots.hpp"
#endif
#include "../play/profile.hpp"
#ifndef __vita__
#include "arm7_trace.hpp"
#include "gx_trace.hpp"
#include "spu_trace.hpp"
#endif

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/power.h>

#include "present_gl.hpp"
#include "sound_vita.hpp"
// The C heap and the main thread's stack (as eidos-vita sizes them, within ATTRIBUTE2=12's budget).
extern "C" {
unsigned int _newlib_heap_size_user = 256u * 1024u * 1024u;
unsigned int sceUserMainThreadStackSize = 4u * 1024u * 1024u;
}
#endif

extern "C" const NtrGameInfo* ntr_game_load(const NtrHostApi* api);

namespace fs = std::filesystem;

namespace {

// What the system says about itself (the Vita: clocks and free memory), for the report.
std::string system_line(const char* when) {
    char buf[256];
#ifdef __vita__
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    sceKernelGetFreeMemorySize(&mem);
    std::snprintf(buf, sizeof buf, "%s: CPU %d MHz, bus %d, GPU %d; free memory: user %d KiB, cdram %d KiB, phycont %d KiB\n",
                  when, scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(), scePowerGetGpuClockFrequency(),
                  mem.size_user / 1024, mem.size_cdram / 1024, mem.size_phycont / 1024);
#else
    std::snprintf(buf, sizeof buf, "%s\n", when);
#endif
    return buf;
}

struct Args {
    fs::path rom, state, script, save, out, csv;
    uint64_t frames = 1800;  // 30 seconds of DS time
    int cpu_speed = 4;       // upstream's default
    bool threaded = true;
    int watchdog_s = 60;  // abort (and so get a crash dump of every thread) after this long without progress; 0: off
    // upstream's speed-ups (RuntimeOptions; their defaults are melonDS's behaviour)
    bool mic_fast = true, spi_instant = true;
    int rtc_batch = 64, spu_batch = 32, sync_cycles = 256;
    int timing = 0;  // 0: off; N: time one call in N (probes.hpp)
    bool fps_probe = false;
    // upstream's perf log (emulation time and interpreter use every 60 frames, and a line for every frame over 10 ms:
    // on the Vita that is every frame, and each line a write to the memory card, ~10 ms; hence off by default)
    bool perf_log = false;
    // The Vita's display: 1 through vitaGL (every frame, on a thread of its own), 0 the CPU framebuffer (every 15th)
    bool gpu_display = true;
    // Our melonDS renderer (src/gpu2d): 0 melonDS's software renderer, 1 ours recording each line (melonDS still draws)
    // 2: also compose each frame on the GPU and compare (desktop)
    int gpu2d = 0;
    int gpu2d_dumps = 4;
    int gpu2d_dump_every = 0;
    bool gpu2d_flip = false;
    bool gpu2d_in_place = true;
    // GPU step 3: 1 records each 3D frame (with gpu2d=2 the desktop draws it and compares); 2 with gpu2d=3: the 3D
    // drawn on the GPU (the Vita's present thread) in place of melonDS's software 3D; with gpu2d=2 (desktop): the
    // composition checked with the 3D drawn on the GPU too
    int gpu3d = 0;
    bool gpu2d_fast = true;
    bool arm7_fast = true;
    bool arm7_compiled = true;
    bool arm7_sleep = true;
    int echo_parts = 4;
    bool arm7_trace = false;
    bool gx_fast = true;
    bool skip_waits = true;
    int gx_instant = 2;
    bool gx_trace = false;
    bool arm9_calls = true;  // the recompiled game's computed calls by src/arm9/calls.cpp
    bool spu_fast = true;
    bool spu_thread = true;
    bool spu_trace = false;
    // The present thread's tests (present::set_gpu3d_tests): one frame in N timed on the GPU; an unchanged 3D picture
    // kept, not drawn again; one frame in N checked against a full draw
    int gpu_profile = 0;
    bool gpu3d_repeat = true;
    int gpu3d_check = 0;
    bool sound = true;        // the game's sound played (Vita)
    bool sound_dump = false;  // the game's sound written to a file (desktop)
    bool play = false;      // the game played (src/play), not measured
    bool wide = false;      // play: the game's 3D wider, for the layout over the whole display (gpu2d/wide.hpp)
    int shots = 0;          // play with gpu2d=3, on the desktop: every so many refreshes, the display as the Vita would show it
    bool wide_pictures() const {
        return play && wide && gpu2d >= 3 && gpu3d >= 2 && gx_fast && gpu2d_fast && !gpu2d_flip && gpu2d_dump_every <= 0;
    }
    play::Settings settings;       // play: the player's own choices (settings.hpp), first as here, then as kept on the card
    fs::path settings_path;         // play's screens at first (play::kLayout)
    int language = 1;       // the console's: 1 English, 2 French, 5 Spanish
    bool pace = true;       // play at the DS's speed (false: as fast as it goes)
    int gpu3d_options = 0;  // gpu3d::Renderer::set_options: 1 no textures, 2 no edge marking (what costs what)

    // One key=value setting; false if the key is unknown.
    bool set(const std::string& kv) {
        const auto eq = kv.find('=');
        if (eq == std::string::npos) return false;
        std::string k = kv.substr(0, eq);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        const int v = std::atoi(kv.c_str() + eq + 1);
        if (k == "threaded") threaded = v != 0;
        else if (k == "cpu_speed") cpu_speed = v;
        else if (k == "frames") frames = uint64_t(v);
        else if (k == "watchdog") watchdog_s = v;
        else if (k == "mic_fast") mic_fast = v != 0;
        else if (k == "spi_instant") spi_instant = v != 0;
        else if (k == "rtc_batch") rtc_batch = v;
        else if (k == "spu_batch") spu_batch = v;
        else if (k == "sync_cycles") sync_cycles = v;
        else if (k == "timing" || k == "arm7_timing") timing = v;
        else if (k == "fps_probe") fps_probe = v != 0;
        else if (k == "perf_log") perf_log = v != 0;
        else if (k == "gpu_display") gpu_display = v != 0;
        else if (k == "gpu2d") gpu2d = v;
        else if (k == "gpu2d_dumps") gpu2d_dumps = v;
        else if (k == "gpu2d_dump_every") gpu2d_dump_every = v;
        else if (k == "gpu2d_flip") gpu2d_flip = v != 0;
        else if (k == "gpu2d_in_place") gpu2d_in_place = v != 0;
        else if (k == "gpu3d") gpu3d = v;
        else if (k == "gpu2d_fast") gpu2d_fast = v != 0;
        else if (k == "arm7_fast") arm7_fast = v != 0;
        else if (k == "arm7_compiled") arm7_compiled = v != 0;
        else if (k == "arm7_sleep") arm7_sleep = v != 0;
        else if (k == "echo_parts") echo_parts = v;
        else if (k == "arm7_trace") arm7_trace = v != 0;
        else if (k == "gx_fast") gx_fast = v != 0;
        else if (k == "skip_waits") skip_waits = v != 0;
        else if (k == "gx_instant") gx_instant = v;
        else if (k == "spu_fast") spu_fast = v != 0;
        else if (k == "spu_thread") spu_thread = v != 0;
        else if (k == "spu_trace") spu_trace = v != 0;
        else if (k == "gx_trace") gx_trace = v != 0;
        else if (k == "arm9_calls") arm9_calls = v != 0;
        else if (k == "gpu_profile") gpu_profile = v;
        else if (k == "gpu3d_repeat") gpu3d_repeat = v != 0;
        else if (k == "gpu3d_check") gpu3d_check = v;
        else if (k == "sound") sound = v != 0;
        else if (k == "sound_dump") sound_dump = v != 0;
        else if (k == "gpu3d_options") gpu3d_options = v;
        else if (k == "play") play = v != 0;
        else if (k == "wide") wide = v != 0;
        else if (k == "shots") shots = v;
        else if (k == "layout") settings.layout = std::clamp(v, 0, play::kLayouts - 1);
        else if (k == "fine") settings.fine = v != 0;
        else if (k == "one_camera") settings.one_camera = v != 0;
        else if (k == "language") language = std::clamp(v, 0, 5);
        else if (k == "pace") pace = v != 0;
        else return false;
        return true;
    }

    // Every setting, for the report: a run's result says how it was made.
    std::string describe() const {
        char buf[700];
        std::snprintf(buf, sizeof buf,
                      "settings: threaded=%d cpu_speed=%d frames=%llu mic_fast=%d spi_instant=%d rtc_batch=%d "
                      "spu_batch=%d sync_cycles=%d timing=%d fps_probe=%d perf_log=%d gpu_display=%d gpu2d=%d "
                      "gpu2d_flip=%d gpu2d_in_place=%d gpu3d=%d gpu3d_options=%d gpu2d_fast=%d arm7_fast=%d arm7_compiled=%d arm7_sleep=%d gx_fast=%d skip_waits=%d gx_instant=%d spu_fast=%d spu_thread=%d "
                      "gpu_profile=%d gpu3d_repeat=%d gpu3d_check=%d sound=%d arm9_calls=%d echo_parts=%d\n",
                      threaded, cpu_speed, (unsigned long long)frames, mic_fast, spi_instant, rtc_batch, spu_batch,
                      sync_cycles, timing, fps_probe, perf_log, gpu_display, gpu2d, gpu2d_flip, gpu2d_in_place, gpu3d, gpu3d_options, gpu2d_fast,
                      arm7_fast, arm7_compiled, arm7_sleep, gx_fast, skip_waits, gx_instant, spu_fast, spu_thread, gpu_profile, gpu3d_repeat, gpu3d_check, sound, arm9_calls, echo_parts);
        return buf;
    }
};

// ---- the watchdog: what the program is doing, and when it last moved on ----
std::atomic<const char*> g_phase{"starting"};
std::atomic<long long> g_last_progress_ms{0};
std::atomic<bool> g_done{false};

long long mono_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// A new phase: on the screen, in the log, and for the watchdog.
void phase(const char* what) {
    g_phase = what;
    g_last_progress_ms = mono_ms();
    std::fprintf(stderr, "bench: phase: %s\n", what);
    ui::status(what);
}

void* watchdog_thread(void* p) {
    // (seconds counted here, not read off the clock: a console that slept did not get stuck)
    const int limit_s = *static_cast<const int*>(p);
    long long last = -1, idle = 0;
    while (!g_done) {
        sleep(1);
        if (g_done) break;
        const long long at = g_last_progress_ms.load();
        idle = at == last ? idle + 1000 : 0;
        last = at;
        if (idle > limit_s * 1000LL) {
            std::fprintf(stderr, "watchdog: no progress for %lld s in phase \"%s\": aborting for a crash dump\n",
                         idle / 1000, g_phase.load());
            std::fflush(stderr);
            ui::status("Stuck: aborting for a dump");
            std::abort();
        }
    }
    return nullptr;
}

std::vector<uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

struct Step {
    uint64_t frame = 0, frames = 4;
    uint32_t buttons = 0;
    int tx = -1, ty = -1, fx = -1, fy = -1;
    float lx = 0, ly = 0, rx = 0, ry = 0;  // (play only: the sticks)
    bool quit = false;
};

uint32_t button_bit(std::string name) {
    for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
    static const struct { const char* n; uint32_t b; } kBits[] = {
        {"a", ntr::KeyA}, {"b", ntr::KeyB}, {"x", ntr::KeyX}, {"y", ntr::KeyY}, {"l", ntr::KeyL}, {"r", ntr::KeyR},
        {"start", ntr::KeyStart}, {"select", ntr::KeySelect}, {"up", ntr::KeyUp}, {"down", ntr::KeyDown},
        {"left", ntr::KeyLeft}, {"right", ntr::KeyRight}};
    for (const auto& k : kBits)
        if (name == k.n) return k.b;
    return 0;
}

bool load_script(const fs::path& p, std::vector<Step>& out, std::string& error) {
    std::ifstream f(p);
    if (!f) return error = "cannot read " + p.string(), false;
    std::string line;
    for (int n = 1; std::getline(f, line); n++) {
        if (const auto h = line.find('#'); h != std::string::npos) line.erase(h);
        std::istringstream ss(line);
        Step s;
        std::string verb;
        if (!(ss >> s.frame)) continue;  // (blank line)
        ss >> verb;
        if (verb == "press") {
            std::string keys;
            ss >> keys;
            std::stringstream ks(keys);
            for (std::string k; std::getline(ks, k, '+');) {
                const uint32_t b = button_bit(k);
                if (!b) return error = "line " + std::to_string(n) + ": unknown button " + k, false;
                s.buttons |= b;
            }
            ss >> s.frames;
        } else if (verb == "touch") {
            char comma = 0;
            if (!(ss >> s.tx >> comma >> s.ty) || comma != ',')
                return error = "line " + std::to_string(n) + ": touch x,y", false;
            ss >> s.frames;
        } else if (verb == "finger") {  // (on the Vita's display, 960x544: our own window)
            char comma = 0;
            if (!(ss >> s.fx >> comma >> s.fy) || comma != ',')
                return error = "line " + std::to_string(n) + ": finger x,y", false;
            ss >> s.frames;
        } else if (verb == "left" || verb == "right") {  // (a stick: left x,y [frames])
            char comma = 0;
            float& x = verb == "left" ? s.lx : s.rx;
            if (!(ss >> x >> comma >> (verb == "left" ? s.ly : s.ry)) || comma != ',')
                return error = "line " + std::to_string(n) + ": " + verb + " x,y", false;
            ss >> s.frames;
        } else if (verb == "quit") {
            s.quit = true;
        } else {
            return error = "line " + std::to_string(n) + ": unknown step " + verb, false;
        }
        out.push_back(s);
    }
    return true;
}

double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

struct Stats {
    std::vector<double> v;
    double mean() const {
        double s = 0;
        for (double x : v) s += x;
        return v.empty() ? 0 : s / double(v.size());
    }
    double pct(double p) const {
        if (v.empty()) return 0;
        std::vector<double> s = v;
        std::sort(s.begin(), s.end());
        return s[std::min(s.size() - 1, size_t(p * double(s.size() - 1) + 0.5))];
    }
    double max() const { return v.empty() ? 0 : *std::max_element(v.begin(), v.end()); }
};

class BenchHost : public ntr::Host {
public:
    BenchHost(const Args& a, std::vector<Step> script, std::vector<uint8_t> state)
        : args_(a), script_(std::move(script)), state_(std::move(state)) {
#ifdef PH_GPU2D_HARNESS
        if (a.gpu2d == 2) {
            fs::path prefix = a.out;
            prefix.replace_extension();
            check_ = std::make_unique<desktop::Gpu2dCheck>(prefix.string() + "-gpu2d", a.gpu2d_dumps,
                                                            a.gpu2d_dump_every, a.gpu3d >= 2);
        }
#endif
    }

    void attach(ntr::Runtime* rt) { rt_ = rt; }

    bool on_frame(const ntr::Frame& f) override {
        const double t = now_ms();
        // This call's own time, which the next frame's wall time includes (however it returns).
        struct HostTime {
            double t0, &out;
            ~HostTime() { out = now_ms() - t0; }
        } host_time{t, last_host_ms_};
        const double host_ms = last_host_ms_;
        boot_frames_++;
        g_last_progress_ms = mono_ms();
        const bench::Probes pr = bench::probes_take();  // (during the boot: thrown away)
        if (!measuring_) {
            if (boot_frames_ % 15 == 0) {
                if (args_.gpu2d < 3) ui::screens(f.top, f.bottom);
                ui::keep_awake();
            }
            if (!state_.empty() && !state_requested_) {
                state_requested_ = true;
                rt_->request_load_state(std::move(state_));
                return true;
            }
            if (!state_requested_ || state_done_) {
                if (!state_ok_ && state_requested_) return false;  // (on_state_loaded said why)
                measuring_ = true;
                boot_ms_ = t - created_ms_;
                start_ms_ = t;
                if (!args_.csv.empty() && (csv_ = std::fopen(args_.csv.string().c_str(), "w")))
                    std::fputs("frame,wall_ms,emulation_ms,render_ms,host_ms,arm7_ms,geometry_ms,timers_ms,dma_ms,"
                               "scheduler_ms,arm9_io_ms,wait3d_ms,arm7_calls,fiber_switches\n",
                               csv_);
                last_ms_ = t;
                std::fprintf(stderr, "bench: measuring from boot frame %llu\n", (unsigned long long)boot_frames_);
                phase("Measuring");
            }
            return true;
        }
        // One measured frame: the runtime's own split, and the wall time since the last frame (nothing else runs
        // between frames here: no window, no pacing).
        emu_.v.push_back(f.emu_ms);
        render_.v.push_back(f.render_ms);
        wall_.v.push_back(t - last_ms_);
        host_.v.push_back(host_ms);
        for (int i = 0; i < bench::kParts; i++) part_[i].v.push_back(pr.ms[i]);
        wait3d_.v.push_back(pr.wait3d_ms);
        arm7_calls_.v.push_back(double(pr.calls[bench::kArm7]));
        switches_.v.push_back(double(pr.fiber_switches));
        last_ms_ = t;
        frame_++;
#ifdef PH_GPU2D_HARNESS
        if (check_) check_->frame(f.top, f.bottom);
#endif
        // The progress display, every 15 frames (a few hundred microseconds on the Vita: outside the emulation time).
        // The DS screens: every frame through vitaGL (a copy here, the rest on its thread), every 15th by the CPU.
        // (gpu2d=3: the present thread composes them itself)
        if (args_.gpu_display && args_.gpu2d < 3) ui::screens(f.top, f.bottom);
        if (frame_ % 15 == 0 || frame_ == args_.frames) {
            ui::Progress p;
            p.frame = frame_;
            p.total = args_.frames;
            p.elapsed_s = (t - start_ms_) / 1000.0;
            p.mean_ms = emu_.mean();
            p.last_ms = f.emu_ms;
            ui::progress(p);
            if (!args_.gpu_display && args_.gpu2d < 3) ui::screens(f.top, f.bottom);
        }
        if (csv_)
            std::fprintf(csv_, "%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%lu,%lu\n",
                         (unsigned long long)frame_, wall_.v.back(), f.emu_ms, f.render_ms, host_ms, pr.ms[0], pr.ms[1],
                         pr.ms[2], pr.ms[3], pr.ms[4], pr.ms[5], pr.wait3d_ms, (unsigned long)pr.calls[bench::kArm7],
                         (unsigned long)pr.fiber_switches);

        uint32_t held = 0;
        bool touching = false;
        int tx = 0, ty = 0;
        for (const Step& s : script_) {
            if (s.quit && frame_ >= s.frame) return false;
            if (frame_ < s.frame || frame_ >= s.frame + s.frames) continue;
            held |= s.buttons;
            if (s.tx >= 0) touching = true, tx = s.tx, ty = s.ty;
        }
        rt_->set_buttons(held, held & ~held_);
        held_ = held;
        if (touching) rt_->touch(tx, ty);
        else rt_->release_touch();
        return frame_ < args_.frames;
    }

#ifdef __vita__
    void on_audio(const int16_t* samples, size_t frames) override {
        if (args_.sound && measuring_) sound::write(samples, frames);  // (not the boot's)
    }
#else
    // sound_dump=1: the samples, as they come, to <out>.s16 (48 kHz, stereo, 16 bits)
    void on_audio(const int16_t* samples, size_t frames) override {
        if (!args_.sound_dump || !measuring_) return;
        if (!pcm_) pcm_ = std::fopen((args_.out.string() + ".s16").c_str(), "wb");
        if (pcm_) std::fwrite(samples, 4, frames, pcm_);
    }
#endif

    void on_state_loaded(bool ok, const std::string& error) override {
        state_done_ = true;
        state_ok_ = ok;
        if (!ok) std::fprintf(stderr, "bench: the save state did not load: %s\n", error.c_str());
        else std::fprintf(stderr, "bench: save state loaded\n");
    }

    ~BenchHost() override {
        if (csv_) std::fclose(csv_);
        if (pcm_) std::fclose(pcm_);
    }

    std::string report() const {
        char buf[512];
        std::string r;
        const double secs = (last_ms_ - start_ms_) / 1000.0;
        std::snprintf(buf, sizeof buf, "boot to the first measured frame (with the state load): %.2f s\n",
                      boot_ms_ / 1000.0);
        r += buf;
        std::snprintf(buf, sizeof buf, "frames %llu in %.2f s: %.1f frames/s (unpaced)\n", (unsigned long long)frame_,
                      secs, secs > 0 ? double(frame_) / secs : 0.0);
        r += buf;
        r += "ms per frame       mean    p50    p95    p99    max\n";
        auto line = [&](const char* name, const Stats& s) {
            std::snprintf(buf, sizeof buf, "%-14s %8.2f %6.2f %6.2f %6.2f %6.2f\n", name, s.mean(), s.pct(0.5),
                          s.pct(0.95), s.pct(0.99), s.max());
            r += buf;
        };
        line("wall", wall_);
        line("emulation", emu_);
        line("  of it render", render_);
        Stats game;
        for (size_t i = 0; i < emu_.v.size(); i++) game.v.push_back(emu_.v[i] - render_.v[i]);
        line("  the rest", game);
        Stats outside;
        for (size_t i = 0; i < wall_.v.size(); i++) outside.v.push_back(wall_.v[i] - emu_.v[i] - host_.v[i]);
        line("  bench host", host_);
        line("  other outside", outside);
        if (args_.timing > 0) {
            // The scheduler's time includes the 2D rendering (scanline events): the render column comes out of it.
            r += "emulation, by part (one call in " + std::to_string(args_.timing) + " timed):\n";
            Stats sched, arm9;
            for (size_t i = 0; i < emu_.v.size(); i++) {
                sched.v.push_back(part_[bench::kSystem].v[i] - render_.v[i]);
                double parts = 0;  // (the scheduler's part holds the render's)
                for (int p = 0; p < bench::kParts; p++) parts += part_[p].v[i];
                arm9.v.push_back(emu_.v[i] - parts);
            }
            line("  render", render_);
#ifdef __vita__
            line("    waiting 3D", wait3d_);
#endif
            for (int p = 0; p < bench::kParts; p++) {
                const std::string name = std::string("  ") + (p == bench::kSystem ? "scheduler" : bench::kPartNames[p]);
                line(name.c_str(), p == bench::kSystem ? sched : part_[p]);
            }
            line("  ARM9+runtime", arm9);
            std::snprintf(buf, sizeof buf, "ARM7 slices per frame: mean %.0f, p50 %.0f, max %.0f\n", arm7_calls_.mean(),
                          arm7_calls_.pct(0.5), arm7_calls_.max());
            r += buf;
#ifdef __vita__
            std::snprintf(buf, sizeof buf, "guest thread switches per frame: mean %.1f, p50 %.0f, max %.0f\n",
                          switches_.mean(), switches_.pct(0.5), switches_.max());
            r += buf;
#endif
        }
        return r;
    }

    bool ok() const { return measuring_ && frame_ > 0; }

    std::string check_report() const {
#ifdef PH_GPU2D_HARNESS
        if (check_) return check_->report();
#endif
        return {};
    }

private:
    const Args& args_;
#ifdef PH_GPU2D_HARNESS
    std::unique_ptr<desktop::Gpu2dCheck> check_;
#endif
    std::vector<Step> script_;
    std::vector<uint8_t> state_;
    ntr::Runtime* rt_ = nullptr;
    bool state_requested_ = false, state_done_ = false, state_ok_ = false, measuring_ = false;
    uint64_t boot_frames_ = 0, frame_ = 0;
    uint32_t held_ = 0;
    double created_ms_ = now_ms(), boot_ms_ = 0, start_ms_ = 0, last_ms_ = 0;
    std::FILE* csv_ = nullptr;
    std::FILE* pcm_ = nullptr;
    double last_host_ms_ = 0;
    Stats emu_, render_, wall_, host_, part_[bench::kParts], wait3d_, arm7_calls_, switches_;
};

struct RunCtx {
    const Args* args;
    int result = 1;
};

void* bench_thread(void* p) {
    RunCtx& ctx = *static_cast<RunCtx*>(p);
    const Args& a = *ctx.args;

    phase("Reading the ROM");
    std::vector<uint8_t> rom = read_file(a.rom);
    if (rom.empty()) return std::fprintf(stderr, "bench: cannot read the ROM %s\n", a.rom.string().c_str()), nullptr;
    phase("Checking the ROM (SHA-1)");
    const ntr::KnownRom* known = ntr::find_known_rom(ntr::sha1(rom));
    if (!known || !known->supported || !ph::select_release(known->game_code))
        return std::fprintf(stderr, "bench: not a supported Phantom Hourglass dump\n"), nullptr;

    static NtrHostApi api;
    ntr_fill_host_api(&api);
    api.find_hook = &ph::find_hook;
    const NtrGameInfo* info = ntr_game_load(&api);
    if (!info || info->abi != NTR_ABI_VERSION) return std::fprintf(stderr, "bench: game code ABI mismatch\n"), nullptr;
    if (info->game_code && std::strcmp(info->game_code, known->game_code) != 0)
        return std::fprintf(stderr, "bench: the game code was built from %s, the ROM is %s\n", info->game_code,
                            known->game_code),
               nullptr;
    ntr::GameCode code;
    code.game_code = info->game_code ? info->game_code : "";
    code.functions = info->functions;
    code.function_count = info->function_count;
    code.overlays = info->overlays;
    code.overlay_count = info->overlay_count;

    std::vector<Step> script;
    if (!a.script.empty()) {
        std::string error;
        if (!load_script(a.script, script, error))
            return std::fprintf(stderr, "bench: script: %s\n", error.c_str()), nullptr;
    }
    std::vector<uint8_t> state;
    if (!a.state.empty()) {
        state = read_file(a.state);
        if (state.empty()) return std::fprintf(stderr, "bench: cannot read %s\n", a.state.string().c_str()), nullptr;
    }

    const std::string sys_start = system_line("start");
    std::fputs(sys_start.c_str(), stderr);
    ph::temple::set_dir(a.out.parent_path());
    ntr::RuntimeOptions opt;
    std::unique_ptr<play::Keeper> keeper;
    if (a.play) {
        fs::path log = a.out;
        log.replace_extension();
        keeper = std::make_unique<play::Keeper>(a.out.parent_path() / "play", a.save, log.string() + "-seconds.csv");
        opt.save_data = keeper->load_save();
    } else if (!a.save.empty()) opt.save_data = read_file(a.save);
    opt.console_name = "Link";
    opt.language = uint8_t(a.language);
    opt.cpu_speed = a.cpu_speed;
    opt.video.renderer = ntr::Renderer::Software;
    opt.video.threaded = a.threaded;
    opt.perf = a.perf_log;
    opt.mic_fast = a.mic_fast;
    opt.spi_instant = a.spi_instant;
    opt.rtc_batch = a.rtc_batch;
    opt.spu_batch = a.spu_batch;
    opt.sync_cycles = a.sync_cycles;
    opt.fps_probe = a.fps_probe;
    ntr::set_render_timing(a.timing != 0);  // (it reads the clock ~800 times a frame)
    bench::probes_timing(a.timing);
    arm7::use_compiled(a.arm7_compiled);
    arm7::set_sleep(a.arm7_sleep);
    arm9::set_echo_parts(a.echo_parts);
#ifndef __vita__
    const bool trace = a.arm7_trace && arm7_trace::open((a.out.string() + ".arm7").c_str());
    bench::probes_arm7(a.arm7_fast, trace ? arm7_trace::after : nullptr);
    const bool trace_gx = a.gx_trace && gx_trace::open((a.out.string() + ".gx").c_str());
    bench::probes_gx(a.gx_fast, trace_gx ? gx_trace::after : nullptr);
    const bool trace_spu = a.spu_trace && spu_trace::open((a.out.string() + ".spu").c_str());
    bench::probes_spu(a.spu_fast, a.spu_thread, trace_spu ? spu_trace::after : nullptr);
#else
    bench::probes_arm7(a.arm7_fast, nullptr);
    bench::probes_gx(a.gx_fast, nullptr);
    bench::probes_spu(a.spu_fast, a.spu_thread, nullptr);
#endif
    gpu2d::set_record_3d(a.gpu3d >= 1);
#ifdef PH_GPU2D_HARNESS
    gpu2d::set_mode(a.gpu2d >= 3 ? gpu2d::Mode::Gpu : a.gpu2d == 2 ? gpu2d::Mode::Frames
                    : a.gpu2d == 1 ? gpu2d::Mode::Record : gpu2d::Mode::Off);
    if (a.gpu2d >= 3) {
        // (no present thread here: three FrameData taken in turn, as the Vita's present_gl.cpp hands them out, so
        // the emulation thread does the same work as on the Vita)
        static gpu2d::FrameData* slots[3] = {new gpu2d::FrameData(), new gpu2d::FrameData(), new gpu2d::FrameData()};
        static int next = 0;
        gpu2d::Sink sink;
        sink.acquire = [](void*) { return slots[next]; };
        static gpu3d::Frame frames3d[3];
        static int shots = 0;
        static std::string shots_prefix;
        shots = a.shots, shots_prefix = a.out.string();
        sink.publish = [](void*) {
            if (shots) desktop::shot(*slots[next], frames3d[next], shots_prefix, shots);
            next = (next + 1) % 3;
        };
        if (a.gpu3d >= 2) sink.frame3d = [](void*) { return &frames3d[next]; };
        gpu2d::set_sink(sink);
        gpu2d::set_gpu_3d(a.gpu3d >= 2);
    }
#else
    gpu2d::set_mode(a.gpu2d >= 3 ? gpu2d::Mode::Gpu : a.gpu2d >= 1 ? gpu2d::Mode::Record : gpu2d::Mode::Off);
#endif

    phase("Creating the runtime");
    gx::set_instant(a.gx_fast && a.gx_instant, a.gx_instant >= 2);
    // (only where ours does all the drawing: the pictures are then wider than melonDS's)
    const bool wide = a.wide_pictures();
    if (wide) gx::set_wide_extra(gpu2d::kWideExtra), gpu2d::set_wide_pictures(true);
    std::unique_ptr<play::PlayHost> player;
    if (a.play) {
        play::Options o;
        o.pace = a.pace, o.settings = a.settings, o.settings_path = a.settings_path.string(), o.spanish = a.language == 5, o.wide = wide, o.frames = a.frames, o.state = std::move(state);
        o.alive = [] { g_last_progress_ms = mono_ms(); };
        if (!script.empty())
            o.pad = [script](uint64_t frame) {
                play::Pad p;
                for (const Step& s : script) {
                    if (frame < s.frame || frame >= s.frame + s.frames) continue;
                    p.buttons |= s.buttons;
                    p.lx += s.lx, p.ly += s.ly, p.rx += s.rx, p.ry += s.ry;
                    if (s.tx >= 0) p.touching = true, p.tx = s.tx, p.ty = s.ty;
                    if (s.fx >= 0) p.finger = p.touching = true, p.fx = s.fx, p.fy = s.fy, p.tx = s.fx * 256 / 960, p.ty = s.fy * 192 / 544;
                }
                return p;
            };
        player = std::make_unique<play::PlayHost>(std::move(o), *keeper);
    }
    BenchHost host(a, a.play ? std::vector<Step>{} : std::move(script), std::move(state));
    ntr::Host& who = player ? static_cast<ntr::Host&>(*player) : host;
    std::unique_ptr<ntr::Runtime> rt = ntr::Runtime::create(std::move(rom), code, who, std::move(opt));
    host.attach(rt.get());
    if (player) player->attach(rt.get());
    if (!arm9::memories_aligned())
        return std::fprintf(stderr, "bench: the DS's memories were not aligned (src/arm9/memory.cpp)\n"), nullptr;
    if (a.arm9_calls) arm9::install(code);
    if (a.gx_fast) gx::install_bus(a.skip_waits);
    std::fprintf(stderr, "bench: %lu recompiled functions, %lu overlays; running\n",
                 (unsigned long)code.function_count, (unsigned long)code.overlay_count);
    phase(a.state.empty() ? "Booting" : "Booting, then the state");
    rt->run();

    std::string report = player ? player->report() : host.report();
    char head[256];
    std::snprintf(head, sizeof head, "ph_bench: cpu_speed %d, software renderer %s, state %s, script %s\n",
                  a.cpu_speed, a.threaded ? "threaded" : "single-thread",
                  a.state.empty() ? "none" : a.state.filename().string().c_str(),
                  a.script.empty() ? "none" : a.script.filename().string().c_str());
    if (a.gpu2d) {
        const gpu2d::Stats g = gpu2d::stats();
        char line[160];
        std::snprintf(line, sizeof line, "gpu2d: %llu frames, %llu whole (192 lines recorded), %llu lines\n",
                      (unsigned long long)g.frames, (unsigned long long)g.whole_frames, (unsigned long long)g.lines);
        report += line;
        const double n = double(g.frames ? g.frames : 1);
        std::snprintf(line, sizeof line, "gpu2d: waiting for the 3D thread, ms a frame: at VCOUNT 192 %.2f, at VBlank %.2f\n",
                      g.wait_finish_us / n / 1000.0, g.wait_idle_us / n / 1000.0);
        report += line;
        std::snprintf(line, sizeof line, "gpu2d: taking the frame's data, ms a frame: %.2f (VRAM regions copied: %.2f of 8)\n",
                      g.fill_us / n / 1000.0, double(g.region_copies) / n);
        report += line;
        if (g.frames_3d) {
            std::snprintf(line, sizeof line,
                          "gpu2d: the 3D on the GPU: %llu 3D frames (%llu the one before again); texture VRAM copied %llu times\n",
                          (unsigned long long)g.frames_3d, (unsigned long long)g.same_3d, (unsigned long long)g.tex_copies);
            report += line;
        }
        report += host.check_report();
    }
    if (a.gx_fast) {
        const gx::Counts& c = gx::counts;
        char line[240];
        std::snprintf(line, sizeof line,
                      "geometry: %llu runs (%llu with stalled writes, %llu commands by melonDS), %llu polygons: %llu "
                      "outside, %llu culled, %llu inside, %llu clipped\n",
                      (unsigned long long)c.runs, (unsigned long long)c.stall_runs, (unsigned long long)c.theirs,
                      (unsigned long long)c.polygons, (unsigned long long)c.outside, (unsigned long long)c.culled,
                      (unsigned long long)c.inside, (unsigned long long)c.clipped);
        report += line;
        if (a.gx_instant) {
            std::snprintf(line, sizeof line, "geometry taking no time, %s; %llu waits for it (%.1f ms); %llu words of the matrices read without (%llu wrong)\n",
                          a.gx_instant >= 2 ? "on its own thread" : "in place", (unsigned long long)c.waits, double(c.waits_us) / 1000,
                          (unsigned long long)c.matrix_reads, (unsigned long long)c.matrix_wrong);
            report += line;
        }
        std::snprintf(line, sizeof line, "waits: %llu loops cut short, %llu turns not taken; %llu divisions and square roots\n",
                      (unsigned long long)gx::bus_counts.waits, (unsigned long long)gx::bus_counts.turns,
                      (unsigned long long)gx::bus_counts.maths);
        report += line;
    }
    if (a.arm7_fast && a.arm7_compiled) {
        char line[120];
        std::snprintf(line, sizeof line, "ARM7 program: %d of %d compiled pieces in use\n", arm7::pieces_in_memory(),
                      arm7::compiled_pieces());
        report += line;
    }
    if (a.spu_thread) {
        const spu::Counts& c = spu::counts;
        char line[400];
        std::snprintf(line, sizeof line, "sound mix on its own thread: %llu of %llu mixes, %llu left for the next, %llu taken back (%.1f ms in all), %llu waited for (%.1f ms), %llu "
                      "reads not foreseen; %llu writes put by, %llu reads told\n", (unsigned long long)c.given, (unsigned long long)c.mixes, (unsigned long long)c.owed,
                      (unsigned long long)c.taken_back, c.taken_back_us / 1000.0, (unsigned long long)c.waits,
                      c.waits_us / 1000.0, (unsigned long long)c.unforeseen, (unsigned long long)c.put_by, (unsigned long long)c.told);
        report += line;
    }
    report += profile::report();
    report = head + a.describe() + sys_start + report + ui::report() +
#ifdef __vita__
             sound::report() +
#endif
             system_line("end");
    std::fputs(report.c_str(), stderr);
    if (std::FILE* f = std::fopen(a.out.string().c_str(), "w")) {
        std::fputs(report.c_str(), f);
        std::fclose(f);
    }
    ctx.result = (player ? player->ok() : host.ok()) ? 0 : 1;
    g_done = true;
    ui::status(ctx.result == 0 ? "Done: see the result file" : "Failed: see the log file");
    return nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    Args a;
#ifdef __vita__
    (void)argc, (void)argv;
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    const fs::path dir = "ux0:data/phantom-vita";
    a.play = fs::exists("app0:play.txt");  // (which of the two applications this is: CMakeLists.txt)
    const char* const kind = a.play ? "play" : "bench";
    if (a.play) {
        a.gpu2d = 3, a.gpu3d = 2, a.frames = 0, a.wide = true;
        a.gpu_profile = 97;  // (a picture now and then, at every phase of the game's three refreshes)
        a.language = play::system_language();
        play::pad_start();
    }
    a.rom = dir / "rom.nds";
    // This run's number: the first NN with no bench-NN-log.txt yet.
    int run = 1;
    char name[64];
    for (;; run++) {
        std::snprintf(name, sizeof name, "%s-%02d-log.txt", kind, run);
        if (!fs::exists(dir / name)) break;
    }
    auto run_file = [&](const char* what) {
        std::snprintf(name, sizeof name, "%s-%02d-%s", kind, run, what);
        return dir / name;
    };
    a.out = run_file("result.txt");
    a.csv = run_file("frames.csv");
    if (!a.play && fs::exists(dir / "bench.state")) a.state = dir / "bench.state";
    if (!a.play && fs::exists(dir / "bench.txt")) a.script = dir / "bench.txt";
    if (fs::exists(dir / "azee.sav")) a.save = dir / "azee.sav";
    std::string unknown;
    if (std::ifstream cfg(dir / (a.play ? "play.cfg" : "bench.cfg")); cfg) {
        for (std::string l; std::getline(cfg, l);) {
            if (const auto h = l.find('#'); h != std::string::npos) l.erase(h);
            if (l.find('=') != std::string::npos && !a.set(l)) unknown += " " + l;
        }
    }
    if (a.play) a.settings_path = dir / "options.txt", a.settings.load(a.settings_path.string());
    std::freopen(run_file("log.txt").string().c_str(), "w", stderr);
    std::setvbuf(stderr, nullptr, _IOLBF, 1024);  // (line by line: a crash must not lose the last lines)
    std::fprintf(stderr, "bench: run %02d; %s", run, a.describe().c_str());
    if (!unknown.empty()) std::fprintf(stderr, "bench: bench.cfg: unknown lines (ignored):%s\n", unknown.c_str());
    if (a.gpu2d >= 3) {
        // (the composition runs on vitaGL's present thread)
        if (!a.gpu_display) std::fprintf(stderr, "bench: gpu2d=3 needs gpu_display=1: on\n");
        a.gpu_display = true;
        // (gpu2d_dumps frames, one each gpu2d_dump_every, to the card: bench-NN-gpu2d-FFFFF.bin; none unless
        // gpu2d_dump_every is set, as each costs the run a moment)
        present::set_compose(a.gpu2d_flip, a.gpu2d_dump_every > 0 ? a.gpu2d_dumps : 0,
                             a.gpu2d_dump_every > 0 ? a.gpu2d_dump_every : 300, run_file("gpu2d").string(),
                             a.gpu2d_in_place, a.gpu3d >= 2, unsigned(a.gpu3d_options), a.gpu2d_fast,
                             a.wide_pictures());
    }
    present::set_gpu3d_tests(a.gpu_profile, a.gpu3d_repeat, a.gpu3d_check);
    if (a.play) ui::play_init(a.settings, a.language == 5);
    else ui::init(a.gpu_display);
    if (a.sound) sound::start();
    if (!a.play) {
        std::snprintf(name, sizeof name, "Run %02d", run);
        ui::status(name);
    }
#else
    a.out = "bench-result.txt";
    for (int i = 1; i < argc; i++) {
        const std::string s = argv[i];
        const bool has = i + 1 < argc;
        if (s == "--rom" && has) a.rom = argv[++i];
        else if (s == "--state" && has) a.state = argv[++i];
        else if (s == "--script" && has) a.script = argv[++i];
        else if (s == "--save" && has) a.save = argv[++i];
        else if (s == "--out" && has) a.out = argv[++i];
        else if (s == "--csv" && has) a.csv = argv[++i];
        else if (s == "--frames" && has) a.frames = std::strtoull(argv[++i], nullptr, 10);
        else if (s == "--cpu-speed" && has) a.cpu_speed = std::atoi(argv[++i]);
        else if (s == "--no-threaded") a.threaded = false;
        else if (s == "--watchdog" && has) a.watchdog_s = std::atoi(argv[++i]);
        else if (s == "--set" && has) {
            if (!a.set(argv[++i])) return std::fprintf(stderr, "ph_bench: unknown setting %s\n", argv[i]), 2;
        }
        else return std::fprintf(stderr, "ph_bench: unknown argument %s\n", s.c_str()), 2;
    }
    if (a.rom.empty()) return std::fprintf(stderr, "ph_bench --rom R [--state S] [--script T] [--frames N] ...\n"), 2;
#endif
#ifdef PH_GPU2D_HARNESS
    if (a.gpu2d == 2 && a.threaded) {
        std::fprintf(stderr, "bench: gpu2d=2: the 3D on the emulation's thread (threaded=0)\n");
        a.threaded = false;
    }
#endif

    // The game runs on a thread with a large stack, as upstream's frontend gives it (64 MiB there).
    RunCtx ctx{&a};
    g_last_progress_ms = mono_ms();
    if (a.watchdog_s > 0) {
        pthread_t w;
        if (pthread_create(&w, nullptr, &watchdog_thread, &a.watchdog_s) == 0) pthread_detach(w);
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 16u * 1024u * 1024u);
    pthread_t t;
    if (pthread_create(&t, &attr, &bench_thread, &ctx) != 0) return std::fprintf(stderr, "cannot start\n"), 1;
    pthread_join(t, nullptr);
#ifdef __vita__
    if (ctx.result != 0) ui::status("Failed: see the log file");
    sleep(ctx.result == 0 ? 3 : 15);  // (time to read the screen before the app closes)
#endif
    std::fflush(stderr);
#ifdef __vita__
    sceKernelExitProcess(ctx.result);
#endif
    return ctx.result;
}
