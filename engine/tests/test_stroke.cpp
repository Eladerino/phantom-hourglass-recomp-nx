// StrokeEmitter (frontend/src/stroke.hpp): the item-aware aiming's pen - its press, move, end and lift rules, so a game
// reading the touch screen every other frame sees every stroke whole.
#include <cmath>
#include <cstdio>
#include <vector>

#include "stroke.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

using ntr::StrokeEmitter;
using ntr::TouchPoint;

constexpr int kMinDown = StrokeEmitter::kMinDown, kMinUp = StrokeEmitter::kMinUp;

// Frames up from the start of `f` at `i` on.
int run_up(const std::vector<TouchPoint>& f, size_t i) {
    int n = 0;
    while (i + n < f.size() && !f[i + n].on) n++;
    return n;
}

void test_press_holds_still() {
    StrokeEmitter e;
    const TouchPoint a = e.step(true, 10, 10);
    const TouchPoint b = e.step(true, 100, 10);  // (moved at once: the pen waits)
    const TouchPoint c = e.step(true, 100, 10);
    CHECK(a == (TouchPoint{true, 10, 10}));
    CHECK(b == (TouchPoint{true, 10, 10}));  // kMinDown frames at the press
    CHECK(c == (TouchPoint{true, 16, 10}));  // then kDefaultStep a frame
    CHECK(kMinDown == 2);
}

void test_step_cap_straight_line() {
    StrokeEmitter e;
    e.set_max_step(5.0f);
    TouchPoint last = e.step(true, 20, 20);
    for (int i = 0; i < 60; i++) {
        const TouchPoint p = e.step(true, 200, 140);  // (far away: caught up along the line)
        CHECK(p.on);
        CHECK(std::hypot(float(p.x - last.x), float(p.y - last.y)) <= 5.0f + 1.5f);  // (rounding)
        // on the line from (20,20) to (200,140): y - 20 = (x - 20) * 120/180
        CHECK(std::fabs(float(p.y - 20) - float(p.x - 20) * (120.0f / 180.0f)) <= 1.5f);
        last = p;
    }
    CHECK(last == (TouchPoint{true, 200, 140}));
}

void test_quick_tap_lasts_min_down() {
    StrokeEmitter e;
    std::vector<TouchPoint> f;
    f.push_back(e.step(true, 50, 60));
    for (int i = 0; i < 5; i++) f.push_back(e.step(false, 50, 60));  // let go at once
    int on = 0;
    while (on < int(f.size()) && f[on].on) on++;
    CHECK(on == kMinDown);
    CHECK(f[0] == (TouchPoint{true, 50, 60}) && f[1] == (TouchPoint{true, 50, 60}));
}

void test_min_up_between_strokes() {
    StrokeEmitter e;
    std::vector<TouchPoint> f;
    f.push_back(e.step(true, 50, 60));
    f.push_back(e.step(true, 50, 60));
    f.push_back(e.step(false, 50, 60));  // lift...
    for (int i = 0; i < 6; i++) f.push_back(e.step(true, 80, 60));  // ...and down again at once
    CHECK(f[0].on && f[1].on && !f[2].on);
    CHECK(run_up(f, 2) == kMinUp);  // never merged into one jumping touch
    CHECK(f[2 + kMinUp] == (TouchPoint{true, 80, 60}));
}

void test_deferred_release_exact_end() {
    StrokeEmitter e;
    std::vector<TouchPoint> f;
    f.push_back(e.step(true, 10, 10));
    for (int i = 0; i < 3; i++) f.push_back(e.step(true, 100, 10));
    for (int i = 0; i < 40; i++) f.push_back(e.step(false, 0, 0));  // let go mid catch-up (where it is ignored)
    size_t last_on = 0;
    for (size_t i = 0; i < f.size(); i++)
        if (f[i].on) last_on = i;
    for (size_t i = 0; i <= last_on; i++) CHECK(f[i].on);  // one unbroken stroke
    CHECK(f[last_on] == (TouchPoint{true, 100, 10}));      // the exact end...
    CHECK(f[last_on - 1] == (TouchPoint{true, 100, 10}));  // ...held kEndHold frames
    CHECK(StrokeEmitter::kEndHold == 2);
    CHECK(!f[last_on + 1].on);
    CHECK(e.idle());
}

void test_long_hold_lifts_at_once() {
    StrokeEmitter e;
    e.step(true, 10, 10);
    for (int i = 0; i < 20; i++) e.step(true, 30, 10);  // there long ago
    CHECK(!e.step(false, 0, 0).on);                     // (seen for many frames: lifts now)
}

void test_canned_tap() {
    StrokeEmitter e;
    CHECK(e.tap(70, 80));
    CHECK(!e.tap(1, 1));  // (one at a time)
    std::vector<TouchPoint> f;
    for (int i = 0; i < 10; i++) f.push_back(e.step(true, 200, 100));  // (wanted down meanwhile: the tap first)
    for (int i = 0; i < StrokeEmitter::kTap; i++) CHECK(f[i] == (TouchPoint{true, 70, 80}));
    CHECK(run_up(f, StrokeEmitter::kTap) == kMinUp);
    CHECK(f[StrokeEmitter::kTap + kMinUp] == (TouchPoint{true, 200, 100}));
}

void test_tap_ends_stroke_first() {
    StrokeEmitter e;
    std::vector<TouchPoint> f;
    f.push_back(e.step(true, 10, 10));
    f.push_back(e.step(true, 10, 10));
    e.tap(200, 150);
    for (int i = 0; i < 12; i++) f.push_back(e.step(true, 10, 10));
    size_t i = 0;
    while (i < f.size() && f[i].on && f[i].x == 10) i++;
    CHECK(i >= 2);
    CHECK(run_up(f, i) == kMinUp);  // the stroke lifted...
    for (int k = 0; k < StrokeEmitter::kTap; k++) CHECK(f[i + kMinUp + k] == (TouchPoint{true, 200, 150}));  // ...then the tap
}

void test_cancel_and_clamp() {
    StrokeEmitter e;
    CHECK(e.step(true, -20, 300) == (TouchPoint{true, 0, 191}));  // (kept on the screen)
    e.step(true, 250, 0);
    e.step(true, 250, 0);
    e.cancel();  // (no catch-up: ends where it is)
    int on = 0;
    for (int i = 0; i < 8; i++)
        if (e.step(true, 250, 0).on && on == i) on++;
    CHECK(on <= StrokeEmitter::kEndHold);
    e.reset();
    CHECK(e.idle());
    CHECK(e.step(true, 5, 5) == (TouchPoint{true, 5, 5}));  // (reset: no wait before the next press)
}

}  // namespace

int main() {
    test_press_holds_still();
    test_step_cap_straight_line();
    test_quick_tap_lasts_min_down();
    test_min_up_between_strokes();
    test_deferred_release_exact_end();
    test_long_hold_lifts_at_once();
    test_canned_tap();
    test_tap_ends_stroke_first();
    test_cancel_and_clamp();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("stroke: all tests passed");
    return 0;
}
