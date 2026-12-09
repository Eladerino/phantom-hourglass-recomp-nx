#include "st_train.hpp"

#include <algorithm>
#include <cmath>

namespace st::train {

Addresses addresses_for(const std::string& game_code, int revision) {
    (void)revision;
    // USA: 0x0213F558 (in the train overlay's data) points to the train's object, its controller at +0x80 (also
    // pointed to from DTCM, 0x027E04D8); on foot the overlay's place holds other code, which the checks in read()
    // turn away. Europe: not measured yet (no ROM to hand), so nothing is read there and the controls keep their own
    // count.
    if (game_code == "BKIE") return {0x0213F558, 0x80};
    return {};
}

namespace {
Addresses g_release;
}  // namespace

void set_release(const std::string& game_code, int revision) { g_release = addresses_for(game_code, revision); }
const Addresses& release_addresses() { return g_release; }

Readback read(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek) {
    Readback r;
    if (!a.train_ptr || !peek) return r;
    const uint32_t t = peek(a.train_ptr);
    if (t - 0x02000000u >= 0x400000u || (t & 3)) return r;
    const uint32_t c = t + a.ctrl_offset;
    if (peek(c + 0x0C) != c + 0x10) return r;  // (the controller's own signature: its constructor sets it)
    const uint32_t gear = peek(c + 0x1FC);
    if (gear > kFast) return r;
    r.valid = true;
    r.gear = int(gear);
    r.switch_shown = (peek(c + 0x354) & 0xFF) == 1;  // (the handle up: a fork ahead)
    r.whistling = peek(c + 0x33C) == 4;
    return r;
}

void Train::reset() {
    gear_ = target_ = kStop;
    want_ = false, attempts_ = 0;
    stop_frames_ = kDetentFrames;
    cue_frames_ = 0;
    queued_ = 0;
    whistle_ = looking_ = readback_ = false;
}

void Train::start(ntr::TouchSeq& seq) {
    if (looking_) seq.release();  // (a drag must start as a new touch, not slide on from the view's)
    looking_ = false;
}

void Train::step(const ntr::VehicleIntent& in, const Readback& rb, ntr::TouchSeq& seq, ntr::TouchPoint& look) {
    look = {};
    readback_ = rb.valid;
    if (rb.valid) gear_ = rb.gear;
    const bool idle = !seq.busy();

    // The gear: one step a press, from the gear asked for so far (two quick presses are two steps).
    const int base = want_ ? target_ : gear_;
    if (base == kStop) stop_frames_ = std::min(stop_frames_ + 1, kDetentFrames);
    else stop_frames_ = 0, cue_frames_ = 0;
    if (cue_frames_ > 0) cue_frames_--;
    int next = base;
    if (in.throttle >= kReverse && in.throttle <= kFast) next = in.throttle;
    else if (in.gear_step > 0) next = std::min(base + 1, int(kFast));
    else if (in.gear_step < 0) {
        if (base > kStop) next = base - 1;
        else if (base == kStop && (!options_.reverse_detent || stop_frames_ >= kDetentFrames)) next = kReverse;
    }
    if (next != base) {
        target_ = next, want_ = true, attempts_ = 0;
        if (next == kStop && in.gear_step < 0) stop_frames_ = 0, cue_frames_ = kDetentCueFrames;
        if (next == kReverse) cue_frames_ = 0;
    }
    if (want_ && idle) {
        if (gear_ == target_) {
            want_ = false;
        } else if (rb.valid && attempts_ >= 2) {
            want_ = false, target_ = gear_;  // (the lever did not move: leave it to the player)
        } else {
            start(seq);
            seq.drag(kLeverX, kNotchY[gear_], kLeverX, kNotchDragY[target_], kDragFrames);
            seq.press(kLeverX, kNotchDragY[target_], kHoldFrames);
            attempts_++;
            if (!rb.valid) gear_ = target_, want_ = false;  // (nothing to read back: taken as made)
        }
    }

    // The rail switch: asked for any time, slid when its handle is up (read back), else at once. The drag starts on
    // the far side, so it moves the handle wherever it is (already that way: it does nothing).
    if (in.switch_dir) queued_ = (in.switch_dir == queued_) ? 0 : in.switch_dir;  // (the same way again: cancelled)
    const bool slide_now = !options_.queued_switches || !rb.valid || rb.switch_shown;
    if (queued_ && slide_now && !seq.busy()) {
        start(seq);
        if (queued_ > 0) seq.drag(kSwitchLeftX, kSwitchY, kSwitchRightX, kSwitchY, kDragFrames);
        else seq.drag(kSwitchRightX, kSwitchY, kSwitchLeftX, kSwitchY, kDragFrames);
        seq.press(queued_ > 0 ? kSwitchRightX : kSwitchLeftX, kSwitchY, kHoldFrames);
        queued_ = 0;
    }

    // A tap on the view (the touch zones, touch_zones.hpp): tapped there for the game - the cannon fires at it, the
    // game's own buttons take it. After what is queued, lifted first (a gesture is never broken, and two touches in a
    // row are two); a cord held down is let go for it and pulled again after while the whistle is still held.
    if (in.fire_pressed && in.aim_valid) {
        if (seq.busy()) seq.release();
        else start(seq);
        seq.tap(int(in.aim_x), int(in.aim_y));
        whistle_ = false;
    }

    // The whistle: the cord pulled while the button is held (at least a short toot); held through a gear's drag or a
    // tap, it is pulled when they end.
    if (!in.whistle) whistle_ = false;
    if (in.whistle && !whistle_ && !seq.busy()) {
        start(seq);
        seq.drag(kCordX, kCordTopY, kCordX, kCordPulledY, kDragFrames);
        seq.press(kCordX, kCordPulledY, 2 * kHoldFrames);
        whistle_ = true;
    } else if (whistle_ && seq.frames_left() <= 2) {
        seq.press(kCordX, kCordPulledY, 4);  // (held on: the sequence is the cord's alone meanwhile)
    }

    // The view: a touch held at the screen's edge the stick (or the mouse) points to, the stronger way.
    if (!seq.busy()) {
        const float dx = in.cam_dx, dy = in.cam_dy;
        if (std::max(std::fabs(dx), std::fabs(dy)) > 0.5f) {
            const int* p = std::fabs(dx) >= std::fabs(dy) ? (dx < 0 ? kLookLeft : kLookRight)
                                                           : (dy < 0 ? kLookUp : kLookDown);
            look = {true, p[0], p[1]};
        }
    }
    looking_ = look.on;
}

ntr::VehicleHud Train::hud() const {
    ntr::VehicleHud h;
    const int g = want_ ? target_ : gear_;
    h.gear = g - 1;  // (-1 reverse, 0 stop, 1 slow, 2 fast)
    // (shown a while after a step down stopped there, not all the time the train stands)
    h.reverse_armed = options_.reverse_detent && g == kStop && stop_frames_ >= kDetentFrames && cue_frames_ > 0;
    h.queued_switch = queued_;
    return h;
}

}  // namespace st::train
