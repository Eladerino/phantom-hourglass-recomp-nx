#include "touch_seq.hpp"

namespace ntr {

bool TouchSeq::push(const Step& s) {
    if (s.frames < 1 || int(steps_.size()) >= kMaxSteps) return false;
    steps_.push_back(s);
    return true;
}

bool TouchSeq::press(int x, int y, int frames) { return push({Kind::Press, x, y, x, y, frames}); }

bool TouchSeq::drag(int x0, int y0, int x1, int y1, int frames) { return push({Kind::Drag, x0, y0, x1, y1, frames}); }

bool TouchSeq::wait(int frames) { return push({Kind::Wait, 0, 0, 0, 0, frames}); }

int TouchSeq::frames_left() const {
    int n = -at_;
    for (const Step& s : steps_) n += s.frames;
    return steps_.empty() ? 0 : n;
}

bool TouchSeq::step(int& x, int& y) {
    if (steps_.empty()) return false;
    const Step& s = steps_.front();
    bool on = true;
    switch (s.kind) {
        case Kind::Press: x = s.x0, y = s.y0; break;
        case Kind::Drag:
            if (s.frames <= 1) {
                x = s.x1, y = s.y1;
            } else {
                // (rounded to the nearest pixel; the last frame exactly at the end)
                const int d = s.frames - 1;
                const auto lerp = [&](int a, int b) {
                    const int num = (b - a) * at_;
                    return a + (num >= 0 ? (num + d / 2) / d : -((-num + d / 2) / d));
                };
                x = lerp(s.x0, s.x1), y = lerp(s.y0, s.y1);
            }
            break;
        case Kind::Wait: on = false; break;
    }
    if (++at_ >= s.frames) steps_.pop_front(), at_ = 0;
    return on;
}

TouchPoint TouchSeq::resolve(TouchPoint chain) {
    if (!busy()) return chain;
    TouchPoint p;
    p.on = step(p.x, p.y);
    if (!p.on) p.x = p.y = 0;
    return p;
}

}  // namespace ntr
