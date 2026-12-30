// The profiler (PH_PROFILE): where the emulation thread's time goes in the recompiled game, by function.
//
// Built with PH_PROFILE, every game function puts its name on a stack as it starts and takes it off as it leaves
// (src/arm9/fast.h, FAST_ENTER). The game's threads run on fibers of their own, so each fiber has its own stack: the
// runtime's fiber_switch is wrapped at link time (-Wl,--wrap) to change which one is in use. A thread of ours looks at
// the stack in use about every millisecond: the function on top gets a sample of its own time, each function on it a
// sample of its time with what it calls. Samples taken while the emulation waits on purpose (the pacing, between
// refreshes: set_idle) are counted apart, and so are those taken while the one camera is on (set_gate).
//
// What the runtime does inside a call from the game (the ARM7, melonDS's events, a refresh's lines) is counted to the
// game function that called it.
#include "profile.hpp"

#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef PH_PROFILE
extern "C" {
enum { PH_PROF_DEPTH = 128 };
struct PhProfStack {
    const char* at[PH_PROF_DEPTH];
    volatile int depth;
};
PhProfStack g_prof_root{};
PhProfStack* volatile ph_prof_now = &g_prof_root;

// (upstream's runtime, engine/runtime/src/fiber.hpp: ntr::fiber_switch)
void __real__ZN3ntr12fiber_switchEPNS_5FiberES1_(void* from, void* to);
}

namespace {

std::unordered_map<void*, PhProfStack*>& stacks() {
    static std::unordered_map<void*, PhProfStack*> m;
    return m;
}
std::atomic<int> g_gate{0}, g_idle{0};
std::atomic<bool> g_running{false};

struct Table {
    std::unordered_map<const char*, uint32_t> self, with, phases;
    std::unordered_map<const char*, std::unordered_map<const char*, uint32_t>> split;  // [the function on top][phase]
    uint64_t samples = 0, idle = 0, outside = 0, deep = 0;
};
Table g_tables[2];  // [gate]
pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;

void* sampler(void*) {
    std::vector<const char*> seen;
    while (g_running.load(std::memory_order_relaxed)) {
        usleep(1000);
        PhProfStack* s = ph_prof_now;
        const char* phase = profile::g_phase;
        const int gate = g_gate.load(std::memory_order_relaxed) ? 1 : 0;
        pthread_mutex_lock(&g_mutex);
        Table& t = g_tables[gate];
        t.samples++;
        int d = s->depth;
        if (!g_idle.load(std::memory_order_relaxed)) t.phases[phase ? phase : "the game's code, or the runtime's not marked"]++;
        if (g_idle.load(std::memory_order_relaxed)) {
            t.idle++;
        } else if (d <= 0) {
            t.outside++;  // (no game function: the runtime between them)
        } else {
            if (d > PH_PROF_DEPTH) d = PH_PROF_DEPTH, t.deep++;
            t.self[s->at[d - 1]]++;
            t.split[s->at[d - 1]][phase ? phase : "its own code, or the runtime's not marked"]++;
            seen.clear();
            for (int i = 0; i < d; i++) {
                const char* f = s->at[i];
                if (std::find(seen.begin(), seen.end(), f) != seen.end()) continue;  // (once a sample, recursion or not)
                seen.push_back(f);
                t.with[f]++;
            }
        }
        pthread_mutex_unlock(&g_mutex);
    }
    return nullptr;
}

void top(std::string& out, const std::unordered_map<const char*, uint32_t>& m, uint64_t of, int most, const char* what) {
    // (by name: a function the game's code has in more than one file has a name of its own in each)
    std::unordered_map<std::string, uint32_t> named;
    for (const auto& [f, n] : m) named[f] += n;
    std::vector<std::pair<std::string, uint32_t>> v(named.begin(), named.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
    char line[220];
    std::snprintf(line, sizeof line, "profile:   %s\n", what);
    out += line;
    for (int i = 0; i < most && i < int(v.size()); i++) {
        std::snprintf(line, sizeof line, "profile:     %5.1f%%  %6u  %s\n", 100.0 * v[i].second / double(of ? of : 1),
                      unsigned(v[i].second), v[i].first.c_str());
        out += line;
    }
}

}  // namespace

extern "C" void __wrap__ZN3ntr12fiber_switchEPNS_5FiberES1_(void* from, void* to) {
    auto& m = stacks();
    m[from] = ph_prof_now;
    PhProfStack*& s = m[to];
    if (!s) s = new PhProfStack{};
    if (s->depth < 0 || s->depth > 4 * PH_PROF_DEPTH) s->depth = 0;  // (a fiber made again where one was)
    ph_prof_now = s;
    __real__ZN3ntr12fiber_switchEPNS_5FiberES1_(from, to);
}

namespace profile {

const char* volatile g_phase = nullptr;
bool on() { return true; }
void start() {
    if (g_running.exchange(true)) return;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 64 * 1024);
    if (pthread_create(&t, &a, sampler, nullptr) != 0) g_running = false;
    pthread_attr_destroy(&a);
}
void set_gate(bool on) { g_gate.store(on ? 1 : 0, std::memory_order_relaxed); }
void set_idle(bool on) { g_idle.store(on ? 1 : 0, std::memory_order_relaxed); }

std::string report() {
    std::string out;
    pthread_mutex_lock(&g_mutex);
    static const char* const kNames[2] = {"everything but the one camera", "the one camera (a scene across both screens)"};
    for (int g = 1; g >= 0; g--) {
        const Table& t = g_tables[g];
        if (!t.samples) continue;
        const uint64_t busy = t.samples - t.idle;
        char line[220];
        std::snprintf(line, sizeof line,
                      "profile: %s: %llu samples (about a millisecond each); %llu waiting on purpose, %llu in no game "
                      "function, %llu deeper than %d; per cent of the rest:\n",
                      kNames[g], (unsigned long long)t.samples, (unsigned long long)t.idle, (unsigned long long)t.outside,
                      (unsigned long long)t.deep, PH_PROF_DEPTH);
        out += line;
        top(out, t.phases, busy, 12, "what the emulation thread was doing (the emulator's parts, inside whatever game function called them)");
        top(out, t.self, busy, 40, "its own time (the function on top; fn_main_0200f258 is OS_Halt, the game waiting for the next refresh, with what the runtime does meanwhile)");
        top(out, t.with, busy, 30, "with what it calls");
        // (the functions with the most time of their own: what of it is the emulator's parts)
        std::unordered_map<std::string, std::unordered_map<const char*, uint32_t>> by_name;
        std::unordered_map<std::string, uint32_t> own;
        for (const auto& [f, m] : t.split)
            for (const auto& [ph, n] : m) by_name[f][ph] += n, own[f] += n;
        std::vector<std::pair<std::string, uint32_t>> most(own.begin(), own.end());
        std::sort(most.begin(), most.end(), [](auto& a, auto& b) { return a.second > b.second; });
        for (int i = 0; i < 4 && i < int(most.size()); i++) {
            const std::string title = "of " + most[i].first + "'s own time";
            top(out, by_name[most[i].first], most[i].second, 8, title.c_str());
        }
    }
    pthread_mutex_unlock(&g_mutex);
    return out;
}

}  // namespace profile

#else

namespace profile {
bool on() { return false; }
void start() {}
void set_gate(bool) {}
void set_idle(bool) {}
std::string report() { return {}; }
}  // namespace profile

#endif
