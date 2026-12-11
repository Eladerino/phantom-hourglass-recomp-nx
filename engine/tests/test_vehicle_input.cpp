// VehicleInput (frontend/src/vehicle_input.hpp): every input source blended into one vehicle intent per frame.
#include <cmath>
#include <cstdio>
#include <string_view>

#include "vehicle_input.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

using namespace ntr;

bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }
constexpr float kDt = 1.0f / 60.0f;

void test_dead_zone() {
    float x = 0.15f, y = 0.1f;  // |v| 0.18 < 0.2
    radial_dead_zone(x, y, 0.2f);
    CHECK(x == 0 && y == 0);
    x = 0.6f, y = 0;
    radial_dead_zone(x, y, 0.2f);
    CHECK(near(x, 0.5f) && y == 0);  // (0.6 - 0.2) / 0.8
    x = 1, y = 1;  // a square gate's corner: clamped to 1
    radial_dead_zone(x, y, 0.2f);
    CHECK(near(std::hypot(x, y), 1.0f) && near(x, y));
    // radial, not per axis: a push along a diagonal just past the zone keeps its direction
    x = 0.15f, y = 0.15f;  // |v| 0.212
    radial_dead_zone(x, y, 0.2f);
    CHECK(x > 0 && near(x, y));
}

void test_steer_takes_larger_source() {
    VehicleInput v;
    VehicleRaw r;
    r.lx = 0.5f;           // -> 0.375 after the dead zone
    r.touch_x = -0.9f;     // -> -0.875: farther, wins
    VehicleIntent in = v.blend(r, kDt);
    CHECK(near(in.steer_x, -0.875f) && in.steer_y == 0);
    r.touch_x = 0;
    in = v.blend(r, kDt);
    CHECK(near(in.steer_x, 0.375f));
    r.buttons = kVbSteerLeft;  // digital: full, farther than the stick
    in = v.blend(r, kDt);
    CHECK(near(in.steer_x, -1.0f));
    r.lx = 0, r.buttons = kVbSteerRight | kVbSteerUp;  // diagonal: unit length
    in = v.blend(r, kDt);
    CHECK(near(std::hypot(in.steer_x, in.steer_y), 1.0f) && in.steer_x > 0 && in.steer_y < 0);
    r.buttons = 0, r.lx = 0.1f, r.ly = 0.1f;  // in the dead zone
    in = v.blend(r, kDt);
    CHECK(in.steer_x == 0 && in.steer_y == 0);
}

void test_buttons_or_and_edges() {
    VehicleInput v;
    VehicleRaw r;
    r.buttons = kVbWhistle;
    VehicleIntent in = v.blend(r, kDt);
    CHECK(in.whistle && in.whistle_pressed && !in.fire);
    in = v.blend(r, kDt);
    CHECK(in.whistle && !in.whistle_pressed);  // held, no new edge
    r.touch_buttons = kVbWhistle | kVbJump;     // the same button from a second source: still no new edge
    in = v.blend(r, kDt);
    CHECK(in.whistle && !in.whistle_pressed && in.jump && in.jump_pressed);
    r = {};
    r.mouse_left = true;  // the mouse's left button fires
    in = v.blend(r, kDt);
    CHECK(in.fire && in.fire_pressed);
    r.mouse_left = false, r.touch_buttons = kVbMap;
    in = v.blend(r, kDt);
    CHECK(!in.fire && in.map && in.map_pressed);
}

void test_gear_triggers_hysteresis() {
    VehicleInput v;
    VehicleRaw r;
    int steps = 0;
    // RT pulled in, chattering around the threshold, then let go and pulled again: two steps up.
    for (float t : {0.0f, 0.4f, 0.55f, 0.45f, 0.52f, 0.35f, 0.6f, 0.2f, 0.0f, 0.9f, 1.0f}) {
        r.rt = t;
        steps += v.blend(r, kDt).gear_step;
    }
    CHECK(steps == 2);
    // LT: down
    r.rt = 0;
    v.blend(r, kDt);
    r.lt = 1;
    CHECK(v.blend(r, kDt).gear_step == -1);
    CHECK(v.blend(r, kDt).gear_step == 0);  // held: once
    // a gear button and the other trigger the same frame cancel
    r.lt = 0;
    v.blend(r, kDt);
    r.rt = 1, r.buttons = kVbGearDown;
    CHECK(v.blend(r, kDt).gear_step == 0);
    // the keys alone
    v.reset();
    r = {};
    r.buttons = kVbGearUp;
    CHECK(v.blend(r, kDt).gear_step == 1);
    CHECK(v.blend(r, kDt).gear_step == 0);
}

void test_switch_dir() {
    VehicleInput v;
    VehicleRaw r;
    r.buttons = kVbSwitchLeft;
    CHECK(v.blend(r, kDt).switch_dir == -1);
    CHECK(v.blend(r, kDt).switch_dir == 0);
    r.buttons = kVbSwitchRight;
    CHECK(v.blend(r, kDt).switch_dir == 1);
    r.buttons = kVbSwitchLeft | kVbSwitchRight;  // (left newly down, right still held)
    CHECK(v.blend(r, kDt).switch_dir == -1);
}

void test_camera_sum_and_clamp() {
    VehicleInput v;
    VehicleRaw r;
    r.rx = 1;  // full: stick_cam_speed per 60 fps frame
    VehicleIntent in = v.blend(r, kDt);
    CHECK(near(in.cam_dx, 4.0f) && in.cam_dy == 0);
    in = v.blend(r, 2 * kDt);  // a slow frame turns twice as far
    CHECK(near(in.cam_dx, 8.0f));
    r.mouse_dx = 8;  // + 2
    r.touch_cam_dx = 1;
    in = v.blend(r, kDt);
    CHECK(near(in.cam_dx, 7.0f));
    r.mouse_dx = -1000;  // clamped
    in = v.blend(r, kDt);
    CHECK(near(in.cam_dx, -16.0f));
    r = {};
    r.ry = 0.1f;  // dead zone
    CHECK(v.blend(r, kDt).cam_dy == 0);
}

void test_aim_and_throttle_pass_through() {
    VehicleInput v;
    VehicleRaw r;
    CHECK(!v.blend(r, kDt).aim_valid);
    r.aim_valid = true, r.aim_x = 120, r.aim_y = 60, r.throttle = 2;
    const VehicleIntent in = v.blend(r, kDt);
    CHECK(in.aim_valid && in.aim_x == 120 && in.aim_y == 60 && in.throttle == 2);
}

void test_reset_rearms_edges() {
    VehicleInput v;
    VehicleRaw r;
    r.buttons = kVbFire, r.rt = 1;
    v.blend(r, kDt);
    v.reset();
    const VehicleIntent in = v.blend(r, kDt);
    CHECK(in.fire_pressed && in.gear_step == 1);
}

void test_mode_names() {
    CHECK(std::string_view(vehicle_mode_name(VehicleMode::Train)) == "train");
    CHECK(std::string_view(vehicle_mode_name(VehicleMode::None)) == "none");
}

}  // namespace


void test_edge_safe_touch() {
    int x = 0, y = 0;
    ntr::edge_safe_touch(128, 125, 100, 60, x, y);  // inside: where it points
    CHECK(x == 100 && y == 60);
    ntr::edge_safe_touch(128, 125, 0, 125, x, y);  // the left edge, level: off the view's strip
    CHECK(x == ntr::kSafeEdge && y == 125);
    ntr::edge_safe_touch(128, 125, 128, 0, x, y);  // the top: just below its strip
    CHECK(x == 128 && y == ntr::kSafeTop);
    ntr::edge_safe_touch(128, 125, 340, 100, x, y);  // widescreen margin: inside, same side, same line
    CHECK(x == 255 - ntr::kSafeEdge && y < 125 && y > 100);
    ntr::edge_safe_touch(128, 125, -80, 70, x, y);
    CHECK(x == ntr::kSafeEdge && y < 125 && y > 70);
}

int main() {
    test_dead_zone();
    test_steer_takes_larger_source();
    test_buttons_or_and_edges();
    test_gear_triggers_hysteresis();
    test_switch_dir();
    test_camera_sum_and_clamp();
    test_aim_and_throttle_pass_through();
    test_reset_rearms_edges();
    test_mode_names();
    test_edge_safe_touch();
    if (failures) std::fprintf(stderr, "%d failure(s)\n", failures);
    else std::printf("vehicle input: all checks passed\n");
    return failures ? 1 : 0;
}
