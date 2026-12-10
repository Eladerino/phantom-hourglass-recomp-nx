// TouchZones (frontend/src/touch_zones.hpp): every finger owned by the zone it went down on, the view's tap or drag,
// the throttle rail, the layout both hit and drawn.
#include <cmath>
#include <cstdio>
#include <vector>

#include "touch_zones.hpp"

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

bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

// A landscape phone: 2400 x 1080, the touch screen alone, 4:3 in the middle (1440 x 1080: 5.625 px a DS pixel).
constexpr float kWinW = 2400, kWinH = 1080;
const Rect kTouch{480, 0, 1440, 1080};

VehicleLayout train() { return vehicle_layout(VehicleMode::Train, kWinW, kWinH, kTouch, {}); }

float cx(const Rect& r) { return r.x + r.w / 2; }
float cy(const Rect& r) { return r.y + r.h / 2; }

void test_layout_train() {
    const VehicleLayout l = train();
    CHECK(near(l.ds_px, 1080.0f / 192.0f));
    const int rail = l.find(ZoneKind::ThrottleRail), whistle = l.find(ZoneKind::Button, kVbWhistle);
    const int sl = l.find(ZoneKind::Button, kVbSwitchLeft), sr = l.find(ZoneKind::Button, kVbSwitchRight);
    const int view = l.find(ZoneKind::Viewport);
    CHECK(rail >= 0 && whistle >= 0 && sl >= 0 && sr >= 0 && view >= 0);
    CHECK(l.find(ZoneKind::DsPassthrough) < 0);
    const Rect& r = l.zones[size_t(rail)].rect;
    CHECK(r.x > kWinW / 2);  // (on the right by default)
    CHECK(l.zones[size_t(whistle)].rect.x < kWinW / 2);
    // The drawn controls come first: a finger on the rail over the picture is the rail's, not the view's.
    CHECK(l.hit(cx(r), cy(r)) == rail);
    CHECK(l.hit(kWinW / 2, kWinH / 2) == view);
    CHECK(l.hit(kWinW / 2, kWinH + 5) == -1);
    // No two drawn controls overlap.
    for (int i = 0; i < l.count; i++)
        for (int j = i + 1; j < l.count; j++) {
            const Rect &a = l.zones[size_t(i)].rect, &b = l.zones[size_t(j)].rect;
            if (l.zones[size_t(i)].kind == ZoneKind::Viewport || l.zones[size_t(j)].kind == ZoneKind::Viewport) continue;
            CHECK(!(a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h));
        }
}

void test_layout_options() {
    VehicleOverlay o;
    o.throttle_left = true;
    o.classic_stylus = true;
    o.scale = 1.2f;
    const VehicleLayout l = vehicle_layout(VehicleMode::Train, kWinW, kWinH, kTouch, o);
    const Rect& r = l.zones[size_t(l.find(ZoneKind::ThrottleRail))].rect;
    CHECK(r.x < kWinW / 2);
    CHECK(l.zones[size_t(l.find(ZoneKind::Button, kVbWhistle))].rect.x > kWinW / 2);
    CHECK(l.find(ZoneKind::Viewport) < 0);
    CHECK(l.find(ZoneKind::DsPassthrough) >= 0);
    CHECK(r.h > train().zones[size_t(train().find(ZoneKind::ThrottleRail))].rect.h);  // (bigger)
    // The map: the stylus alone.
    const VehicleLayout m = vehicle_layout(VehicleMode::Map, kWinW, kWinH, kTouch, {});
    CHECK(m.count == 1 && m.zones[0].kind == ZoneKind::DsPassthrough);
    // Nothing on foot.
    CHECK(vehicle_layout(VehicleMode::None, kWinW, kWinH, kTouch, {}).count == 0);
    // Upright: the controls under the picture, not over it.
    const Rect upright_touch{0, 400, 1080, 810};
    const VehicleLayout u = vehicle_layout(VehicleMode::Train, 1080, 2400, upright_touch, {});
    CHECK(u.zones[size_t(u.find(ZoneKind::ThrottleRail))].rect.y >= upright_touch.y + upright_touch.h);
}

void test_rail() {
    TouchZones z;
    const VehicleLayout l = train();
    z.set_layout(l);
    const Rect& r = l.zones[size_t(l.find(ZoneKind::ThrottleRail))].rect;
    const float cell = r.h / 4;
    z.down(1, cx(r), r.y + r.h - cell * 0.5f, 0);  // the bottom notch: reverse
    TouchOutput o = z.take();
    CHECK(o.throttle == 0);
    CHECK(z.rail_notch() == 0);
    z.move(1, cx(r), r.y + r.h - cell * 0.6f, 10);  // (the same notch: nothing new)
    CHECK(z.take().throttle == -1);
    z.move(1, cx(r), r.y + cell * 0.5f, 20);  // up to Fast
    CHECK(z.take().throttle == 3);
    z.move(1, cx(r), r.y - 300, 30);  // past the top: still Fast, the finger still the rail's
    CHECK(z.take().throttle == -1);
    CHECK(z.rail_notch() == 3);
    z.up(1, cx(r), r.y - 300, 40);
    CHECK(z.rail_notch() == -1);
    CHECK(z.fingers() == 0);
}

constexpr float kDs = 1080.0f / 192.0f;  // window pixels a DS pixel

void test_view_tap() {
    TouchZones z;
    z.set_layout(train());
    // A tap: still, short.
    z.down(5, 1000, 500, 1000);
    z.move(5, 1000 + 3 * kDs, 500, 1050);  // (3 DS pixels: still a tap)
    z.up(5, 1000 + 3 * kDs, 500, 1100);
    TouchOutput o = z.take();
    CHECK(o.taps == 1);
    CHECK(near(o.tap_x, 1000) && near(o.tap_y, 500));  // (where it went down)
    CHECK(o.cam_dx == 0 && o.cam_dy == 0);
    CHECK(z.take().taps == 0);  // (taken)
    // Too long: neither a tap nor a drag (held still).
    z.down(6, 1000, 500, 2000);
    z.up(6, 1000, 500, 2000 + 181);
    o = z.take();
    CHECK(o.taps == 0 && o.cam_dx == 0);
    // At exactly the limit: a tap.
    z.down(7, 1000, 500, 3000);
    z.up(7, 1000, 500, 3180);
    CHECK(z.take().taps == 1);
    // Cancelled: no tap.
    z.down(8, 1000, 500, 4000);
    z.cancel(8);
    CHECK(z.take().taps == 0);
    CHECK(z.fingers() == 0);
}

void test_view_drag() {
    TouchZones z;
    z.set_layout(train());
    z.down(1, 1000, 500, 0);
    z.move(1, 1000 + 5 * kDs, 500, 16);  // under 12 DS pixels, early: not yet anything
    TouchOutput o = z.take();
    CHECK(o.cam_dx == 0);
    z.move(1, 1000 + 15 * kDs, 500 - 2 * kDs, 32);  // past 12: a drag, counted from where it went down
    o = z.take();
    CHECK(near(o.cam_dx, 15, 0.01f) && near(o.cam_dy, -2, 0.01f));
    z.move(1, 1000 + 25 * kDs, 500 - 2 * kDs, 48);
    CHECK(near(z.take().cam_dx, 10, 0.01f));
    z.up(1, 1000 + 25 * kDs, 500 - 2 * kDs, 60);  // (quick, but it was a drag: no tap)
    CHECK(z.take().taps == 0);
    // Slow: still under 12 DS pixels but past 180 ms, a drag (a slow look around).
    z.down(2, 1000, 500, 1000);
    z.move(2, 1000 + 4 * kDs, 500, 1200);
    o = z.take();
    CHECK(near(o.cam_dx, 4, 0.01f));
    z.up(2, 1000 + 4 * kDs, 500, 1210);
    CHECK(z.take().taps == 0);
}

void test_many_fingers() {
    // The done-when case: a thumb on the rail, a finger holding the whistle, another tapping the view, all at once.
    TouchZones z;
    const VehicleLayout l = train();
    z.set_layout(l);
    const int whistle = l.find(ZoneKind::Button, kVbWhistle), rail = l.find(ZoneKind::ThrottleRail);
    const Rect& wr = l.zones[size_t(whistle)].rect;
    const Rect& rr = l.zones[size_t(rail)].rect;
    z.down(100, cx(rr), rr.y + rr.h * 0.6f, 0);  // stop (notch 1)
    z.down(200, cx(wr), cy(wr), 5);
    CHECK(z.fingers() == 2);
    TouchOutput o = z.take();
    CHECK(o.throttle == 1);
    CHECK(o.buttons == kVbWhistle);
    CHECK(z.held_zones() == ((1u << whistle) | (1u << rail)));
    z.down(300, 1200, 400, 10);
    z.up(300, 1200, 400, 60);
    z.move(100, cx(rr), rr.y + rr.h * 0.1f, 70);  // fast
    o = z.take();
    CHECK(o.taps == 1 && near(o.tap_x, 1200));
    CHECK(o.throttle == 3);
    CHECK(o.buttons == kVbWhistle);  // (still held through all of it)
    // The whistle's finger slides off onto the view: still the whistle's.
    z.move(200, 1200, 600, 400);
    o = z.take();
    CHECK(o.buttons == kVbWhistle);
    CHECK(o.cam_dx == 0 && o.taps == 0);
    z.up(200, 1200, 600, 500);
    CHECK(z.take().buttons == 0);
    CHECK(z.rail_notch() == 3);
    // A finger the zones don't track (down on nothing) changes nothing.
    z.down(400, 10, kWinH - 2, 600);
    CHECK(z.fingers() == 1);
    z.move(400, 1200, 500, 610);
    z.up(400, 1200, 500, 620);
    CHECK(z.take().taps == 0);
    // More than the table holds: refused, the others kept.
    for (uint64_t i = 0; i < 20; i++) z.down(1000 + i, 1000, 500, 700);
    CHECK(z.fingers() == TouchZones::kMaxFingers);
    CHECK(z.rail_notch() == 3);
    z.clear();
    CHECK(z.fingers() == 0);
    CHECK(z.take().throttle == -1);
}

void test_owner_fixed_across_layouts() {
    // The layout changes (the phone turned, the overlay resized) while a finger is down: it keeps its zone.
    TouchZones z;
    const VehicleLayout l = train();
    z.set_layout(l);
    const Rect& wr = l.zones[size_t(l.find(ZoneKind::Button, kVbWhistle))].rect;
    z.down(1, cx(wr), cy(wr), 0);
    VehicleOverlay o;
    o.throttle_left = true;  // (the whistle moves to the other side)
    z.set_layout(vehicle_layout(VehicleMode::Train, kWinW, kWinH, kTouch, o));
    z.move(1, cx(wr) + 2, cy(wr), 10);
    CHECK(z.take().buttons == kVbWhistle);
    // ...and a new finger takes the new layout's zone at that point.
    z.down(2, wr.x + 20, cy(wr), 20);
    const TouchOutput t = z.take();
    CHECK(t.throttle >= 0);  // (the rail is there now)
}

void test_stylus() {
    VehicleOverlay o;
    o.classic_stylus = true;
    TouchZones z;
    z.set_layout(vehicle_layout(VehicleMode::Train, kWinW, kWinH, kTouch, o));
    z.down(1, 1000, 500, 0);
    TouchOutput t = z.take();
    CHECK(t.stylus && near(t.stylus_x, 1000) && near(t.stylus_y, 500));
    z.down(2, 1500, 300, 10);  // a second finger there: the stylus doesn't jump to it
    z.move(1, 1010, 510, 20);
    t = z.take();
    CHECK(t.stylus && near(t.stylus_x, 1010));
    CHECK(t.taps == 0 && t.cam_dx == 0);
    z.up(1, 1010, 510, 30);  // the stylus lifted: the other finger doesn't take over
    CHECK(!z.take().stylus);
    z.up(2, 1500, 300, 40);
    z.down(3, 900, 400, 50);
    CHECK(z.take().stylus);
}

// The ship: GO / STOP on the throttle's side, JUMP and the stylus toggle on the other, the view under them.
void test_layout_boat() {
    const VehicleLayout l = vehicle_layout(VehicleMode::Boat, kWinW, kWinH, kTouch, {});
    const int go = l.find(ZoneKind::Button, kVbGearUp), stop = l.find(ZoneKind::Button, kVbGearDown);
    const int jump = l.find(ZoneKind::Button, kVbJump), pen = l.find(ZoneKind::Button, kVbMap);
    CHECK(go >= 0 && stop >= 0 && jump >= 0 && pen >= 0 && l.find(ZoneKind::Viewport) >= 0);
    CHECK(l.find(ZoneKind::LeftControl) < 0);
    CHECK(l.zones[size_t(go)].rect.x > kWinW / 2 && l.zones[size_t(jump)].rect.x < kWinW / 2);
    CHECK(l.zones[size_t(pen)].toggle);
    CHECK(l.hit(cx(l.zones[size_t(go)].rect), cy(l.zones[size_t(go)].rect)) == go);  // (over the view: the button)
    VehicleOverlay left;
    left.throttle_left = true;
    const VehicleLayout m = vehicle_layout(VehicleMode::Boat, kWinW, kWinH, kTouch, left);
    CHECK(m.zones[size_t(m.find(ZoneKind::Button, kVbGearUp))].rect.x < kWinW / 2);
    // The chart: the touch screen is the stylus, nothing drawn.
    const VehicleLayout c = vehicle_layout(VehicleMode::Map, kWinW, kWinH, kTouch, {});
    CHECK(c.count == 1 && c.find(ZoneKind::DsPassthrough) == 0);
}

void test_stick() {
    TouchZones z;
    VehicleLayout l;  // (no game's layout has the floating stick now: one made for the test)
    Zone s;
    s.kind = ZoneKind::LeftControl;
    s.rect = {0, 0, kWinW * 0.4f, kWinH};
    l.add(s);
    l.ds_px = kDs;
    z.set_layout(l);
    CHECK(l.find(ZoneKind::LeftControl) >= 0);
    z.down(1, 200, 600, 0);
    z.move(1, 200 + 12 * kDs, 600, 10);  // half the travel right
    TouchOutput t = z.take();
    CHECK(near(t.stick_x, 0.5f, 0.01f) && near(t.stick_y, 0));
    z.move(1, 200, 600 + 100 * kDs, 20);  // far down: clamped to full
    t = z.take();
    CHECK(near(t.stick_x, 0) && near(t.stick_y, 1.0f));
    float sx, sy, fx, fy;
    CHECK(z.stick(sx, sy, fx, fy) && near(sx, 200) && near(sy, 600));
    z.up(1, 200, 600, 30);
    t = z.take();
    CHECK(t.stick_x == 0 && t.stick_y == 0);
    CHECK(!z.stick(sx, sy, fx, fy));
}

void test_toggle() {
    // The train's STYLUS button: each touch flips it, it is never a held button for the game; clear() turns it off.
    TouchZones z;
    const VehicleLayout l = train();
    z.set_layout(l);
    const int pen = l.find(ZoneKind::Button, kVbMap);
    CHECK(pen >= 0 && l.zones[size_t(pen)].toggle);
    const Rect& r = l.zones[size_t(pen)].rect;
    z.down(1, cx(r), cy(r), 0);
    CHECK(z.latched() == kVbMap);
    CHECK(z.take().buttons == 0);
    z.up(1, cx(r), cy(r), 50);
    CHECK(z.latched() == kVbMap);
    z.down(2, cx(r), cy(r), 100);
    z.up(2, cx(r), cy(r), 150);
    CHECK(z.latched() == 0);
    z.down(3, cx(r), cy(r), 200);
    VehicleTouchLink link;
    link.publish(true, z, z.take(), 0, 0);
    VehicleDraw d;
    CHECK(link.drawn(d) && d.latched == kVbMap);
    z.clear();
    CHECK(z.latched() == 0);
}

void test_link() {
    TouchZones z;
    const VehicleLayout l = train();
    z.set_layout(l);
    VehicleTouchLink link;
    VehicleRaw raw;
    CHECK(!link.take(raw));
    // Two main-loop turns before the game's frame: their drags add up, the tap and the rail come through once.
    z.down(1, 1000, 500, 0);
    z.move(1, 1000 + 20 * kDs, 500, 10);
    link.publish(true, z, z.take(), 0, 0);
    z.move(1, 1000 + 30 * kDs, 500, 20);
    z.down(2, 1300, 300, 20);
    z.up(2, 1300, 300, 40);
    const Rect& rr = l.zones[size_t(l.find(ZoneKind::ThrottleRail))].rect;
    z.down(3, cx(rr), rr.y + 1, 40);
    link.publish(true, z, z.take(), 146, 53);
    CHECK(link.take(raw));
    CHECK(near(raw.touch_cam_dx, 30, 0.01f));
    CHECK(raw.throttle == 3);
    CHECK((raw.touch_buttons & kVbFire) && raw.aim_valid && raw.aim_x == 146 && raw.aim_y == 53);
    VehicleDraw d;
    CHECK(link.drawn(d) && d.rail_notch == 3 && d.layout.count == l.count);
    VehicleRaw raw2;
    CHECK(link.take(raw2));  // (the next frame: nothing new)
    CHECK(raw2.touch_cam_dx == 0 && raw2.throttle == -1 && !raw2.aim_valid && raw2.touch_buttons == 0);
    // Off: nothing more, and nothing pending kept for later.
    z.move(1, 1000 + 60 * kDs, 500, 50);
    link.publish(true, z, z.take(), 0, 0);
    link.publish(false, z, {}, 0, 0);
    VehicleRaw raw3;
    CHECK(!link.take(raw3) && raw3.touch_cam_dx == 0);
    CHECK(!link.drawn(d));
    link.publish(true, z, z.take(), 0, 0);
    CHECK(link.take(raw3) && raw3.touch_cam_dx == 0);
}

void test_draw() {
    // Drawn where it is hit: every box drawn for a control lies in that control's rectangle.
    const VehicleLayout l = train();
    VehicleDraw d;
    d.layout = l;
    d.held_zones = 1u << l.find(ZoneKind::Button, kVbWhistle);
    std::vector<Rect> boxes;
    int texts = 0;
    draw_vehicle_layout(d, 2, [&](const Rect& r, uint32_t) { boxes.push_back(r); },
                        [&](float, float, float, const std::string&, uint32_t) { texts++; });
    CHECK(!boxes.empty());
    CHECK(texts == 4 + 4);  // the rail's four notches, the four buttons
    for (const Rect& b : boxes) {
        bool inside = false;
        for (int i = 0; i < l.count; i++) {
            const Zone& zn = l.zones[size_t(i)];
            if (zn.kind == ZoneKind::Viewport) continue;
            const Rect& r = zn.rect;
            if (b.x >= r.x - 1 && b.y >= r.y - 1 && b.x + b.w <= r.x + r.w + 1 && b.y + b.h <= r.y + r.h + 1) inside = true;
        }
        CHECK(inside);
    }
}

}  // namespace

int main() {
    test_layout_train();
    test_layout_options();
    test_rail();
    test_view_tap();
    test_view_drag();
    test_many_fingers();
    test_owner_fixed_across_layouts();
    test_stylus();
    test_layout_boat();
    test_stick();
    test_toggle();
    test_link();
    test_draw();
    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::printf("touch_zones: all passed\n");
    return failures ? 1 : 0;
}
