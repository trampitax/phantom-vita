// ntr fibers (upstream engine/runtime/src/fiber.hpp) on the Vita: each fiber is a real kernel thread, and they hand
// a baton to one another, so exactly one of them runs at a time, as fibers would.
//
// Two lighter ways failed on hardware (docs/PLAN.md, Vita notes):
// - SceFiber: VitaSDK's pthread, and so libstdc++'s mutexes and function-static guards, broke inside a fiber (a
//   static's guard locked a null mutex).
// - A stack switch of our own (ARMv7 assembly): the kernel stopped the thread (stop reason 0x10006) the first time
//   it blocked in a wait (sceKernelWaitSema) on a stack that was not its own.
// A thread has its own stack, which the kernel knows, and its own pthread identity: both are what they expect.
// eidos-vita runs its game's threads the same way.
//
// fiber_switch(from, to) signals `to`'s semaphore and waits on `from`'s. A new fiber's thread starts at once and
// waits for its first turn. fiber_destroy deletes the semaphore of a fiber waiting for its turn: its wait fails, and
// its thread ends there (a save state's load discards every guest thread this way).
#include <psp2/kernel/threadmgr.h>

#include <cstdio>
#include <cstdlib>

#include "fiber.hpp"

// Guest thread switches so far (the bench reads and resets it: src/bench/probes.cpp).
extern "C" {
unsigned ntr_vita_fiber_switches = 0;
}

namespace ntr {

struct Fiber {
    SceUID sema = -1;    // its turn: signalled when another fiber switches to it
    SceUID thread = -1;  // -1 for the thread fiber_init_thread was called on
    FiberEntry entry = nullptr;
    void* arg = nullptr;
};

namespace {

void check(int r, const char* what) {
    if (r < 0) {
        std::fprintf(stderr, "fiber: %s failed: 0x%08x\n", what, unsigned(r));
        std::abort();
    }
}

SceUID make_sema() {
    const SceUID s = sceKernelCreateSema("ntr_fiber", 0, 0, 1, nullptr);
    check(s, "sceKernelCreateSema");
    return s;
}

// Waits for this fiber's turn. A failed wait means the fiber was destroyed while it waited: its thread ends.
void wait_turn(Fiber* f) {
    if (sceKernelWaitSema(f->sema, 1, nullptr) < 0) sceKernelExitDeleteThread(0);
}

int thread_main(SceSize, void* argp) {
    Fiber* f = *static_cast<Fiber**>(argp);
    wait_turn(f);
    f->entry(f->arg);
    std::fprintf(stderr, "fiber: entry returned\n");  // (fiber.hpp's entries never return)
    std::abort();
}

}  // namespace

Fiber* fiber_init_thread() {
    Fiber* f = new Fiber{};
    f->sema = make_sema();
    return f;
}

Fiber* fiber_create(std::size_t stack_size, FiberEntry entry, void* arg) {
    Fiber* f = new Fiber{};
    f->entry = entry;
    f->arg = arg;
    f->sema = make_sema();
    // The creator's priority: only one of these threads is ever ready, so they never compete with one another.
    f->thread = sceKernelCreateThread("ntr_fiber", &thread_main, sceKernelGetThreadCurrentPriority(),
                                      static_cast<SceSize>(stack_size), 0, 0, nullptr);
    check(f->thread, "sceKernelCreateThread");
    check(sceKernelStartThread(f->thread, sizeof f, &f), "sceKernelStartThread");  // (it waits for its turn)
    return f;
}

void fiber_switch(Fiber* from, Fiber* to) {
    if (from == to) return;
    ntr_vita_fiber_switches++;
    check(sceKernelSignalSema(to->sema, 1), "sceKernelSignalSema");
    wait_turn(from);
}

void fiber_destroy(Fiber* f) {
    // Never the running fiber (fiber.hpp): its thread, if it has one, is waiting for its turn, and ends when the
    // semaphore it waits on goes away.
    sceKernelDeleteSema(f->sema);
    delete f;
}

}  // namespace ntr
