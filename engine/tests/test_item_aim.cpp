// ItemAim (frontend/src/item_aim.hpp): the item-aware aiming's profiles, and the mouse's place on the touch screen
// (layout.hpp, to_ds_aim) whatever the window's shape, layout and widescreen width.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "item_aim.hpp"
#include "layout.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

using ntr::AimCtx;
using ntr::AimOut;
using ntr::AimProfile;
using ntr::AimRaw;
using ntr::AimTuning;
using ntr::ItemAim;
using ntr::TouchPoint;

void test_names_and_speeds() {
    CHECK(std::string(ntr::aim_profile_name(AimProfile::None)) == "none");
    CHECK(std::string(ntr::aim_profile_name(AimProfile::Brush)) == "brush");
    for (int i = 1; i < 5; i++) CHECK(ntr::aim_speed_px(i) > ntr::aim_speed_px(i - 1));
    CHECK(ntr::aim_speed_px(-3) == ntr::aim_speed_px(0) && ntr::aim_speed_px(9) == ntr::aim_speed_px(4));
}

// No item (profile None): nothing at all - the Host keeps the Classic pointer.
void test_none_passes_through() {
    CHECK(!ItemAim::supports(AimProfile::None));
    ItemAim aim;
    AimCtx ctx;  // (None)
    AimRaw raw;
    raw.rt = 1.0f, raw.rx = 1.0f, raw.mouse_valid = true, raw.mouse_left = true, raw.mouse_x = 30, raw.mouse_y = 40;
    for (int i = 0; i < 10; i++) {
        const AimOut out = aim.step(ctx, raw, AimTuning{});
        CHECK(!out.touch.on);
        CHECK(!out.hud.shown);
        CHECK(!out.blow && !out.suppress_move);
    }
    CHECK(aim.profile() == AimProfile::None);
}

// The mouse over the touch screen -> DS pixels, and back (aim_hud.hpp draws with from_ds): exact for any window shape
// (4:3, 16:9, 21:9, a phone held upright), layout (the touch screen alone, both), stretched or not, any widescreen
// width; in a widescreen margin x goes beyond 0..255 so a direction from it is still right.
void test_mouse_mapping_every_aspect() {
    struct Win { float w, h; };
    const Win wins[] = {{1024, 768}, {1280, 720}, {1920, 1080}, {2560, 1080}, {3440, 1440}, {1280, 800},
                        {1080, 2400}, {2400, 1080}, {800, 600}, {500, 1000}};
    const int extras[] = {0, 21, 43, 64, 96};
    const ntr::Layout layouts[] = {ntr::Layout::Bottom, ntr::Layout::Both};
    for (const Win& win : wins)
        for (int extra : extras)
            for (ntr::Layout layout : layouts)
                for (int stretch = 0; stretch < 2; stretch++) {
                    const ntr::Views v = ntr::compute_views(win.w, win.h, layout, stretch != 0, extra, 1);
                    CHECK(v.bottom_shown && v.bottom.w > 0 && v.bottom.h > 0);
                    const float pts[][2] = {{128, 96}, {0, 0}, {255, 191}, {37.5f, 150.25f}, {-float(extra), 10},
                                            {255.0f + float(extra), 180}};
                    for (const auto& p : pts) {
                        float wx = 0, wy = 0, dx = 0, dy = 0;
                        ntr::from_ds(v.bottom, extra, p[0], p[1], wx, wy);
                        ntr::to_ds_aim(v.bottom, extra, wx, wy, dx, dy);
                        CHECK(std::fabs(dx - p[0]) < 0.01f && std::fabs(dy - p[1]) < 0.01f);
                        // (inside the DS's own 256: the same pixel the stylus mapping gives)
                        if (p[0] >= 0 && p[0] < 255 && p[1] < 191) {
                            int sx = 0, sy = 0;
                            ntr::to_ds(v.bottom, extra, wx + 0.01f, wy + 0.01f, sx, sy);
                            CHECK(std::abs(sx - int(std::floor(p[0] + 0.001f))) <= 1);
                            CHECK(std::abs(sy - int(std::floor(p[1] + 0.001f))) <= 1);
                        }
                    }
                    // the screen's middle is the DS's middle whatever the margins
                    float dx = 0, dy = 0;
                    ntr::to_ds_aim(v.bottom, extra, v.bottom.x + v.bottom.w / 2, v.bottom.y + v.bottom.h / 2, dx, dy);
                    CHECK(std::fabs(dx - 128.0f) < 0.01f && std::fabs(dy - 96.0f) < 0.01f);
                }
}

// A test rig: one context, frames stepped with the input given.
struct Rig {
    ItemAim aim;
    AimCtx ctx;
    AimTuning tune;
    AimOut run(const AimRaw& r) { return aim.step(ctx, r, tune); }
    std::vector<AimOut> run(const AimRaw& r, int frames) {
        std::vector<AimOut> out;
        for (int i = 0; i < frames; i++) out.push_back(run(r));
        return out;
    }
};

AimCtx radial_ctx() {
    AimCtx c;
    c.profile = AimProfile::Radial;
    c.item_out = true;
    c.anchor_x = 128, c.anchor_y = 100, c.anchor_valid = true;
    c.origin_x = 128, c.origin_y = 96;
    c.facing_x = 0, c.facing_y = 1;  // (down the screen)
    c.radius_px = 40, c.range_px = 72;
    return c;
}

// The last frame touched in `f`, and whether the touch was unbroken until then.
int last_on(const std::vector<AimOut>& f) {
    int last = -1;
    for (int i = 0; i < int(f.size()); i++)
        if (f[i].touch.on) last = i;
    return last;
}

void test_radial_facing_and_release() {
    CHECK(ItemAim::supports(AimProfile::Radial));
    Rig r;
    r.ctx = radial_ctx();
    AimRaw raw;
    CHECK(!r.run(raw).touch.on);  // (RT not pulled: nothing, the reticle only)
    raw.rt = 1.0f;
    const AimOut o = r.run(raw);
    CHECK(o.touch == (TouchPoint{true, 128, 136}));  // the origin + the facing * the radius
    CHECK(o.suppress_move && o.hud.shown && o.hud.down);
    raw.rt = 0.0f;
    const auto f = r.run(raw, 6);
    CHECK(last_on(f) <= 1);  // (let go: up within the press's 2 frames)
    CHECK(!f.back().touch.on && !f.back().suppress_move);
}

void test_radial_stick_turns_and_is_kept() {
    Rig r;
    r.ctx = radial_ctx();
    AimRaw raw;
    raw.rt = 1.0f, raw.rx = 1.0f;
    CHECK(r.run(raw).touch == (TouchPoint{true, 168, 96}));  // (aimed right before the press)
    raw.rx = 0.0f, raw.ry = -1.0f;                           // turned up: the pen goes round, capped
    auto f = r.run(raw, 30);
    for (size_t i = 1; i < f.size(); i++) {
        CHECK(f[i].touch.on);
        CHECK(std::hypot(float(f[i].touch.x - f[i - 1].touch.x), float(f[i].touch.y - f[i - 1].touch.y)) <= 7.5f);
    }
    CHECK(f.back().touch == (TouchPoint{true, 128, 56}));
    raw.ry = 0.0f;  // the stick springs back, RT still held: the aim stays
    f = r.run(raw, 5);
    CHECK(f.back().touch == (TouchPoint{true, 128, 56}));
    raw.rt = 0.0f;  // (held there long enough for the game to see it: up at once - the shot where it was aimed)
    f = r.run(raw, 6);
    CHECK(last_on(f) == -1);
    // the next hold, the stick idle: the facing again
    raw.rt = 1.0f;
    r.run(raw, 2);
    CHECK(r.run(raw).touch == (TouchPoint{true, 128, 136}));
}

void test_radial_mouse_and_a() {
    Rig r;
    r.ctx = radial_ctx();
    AimRaw raw;
    raw.mouse_valid = true, raw.mouse_x = 128 + 30, raw.mouse_y = 96 - 40;  // (3, -4): 5 apart
    CHECK(!r.run(raw).touch.on);
    raw.mouse_left = true;
    CHECK(r.run(raw).touch == (TouchPoint{true, 152, 64}));  // the radius the mouse's way
    raw.mouse_left = false;
    r.run(raw, 6);
    // A as the use button; with the right stick idle, the left one aims
    Rig a;
    a.ctx = radial_ctx();
    AimRaw ra;
    ra.a_held = true, ra.lx = -1.0f;
    CHECK(a.run(ra).touch == (TouchPoint{true, 88, 96}));
}

void test_radial_whirlwind_blows() {
    Rig r;
    r.ctx = radial_ctx();
    r.ctx.needs_mic = true;
    r.tune.blow_frames = 30;
    AimRaw raw;
    raw.rt = 1.0f;
    r.run(raw, 5);
    raw.rt = 0.0f;
    const auto f = r.run(raw, 40);
    int blows = 0, i = 0;
    while (i < int(f.size()) && f[i].blow) {
        CHECK(f[i].touch.on);  // the pen down while it blows
        blows++, i++;
    }
    CHECK(blows == 30);
    CHECK(!f[i + 1].touch.on);
    for (const AimOut& o : f) CHECK(!o.blow || o.touch.on);
}

void test_radial_bombs_throw_and_drop() {
    Rig r;
    r.ctx = radial_ctx();
    r.ctx.throws = true;
    r.ctx.anchor_x = 100, r.ctx.anchor_y = 100;
    AimRaw raw;
    raw.rt = 1.0f, raw.rx = 1.0f;  // all the way: the reach
    auto f = r.run(raw, 12);
    for (int i = 0; i < ntr::StrokeEmitter::kTap; i++) CHECK(f[i].touch == (TouchPoint{true, 172, 100}));
    for (int i = ntr::StrokeEmitter::kTap; i < 12; i++) CHECK(!f[i].touch.on);  // (one tap a pull)
    CHECK(f[0].hud.ring && f[0].hud.ring_r == 72.0f);
    raw.rt = 0.0f, raw.rx = 0.0f, raw.lt = 1.0f;  // LT: a drop at his feet
    f = r.run(raw, 8);
    int on = 0;
    for (const AimOut& o : f)
        if (o.touch.on) {
            CHECK(o.touch == (TouchPoint{true, 100, 104}));
            on++;
        }
    CHECK(on == ntr::StrokeEmitter::kTap);
}

void test_radial_b_cancels() {
    Rig r;
    r.ctx = radial_ctx();
    AimRaw raw;
    raw.rt = 1.0f;
    r.run(raw, 4);
    raw.b_pressed = true;
    r.run(raw);
    raw.b_pressed = false;
    const auto f = r.run(raw, 8);  // RT still held: nothing until it is let go
    CHECK(last_on(f) <= 1);
    CHECK(!f.back().touch.on);
    raw.rt = 0.0f;
    r.run(raw, 3);
    raw.rt = 1.0f;
    CHECK(r.run(raw).touch.on);
}

AimCtx path_ctx() {
    AimCtx c;
    c.profile = AimProfile::Path;
    c.item_out = true;
    c.anchor_x = 100, c.anchor_y = 120, c.anchor_valid = true;
    return c;
}

// Every touch of a stroke: on, unbroken, no step past the cap (and rounding).
void check_unbroken(const std::vector<AimOut>& f, int from, int to, float cap) {
    for (int i = from; i <= to; i++) {
        CHECK(f[i].touch.on);
        if (i > from)
            CHECK(std::hypot(float(f[i].touch.x - f[i - 1].touch.x), float(f[i].touch.y - f[i - 1].touch.y)) <=
                  cap + 1.5f);
    }
}

void test_path_draws_from_link() {
    CHECK(ItemAim::supports(AimProfile::Path));
    Rig r;
    r.ctx = path_ctx();
    r.tune.trace_speed = 4.0f;
    AimRaw raw;
    CHECK(r.run(raw).hud.x == 100.0f);  // (the reticle on Link: where the pen goes down)
    raw.rt = 1.0f, raw.rx = 1.0f;
    auto f = r.run(raw, 12);
    const TouchPoint end = f[11].touch;
    CHECK(f[0].touch == (TouchPoint{true, 100, 120}));  // down on Link...
    CHECK(f[1].touch == (TouchPoint{true, 100, 120}));  // ...held there
    CHECK(f[11].touch.on && f[11].touch.y == 120 && f[11].touch.x > 120);
    for (int i = 3; i < 12; i++) CHECK(f[i].touch.x - f[i - 1].touch.x <= 6);
    CHECK(f[11].hud.trail >= 4);
    // LT held: half as fast
    Rig s;
    s.ctx = path_ctx();
    s.tune.trace_speed = 4.0f;
    AimRaw slow = raw;
    slow.lt = 1.0f;
    const auto g = s.run(slow, 12);
    CHECK(g[11].touch.x - 100 < f[11].touch.x - 100);
    // let go: it ends where it was drawn, held, then lifts
    raw.rt = 0.0f, raw.rx = 0.0f;
    f = r.run(raw, 20);
    const int l = last_on(f);
    CHECK(l >= 0 && f[l].touch == end);  // (the end shown its second frame, then up)
    check_unbroken(f, 0, l, 6.0f);
    CHECK(!f.back().touch.on && !f.back().suppress_move);
}

void test_path_mouse_whip_unbroken() {
    Rig r;
    r.ctx = path_ctx();
    AimRaw raw;
    raw.mouse_valid = true, raw.mouse_x = 100, raw.mouse_y = 120;
    r.run(raw);
    raw.mouse_left = true;
    std::vector<AimOut> f;
    // the mouse whipped across the screen and back at full speed
    const float xs[] = {250, 5, 250, 5, 128};
    for (float x : xs) {
        raw.mouse_x = x, raw.mouse_y = x * 0.5f;
        for (const AimOut& o : r.run(raw, 3)) f.push_back(o);
    }
    raw.mouse_left = false;
    for (const AimOut& o : r.run(raw, 120)) f.push_back(o);
    const int l = last_on(f);
    check_unbroken(f, 0, l, ntr::StrokeEmitter::kDefaultStep);
    CHECK(f[l].touch == (TouchPoint{true, 128, 64}));  // the release waited for the last point
}

void test_path_b_walks_back() {
    Rig r;
    r.ctx = path_ctx();
    AimRaw raw;
    raw.rt = 1.0f, raw.ry = -1.0f;
    r.run(raw, 15);
    raw.ry = 0.0f, raw.b_pressed = true;
    std::vector<AimOut> f = r.run(raw, 1);
    raw.b_pressed = false;  // (RT still held: no new stroke)
    for (const AimOut& o : r.run(raw, 30)) f.push_back(o);
    const int l = last_on(f);
    check_unbroken(f, 0, l, 6.0f);
    CHECK(f[l].touch == (TouchPoint{true, 100, 120}));  // back on Link, then up
    CHECK(!f.back().touch.on);
}

void test_path_snaps_to_target() {
    Rig r;
    r.ctx = path_ctx();
    r.ctx.target_count = 1, r.ctx.target_x[0] = 140, r.ctx.target_y[0] = 118;
    r.tune.trace_speed = 4.0f;
    AimRaw raw;
    raw.rt = 1.0f, raw.rx = 1.0f;
    const auto f = r.run(raw, 30);
    // drawn right along y 120: lined up through the target's middle, slower there - and on past it
    int near = 0, lowest = 999;
    for (const AimOut& o : f) {
        if (std::hypot(float(o.touch.x - 140), float(o.touch.y - 118)) <= 3.0f) near++;
        lowest = std::min(lowest, o.touch.y);
    }
    CHECK(near >= 2);
    CHECK(lowest <= 119);
    CHECK(f.back().touch.x > 150);  // (never held on it)
    Rig n;  // (no target: straight through)
    n.ctx = path_ctx();
    n.tune.trace_speed = 4.0f;
    const auto g = n.run(raw, 30);
    CHECK(g.back().touch.x > f.back().touch.x);
}

AimCtx reticle_ctx() {
    AimCtx c;
    c.profile = AimProfile::Reticle;
    c.item_out = true;
    c.anchor_x = 120, c.anchor_y = 100, c.anchor_valid = true;
    c.facing_x = 1, c.facing_y = 0;  // (right)
    c.range_px = 64;
    return c;
}

void test_reticle_follows_link_within_reach() {
    CHECK(ItemAim::supports(AimProfile::Reticle));
    Rig r;
    r.ctx = reticle_ctx();
    r.tune.reticle_speed = 4.0f;
    AimRaw raw;
    AimOut o = r.run(raw);
    CHECK(o.hud.x == 144.0f && o.hud.y == 100.0f);  // in front of Link
    CHECK(o.hud.ring && o.hud.ring_r == 64.0f && !o.touch.on);
    r.ctx.anchor_x = 100, r.ctx.anchor_y = 80;  // Link walks: the reticle with him
    o = r.run(raw);
    CHECK(o.hud.x == 124.0f && o.hud.y == 80.0f);
    raw.rx = 1.0f;  // pushed right for long: kept to the reach
    for (int i = 0; i < 40; i++) o = r.run(raw);
    CHECK(std::fabs(o.hud.x - 164.0f) < 0.01f && o.hud.y == 80.0f);
    CHECK(!o.touch.on && !o.suppress_move);  // (Link may walk while it aims)
}

void test_reticle_quick_tap() {
    Rig r;
    r.ctx = reticle_ctx();
    AimRaw raw;
    raw.rt = 1.0f;
    std::vector<AimOut> f = r.run(raw, 1);  // pulled and let go at once
    raw.rt = 0.0f;
    for (const AimOut& o : r.run(raw, 8)) f.push_back(o);
    int on = 0;
    for (const AimOut& o : f)
        if (o.touch.on) {
            CHECK(o.touch == (TouchPoint{true, 144, 100}));
            on++;
        }
    CHECK(on == ntr::StrokeEmitter::kTap);
    CHECK(last_on(f) == on - 1);  // (one tap, unbroken)
}

void test_reticle_tightrope_drag() {
    Rig r;
    r.ctx = reticle_ctx();
    r.tune.reticle_speed = 4.0f;
    AimRaw raw;
    raw.rt = 1.0f;
    std::vector<AimOut> f = r.run(raw, 3);  // down on the first peg (144,100)
    raw.ry = 1.0f;                          // drawn down to the next
    for (const AimOut& o : r.run(raw, 10)) f.push_back(o);
    raw.ry = 0.0f, raw.rt = 0.0f;
    for (const AimOut& o : r.run(raw, 20)) f.push_back(o);
    CHECK(f[0].touch == (TouchPoint{true, 144, 100}));
    const int l = last_on(f);
    check_unbroken(f, 0, l, 6.0f);
    CHECK(f[l].touch.x == 144 && f[l].touch.y >= 130);  // let go where it was drawn to
    bool marked = false;
    for (const AimOut& o : f)
        if (o.hud.mark) marked = o.hud.mark_x == 144.0f && o.hud.mark_y == 100.0f;
    CHECK(marked);  // the first peg shown while drawing
    const AimOut after = r.run(raw);
    CHECK(after.hud.x == 144.0f && after.hud.y == float(f[l].touch.y));  // (the reticle stays at the end)
}

void test_reticle_hammer_holds_still() {
    Rig r;
    r.ctx = reticle_ctx();
    r.ctx.hold_charges = true;
    AimRaw raw;
    raw.rt = 1.0f;
    r.run(raw, 2);
    raw.rx = -1.0f;  // (the stick does not drag a charge)
    for (const AimOut& o : r.run(raw, 20)) CHECK(o.touch == (TouchPoint{true, 144, 100}));
}

void test_reticle_lt_and_b() {
    Rig r;
    r.ctx = reticle_ctx();
    AimRaw raw;
    raw.lt = 1.0f;  // no targets: a tap just in front of Link
    auto f = r.run(raw, 8);
    int on = 0;
    for (const AimOut& o : f)
        if (o.touch.on) {
            CHECK(o.touch == (TouchPoint{true, 136, 100}));
            on++;
        }
    CHECK(on == ntr::StrokeEmitter::kTap);
    raw.lt = 0.0f;
    r.run(raw, 3);
    r.ctx.target_count = 2;  // targets: the reticle to the nearest
    r.ctx.target_x[0] = 30, r.ctx.target_y[0] = 30, r.ctx.target_x[1] = 160, r.ctx.target_y[1] = 110;
    raw.lt = 1.0f;
    f = r.run(raw, 2);
    CHECK(!f[0].touch.on && f[1].hud.x == 160.0f && f[1].hud.y == 110.0f);
    // B while dragging: back to where it went down, then up
    Rig b;
    b.ctx = reticle_ctx();
    AimRaw rb;
    rb.rt = 1.0f;
    b.run(rb, 3);
    rb.ry = -1.0f;
    b.run(rb, 8);
    rb.ry = 0.0f, rb.b_pressed = true;
    std::vector<AimOut> g = b.run(rb, 1);
    rb.b_pressed = false;
    for (const AimOut& o : b.run(rb, 20)) g.push_back(o);
    const int l = last_on(g);
    CHECK(l >= 0 && g[l].touch == (TouchPoint{true, 144, 100}));
}

void test_reticle_mouse_click() {
    Rig r;
    r.ctx = reticle_ctx();
    AimRaw raw;
    raw.mouse_valid = true, raw.mouse_x = 200, raw.mouse_y = 40;  // (anywhere on the screen: beyond the reach too)
    CHECK(r.run(raw).hud.x == 200.0f);
    raw.mouse_left = true;
    std::vector<AimOut> f = r.run(raw, 1);
    raw.mouse_left = false;
    for (const AimOut& o : r.run(raw, 8)) f.push_back(o);
    int on = 0;
    for (const AimOut& o : f)
        if (o.touch.on) {
            CHECK(o.touch == (TouchPoint{true, 200, 40}));
            on++;
        }
    CHECK(on == ntr::StrokeEmitter::kTap);
}

AimCtx brush_ctx() {
    AimCtx c = reticle_ctx();
    c.profile = AimProfile::Brush;
    return c;
}

void test_brush_paints_and_lifts() {
    CHECK(ItemAim::supports(AimProfile::Brush));
    Rig r;
    r.ctx = brush_ctx();
    r.tune.reticle_speed = 4.0f;
    AimRaw raw;
    raw.rt = 1.0f;
    std::vector<AimOut> f = r.run(raw, 2);
    CHECK(f[0].touch == (TouchPoint{true, 144, 100}) && f[0].suppress_move);  // (Link stands while it paints)
    raw.rx = -1.0f;  // painted left, under Link and past him
    for (const AimOut& o : r.run(raw, 15)) f.push_back(o);
    CHECK(f.back().hud.trail >= 5);
    raw.rx = 0.0f, raw.rt = 0.0f;
    for (const AimOut& o : r.run(raw, 10)) f.push_back(o);
    const int l = last_on(f);
    check_unbroken(f, 0, l, 6.0f);
    CHECK(f[l].touch.x <= 144 - 50 && f[l].touch.y == 100);
    CHECK(!f.back().touch.on && f.back().hud.trail == 0);
    // with move_while_down the stick still walks him
    Rig w;
    w.ctx = brush_ctx();
    w.ctx.move_while_down = true;
    AimRaw rw;
    rw.rt = 1.0f;
    CHECK(w.run(rw).touch.on && !w.run(rw).suppress_move);
}

void test_brush_self_lift_and_b() {
    Rig r;
    r.ctx = brush_ctx();
    AimRaw raw;
    raw.lt = 1.0f;  // Self-Lift: just under his feet
    auto f = r.run(raw, 8);
    int on = 0;
    for (const AimOut& o : f)
        if (o.touch.on) {
            CHECK(o.touch == (TouchPoint{true, 120, 106}));
            on++;
        }
    CHECK(on == ntr::StrokeEmitter::kTap);
    raw.lt = 0.0f;
    r.run(raw, 3);
    raw.rt = 1.0f, raw.ry = 1.0f;
    r.run(raw, 10);
    raw.b_pressed = true;  // B: up where it is (RT still held: no new stroke)
    f = r.run(raw, 1);
    raw.b_pressed = false;
    for (const AimOut& o : r.run(raw, 10)) f.push_back(o);
    CHECK(last_on(f) <= ntr::StrokeEmitter::kEndHold);
    CHECK(!f.back().touch.on);
}

// The Item hold setting's Toggle (ItemHold): a press latches L or R for the game, the next press lets it go, and so
// does Link not moving for a while; Hold changes nothing.
void test_item_hold_toggle() {
    constexpr uint32_t kL = 1u << 9, kR = 1u << 8, kA = 1u << 0, kItem = kL | kR;
    ntr::ItemHold h;
    uint32_t held = kL, pressed = kL;
    h.step(false, true, kItem, held, pressed);  // Hold: as the buttons are
    CHECK(held == kL && pressed == kL && !h.latched());
    h.step(true, true, kItem, held = kR, pressed = kR);  // Toggle: R pressed...
    CHECK(held == kR && pressed == kR && h.latched());   // (the game sees its press once)
    h.step(true, true, kItem, held = kA, pressed = kA);  // ...and let go: still held for the game
    CHECK(held == (kA | kR) && pressed == kA);
    for (int i = 0; i < 5; i++) h.step(true, true, kItem, held = 0, pressed = 0);
    CHECK(held == kR);
    h.step(true, true, kItem, held = kR, pressed = kR);  // pressed again: let go (no second press for the game)
    CHECK(!h.latched() && held == kR && pressed == 0);
    h.step(true, true, kItem, held = 0, pressed = 0);
    CHECK(held == 0);
    // Link not free a moment (the item's own action): kept; long (a screen, a talk): let go
    h.step(true, true, kItem, held = kL, pressed = kL);
    for (int i = 0; i < ntr::ItemHold::kLetGo; i++) h.step(true, false, kItem, held = 0, pressed = 0);
    CHECK(h.latched() && held == kL);
    h.step(true, false, kItem, held = 0, pressed = 0);
    CHECK(!h.latched() && held == 0);
    // (a press while he cannot move latches nothing)
    h.step(true, false, kItem, held = kL, pressed = kL);
    CHECK(!h.latched());
    // the setting back to Hold: let go at once
    h.step(true, true, kItem, held = kL, pressed = kL);
    h.step(false, true, kItem, held = 0, pressed = 0);
    CHECK(!h.latched() && held == 0);
}

}  // namespace

int main() {
    test_names_and_speeds();
    test_none_passes_through();
    test_mouse_mapping_every_aspect();
    test_radial_facing_and_release();
    test_radial_stick_turns_and_is_kept();
    test_radial_mouse_and_a();
    test_radial_whirlwind_blows();
    test_radial_bombs_throw_and_drop();
    test_radial_b_cancels();
    test_path_draws_from_link();
    test_path_mouse_whip_unbroken();
    test_path_b_walks_back();
    test_path_snaps_to_target();
    test_reticle_follows_link_within_reach();
    test_reticle_quick_tap();
    test_reticle_tightrope_drag();
    test_reticle_hammer_holds_still();
    test_reticle_lt_and_b();
    test_reticle_mouse_click();
    test_brush_paints_and_lifts();
    test_brush_self_lift_and_b();
    test_item_hold_toggle();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("item_aim: all tests passed");
    return 0;
}
