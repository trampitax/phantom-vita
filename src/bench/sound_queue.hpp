// The game's sound on its way from the emulation thread to the audio thread: a ring of stereo samples (48 kHz), one
// writer and one reader, no locks.
//
// The emulation does not yet run at full speed, and unevenly (a heavy frame in three): it makes fewer samples than
// the output plays. Rather than holes, the reader plays what there is more slowly, down to kSlowest, steering by how
// much is waiting: continuous, but lower in pitch until the game runs at full speed, where it is the game's own.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bench {

class SoundQueue {
public:
    static constexpr uint32_t kSize = 32768;    // stereo samples (a power of two): 0.68 s
    static constexpr uint32_t kTarget = 7200;   // waiting, at full speed: 150 ms (a heavy frame takes ~65)
    static constexpr float kSlowest = 0.3f;

    // The writer: samples beyond the room left are dropped (the game faster than the output: an unpaced run).
    void write(const int16_t* s, size_t n) {
        const uint32_t w = w_.load(std::memory_order_relaxed);
        const uint32_t room = kSize - (w - r_.load(std::memory_order_acquire));
        const uint32_t take = uint32_t(std::min<size_t>(n, room));
        for (uint32_t i = 0; i < take; i++) {
            const uint32_t at = ((w + i) & (kSize - 1)) * 2;
            ring_[at] = s[i * 2], ring_[at + 1] = s[i * 2 + 1];
            peak_ = std::max({peak_, std::abs(int(s[i * 2])), std::abs(int(s[i * 2 + 1]))});
        }
        w_.store(w + take, std::memory_order_release);
        written_ += take, dropped_ += n - take;
    }

    // The reader: n samples, silence while there are too few to start (or start again) with.
    void read(int16_t* out, uint32_t n) {
        const uint32_t w = w_.load(std::memory_order_acquire);
        uint32_t r = r_.load(std::memory_order_relaxed);
        uint32_t have = w - r;
        if (!playing_ && have >= kTarget) playing_ = true, rate_ = 1.0f;
        // the speed this much waiting asks for, taken up gently (a jump in pitch is heard)
        const float want = std::clamp(float(have) / float(kTarget), kSlowest, 1.0f);
        rate_ += (want - rate_) * 0.05f;
        uint32_t i = 0;
        if (playing_) {
            played_ += n;
            rates_ += double(rate_) * n;
            for (; i < n && have >= 2; i++) {
                const int16_t* a = &ring_[(r & (kSize - 1)) * 2];
                const int16_t* b = &ring_[((r + 1) & (kSize - 1)) * 2];
                for (int c = 0; c < 2; c++) out[i * 2 + c] = int16_t(float(a[c]) + float(b[c] - a[c]) * at_);
                at_ += rate_;
                if (at_ >= 1.0f) at_ -= 1.0f, r++, have--;
            }
            if (i < n) playing_ = false, gaps_++;
        }
        for (; i < n; i++) out[i * 2] = out[i * 2 + 1] = 0;
        r_.store(r, std::memory_order_release);
    }

    // For the report (read once both sides are quiet, or near enough).
    uint64_t written() const { return written_; }
    uint64_t dropped() const { return dropped_; }
    uint64_t gaps() const { return gaps_; }
    int peak() const { return peak_; }
    // (while it played: not the silence before it starts)
    double mean_rate() const { return played_ ? rates_ / double(played_) : 0.0; }

private:
    std::vector<int16_t> ring_ = std::vector<int16_t>(kSize * 2);
    std::atomic<uint32_t> w_{0}, r_{0};
    // the writer's
    uint64_t written_ = 0, dropped_ = 0;
    int peak_ = 0;
    // the reader's
    bool playing_ = false;
    float rate_ = 1.0f, at_ = 0.0f;  // at_: how far between sample r and the next
    uint64_t gaps_ = 0, played_ = 0;
    double rates_ = 0;
};

}  // namespace bench
