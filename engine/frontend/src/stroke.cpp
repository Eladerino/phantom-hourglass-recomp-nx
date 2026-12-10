#include "stroke.hpp"

#include <algorithm>
#include <cmath>

namespace ntr {

TouchPoint StrokeEmitter::pen() const { return {true, int(std::lround(px_)), int(std::lround(py_))}; }

void StrokeEmitter::lift() {
    state_ = State::Up;
    up_frames_ = 1;  // (this frame is the first one up)
    down_frames_ = 0, end_frames_ = 0;
    releasing_ = false, moved_ = false;
}

bool StrokeEmitter::tap(int x, int y, int frames) {
    if (canned_busy()) return false;
    tap_pending_ = true;
    tap_x_ = std::clamp(x, 0, 255), tap_y_ = std::clamp(y, 0, 191), tap_frames_ = std::max(1, frames);
    return true;
}

void StrokeEmitter::cancel() {
    seq_.cancel();
    tap_pending_ = false;
    if (state_ == State::Canned) {
        lift();
        up_frames_ = 0;  // (the next step is the first frame up)
        return;
    }
    if (state_ == State::Down) releasing_ = true, tx_ = px_, ty_ = py_;
}

void StrokeEmitter::reset() {
    const float step = max_step_;
    *this = StrokeEmitter();
    max_step_ = step;
}

TouchPoint StrokeEmitter::step(bool down, float x, float y) {
    x = std::clamp(x, 0.0f, 255.0f), y = std::clamp(y, 0.0f, 191.0f);
    switch (state_) {
        case State::Canned: {
            int cx = 0, cy = 0;
            if (seq_.step(cx, cy)) {
                px_ = tx_ = float(cx), py_ = ty_ = float(cy);
                return pen();
            }
            lift();
            return {};
        }
        case State::Up: {
            if (up_frames_ < kMinUp) {
                up_frames_++;
                return {};
            }
            if (tap_pending_) {
                tap_pending_ = false;
                seq_.press(tap_x_, tap_y_, tap_frames_);
                state_ = State::Canned;
                return step(false, x, y);  // (its first frame now)
            }
            if (!down) {
                up_frames_ = std::min(up_frames_ + 1, 1000);
                return {};
            }
            state_ = State::Down;
            px_ = tx_ = sx_ = x, py_ = ty_ = sy_ = y;
            down_frames_ = 1, end_frames_ = 1;
            releasing_ = false, moved_ = false;
            last_ = pen();
            return last_;
        }
        case State::Down: {
            if (tap_pending_) releasing_ = true;  // (a stroke under way ends first)
            if (!releasing_) {
                if (down) tx_ = x, ty_ = y;
                else releasing_ = true;
            }
            const bool at = px_ == tx_ && py_ == ty_;
            if (releasing_ && at && down_frames_ >= kMinDown && (!moved_ || end_frames_ >= kEndHold)) {
                lift();
                return {};
            }
            down_frames_++;
            if (down_frames_ > kMinDown) {  // (held still at first: the game sees the press before any move)
                const float dx = tx_ - px_, dy = ty_ - py_, d = std::hypot(dx, dy);
                if (d <= max_step_) px_ = tx_, py_ = ty_;
                else px_ += dx / d * max_step_, py_ += dy / d * max_step_;
            }
            const TouchPoint p = pen();
            end_frames_ = p == last_ ? end_frames_ + 1 : 1;  // (frames this very point has been shown)
            last_ = p;
            if (std::lround(px_) != std::lround(sx_) || std::lround(py_) != std::lround(sy_)) moved_ = true;
            return p;
        }
    }
    return {};
}

}  // namespace ntr
