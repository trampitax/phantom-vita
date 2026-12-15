// What one thread waits on until another tells it: a count, kept by the kernel on the Vita (VitaSDK's pthread polls).
#pragma once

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

}  // namespace gx
