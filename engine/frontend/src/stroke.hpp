// The item-aware aiming's pen (item_aim.hpp): what the player wants of the stylus each frame - down or up, and where -
// turned into the touch the DS sees, one sample per emulated frame, so a game that reads the touch screen every other
// frame (both games' logic runs at 30 Hz) never misses a press, a release or a stroke's end:
//
//   - a press lasts at least kMinDown frames before the pen first moves, a tap kTap frames (as the A tap's);
//   - a lift lasts at least kMinUp frames before the next press, so two strokes never merge into one jumping touch;
//   - the pen moves at most `max_step` pixels a frame: a stick or mouse faster than that is caught up along the
//     straight line over the next frames, never jumped;
//   - the last point of a stroke that moved is held kEndHold frames before the lift, so the game sees the exact end;
//   - a release is deferred, never dropped: let go mid catch-up, the pen finishes the line, holds, then lifts.
//
// Canned strokes (a tap, a self-lift under Link) go through its own TouchSeq (touch_seq.hpp), not the Host's, so the
// vehicle controls' sequences and the aiming never starve each other. Plain logic, no SDL (tests/test_stroke.cpp).
#pragma once

#include "touch_seq.hpp"

namespace ntr {

class StrokeEmitter {
public:
    static constexpr int kMinDown = 2, kTap = 4, kMinUp = 2, kEndHold = 2;
    static constexpr float kDefaultStep = 6.0f;  // pixels a frame: 12 a game tick at 30 Hz

    // One frame: the pen wanted down (`down`) at (x, y), DS pixels (kept on the screen, 0..255 x 0..191) -> the
    // touch this frame. A canned stroke queued (tap) plays first, once the pen is up.
    TouchPoint step(bool down, float x, float y);
    // A tap of `frames` frames at (x, y): played after the pen is lifted (a stroke under way ends first, as if let
    // go). False: one is already waiting or playing.
    bool tap(int x, int y, int frames = kTap);
    // Lift as soon as the rules allow, without finishing a catch-up (the stroke ends where the pen is); canned strokes
    // are dropped. reset(): everything forgotten at once (the aiming handed back to the pointer).
    void cancel();
    void reset();

    void set_max_step(float px) { max_step_ = px > 0.5f ? px : 0.5f; }
    float max_step() const { return max_step_; }

    bool pen_down() const { return state_ == State::Down; }
    bool releasing() const { return releasing_; }
    bool canned_busy() const { return seq_.busy() || tap_pending_; }
    bool idle() const { return state_ == State::Up && !canned_busy(); }
    float pen_x() const { return px_; }
    float pen_y() const { return py_; }
    // Where the pen goes (the last wanted point while down); differs from the pen while it catches up.
    float target_x() const { return tx_; }
    float target_y() const { return ty_; }
    float start_x() const { return sx_; }  // where the stroke under way went down
    float start_y() const { return sy_; }
    bool moved() const { return moved_; }  // the stroke under way has left where it went down

private:
    enum class State { Up, Down, Canned };
    TouchPoint pen() const;
    void lift();

    State state_ = State::Up;
    int up_frames_ = kMinUp;  // frames since the last lift (a first press needs no wait)
    int down_frames_ = 0;     // frames since the press
    int end_frames_ = 0;      // frames held at the end, releasing
    bool releasing_ = false;
    bool moved_ = false;
    float px_ = 128, py_ = 96, tx_ = 128, ty_ = 96, sx_ = 128, sy_ = 96;
    float max_step_ = kDefaultStep;
    TouchPoint last_;  // the touch shown last frame, while down
    TouchSeq seq_;
    bool tap_pending_ = false;
    int tap_x_ = 0, tap_y_ = 0, tap_frames_ = kTap;
};

}  // namespace ntr
