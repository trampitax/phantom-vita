// The DS's speed: 59.8261 refreshes a second, no faster. A refresh may come late (the one the game draws in takes twice a
// refresh's time) and those after it then come as soon as they can, until the time is made up; but what is lost beyond
// kMostBehind is lost: the game was slow, and does not rush afterwards.
#pragma once

#include <cstdint>

namespace play {

class Pacer {
public:
    static constexpr double kPeriodMs = 1000.0 / 59.8261;
    static constexpr double kMostBehind = 60.0;

    // At a refresh's end, the time now: how long to wait before the next (ms), 0 if it is due already.
    double next(double now) {
        if (due_ < 0) due_ = now;
        due_ += kPeriodMs;
        if (now - due_ > kMostBehind) {
            lost_ += now - due_ - kMostBehind;
            due_ = now - kMostBehind;
        }
        return due_ > now ? due_ - now : 0;
    }
    void restart() { due_ = -1; }        // after a stop (the console slept)
    double lost_ms() const { return lost_; }  // how much the game has fallen behind for good

private:
    double due_ = -1, lost_ = 0;
};

}  // namespace play
