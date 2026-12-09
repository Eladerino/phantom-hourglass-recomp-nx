#include "pointer.hpp"

#include <algorithm>
#include <cmath>

#include "ntr/runtime.hpp"

namespace ntr {
namespace {
constexpr uint32_t kDpad = KeyUp | KeyDown | KeyLeft | KeyRight;
}  // namespace

Pointer::Touch Pointer::step(bool active, uint32_t held, uint32_t pressed, float stick_x, float stick_y, bool item,
                             int wide_extra) {
    Touch t;
    if (!active) {
        shown_ = false, used_ = false, dpad_frames_ = 0, back_frames_ = 0;
        return t;
    }
    shown_ = true;
    // (a press counts too: a quick tap is down and up within one frame)
    if (((held | pressed) & (kDpad | KeyA)) || (pressed & KeyB) || std::hypot(stick_x, stick_y) > 0.2f) used_ = true;
    // The D-pad: 1.5 pixels a frame, up to 4 when held a while; the stick: as far as it is pushed, up to 5.
    float dx = 0, dy = 0;
    const bool stick = std::hypot(stick_x, stick_y) > 0.2f;
    if ((held & kDpad) && !stick) {  // (a stick pushed may also read as the D-pad: it alone moves it then)
        const float speed = std::min(4.0f, 1.5f + float(dpad_frames_++) * 0.08f);
        if (held & KeyLeft) dx -= speed;
        if (held & KeyRight) dx += speed;
        if (held & KeyUp) dy -= speed;
        if (held & KeyDown) dy += speed;
    } else {
        dpad_frames_ = 0;
    }
    if (const float m = std::hypot(stick_x, stick_y); m > 0.2f) {
        const float speed = 5.0f * (m - 0.2f) / 0.8f;
        dx += stick_x / m * speed, dy += stick_y / m * speed;
    }
    const float margin = float(std::max(0, wide_extra));
    x_ = std::clamp(x_ + dx, -margin, 255.0f + margin), y_ = std::clamp(y_ + dy, 0.0f, 191.0f);
    if ((pressed & KeyB) && !item) back_frames_ = 4;
    if (held & KeyA) {
        t.on = true, t.is_ds = false, t.x = int(std::lround(x_)), t.y = int(std::lround(y_));
    } else if (back_frames_ > 0) {
        back_frames_--;
        t.on = true, t.is_ds = true, t.x = kBackX, t.y = kBackY;
    }
    return t;
}

}  // namespace ntr
