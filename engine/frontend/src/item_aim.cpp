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
        case AimProfile::Radial:
        case AimProfile::Path:
        case AimProfile::Reticle:
        case AimProfile::Brush: return true;
        case AimProfile::None: return false;
    }
    return false;
}

void ItemHold::step(bool toggle, bool link_free, uint32_t item_keys, uint32_t& held, uint32_t& pressed) {
    not_free_ = link_free ? 0 : std::min(not_free_ + 1, 1000);
    if (!toggle || not_free_ > kLetGo) {
        key_ = 0;
        return;
    }
    const bool was = key_ != 0;
    if (const uint32_t p = pressed & item_keys) {
        if (key_ & p) key_ = 0;                     // pressed again: put away (as it is let go)
        else if (link_free) key_ = p & (~p + 1u);   // (one of them, if both)
    }
    held |= key_;
    if (was) pressed &= ~item_keys;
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

namespace {
float clamp_x(float x) { return std::clamp(x, 0.0f, 255.0f); }
float clamp_y(float y) { return std::clamp(y, 0.0f, 191.0f); }
}  // namespace

// Radial (the Bow, the Whirlwind; Bombs with `throws`): the aim turns around the origin - the stick's way (kept for
// the rest of a hold once turned, so a stick springing back as the trigger is let go does not swing the shot), the
// mouse's from the origin, else the way Link faces. RT held: the pen down there, following the aim; let go: it lifts
// (the shot). The Whirlwind keeps the pen down and blows blow_frames first. Bombs: RT taps where the aim is, as far as
// the stick is pushed (the mouse: where it is, up to the reach); LT drops one at Link's feet.
void ItemAim::radial(const AimCtx& c, const In& in, const AimTuning& t, AimOut& out) {
    const float ox = c.throws ? c.anchor_x : c.origin_x, oy = c.throws ? c.anchor_y : c.origin_y;
    float mouse_d = 0;
    if (in.mouse) {
        const float dx = in.mx - ox, dy = in.my - oy;
        mouse_d = std::hypot(dx, dy);
        if (mouse_d > 2.0f) dir_x_ = dx / mouse_d, dir_y_ = dy / mouse_d, dir_kept_ = true;
    } else if (in.am > 0) {
        dir_x_ = in.ax, dir_y_ = in.ay, dir_kept_ = true;
    } else if (!dir_kept_) {
        dir_x_ = c.facing_x, dir_y_ = c.facing_y;
    }
    float dist = c.radius_px;
    if (c.throws) {
        if (in.mouse) dist = std::clamp(mouse_d, 0.0f, c.range_px);
        else if (in.am > 0) dist = c.radius_px + (c.range_px - c.radius_px) * in.am;
    }
    const float ax = clamp_x(ox + dir_x_ * dist), ay = clamp_y(oy + dir_y_ * dist);

    if (in.cancel && (in.use || !pen_.idle())) {  // B: the pen up where it is, the blow stopped
        pen_.cancel();
        blow_left_ = 0, hold_cancelled_ = in.use;
    }
    if (!in.use) hold_cancelled_ = false;
    bool want = false;
    if (c.throws) {
        if (in.use_pressed && !hold_cancelled_) pen_.tap(int(std::lround(ax)), int(std::lround(ay)));
        if (in.quick_pressed)  // (a drop: just under Link, where he stands)
            pen_.tap(int(std::lround(c.anchor_x)), int(std::lround(clamp_y(c.anchor_y + 4.0f))));
    } else {
        if (c.needs_mic && in.use_released && pen_.pen_down() && !hold_cancelled_) blow_left_ = t.blow_frames;
        want = (in.use && !hold_cancelled_) || blow_left_ > 0;
    }
    out.touch = pen_.step(want, ax, ay);
    out.blow = blow_left_ > 0 && out.touch.on;
    if (blow_left_ > 0) blow_left_--;
    if (!in.use && pen_.idle() && blow_left_ == 0) dir_kept_ = in.mouse;  // (the next hold starts from the facing)

    AimHud& h = out.hud;
    h.shown = true;
    h.down = out.touch.on;
    h.x = h.down ? float(out.touch.x) : ax, h.y = h.down ? float(out.touch.y) : ay;
    h.line = true, h.line_x = c.anchor_x, h.line_y = c.anchor_y;
    if (h.down && std::hypot(pen_.pen_x() - ax, pen_.pen_y() - ay) > 1.5f) h.lag = true, h.lag_x = ax, h.lag_y = ay;
    if (c.throws) h.ring = true, h.ring_x = c.anchor_x, h.ring_y = c.anchor_y, h.ring_r = c.range_px;
}

// The nearest of the context's targets within `radius` of (x, y); false: none.
static bool nearest_target(const AimCtx& c, float x, float y, float radius, float& tx, float& ty) {
    float best = radius;
    bool found = false;
    for (int i = 0; i < c.target_count && i < AimCtx::kMaxTargets; i++) {
        const float d = std::hypot(c.target_x[i] - x, c.target_y[i] - y);
        if (d <= best) best = d, tx = c.target_x[i], ty = c.target_y[i], found = true;
    }
    return found;
}

// Path (the Boomerang, Bombchus): RT pressed puts the pen down on Link; held, the right stick draws at the aim speed
// (as far as it is pushed; LT held, or near a target, slower - and a target near pulls the pen in), or the pen chases
// the mouse; let go: the pen finishes, holds the end and lifts (thrown). B: the pen walks back to Link and lifts.
void ItemAim::path(const AimCtx& c, const In& in, const AimTuning& t, AimOut& out) {
    bool want = false;
    if (drawing_) {
        if (in.cancel) walking_back_ = true;
        if (walking_back_) {  // (one frame wanting the start, then let go: the pen gets there first)
            want_x_ = pen_.start_x(), want_y_ = pen_.start_y();
            want = true, drawing_ = false;
        } else if (!in.use) {
            drawing_ = false;
        } else {
            float vx = 0, vy = 0;
            if (in.mouse) {
                want_x_ = in.mx, want_y_ = in.my;
            } else if (in.am > 0) {
                const float speed = t.trace_speed * in.am * (in.slow ? t.slow_factor : 1.0f);
                vx = in.ax * speed, vy = in.ay * speed;
            }
            // A target near: slower, and drawn in - sideways only while the stick draws on (the path is lined up
            // through its middle but goes on past it, never held there), straight in while the stick rests.
            float sx = 0, sy = 0;
            if (!in.mouse && nearest_target(c, want_x_, want_y_, t.snap_radius, sx, sy)) {
                const float ox = sx - want_x_, oy = sy - want_y_, v = std::hypot(vx, vy);
                if (v > 0.01f) {
                    const float ux = vx / v, uy = vy / v, along = ox * ux + oy * uy;
                    want_x_ += (ox - along * ux) * 0.25f, want_y_ += (oy - along * uy) * 0.25f;
                    vx *= t.slow_factor, vy *= t.slow_factor;
                } else {
                    want_x_ += ox * 0.25f, want_y_ += oy * 0.25f;
                }
            }
            want_x_ = clamp_x(want_x_ + vx), want_y_ = clamp_y(want_y_ + vy);
            want = true;
        }
    } else if (in.use_pressed) {
        drawing_ = true, walking_back_ = false;
        want_x_ = clamp_x(c.anchor_x), want_y_ = clamp_y(c.anchor_y);
        want = true;
        trail_n_ = 0;
    }
    out.touch = pen_.step(want, want_x_, want_y_);
    if (out.touch.on) trail_add(float(out.touch.x), float(out.touch.y));
    else if (pen_.idle() && !drawing_) trail_n_ = 0;

    AimHud& h = out.hud;
    h.shown = true;
    h.down = out.touch.on;
    if (h.down) h.x = float(out.touch.x), h.y = float(out.touch.y);
    else if (drawing_) h.x = want_x_, h.y = want_y_;
    else h.x = clamp_x(c.anchor_x), h.y = clamp_y(c.anchor_y);  // (where the pen goes down)
    if (h.down && std::hypot(pen_.pen_x() - want_x_, pen_.pen_y() - want_y_) > 1.5f)
        h.lag = true, h.lag_x = want_x_, h.lag_y = want_y_;
    h.trail = trail_n_;
    std::copy(trail_x_, trail_x_ + trail_n_, h.trail_x);
    std::copy(trail_y_, trail_y_ + trail_n_, h.trail_y);
}
// The reticle: placed in front of Link when the item comes out; while the pen is up it is kept from Link (it follows
// him), within the item's reach and the screen; while it is down (`fixed`) it is a point on the screen. The stick
// moves it at the aim speed; the mouse puts it where it is.
void ItemAim::move_reticle(const AimCtx& c, const In& in, const AimTuning& t, bool fixed) {
    if (!ret_set_) {
        const float d = std::min(24.0f, c.range_px);
        ret_dx_ = c.facing_x * d, ret_dy_ = c.facing_y * d, ret_set_ = true;
    }
    if (fixed) {
        const float bx = want_x_, by = want_y_;
        if (in.mouse) want_x_ = in.mx, want_y_ = in.my;
        else if (in.am > 0) want_x_ += in.ax * t.reticle_speed * in.am, want_y_ += in.ay * t.reticle_speed * in.am;
        want_x_ = clamp_x(want_x_), want_y_ = clamp_y(want_y_);
        if (std::hypot(want_x_ - bx, want_y_ - by) > 0.25f) held_moved_ = true;
        return;
    }
    if (in.mouse) ret_dx_ = in.mx - c.anchor_x, ret_dy_ = in.my - c.anchor_y;
    else if (in.am > 0) ret_dx_ += in.ax * t.reticle_speed * in.am, ret_dy_ += in.ay * t.reticle_speed * in.am;
    if (!in.mouse) {  // (the mouse goes anywhere on the screen; the stick within the reach)
        const float d = std::hypot(ret_dx_, ret_dy_);
        if (d > c.range_px && d > 0) ret_dx_ *= c.range_px / d, ret_dy_ *= c.range_px / d;
    }
    want_x_ = clamp_x(c.anchor_x + ret_dx_), want_y_ = clamp_y(c.anchor_y + ret_dy_);
}

// Reticle (the Grappling Hook, the Hammer, the Shovel, the Whip): RT tapped is a 4-frame tap at the reticle (a peg,
// a switch, a dig, a crack of the whip). RT held: the pen down there; moved while held, it drags from there to where
// the reticle goes, and lifts there when let go - a tightrope from one peg to the next, the first one marked. The
// Hammer (`hold_charges`): held, the pen stays put whatever the stick does (a charge, never a drag). LT: the reticle
// to the nearest target if the game gives any, else a tap just in front of Link. B: the pen back to where it went
// down, and up.
void ItemAim::reticle(const AimCtx& c, const In& in, const AimTuning& t, AimOut& out) {
    bool want = false;
    if (drawing_) {
        held_frames_++;
        if (in.cancel) walking_back_ = true;
        if (walking_back_) {
            want_x_ = pen_.start_x(), want_y_ = pen_.start_y();
            want = true, drawing_ = false, tap_left_ = 0;
        } else if (!in.use) {
            drawing_ = false;
            if (!held_moved_) tap_left_ = std::max(0, StrokeEmitter::kTap - held_frames_);  // (a quick press: a tap)
            want = tap_left_ > 0;
        } else {
            if (!c.hold_charges) move_reticle(c, in, t, true);
            want = true;
        }
    } else if (tap_left_ > 0) {
        tap_left_--;
        want = tap_left_ > 0;
    } else {
        if (pen_.idle()) {
            if (held_moved_) {  // (a drag over: the reticle stays where it ended, from Link)
                ret_dx_ = want_x_ - c.anchor_x, ret_dy_ = want_y_ - c.anchor_y;
                held_moved_ = false;
            }
            move_reticle(c, in, t, false);
        }
        if (in.use_pressed) {
            drawing_ = true, walking_back_ = false, held_moved_ = false, held_frames_ = 0;
            want = true;
        } else if (in.quick_pressed) {
            float sx = 0, sy = 0;
            if (nearest_target(c, want_x_, want_y_, 1e9f, sx, sy))
                ret_dx_ = sx - c.anchor_x, ret_dy_ = sy - c.anchor_y, want_x_ = sx, want_y_ = sy;
            else
                pen_.tap(int(std::lround(clamp_x(c.anchor_x + c.facing_x * 16.0f))),
                         int(std::lround(clamp_y(c.anchor_y + c.facing_y * 16.0f))));
        }
    }
    out.touch = pen_.step(want, want_x_, want_y_);

    AimHud& h = out.hud;
    h.shown = true;
    h.down = out.touch.on;
    h.x = h.down ? float(out.touch.x) : want_x_, h.y = h.down ? float(out.touch.y) : want_y_;
    if (h.down && pen_.moved()) h.mark = true, h.mark_x = pen_.start_x(), h.mark_y = pen_.start_y();
    if (h.down && std::hypot(pen_.pen_x() - want_x_, pen_.pen_y() - want_y_) > 1.5f)
        h.lag = true, h.lag_x = want_x_, h.lag_y = want_y_;
    if (!h.down) {
        h.line = true, h.line_x = c.anchor_x, h.line_y = c.anchor_y;
        h.ring = true, h.ring_x = c.anchor_x, h.ring_y = c.anchor_y, h.ring_r = c.range_px;
    }
}
// Brush (the Sand Wand): the reticle as Reticle's; RT held paints - the pen down at the reticle, the right stick (or
// the mouse) drawing on, screen fixed - and let go it lifts where it got to. Link walks meanwhile only if the item lets
// him (`move_while_down`). LT: Self-Lift, a tap just under Link's feet. B: the pen up where it is.
void ItemAim::brush(const AimCtx& c, const In& in, const AimTuning& t, AimOut& out) {
    bool want = false;
    if (drawing_) {
        if (in.cancel) pen_.cancel(), drawing_ = false;
        else if (!in.use) drawing_ = false;
        else move_reticle(c, in, t, true), want = true;
    } else {
        if (pen_.idle()) {
            if (held_moved_) {  // (the reticle stays where the painting ended)
                ret_dx_ = want_x_ - c.anchor_x, ret_dy_ = want_y_ - c.anchor_y;
                held_moved_ = false;
            }
            move_reticle(c, in, t, false);
        }
        if (in.use_pressed) {
            drawing_ = true, held_moved_ = false;
            want = true;
            trail_n_ = 0;
        } else if (in.quick_pressed) {
            pen_.tap(int(std::lround(clamp_x(c.anchor_x))), int(std::lround(clamp_y(c.anchor_y + 6.0f))));
        }
    }
    out.touch = pen_.step(want, want_x_, want_y_);
    if (out.touch.on && drawing_) trail_add(float(out.touch.x), float(out.touch.y));
    else if (pen_.idle() && !drawing_) trail_n_ = 0;

    AimHud& h = out.hud;
    h.shown = true;
    h.down = out.touch.on;
    h.x = h.down ? float(out.touch.x) : want_x_, h.y = h.down ? float(out.touch.y) : want_y_;
    if (h.down && std::hypot(pen_.pen_x() - want_x_, pen_.pen_y() - want_y_) > 1.5f)
        h.lag = true, h.lag_x = want_x_, h.lag_y = want_y_;
    if (!h.down) h.ring = true, h.ring_x = c.anchor_x, h.ring_y = c.anchor_y, h.ring_r = c.range_px;
    h.trail = trail_n_;
    std::copy(trail_x_, trail_x_ + trail_n_, h.trail_x);
    std::copy(trail_y_, trail_y_ + trail_n_, h.trail_y);
}

}  // namespace ntr
