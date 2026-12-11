// The one-tap lid: closed for a number of emulated frames, then open again (ntr::pulse_lid_close). The frontend's
// thread starts a pulse, the emulation thread steps it once per frame.
#pragma once

#include <algorithm>
#include <atomic>

namespace ntr {

class LidPulse {
public:
    static constexpr int kMinFrames = 2;

    // Close the lid for `frames` frames from now (at least kMinFrames). A pulse already under way is only lengthened.
    void start(int frames) {
        const int want = std::max(frames, kMinFrames);
        int cur = left_.load(std::memory_order_relaxed);
        while (cur < want && !left_.compare_exchange_weak(cur, want, std::memory_order_relaxed)) {
        }
    }
    // One emulated frame: whether the pulse holds the lid closed during it.
    bool step() {
        int cur = left_.load(std::memory_order_relaxed);
        while (cur > 0 && !left_.compare_exchange_weak(cur, cur - 1, std::memory_order_relaxed)) {
        }
        return cur > 0;
    }
    int left() const { return left_.load(std::memory_order_relaxed); }

private:
    std::atomic<int> left_{0};
};

}  // namespace ntr
