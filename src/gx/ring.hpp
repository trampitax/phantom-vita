// A queue from one thread to another that takes out everything in order: the commands for the geometry thread (gx.cpp).
// The side that puts in may be several threads by turns (the runtime's fibers are threads on the Vita).
#pragma once

#include <atomic>
#include <cstdint>

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <condition_variable>
#include <mutex>
#endif

namespace gx {

#ifdef __vita__
class Signal {
public:
    void post() { sceKernelSignalSema(id_, 1); }
    void wait() { sceKernelWaitSema(id_, 1, nullptr); }

private:
    SceUID id_ = sceKernelCreateSema("gx", 0, 0, 0x7FFFFFFF, nullptr);
};
#else
class Signal {
public:
    void post() {
        std::lock_guard<std::mutex> l(m_);
        n_++;
        c_.notify_one();
    }
    void wait() {
        std::unique_lock<std::mutex> l(m_);
        c_.wait(l, [this] { return n_ > 0; });
        n_--;
    }

private:
    std::mutex m_;
    std::condition_variable c_;
    int n_ = 0;
};
#endif

inline void spin() {
#ifdef __arm__
    __asm__ volatile("yield");
#elif defined(__x86_64__)
    __asm__ volatile("pause");
#endif
}

template <typename T, uint32_t kSize>
class Ring {
    static_assert((kSize & (kSize - 1)) == 0);
    static constexpr uint32_t kShow = 32;   // the other thread sees the words this many at a time
    static constexpr uint32_t kWake = 256;  // and is woken for this many (or by flush and wait)

public:
    // ---- the side that puts in ----
    void put(const T& v) {
        if (put_ - taken_seen_ >= kSize) make_room();
        at_[put_++ % kSize] = v;
        if (put_ % kShow == 0) show();
    }
    void show() {
        if (shown_.load(std::memory_order_relaxed) == put_) return;
        shown_.store(put_);
        if (put_ - taken_.load(std::memory_order_relaxed) >= kWake) wake();
    }
    void flush() {
        shown_.store(put_);
        wake();
    }
    // Until all of it has been worked through. True if it was not yet.
    bool wait() {
        if (taken_.load(std::memory_order_acquire) == put_) return false;
        flush();
        for (int i = 0; i < 2000; i++) {
            if (taken_.load(std::memory_order_acquire) == put_) return true;
            spin();
        }
        while (taken_.load() != put_) {
            wanted_.store(true);
            if (taken_.load() != put_) done_.wait();  // (a signal left over from before: round again)
        }
        return true;
    }

    // ---- the side that takes out: for ever ----
    template <typename F>
    [[noreturn]] void work(F&& each) {
        uint32_t at = 0;
        for (;;) {
            uint32_t end = shown_.load(std::memory_order_acquire);
            for (int i = 0; i < 4000 && at == end; i++) {
                if (wanted_.load(std::memory_order_relaxed)) tell();
                spin();
                end = shown_.load(std::memory_order_acquire);
            }
            if (at == end) {
                asleep_.store(true);
                end = shown_.load();
                if (at == end || !asleep_.exchange(false)) {
                    if (wanted_.load()) tell();
                    work_.wait();
                }
                continue;
            }
            while (at != end) {
                // (what is done is told now and then: the other side may wait for room)
                const uint32_t stop = end - at > 512 ? at + 512 : end;
                for (; at != stop; at++) each(at_[at % kSize]);
                taken_.store(at);
            }
            if (wanted_.load()) tell();
        }
    }

private:
    void wake() {
        if (asleep_.load() && asleep_.exchange(false)) work_.post();
    }
    void tell() {
        if (wanted_.exchange(false)) done_.post();
    }
    __attribute__((noinline, cold)) void make_room() {
        taken_seen_ = taken_.load(std::memory_order_acquire);
        if (put_ - taken_seen_ < kSize) return;
        flush();
        while (put_ - (taken_seen_ = taken_.load(std::memory_order_acquire)) > kSize / 2) spin();
    }

    T at_[kSize];
    alignas(64) uint32_t put_ = 0;
    uint32_t taken_seen_ = 0;
    alignas(64) std::atomic<uint32_t> shown_{0};
    alignas(64) std::atomic<uint32_t> taken_{0};
    alignas(64) std::atomic<bool> asleep_{false};
    std::atomic<bool> wanted_{false};
    Signal work_, done_;
};

}  // namespace gx
