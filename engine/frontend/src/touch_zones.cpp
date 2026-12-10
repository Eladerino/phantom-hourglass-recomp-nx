#include "touch_zones.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ntr {

bool VehicleLayout::add(const Zone& z) {
    if (count >= kMaxZones || z.rect.w <= 0 || z.rect.h <= 0) return false;
    zones[size_t(count++)] = z;
    return true;
}

int VehicleLayout::hit(float x, float y) const {
    for (int i = 0; i < count; i++)
        if (zones[size_t(i)].rect.contains(x, y)) return i;
    return -1;
}

int VehicleLayout::find(ZoneKind kind, uint32_t button) const {
    for (int i = 0; i < count; i++)
        if (zones[size_t(i)].kind == kind && (button == 0 || zones[size_t(i)].button == button)) return i;
    return -1;
}

namespace {

Zone area_zone(ZoneKind kind, const Rect& r) {
    Zone z;
    z.kind = kind;
    z.rect = r;
    return z;
}

Zone button_zone(const Rect& r, uint32_t bit, const char* label) {
    Zone z;
    z.kind = ZoneKind::Button;
    z.rect = r;
    z.button = bit;
    z.label = label;
    return z;
}

}  // namespace

VehicleLayout vehicle_layout(VehicleMode mode, float win_w, float win_h, const Rect& touch, const VehicleOverlay& o) {
    VehicleLayout l;
    l.opacity = std::clamp(o.opacity, 0.05f, 1.0f);
    l.touch = touch;
    if (mode == VehicleMode::None || win_w <= 0 || win_h <= 0) return l;
    // One unit: a tenth of the window's short side, times the player's size.
    const float u = std::min(win_w, win_h) * 0.1f * std::clamp(o.scale, 0.5f, 2.0f);
    const float m = 0.35f * u;  // the margin from the window's edge
    l.ds_px = touch.h > 0 ? touch.h / 192.0f : u / 10.0f;
    const bool have_view = touch.w > 0 && touch.h > 0;
    // The controls' middle: under the picture when there is room there (a phone held upright), else the window's.
    const float below = have_view ? win_h - (touch.y + touch.h) : 0.0f;
    const float block_h = 4.6f * u;  // (the rail; the buttons beside it reach 2.6 units under the middle)
    const float cy = below >= 5.4f * u + 2 * m ? touch.y + touch.h + below / 2 : win_h / 2;

    if (mode == VehicleMode::Map) {  // (the route is drawn with the stylus)
        if (have_view) l.add(area_zone(ZoneKind::DsPassthrough, touch));
        return l;
    }
    const ZoneKind view = o.classic_stylus ? ZoneKind::DsPassthrough : ZoneKind::Viewport;
    if (mode == VehicleMode::Train) {
        Zone rail;
        rail.kind = ZoneKind::ThrottleRail;
        const float rw = 1.3f * u;
        rail.rect = {o.throttle_left ? m : win_w - m - rw, cy - block_h / 2, rw, block_h};
        rail.notches = 4;
        rail.notch_labels = {"REV", "STOP", "SLOW", "FAST"};
        l.add(rail);
        const float bw = 2.6f * u, x0 = o.throttle_left ? win_w - m - bw : m;
        l.add(button_zone({x0, cy - 1.5f * u, bw, 1.3f * u}, kVbWhistle, "WHISTLE"));
        l.add(button_zone({x0, cy + 0.2f * u, 1.2f * u, 1.2f * u}, kVbSwitchLeft, "<"));
        l.add(button_zone({x0 + bw - 1.2f * u, cy + 0.2f * u, 1.2f * u, 1.2f * u}, kVbSwitchRight, ">"));
        // The stylus for the view, on and off: the rail map (not told apart from the train's screen yet) is drawn on.
        Zone pen = button_zone({x0, cy + 1.6f * u, bw, 1.0f * u}, kVbMap, "STYLUS");
        pen.toggle = true;
        l.add(pen);
        if (have_view) l.add(area_zone(view, touch));
        return l;
    }
    // The ship (ph_boat.hpp): it keeps to the drawn route, so no stick - GO and STOP on the throttle's side, JUMP and
    // the stylus toggle on the other; the view between them fires the cannon where it is tapped and looks around when
    // dragged. (The sea chart needs no toggle: with the lever gone the game is in Map mode, the stylus's.)
    const float bw = 2.2f * u, xt = o.throttle_left ? m : win_w - m - bw, xb = o.throttle_left ? win_w - m - bw : m;
    l.add(button_zone({xt, cy - 1.5f * u, bw, 1.3f * u}, kVbGearUp, "GO"));
    l.add(button_zone({xt, cy + 0.2f * u, bw, 1.3f * u}, kVbGearDown, "STOP"));
    l.add(button_zone({xb, cy - 1.5f * u, bw, 1.3f * u}, kVbJump, "JUMP"));
    Zone pen = button_zone({xb, cy + 0.2f * u, bw, 1.0f * u}, kVbMap, "STYLUS");
    pen.toggle = true;
    l.add(pen);
    if (have_view) l.add(area_zone(view, touch));
    return l;
}

// ---- TouchZones ----------------------------------------------------------------------------------------------------

TouchZones::Finger* TouchZones::find(uint64_t id) {
    for (Finger& f : fingers_)
        if (f.used && f.id == id) return &f;
    return nullptr;
}

int TouchZones::notch_at(const Finger& f, float y) const {
    const int n = std::max(1, f.z.notches);
    const float cell = f.z.rect.h / float(n);
    if (cell <= 0) return 0;
    return std::clamp(int(std::floor((f.z.rect.y + f.z.rect.h - y) / cell)), 0, n - 1);
}

void TouchZones::down(uint64_t id, float x, float y, uint64_t ms) {
    if (find(id)) up(id, x, y, ms);  // (a down for a finger thought down: the old touch ended unseen)
    const int zi = layout_.hit(x, y);
    if (zi < 0) return;
    Finger* f = nullptr;
    for (Finger& c : fingers_)
        if (!c.used) {
            f = &c;
            break;
        }
    if (!f) return;
    *f = {};
    f->used = true;
    f->id = id;
    f->zone = zi;
    f->z = layout_.zones[size_t(zi)];
    f->ds_px = std::max(0.01f, layout_.ds_px);
    f->x0 = f->x = x, f->y0 = f->y = y;
    f->t0 = ms;
    switch (f->z.kind) {
        case ZoneKind::ThrottleRail:
            f->notch = notch_at(*f, y);
            out_.throttle = f->notch;
            break;
        case ZoneKind::Button:
            if (f->z.toggle) latched_ ^= f->z.button;
            break;
        case ZoneKind::DsPassthrough: {
            bool other = false;
            for (const Finger& c : fingers_)
                if (&c != f && c.used && c.stylus) other = true;
            f->stylus = !other;  // (one stylus: a second finger there does nothing, so the stylus never jumps)
            break;
        }
        default: break;
    }
    update_held();
}

void TouchZones::move(uint64_t id, float x, float y, uint64_t ms) {
    Finger* f = find(id);
    if (!f) return;
    switch (f->z.kind) {
        case ZoneKind::ThrottleRail: {
            const int n = notch_at(*f, y);
            if (n != f->notch) f->notch = n, out_.throttle = n;
            break;
        }
        case ZoneKind::Viewport:
            if (!f->drag) {
                const float d = std::hypot(x - f->x0, y - f->y0) / f->ds_px;
                if (d >= tuning_.tap_ds || ms - f->t0 > tuning_.tap_ms) {
                    f->drag = true;  // (from where it went down: none of the motion is lost)
                    out_.cam_dx += (x - f->x0) / f->ds_px, out_.cam_dy += (y - f->y0) / f->ds_px;
                }
            } else {
                out_.cam_dx += (x - f->x) / f->ds_px, out_.cam_dy += (y - f->y) / f->ds_px;
            }
            break;
        default: break;
    }
    f->x = x, f->y = y;
    update_held();
}

void TouchZones::up(uint64_t id, float x, float y, uint64_t ms) {
    Finger* f = find(id);
    if (!f) return;
    move(id, x, y, ms);
    if (f->z.kind == ZoneKind::Viewport && !f->drag && ms - f->t0 <= tuning_.tap_ms) {
        out_.taps++;
        out_.tap_x = f->x0, out_.tap_y = f->y0;  // (where it went down: the point aimed at)
    }
    f->used = false;
    update_held();
}

void TouchZones::cancel(uint64_t id) {
    if (Finger* f = find(id)) f->used = false;
    update_held();
}

void TouchZones::clear() {
    for (Finger& f : fingers_) f.used = false;
    out_ = {};
    latched_ = 0;
}

void TouchZones::update_held() {
    out_.buttons = 0;
    out_.stick_x = out_.stick_y = 0;
    out_.stylus = false;
    uint64_t stick_t = 0;
    bool stick_found = false;
    for (const Finger& f : fingers_) {
        if (!f.used) continue;
        if (f.z.kind == ZoneKind::Button && !f.z.toggle) out_.buttons |= f.z.button;
        if (f.z.kind == ZoneKind::DsPassthrough && f.stylus) out_.stylus = true, out_.stylus_x = f.x, out_.stylus_y = f.y;
        if (f.z.kind == ZoneKind::LeftControl && (!stick_found || f.t0 >= stick_t)) {  // (the newest one steers)
            stick_found = true, stick_t = f.t0;
            const float r = std::max(1e-3f, tuning_.stick_ds * f.ds_px);
            float sx = (f.x - f.x0) / r, sy = (f.y - f.y0) / r;
            const float len = std::hypot(sx, sy);
            if (len > 1.0f) sx /= len, sy /= len;
            out_.stick_x = sx, out_.stick_y = sy;
        }
    }
}

TouchOutput TouchZones::take() {
    const TouchOutput o = out_;
    out_.cam_dx = out_.cam_dy = 0;
    out_.throttle = -1;
    out_.taps = 0;
    return o;
}

int TouchZones::fingers() const {
    int n = 0;
    for (const Finger& f : fingers_) n += f.used ? 1 : 0;
    return n;
}

uint32_t TouchZones::held_zones() const {
    uint32_t bits = 0;
    for (const Finger& f : fingers_)
        if (f.used && f.zone >= 0 && f.zone < 32) bits |= 1u << f.zone;
    return bits;
}

int TouchZones::rail_notch() const {
    for (const Finger& f : fingers_)
        if (f.used && f.z.kind == ZoneKind::ThrottleRail) return f.notch;
    return -1;
}

bool TouchZones::stick(float& cx, float& cy, float& x, float& y) const {
    const Finger* best = nullptr;
    for (const Finger& f : fingers_)
        if (f.used && f.z.kind == ZoneKind::LeftControl && (!best || f.t0 >= best->t0)) best = &f;
    if (!best) return false;
    cx = best->x0, cy = best->y0, x = best->x, y = best->y;
    return true;
}

// ---- VehicleTouchLink ----------------------------------------------------------------------------------------------

void VehicleTouchLink::publish(bool on, const TouchZones& z, const TouchOutput& out, int tap_ds_x, int tap_ds_y) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on) {
        stick_x_ = stick_y_ = cam_dx_ = cam_dy_ = 0;
        buttons_ = 0;
        throttle_ = -1;
        taps_ = 0;
        draw_ = {};
        on_ = false;
        return;
    }
    stick_x_ = out.stick_x, stick_y_ = out.stick_y;
    buttons_ = out.buttons;
    cam_dx_ += out.cam_dx, cam_dy_ += out.cam_dy;
    if (out.throttle >= 0) throttle_ = out.throttle;
    if (out.taps > 0) taps_ += out.taps, tap_x_ = tap_ds_x, tap_y_ = tap_ds_y;
    draw_.layout = z.layout();
    draw_.held_zones = z.held_zones();
    draw_.rail_notch = z.rail_notch();
    draw_.latched = z.latched();
    draw_.stick = z.stick(draw_.stick_cx, draw_.stick_cy, draw_.stick_x, draw_.stick_y);
    on_ = true;
}

bool VehicleTouchLink::take(VehicleRaw& raw) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_) return false;
    raw.touch_x = stick_x_, raw.touch_y = stick_y_;
    raw.touch_buttons |= buttons_;
    raw.touch_cam_dx += cam_dx_, raw.touch_cam_dy += cam_dy_;
    if (throttle_ >= 0) raw.throttle = throttle_;
    if (taps_ > 0) {
        raw.touch_buttons |= kVbFire;
        raw.aim_x = float(tap_x_), raw.aim_y = float(tap_y_), raw.aim_valid = true;
    }
    cam_dx_ = cam_dy_ = 0;
    throttle_ = -1;
    taps_ = 0;
    return true;
}

bool VehicleTouchLink::drawn(VehicleDraw& d) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_) return false;
    d = draw_;
    return true;
}

// ---- drawing -------------------------------------------------------------------------------------------------------

namespace {

uint32_t with_alpha(uint32_t rgb, float a) {
    return (uint32_t(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f) << 24) | (rgb & 0xFFFFFFu);
}

void label(const TextFn& text, const Rect& r, const std::string& s, float max_size, uint32_t argb) {
    if (s.empty()) return;
    const float size = std::max(1.0f, std::min(max_size, r.w * 0.85f / float(s.size())));
    text(r.x + (r.w - size * float(s.size())) / 2, r.y + (r.h - size) / 2, size, s, argb);
}

}  // namespace

void draw_vehicle_layout(const VehicleDraw& d, int rail_gear, const FillFn& fill, const TextFn& text) {
    const VehicleLayout& l = d.layout;
    const float a = l.opacity;
    constexpr uint32_t kBack = 0x182028, kHeld = 0x4878B8, kLit = 0x3C8C46, kInk = 0xFFFFFF;
    for (int i = 0; i < l.count; i++) {
        const Zone& z = l.zones[size_t(i)];
        const bool held = ((d.held_zones >> i) & 1u) || (z.toggle && (d.latched & z.button));
        const Rect& r = z.rect;
        if (z.kind == ZoneKind::Button) {
            fill(r, with_alpha(held ? kHeld : kBack, held ? std::min(1.0f, a + 0.2f) : a));
            label(text, r, z.label, r.h * 0.4f, with_alpha(kInk, std::min(1.0f, a + 0.3f)));
        } else if (z.kind == ZoneKind::ThrottleRail) {
            fill(r, with_alpha(kBack, a));
            const int n = std::max(1, z.notches);
            const float cell = r.h / float(n), line = std::max(1.0f, r.w * 0.03f);
            for (int k = 0; k < n; k++) {
                const Rect c{r.x, r.y + r.h - float(k + 1) * cell, r.w, cell};
                if (k == d.rail_notch) fill(c, with_alpha(kHeld, std::min(1.0f, a + 0.2f)));
                else if (k == rail_gear) fill(c, with_alpha(kLit, a));
                if (k > 0) fill({r.x, c.y + c.h - line / 2, r.w, line}, with_alpha(kInk, a * 0.5f));
                const char* s = k < int(z.notch_labels.size()) ? z.notch_labels[size_t(k)] : nullptr;
                if (s) label(text, c, s, cell * 0.35f, with_alpha(kInk, std::min(1.0f, a + 0.3f)));
            }
        }
    }
    if (d.stick) {  // the floating stick: a ring at its centre, a knob at the finger
        const float r = TouchTuning{}.stick_ds * l.ds_px, t = std::max(2.0f, r * 0.08f);
        const uint32_t ring = with_alpha(kInk, a * 0.6f);
        fill({d.stick_cx - r, d.stick_cy - r, 2 * r, t}, ring);
        fill({d.stick_cx - r, d.stick_cy + r - t, 2 * r, t}, ring);
        fill({d.stick_cx - r, d.stick_cy - r, t, 2 * r}, ring);
        fill({d.stick_cx + r - t, d.stick_cy - r, t, 2 * r}, ring);
        float kx = d.stick_x - d.stick_cx, ky = d.stick_y - d.stick_cy;
        const float len = std::hypot(kx, ky);
        if (len > r) kx = kx / len * r, ky = ky / len * r;
        const float k = r * 0.35f;
        fill({d.stick_cx + kx - k, d.stick_cy + ky - k, 2 * k, 2 * k}, with_alpha(kHeld, std::min(1.0f, a + 0.2f)));
    }
}

}  // namespace ntr
