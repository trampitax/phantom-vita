// melonDS's semaphores and mutexes (Platform.h) on the Vita's own kernel objects, in place of upstream's
// (engine/runtime/src/melon_platform.cpp: std::mutex and std::condition_variable).
//
// VitaSDK's pthread waits by polling: a semaphore wait with a 500 us time-out, again and again, so that a wait can be
// cancelled. melonDS's threaded 3D renderer, which hands every frame to its thread through these semaphores, then
// locked up with the game's thread on the Vita (eidos-vita met the same and uses the kernel's objects too). The kernel
// waits properly, and wakes a thread once instead of two thousand times a second.
//
// The linker swaps these in for upstream's (-Wl,--wrap=<symbol>, CMakeLists.txt): every call from melonDS reaches the
// __wrap_ function; upstream's own stay in the program, unused.
#include <psp2/kernel/threadmgr.h>

#include <cstdio>
#include <cstdlib>

namespace {

struct Sema {
    SceUID id;
};
struct Mutex {
    SceUID id;
};

[[noreturn]] void fail(const char* what, int r) {
    std::fprintf(stderr, "melon_sync_vita: %s failed: 0x%08x\n", what, unsigned(r));
    std::abort();
}

}  // namespace

// The symbols are melonDS::Platform's, by their mangled names (the linker's --wrap works on symbol names).
extern "C" {

void* __wrap__ZN7melonDS8Platform16Semaphore_CreateEv() {
    const SceUID id = sceKernelCreateSema("melonDS", 0, 0, 0x7FFFFFFF, nullptr);
    if (id < 0) fail("sceKernelCreateSema", id);
    return new Sema{id};
}

void __wrap__ZN7melonDS8Platform14Semaphore_FreeEPNS0_9SemaphoreE(void* s) {
    if (!s) return;
    sceKernelDeleteSema(static_cast<Sema*>(s)->id);
    delete static_cast<Sema*>(s);
}

void __wrap__ZN7melonDS8Platform15Semaphore_ResetEPNS0_9SemaphoreE(void* s) {
    while (sceKernelPollSema(static_cast<Sema*>(s)->id, 1) >= 0) {
    }
}

void __wrap__ZN7melonDS8Platform14Semaphore_WaitEPNS0_9SemaphoreE(void* s) {
    const int r = sceKernelWaitSema(static_cast<Sema*>(s)->id, 1, nullptr);
    if (r < 0) fail("sceKernelWaitSema", r);
}

bool __wrap__ZN7melonDS8Platform17Semaphore_TryWaitEPNS0_9SemaphoreEi(void* s, int timeout_ms) {
    const SceUID id = static_cast<Sema*>(s)->id;
    if (timeout_ms <= 0) return sceKernelPollSema(id, 1) >= 0;
    SceUInt timeout_us = SceUInt(timeout_ms) * 1000u;
    return sceKernelWaitSema(id, 1, &timeout_us) >= 0;
}

void __wrap__ZN7melonDS8Platform14Semaphore_PostEPNS0_9SemaphoreEi(void* s, int count) {
    const int r = sceKernelSignalSema(static_cast<Sema*>(s)->id, count);
    if (r < 0) fail("sceKernelSignalSema", r);
}

void* __wrap__ZN7melonDS8Platform12Mutex_CreateEv() {
    const SceUID id = sceKernelCreateMutex("melonDS", SCE_KERNEL_MUTEX_ATTR_RECURSIVE, 0, nullptr);
    if (id < 0) fail("sceKernelCreateMutex", id);
    return new Mutex{id};
}

void __wrap__ZN7melonDS8Platform10Mutex_FreeEPNS0_5MutexE(void* m) {
    if (!m) return;
    sceKernelDeleteMutex(static_cast<Mutex*>(m)->id);
    delete static_cast<Mutex*>(m);
}

void __wrap__ZN7melonDS8Platform10Mutex_LockEPNS0_5MutexE(void* m) {
    const int r = sceKernelLockMutex(static_cast<Mutex*>(m)->id, 1, nullptr);
    if (r < 0) fail("sceKernelLockMutex", r);
}

void __wrap__ZN7melonDS8Platform12Mutex_UnlockEPNS0_5MutexE(void* m) {
    sceKernelUnlockMutex(static_cast<Mutex*>(m)->id, 1);
}

bool __wrap__ZN7melonDS8Platform13Mutex_TryLockEPNS0_5MutexE(void* m) {
    return sceKernelTryLockMutex(static_cast<Mutex*>(m)->id, 1) >= 0;
}

}  // extern "C"
