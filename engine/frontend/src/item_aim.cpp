#include "item_aim.hpp"

#include <algorithm>
#include <cmath>

namespace ntr {

const char* aim_profile_name(AimProfile p) {
    switch (p) {
        case AimProfile::None: return "none";
        case AimProfile::Radial: return "radial";
        case AimProfile::Path: return "path";
        case AimProfile::Reticle: return "reticle";
        case AimProfile::Brush: return "brush";
    }
    return "?";
}

float aim_speed_px(int step) {
    static constexpr float kSpeeds[] = {2.0f, 3.0f, 4.0f, 5.5f, 7.0f};
    return kSpeeds[std::clamp(step, 0, 4)];
}

bool ItemAim::supports(AimProfile p) {
    switch (p) {
        case AimProfile::None:
        case AimProfile::Radial:
        case AimProfile::Path:
        case AimProfile::Reticle:
        case AimProfile::Brush: return false;
    }
    return false;
}

void ItemAim::reset() { *this = ItemAim(); }

ItemAim::In ItemAim::read(const AimCtx& ctx, const AimRaw& raw, const AimTuning& tune) {
    (void)ctx;
    In in;
    rt_on_ = raw.rt >= (rt_on_ ? tune.trigger_off : tune.trigger_on);
    lt_on_ = raw.lt >= (lt_on_ ? tune.trigger_off : tune.trigger_on);
    // The aim stick: the right one; with A as the use button and the right one idle, the left one (Link stands while
    // the pen is down anyway).
    const auto past = [&](float x, float y, float& ax, float& ay, float& am) {
        const float m = std::hypot(x, y);
        if (m <= tune.dead_zone) return false;
        ax = x / m, ay = y / m, am = std::min(1.0f, (m - tune.dead_zone) / (1.0f - tune.dead_zone));
        return true;
    };
    if (!past(raw.rx, raw.ry, in.ax, in.ay, in.am) && raw.a_held && !rt_on_) past(raw.lx, raw.ly, in.ax, in.ay, in.am);
    // The mouse is the aim once it moves over the touch screen or a button of it is down there; a stick pushed takes
    // the aim back.
    if (!raw.mouse_valid) {
        mouse_src_ = false;
    } else {
        if (std::hypot(raw.mouse_x - mouse_last_x_, raw.mouse_y - mouse_last_y_) > 0.5f || raw.mouse_left ||
            raw.mouse_right)
            mouse_src_ = true;
        mouse_last_x_ = raw.mouse_x, mouse_last_y_ = raw.mouse_y;
    }
    if (in.am > 0) mouse_src_ = false;
    in.mouse = mouse_src_, in.mx = raw.mouse_x, in.my = raw.mouse_y;
    in.use = rt_on_ || raw.a_held || (raw.mouse_valid && raw.mouse_left);
    in.quick = lt_on_ || (raw.mouse_valid && raw.mouse_right);
    in.use_pressed = in.use && !use_, in.use_released = !in.use && use_;
    in.quick_pressed = in.quick && !quick_;
    in.slow = lt_on_;
    in.cancel = raw.b_pressed;
    return in;
}

void ItemAim::trail_add(float x, float y) {
    if (trail_n_ > 0) {
        const int last = trail_n_ - 1;
        if (std::hypot(x - trail_x_[last], y - trail_y_[last]) < 5.0f) return;  // (a dot every 5 pixels or so)
    }
    if (trail_n_ == AimHud::kTrail) {  // (full: the oldest goes)
        std::copy(trail_x_ + 1, trail_x_ + AimHud::kTrail, trail_x_);
        std::copy(trail_y_ + 1, trail_y_ + AimHud::kTrail, trail_y_);
        trail_n_--;
    }
    trail_x_[trail_n_] = x, trail_y_[trail_n_] = y, trail_n_++;
}

AimOut ItemAim::step(const AimCtx& ctx, const AimRaw& raw, const AimTuning& tune) {
    AimOut out;
    if (ctx.profile != profile_) {
        reset();
        profile_ = ctx.profile;
    }
    pen_.set_max_step(ctx.max_step > 0 ? ctx.max_step : StrokeEmitter::kDefaultStep);
    const In in = read(ctx, raw, tune);
    switch (profile_) {
        case AimProfile::None: break;
        case AimProfile::Radial: radial(ctx, in, tune, out); break;
        case AimProfile::Path: path(ctx, in, tune, out); break;
        case AimProfile::Reticle: reticle(ctx, in, tune, out); break;
        case AimProfile::Brush: brush(ctx, in, tune, out); break;
    }
    use_ = in.use, quick_ = in.quick;
    out.suppress_move = !pen_.idle() && !ctx.move_while_down;
    return out;
}

// The profiles (M2-M5 of the plan): none yet, so supports() sends every item to the Classic pointer.
void ItemAim::radial(const AimCtx&, const In&, const AimTuning&, AimOut&) {}
void ItemAim::path(const AimCtx&, const In&, const AimTuning&, AimOut&) {}
void ItemAim::reticle(const AimCtx&, const In&, const AimTuning&, AimOut&) {}
void ItemAim::brush(const AimCtx&, const In&, const AimTuning&, AimOut&) {}

}  // namespace ntr
