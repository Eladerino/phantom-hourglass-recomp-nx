// A touch sequence: taps and drags on the touch screen played out one frame at a time, for controls the game only
// takes by stylus (the train's gear lever, the whistle cord; the ship's buttons). Queued by the game's frontend,
// stepped once per frame by the game thread (Host::on_frame), at the top of the touch chain: while a sequence runs it
// alone decides the touch, so a finger or the pointer cannot break a drag half way. Plain logic, no SDL
// (tests/test_touch_seq.cpp). Not thread-safe: queue and step it from the game thread.
#pragma once

#include <cstdint>
#include <deque>

namespace ntr {

// The touch screen for one frame: touched or not, where (DS pixels).
struct TouchPoint {
    bool on = false;
    int x = 0, y = 0;
    bool operator==(const TouchPoint&) const = default;
};

class TouchSeq {
public:
    // At most this many steps queued; a step past it is refused (false) and nothing of it is queued.
    static constexpr int kMaxSteps = 64;

    // The stylus held at (x, y) for `frames` frames (at least 1).
    bool press(int x, int y, int frames);
    // The stylus down at (x0, y0) and moved in a straight line to (x1, y1), reaching it on the last of `frames`
    // frames (at least 1; with 1 it is at (x1, y1)).
    bool drag(int x0, int y0, int x1, int y1, int frames);
    // The stylus up for `frames` frames (at least 1).
    bool wait(int frames);
    // The stylus up for one frame: between two presses, so the game sees two taps (a press right after a press is
    // one long touch that jumps).
    bool release() { return wait(1); }
    // press, then release: one tap the game sees as one.
    bool tap(int x, int y, int frames = 2) { return press(x, y, frames) && release(); }

    // One frame: the touch then (true: touched at x, y), and the sequence moves on. With nothing queued, false.
    bool step(int& x, int& y);
    // The touch chain's head: while a sequence runs, its touch (stepping it); else `chain`, what the rest of the
    // chain decided.
    TouchPoint resolve(TouchPoint chain);

    bool busy() const { return !steps_.empty(); }
    int frames_left() const;  // (the whole queue)
    void cancel() { steps_.clear(), at_ = 0; }

private:
    enum class Kind : uint8_t { Press, Drag, Wait };
    struct Step {
        Kind kind;
        int x0, y0, x1, y1, frames;
    };
    bool push(const Step& s);
    std::deque<Step> steps_;
    int at_ = 0;  // frames of the first step already played
};

}  // namespace ntr
