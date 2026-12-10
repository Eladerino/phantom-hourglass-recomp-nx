// TouchSeq (frontend/src/touch_seq.hpp): taps and drags played out frame by frame, first in the touch chain.
#include <cstdio>
#include <vector>

#include "layout.hpp"
#include "touch_seq.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

using ntr::TouchPoint;
using ntr::TouchSeq;

std::vector<TouchPoint> run(TouchSeq& s, int frames) {
    std::vector<TouchPoint> out;
    for (int i = 0; i < frames; i++) {
        TouchPoint p;
        p.on = s.step(p.x, p.y);
        if (!p.on) p.x = p.y = 0;
        out.push_back(p);
    }
    return out;
}

void test_empty() {
    TouchSeq s;
    int x = 7, y = 9;
    CHECK(!s.busy());
    CHECK(!s.step(x, y));
    CHECK(x == 7 && y == 9);  // (untouched)
    CHECK(s.frames_left() == 0);
    const TouchPoint live{true, 40, 50};
    CHECK(s.resolve(live) == live);  // nothing queued: the rest of the chain decides
}

void test_press_release() {
    TouchSeq s;
    CHECK(s.tap(100, 80, 3));
    CHECK(s.busy());
    CHECK(s.frames_left() == 4);
    const auto f = run(s, 5);
    for (int i = 0; i < 3; i++) CHECK(f[i] == (TouchPoint{true, 100, 80}));
    CHECK(!f[3].on);  // the release frame
    CHECK(!f[4].on);
    CHECK(!s.busy());
}

void test_drag_ends_exactly() {
    TouchSeq s;
    CHECK(s.drag(10, 100, 10, 40, 6));
    const auto f = run(s, 6);
    CHECK(f[0] == (TouchPoint{true, 10, 100}));
    CHECK(f[5] == (TouchPoint{true, 10, 40}));
    for (int i = 1; i < 6; i++) CHECK(f[i].on && f[i].y < f[i - 1].y);  // moving up every frame
    CHECK(f[1].y == 88);  // 100 - 60 * 1/5
    CHECK(!s.busy());

    TouchSeq one;
    CHECK(one.drag(0, 0, 30, 20, 1));
    const auto g = run(one, 1);
    CHECK(g[0] == (TouchPoint{true, 30, 20}));

    TouchSeq neg;  // (rounding the same both ways)
    CHECK(neg.drag(0, 0, -3, 3, 3));
    const auto h = run(neg, 3);
    CHECK(h[1].x == -2 && h[1].y == 2);  // -1.5 and 1.5, rounded away from 0
}

void test_wait_and_chain() {
    TouchSeq s;
    CHECK(s.press(5, 5, 1));
    CHECK(s.wait(2));
    CHECK(s.press(6, 6, 1));
    CHECK(s.frames_left() == 4);
    const auto f = run(s, 4);
    CHECK(f[0].on && !f[1].on && !f[2].on && f[3] == (TouchPoint{true, 6, 6}));
}

void test_refused_steps() {
    TouchSeq s;
    CHECK(!s.press(0, 0, 0));
    CHECK(!s.wait(-1));
    CHECK(!s.busy());
    for (int i = 0; i < TouchSeq::kMaxSteps; i++) CHECK(s.press(i, i, 1));
    CHECK(!s.press(1, 1, 1));  // full
    CHECK(s.frames_left() == TouchSeq::kMaxSteps);
    s.cancel();
    CHECK(!s.busy() && s.frames_left() == 0);
}

// A 6-frame drag on the train's lever while a stray finger is down (and lifts) on the touch screen: the drag runs
// to its end untouched, then the finger has the screen again.
void test_drag_not_broken_by_live_touch() {
    TouchSeq s;
    CHECK(s.drag(200, 150, 200, 110, 6));
    CHECK(s.release());
    std::vector<TouchPoint> seen;
    for (int f = 0; f < 10; f++) {
        const TouchPoint live = f == 3 ? TouchPoint{} : TouchPoint{true, 20 + f, 30};
        seen.push_back(s.resolve(live));
    }
    CHECK(seen[0] == (TouchPoint{true, 200, 150}));
    for (int f = 0; f < 6; f++) CHECK(seen[f].on && seen[f].x == 200);
    CHECK(seen[5] == (TouchPoint{true, 200, 110}));
    CHECK(!seen[6].on);                             // the sequence's own release
    CHECK(seen[7] == (TouchPoint{true, 27, 30}));   // then the finger
    CHECK(seen[9] == (TouchPoint{true, 29, 30}));
}

void test_from_ds_inverts_to_ds() {
    for (int extra : {0, 26, 96}) {
        const ntr::Rect r{40, 300, 2.5f * (256 + 2 * extra), 2.5f * 192};
        for (int dx : {0, 1, 100, 255}) {
            for (int dy : {0, 77, 191}) {
                float px = 0, py = 0;
                ntr::from_ds(r, extra, float(dx) + 0.5f, float(dy) + 0.5f, px, py);  // (the pixel's centre)
                int x = -1, y = -1;
                ntr::to_ds(r, extra, px, py, x, y);
                CHECK(x == dx && y == dy);
            }
        }
        float px = 0, py = 0;
        ntr::from_ds(r, extra, float(-extra), 0, px, py);  // the wide picture's left edge
        CHECK(px == r.x && py == r.y);
    }
}

}  // namespace

int main() {
    test_empty();
    test_press_release();
    test_drag_ends_exactly();
    test_wait_and_chain();
    test_refused_steps();
    test_drag_not_broken_by_live_touch();
    test_from_ds_inverts_to_ds();
    if (failures) std::fprintf(stderr, "%d failure(s)\n", failures);
    else std::printf("touch seq: all checks passed\n");
    return failures ? 1 : 0;
}
