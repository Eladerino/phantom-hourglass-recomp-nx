// The PC minimap's place and mouse (frontend/src/minimap.hpp): placement, keeping it on screen, the side it sits on,
// the settings text, the mouse's click / drag / corner resize, and the edit mode's steps.
#include <cmath>
#include <cstdio>

#include "minimap.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace ntr;

static bool close_to(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }
static const float kW = 1920, kH = 1080, kAspect = 256.0f / 192.0f;

static bool on_screen(const Rect& r, float w = kW, float h = kH) {
    return r.x >= -0.01f && r.y >= -0.01f && r.x + r.w <= w + 0.01f && r.y + r.h <= h + 0.01f;
}

static void test_default() {
    const Rect d = minimap::default_rect(kW, kH, kAspect);
    CHECK(close_to(d.h, kH * 0.22f));
    CHECK(close_to(d.w, d.h * kAspect));
    CHECK(close_to(d.x, kH * 0.015f));
    CHECK(close_to(d.y + d.h, kH - kH * 0.015f));
    const MapPlace p;  // (not custom: the default place)
    const Rect r = minimap::rect(p, kW, kH, kAspect);
    CHECK(close_to(r.x, d.x) && close_to(r.y, d.y) && close_to(r.w, d.w) && close_to(r.h, d.h));
    // Widescreen's hidden screen is wider: the rectangle follows its shape.
    const float wide = (256.0f + 2 * 43) / 192.0f;
    CHECK(close_to(minimap::rect(p, kW, kH, wide).w, d.h * wide));
}

static void test_custom_place() {
    MapPlace p{1, 0.3f, 0.4f, 1.0f, true};  // right side, centre 0.3 heights in, 0.4 down
    Rect r = minimap::rect(p, kW, kH, kAspect);
    CHECK(close_to(r.x + r.w / 2, kW - 0.3f * kH, 0.5f));
    CHECK(close_to(r.y + r.h / 2, 0.4f * kH, 0.5f));
    // A wider window: still 0.3 heights from the right edge.
    r = minimap::rect(p, 2560, kH, kAspect);
    CHECK(close_to(r.x + r.w / 2, 2560 - 0.3f * kH, 0.5f));
    // Twice the size.
    p.scale = 2;
    CHECK(close_to(minimap::rect(p, kW, kH, kAspect).h, 2 * kH * 0.22f, 0.5f));
}

static void test_clamp() {
    // Off the right edge and below the bottom: the whole rectangle comes back on screen.
    MapPlace p{1, -0.5f, 1.4f, 1.0f, true};
    CHECK(on_screen(minimap::rect(p, kW, kH, kAspect)));
    // Size limits.
    p = MapPlace{-1, 0.5f, 0.5f, 9.0f, true};
    CHECK(close_to(minimap::clamp(p, kW, kH, kAspect).scale, minimap::kMaxScale));
    p.scale = 0.1f;
    CHECK(close_to(minimap::clamp(p, kW, kH, kAspect).scale, minimap::kMinScale));
    // A small, wide-short window: never larger than the window.
    p = MapPlace{-1, 0.5f, 0.5f, 2.5f, true};
    const Rect r = minimap::rect(p, 400, 150, kAspect);
    CHECK(r.h <= 150.01f && r.w <= 400.01f);
    CHECK(on_screen(r, 400, 150));
    // Shrinking the window keeps it on screen.
    p = MapPlace{1, 0.2f, 0.8f, 2.0f, true};
    CHECK(on_screen(minimap::rect(p, 800, 600, kAspect), 800, 600));
}

static void test_moved_side() {
    MapPlace p;  // the default, left
    p = minimap::moved(p, 50, -100, kW, kH, kAspect);
    CHECK(p.custom && p.side == -1);
    const Rect d = minimap::default_rect(kW, kH, kAspect);
    const Rect r = minimap::rect(p, kW, kH, kAspect);
    CHECK(close_to(r.x, d.x + 50, 0.5f) && close_to(r.y, d.y - 100, 0.5f));
    // Across the middle: the right edge is nearer now.
    p = minimap::moved(p, kW * 0.6f, 0, kW, kH, kAspect);
    CHECK(p.side == 1);
    const Rect r2 = minimap::rect(p, kW, kH, kAspect);
    CHECK(close_to(r2.x, r.x + kW * 0.6f, 0.5f));
    // Far past the edge: stops there.
    p = minimap::moved(p, 5000, 5000, kW, kH, kAspect);
    const Rect r3 = minimap::rect(p, kW, kH, kAspect);
    CHECK(close_to(r3.x + r3.w, kW, 0.5f) && close_to(r3.y + r3.h, kH, 0.5f));
}

static void test_scaled() {
    MapPlace p{-1, 0.5f, 0.5f, 1.0f, true};
    const Rect a = minimap::rect(p, kW, kH, kAspect);
    p = minimap::scaled(p, 1.5f, kW, kH, kAspect);
    const Rect b = minimap::rect(p, kW, kH, kAspect);
    CHECK(close_to(p.scale, 1.5f));
    CHECK(close_to(a.x + a.w / 2, b.x + b.w / 2, 0.5f) && close_to(a.y + a.h / 2, b.y + b.h / 2, 0.5f));  // about its centre
    p = minimap::scaled(p, 100.0f, kW, kH, kAspect);
    CHECK(close_to(p.scale, minimap::kMaxScale));
    // From the default place.
    MapPlace q;
    q = minimap::scaled(q, 0.75f, kW, kH, kAspect);
    CHECK(q.custom && close_to(q.scale, 0.75f));
}

static void test_parse_format() {
    MapPlace p{1, 0.25f, 0.6f, 1.75f, true};
    MapPlace q;
    CHECK(minimap::parse(minimap::format(p), q));
    CHECK(q.custom && q.side == 1 && close_to(q.mx, 0.25f, 1e-3f) && close_to(q.my, 0.6f, 1e-3f) && close_to(q.scale, 1.75f, 1e-3f));
    CHECK(minimap::parse("-1,0.1,0.9,1", q) && q.side == -1);
    // The phone's lay_land_map allowed 3.0: kept to this range.
    CHECK(minimap::parse("1,0.1,0.9,3", q) && close_to(q.scale, minimap::kMaxScale));
    MapPlace keep{1, 0.2f, 0.3f, 1.0f, true};
    CHECK(!minimap::parse("", keep));
    CHECK(!minimap::parse("0,0.1,0.1,1", keep));
    CHECK(!minimap::parse("1,0.1,0.1", keep));
    CHECK(!minimap::parse("1,0.1,0.1,1,5", keep));
    CHECK(!minimap::parse("1,0.1,0.1,-1", keep));
    CHECK(!minimap::parse("1,nan,0.1,1", keep));
    CHECK(keep.side == 1 && close_to(keep.mx, 0.2f));
    CHECK(minimap::format(MapPlace{}).empty());  // (the default: nothing saved)
}

static void test_mouse() {
    MapPlace place;
    const Rect r = minimap::rect(place, kW, kH, kAspect);
    MapMouse m;
    // Outside: not the minimap's.
    CHECK(!m.down(r.x + r.w + 10, r.y + 10, r, place, kW, kH, kAspect));
    CHECK(!m.active());
    // A click: swap.
    CHECK(m.down(r.x + r.w / 2, r.y + r.h / 2, r, place, kW, kH, kAspect));
    CHECK(m.mode() == MapMouse::Mode::Press);
    CHECK(m.move(r.x + r.w / 2 + 3, r.y + r.h / 2, place, kW, kH, kAspect) == MapAction::None);  // (under the threshold)
    CHECK(m.up() == MapAction::Swap);
    CHECK(!place.custom);
    // A drag: moved by as much as the pointer, then committed.
    const float x0 = r.x + r.w / 2, y0 = r.y + r.h / 2;
    CHECK(m.down(x0, y0, r, place, kW, kH, kAspect));
    CHECK(m.move(x0 + 200, y0 - 300, place, kW, kH, kAspect) == MapAction::Changed);
    CHECK(m.mode() == MapMouse::Mode::Drag);
    const Rect moved = minimap::rect(place, kW, kH, kAspect);
    CHECK(close_to(moved.x, r.x + 200, 0.5f) && close_to(moved.y, r.y - 300, 0.5f));
    CHECK(m.up() == MapAction::Commit);
    // A corner: resize about the centre.
    MapPlace p{-1, 0.5f, 0.5f, 1.0f, true};
    const Rect s = minimap::rect(p, kW, kH, kAspect);
    const float cx = s.x + s.w / 2, cy = s.y + s.h / 2;
    CHECK(m.down(s.x + s.w - 2, s.y + s.h - 2, s, p, kW, kH, kAspect));
    CHECK(m.mode() == MapMouse::Mode::Resize);
    const float dx = (s.x + s.w - 2) - cx, dy = (s.y + s.h - 2) - cy;
    CHECK(m.move(cx + dx * 1.5f, cy + dy * 1.5f, p, kW, kH, kAspect) == MapAction::Changed);
    CHECK(close_to(p.scale, 1.5f, 0.01f));
    const Rect s2 = minimap::rect(p, kW, kH, kAspect);
    CHECK(close_to(s2.x + s2.w / 2, cx, 0.5f) && close_to(s2.y + s2.h / 2, cy, 0.5f));
    CHECK(m.up() == MapAction::Commit);
    // Shown higher than its place (a text box under it): pressed where it is drawn, moved from its place.
    Rect shown = r;
    shown.y -= 100;
    MapPlace d;
    CHECK(m.down(shown.x + shown.w / 2, shown.y + shown.h / 2, shown, d, kW, kH, kAspect));
    CHECK(m.move(shown.x + shown.w / 2 + 40, shown.y + shown.h / 2, d, kW, kH, kAspect) == MapAction::Changed);
    CHECK(close_to(minimap::rect(d, kW, kH, kAspect).y, r.y, 0.5f));
    // Cancelled mid-drag: back where it was.
    m.cancel(d);
    CHECK(!d.custom && !m.active());
    CHECK(m.up() == MapAction::None);
}

static void test_nudged() {
    MapPlace p{-1, 0.5f, 0.5f, 1.0f, true};
    const Rect a = minimap::rect(p, kW, kH, kAspect);
    // Half a second, the stick fully right: 0.3 window heights.
    MapPlace q = minimap::nudged(p, 1, 0, 0, 0.5f, kW, kH, kAspect);
    CHECK(close_to(minimap::rect(q, kW, kH, kAspect).x, a.x + 0.3f * kH, 0.5f));
    // One second, growing: x1.8.
    q = minimap::nudged(p, 0, 0, 1, 1.0f, kW, kH, kAspect);
    CHECK(close_to(q.scale, 1.8f, 0.01f));
    q = minimap::nudged(p, 0, 0, -1, 1.0f, kW, kH, kAspect);
    CHECK(close_to(q.scale, 1.0f / 1.8f, 0.01f));
    // Nothing pushed: unchanged.
    CHECK(minimap::nudged(p, 0, 0, 0, 1.0f, kW, kH, kAspect) == p);
}

int main() {
    test_default();
    test_custom_place();
    test_clamp();
    test_moved_side();
    test_scaled();
    test_parse_format();
    test_mouse();
    test_nudged();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("minimap: all checks passed");
    return 0;
}
