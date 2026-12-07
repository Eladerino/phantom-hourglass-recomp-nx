#include "ph_actions.hpp"

#include <algorithm>
#include <cmath>

#include "ntr/runtime.hpp"

namespace ph::actions {
namespace {
constexpr uint32_t kDpad = ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight;
constexpr uint32_t kFace = ntr::KeyA | ntr::KeyB | ntr::KeyX | ntr::KeyY;
constexpr int kTap = 4;  // frames Select is held for the game when it is a tap
}  // namespace

void Layout::step(uint32_t& held, uint32_t& pressed, bool overworld, bool stick_moved) {
    const bool select = held & ntr::KeySelect;
    // (a face button held now: a D-pad Up press is a slash or a roll, not the map - read before the face
    // buttons are stripped below)
    const bool face_held = held & kFace;
    // (a Select pressed and already let go by this frame - a quick tap on the phone's screen - is a tap too)
    if ((select || (pressed & ntr::KeySelect)) && !select_down_) select_down_ = true, select_used_ = false;
    bool collection = false;
    if (select && (held & ntr::KeyStart)) select_used_ = true;  // (Select + Start: the program's menu)
    if (select && (held & kDpad)) {
        select_used_ = true;
        if (pressed & ntr::KeyUp) collection = true;  // Select + Up: the Collection
    }
    if (select && stick_moved) select_used_ = true;  // (Select + stick: moving with Select held uses it too)
    if (!select && select_down_) {
        select_down_ = false;
        if (!select_used_) collection = true;  // Select alone, let go
    }
    // The face buttons never reach the game (they are Link's moves); the D-pad does, but only in the overworld -
    // elsewhere (an item held, a screen open) it is the pointer's. Up with Select held is the Collection's,
    // not the game's.
    const uint32_t gone = kFace | ntr::KeySelect | (select ? ntr::KeyStart : 0u) | (overworld ? 0u : kDpad);
    held &= ~gone;
    pressed &= ~gone;
    if (select) {
        held &= ~ntr::KeyUp;
        pressed &= ~ntr::KeyUp;
    }
    if (collection) select_tap_ = kTap;
    if (select_tap_ > 0) {
        held |= ntr::KeySelect;
        if (select_tap_ == kTap) pressed |= ntr::KeySelect;
        select_tap_--;
    }
    // D-pad Up in the overworld: the map (the DS's B), a tap the game reads, like Select's. Not with Select held
    // (then Up is the Collection's), not while an item is held (then Up aims the pointer), and not with a
    // face button held (then it is a slash or a roll, not the map - B+Up is the long slash). While the tap runs,
    // Up itself is held back, so holding Up after the tap passes it as held-only and no second map opens.
    // Left passes through untouched: it is the DS's own Menu bind.
    if (overworld && !select && !face_held && (pressed & ntr::KeyUp)) map_tap_ = kTap;
    if (map_tap_ > 0) {
        held |= ntr::KeyB;
        if (map_tap_ == kTap) pressed |= ntr::KeyB;
        map_tap_--;
        held &= ~ntr::KeyUp;
        pressed &= ~ntr::KeyUp;
    }
}

void Layout::reset() { select_down_ = false, select_used_ = false, select_tap_ = 0, map_tap_ = 0; }

Pointer::Touch Pointer::step(bool active, uint32_t held, uint32_t pressed, float stick_x, float stick_y, bool item) {
    Touch t;
    if (!active) {
        shown_ = false, used_ = false, dpad_frames_ = 0, back_frames_ = 0;
        return t;
    }
    shown_ = true;
    // (a press counts too: a quick tap is down and up within one frame)
    if (((held | pressed) & (kDpad | ntr::KeyA)) || (pressed & ntr::KeyB) || std::hypot(stick_x, stick_y) > 0.2f) used_ = true;
    // The D-pad: 1.5 pixels a frame, up to 4 when held a while; the stick: as far as it is pushed, up to 5.
    float dx = 0, dy = 0;
    const bool stick = std::hypot(stick_x, stick_y) > 0.2f;
    if ((held & kDpad) && !stick) {  // (a stick pushed may also read as the D-pad: it alone moves it then)
        const float speed = std::min(4.0f, 1.5f + float(dpad_frames_++) * 0.08f);
        if (held & ntr::KeyLeft) dx -= speed;
        if (held & ntr::KeyRight) dx += speed;
        if (held & ntr::KeyUp) dy -= speed;
        if (held & ntr::KeyDown) dy += speed;
    } else {
        dpad_frames_ = 0;
    }
    if (const float m = std::hypot(stick_x, stick_y); m > 0.2f) {
        const float speed = 5.0f * (m - 0.2f) / 0.8f;
        dx += stick_x / m * speed, dy += stick_y / m * speed;
    }
    x_ = std::clamp(x_ + dx, 0.0f, 255.0f), y_ = std::clamp(y_ + dy, 0.0f, 191.0f);
    if ((pressed & ntr::KeyB) && !item) back_frames_ = 4;
    if (held & ntr::KeyA) {
        t.on = true, t.x = int(std::lround(x_)), t.y = int(std::lround(y_));
    } else if (back_frames_ > 0) {
        back_frames_--;
        t.on = true, t.x = kBackX, t.y = kBackY;
    }
    return t;
}

}  // namespace ph::actions
