#include "vehicle_input.hpp"

#include <algorithm>
#include <cmath>

namespace ntr {

const char* vehicle_mode_name(VehicleMode m) {
    switch (m) {
        case VehicleMode::None: return "none";
        case VehicleMode::Boat: return "boat";
        case VehicleMode::BoatSalvage: return "salvage";
        case VehicleMode::BoatCannon: return "cannon";
        case VehicleMode::Train: return "train";
        case VehicleMode::Map: return "map";
    }
    return "?";
}

void radial_dead_zone(float& x, float& y, float dead_zone) {
    const float m = std::hypot(x, y);
    if (m <= dead_zone || m <= 0.0f) {
        x = y = 0;
        return;
    }
    const float out = std::min(1.0f, (m - dead_zone) / std::max(1e-6f, 1.0f - dead_zone));
    x = x / m * out, y = y / m * out;
}

void VehicleInput::reset() {
    last_buttons_ = 0;
    lt_on_ = rt_on_ = false;
}

VehicleIntent VehicleInput::blend(const VehicleRaw& raw, float dt) {
    const VehicleTuning& t = tuning_;
    VehicleIntent in;

    uint32_t b = raw.buttons | raw.touch_buttons;
    if (raw.mouse_left) b |= kVbFire;
    const uint32_t down = b & ~last_buttons_;
    last_buttons_ = b;

    // Steering: the farther of the two sticks, then the digital directions if farther still.
    float sx = raw.lx, sy = raw.ly;
    radial_dead_zone(sx, sy, t.dead_zone);
    float tx = raw.touch_x, ty = raw.touch_y;
    radial_dead_zone(tx, ty, t.dead_zone);
    if (std::hypot(tx, ty) > std::hypot(sx, sy)) sx = tx, sy = ty;
    float dx = float((b & kVbSteerRight) != 0) - float((b & kVbSteerLeft) != 0);
    float dy = float((b & kVbSteerDown) != 0) - float((b & kVbSteerUp) != 0);
    if (dx != 0 && dy != 0) dx *= 0.70710678f, dy *= 0.70710678f;
    if (std::hypot(dx, dy) > std::hypot(sx, sy)) sx = dx, sy = dy;
    in.steer_x = std::clamp(sx, -1.0f, 1.0f);
    in.steer_y = std::clamp(sy, -1.0f, 1.0f);

    // Camera: every source summed.
    float rx = raw.rx, ry = raw.ry;
    radial_dead_zone(rx, ry, t.dead_zone);
    const float frames = std::max(0.0f, dt) * 60.0f;
    in.cam_dx = std::clamp(rx * t.stick_cam_speed * frames + raw.mouse_dx * t.mouse_cam_scale + raw.touch_cam_dx,
                           -t.cam_max, t.cam_max);
    in.cam_dy = std::clamp(ry * t.stick_cam_speed * frames + raw.mouse_dy * t.mouse_cam_scale + raw.touch_cam_dy,
                           -t.cam_max, t.cam_max);

    in.aim_valid = raw.aim_valid;
    if (raw.aim_valid) in.aim_x = raw.aim_x, in.aim_y = raw.aim_y;

    // Gear: the triggers with hysteresis, and the gear buttons, one step per press.
    const bool rt_was = rt_on_, lt_was = lt_on_;
    rt_on_ = rt_on_ ? raw.rt > t.trigger_off : raw.rt >= t.trigger_on;
    lt_on_ = lt_on_ ? raw.lt > t.trigger_off : raw.lt >= t.trigger_on;
    const bool up = (rt_on_ && !rt_was) || (down & kVbGearUp);
    const bool dn = (lt_on_ && !lt_was) || (down & kVbGearDown);
    in.gear_step = int(up) - int(dn);
    in.throttle = raw.throttle;

    const bool sl = down & kVbSwitchLeft, sr = down & kVbSwitchRight;
    in.switch_dir = int(sr) - int(sl);

    in.fire = b & kVbFire, in.whistle = b & kVbWhistle, in.jump = b & kVbJump, in.map = b & kVbMap;
    in.fire_pressed = down & kVbFire, in.whistle_pressed = down & kVbWhistle;
    in.jump_pressed = down & kVbJump, in.map_pressed = down & kVbMap;
    return in;
}

void edge_safe_touch(float ox, float oy, float sx, float sy, int& tx, int& ty) {
    constexpr float x0 = float(kSafeEdge), x1 = float(255 - kSafeEdge), y0 = float(kSafeTop), y1 = 191.0f;
    ox = std::clamp(ox, x0, x1), oy = std::clamp(oy, y0, y1);  // (the cannon itself kept inside: a start in the box)
    float t = 1.0f;  // how far along the cannon -> pointer line the touch goes
    const float dx = sx - ox, dy = sy - oy;
    if (sx < x0) t = std::min(t, (x0 - ox) / dx);
    if (sx > x1) t = std::min(t, (x1 - ox) / dx);
    if (sy < y0) t = std::min(t, (y0 - oy) / dy);
    if (sy > y1) t = std::min(t, (y1 - oy) / dy);
    t = std::max(t, 0.0f);
    tx = std::clamp(int(std::lround(ox + dx * t)), kSafeEdge, 255 - kSafeEdge);
    ty = std::clamp(int(std::lround(oy + dy * t)), kSafeTop, 191);
}

}  // namespace ntr
