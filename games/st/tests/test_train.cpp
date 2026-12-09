// The train's controls (frontend/src/st_train.cpp): gears with the reverse detent, the queued rail switch, the
// whistle, the view, and reading the game's train back.
#include <cstdint>
#include <cstdio>
#include <map>

#include "st_train.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace st::train;

namespace {
ntr::VehicleIntent none() { return {}; }
ntr::VehicleIntent gear(int step) {
    ntr::VehicleIntent i;
    i.gear_step = step;
    return i;
}
ntr::VehicleIntent sw(int dir) {
    ntr::VehicleIntent i;
    i.switch_dir = dir;
    return i;
}
// Plays the sequence out (as the frontend does, one step a frame), returning its first and last touch.
struct Played {
    ntr::TouchPoint first, last;
    int frames = 0;
};
Played play(ntr::TouchSeq& seq) {
    Played p;
    int x = 0, y = 0;
    while (seq.busy()) {
        const bool on = seq.step(x, y);
        const ntr::TouchPoint t{on, x, y};
        if (on && !p.first.on) p.first = t;
        if (on) p.last = t;
        p.frames++;
    }
    return p;
}
// Frames with no input (the sequence stepped meanwhile), the game's state as given.
void idle(Train& t, ntr::TouchSeq& seq, const Readback& rb, int frames) {
    ntr::TouchPoint look;
    for (int i = 0; i < frames; i++) {
        int x, y;
        seq.step(x, y);
        t.step(none(), rb, seq, look);
    }
}
}  // namespace

// Without read back: each press is one notch, dragged from the last notch to the next.
static void test_gear_steps() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    const Readback rb;
    t.step(gear(+1), rb, seq, look);
    Played p = play(seq);
    CHECK(p.first.on && p.first.x == kLeverX && p.first.y == kNotchY[kStop]);
    CHECK(p.last.x == kLeverX && p.last.y == kNotchDragY[kSlow]);
    CHECK(t.gear() == kSlow);
    t.step(gear(+1), rb, seq, look);
    p = play(seq);
    CHECK(p.first.y == kNotchY[kSlow] && p.last.y == kNotchDragY[kFast]);
    t.step(gear(+1), rb, seq, look);  // (top notch: nothing)
    CHECK(!seq.busy() && t.gear() == kFast);
}

// Two presses while the first drag runs: the second waits, then drags on from where the first ended.
static void test_gear_quick_presses() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    Readback rb;
    rb.valid = true, rb.gear = kFast;
    t.step(none(), rb, seq, look);
    t.step(gear(-1), rb, seq, look);
    CHECK(seq.busy());
    int x, y;
    seq.step(x, y);
    rb.gear = kSlow;  // (the game took the first)
    t.step(gear(-1), rb, seq, look);
    CHECK(t.target() == kStop);
    while (seq.busy()) seq.step(x, y);
    t.step(none(), rb, seq, look);
    // (the first drag ended; the second starts on the slow notch)
    CHECK(seq.busy());
    Played p = play(seq);
    CHECK(p.first.y == kNotchY[kSlow] && p.last.y == kNotchDragY[kStop]);
}

// The detent: stepping down to Stop stops there; a press soon after is eaten, one after a pause reverses. From rest
// (a trip's start) one press reverses.
static void test_reverse_detent() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    const Readback rb;
    CHECK(!t.hud().reverse_armed);  // (at rest: no cue)
    t.step(gear(+1), rb, seq, look);
    play(seq);
    t.step(gear(-1), rb, seq, look);  // slow -> stop
    play(seq);
    CHECK(t.gear() == kStop && !t.hud().reverse_armed);
    t.step(gear(-1), rb, seq, look);  // too soon: eaten
    CHECK(!seq.busy() && t.gear() == kStop);
    idle(t, seq, rb, kDetentFrames);
    CHECK(t.hud().reverse_armed);
    Train v;  // (the cue goes after a while; the detent stays open)
    v.step(gear(+1), rb, seq, look);
    play(seq);
    v.step(gear(-1), rb, seq, look);
    play(seq);
    idle(v, seq, rb, kDetentCueFrames + 1);
    CHECK(!v.hud().reverse_armed);
    v.step(gear(-1), rb, seq, look);
    play(seq);
    CHECK(v.gear() == kReverse);
    t.step(gear(-1), rb, seq, look);
    Played p = play(seq);
    CHECK(t.gear() == kReverse && p.last.y == kNotchDragY[kReverse]);
    CHECK(t.hud().gear == -1);
    // Off: straight through.
    Train u;
    u.options().reverse_detent = false;
    u.step(gear(+1), rb, seq, look);
    play(seq);
    u.step(gear(-1), rb, seq, look);
    play(seq);
    u.step(gear(-1), rb, seq, look);
    play(seq);
    CHECK(u.gear() == kReverse);
}

// Read back: a gear the game did not take is tried once more, then left; a gear the game changes itself is followed.
static void test_gear_readback() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    Readback rb;
    rb.valid = true, rb.gear = kStop;
    t.step(gear(+1), rb, seq, look);
    play(seq);
    t.step(none(), rb, seq, look);  // still Stop: again
    CHECK(seq.busy());
    play(seq);
    t.step(none(), rb, seq, look);  // and again not: given up
    CHECK(!seq.busy() && t.target() == kStop);
    rb.gear = kFast;  // (the game's own change)
    t.step(none(), rb, seq, look);
    CHECK(t.gear() == kFast && t.hud().gear == 2 && !seq.busy());
}

// The switch: queued until the handle is up, slid from the far side; the same way again cancels.
static void test_switch_queue() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    Readback rb;
    rb.valid = true, rb.gear = kFast;
    t.step(sw(+1), rb, seq, look);
    CHECK(!seq.busy() && t.queued_switch() == 1 && t.hud().queued_switch == 1);
    t.step(sw(+1), rb, seq, look);
    CHECK(t.queued_switch() == 0);
    t.step(sw(-1), rb, seq, look);
    idle(t, seq, rb, 30);
    CHECK(!seq.busy() && t.queued_switch() == -1);
    rb.switch_shown = true;
    t.step(none(), rb, seq, look);
    Played p = play(seq);
    CHECK(p.first.x == kSwitchRightX && p.first.y == kSwitchY && p.last.x == kSwitchLeftX);
    CHECK(t.queued_switch() == 0);
    // Not queued (the setting off, or nothing to read back): at once.
    Train u;
    u.step(sw(+1), Readback{}, seq, look);
    p = play(seq);
    CHECK(p.first.x == kSwitchLeftX && p.last.x == kSwitchRightX);
}

// The whistle: the cord pulled from the top, held as long as the button.
static void test_whistle() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    const Readback rb;
    ntr::VehicleIntent w;
    w.whistle = w.whistle_pressed = true;
    t.step(w, rb, seq, look);
    int x, y, held = 0;
    CHECK(seq.step(x, y) && x == kCordX && y == kCordTopY);
    w.whistle_pressed = false;
    for (int i = 0; i < 60; i++) {
        if (seq.step(x, y) && y == kCordPulledY) held++;
        t.step(w, rb, seq, look);
    }
    CHECK(held >= 50);
    t.step(none(), rb, seq, look);
    Played p = play(seq);
    CHECK(p.frames <= 6);  // (let go: what is queued runs out)
}

// A tap on the view (the touch zones): a tap there for the game, after what is queued; the whistle pulled again after.
static void test_tap() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    const Readback rb;
    ntr::VehicleIntent f;
    f.fire_pressed = f.fire = true;  // (the mouse's button alone: no aim, nothing)
    t.step(f, rb, seq, look);
    CHECK(!seq.busy());
    f.aim_valid = true, f.aim_x = 140, f.aim_y = 70;
    t.step(f, rb, seq, look);
    Played p = play(seq);
    CHECK(p.first.x == 140 && p.first.y == 70 && p.last.x == 140 && p.frames == 3);
    // While the cord is held: let go, the tap, the cord pulled again from the top.
    ntr::VehicleIntent w;
    w.whistle = w.whistle_pressed = true;
    t.step(w, rb, seq, look);
    w.whistle_pressed = false;
    int x, y;
    for (int i = 0; i < 20; i++) seq.step(x, y), t.step(w, rb, seq, look);
    ntr::VehicleIntent wf = w;
    wf.fire_pressed = wf.fire = wf.aim_valid = true, wf.aim_x = 60, wf.aim_y = 90;
    t.step(wf, rb, seq, look);
    bool lifted = false, tapped = false, repulled = false;
    for (int i = 0; i < 40; i++) {
        const bool on = seq.step(x, y);
        if (!on && !tapped) lifted = true;
        if (on && x == 60 && y == 90) {
            CHECK(lifted);
            tapped = true;
        }
        if (on && tapped && x == kCordX && y == kCordTopY) repulled = true;
        t.step(w, rb, seq, look);
    }
    CHECK(tapped && repulled);
}

// The view: the stronger way of the stick to that edge; nothing while a gesture runs; a gesture after it lifts first.
static void test_look() {
    Train t;
    ntr::TouchSeq seq;
    ntr::TouchPoint look;
    const Readback rb;
    ntr::VehicleIntent c;
    c.cam_dx = -3, c.cam_dy = 1;
    t.step(c, rb, seq, look);
    CHECK(look.on && look.x == kLookLeft[0] && look.y == kLookLeft[1]);
    c.cam_dx = 0.1f, c.cam_dy = 4;
    t.step(c, rb, seq, look);
    CHECK(look.on && look.x == kLookDown[0] && look.y == kLookDown[1]);
    c.cam_dy = 0.2f;
    t.step(c, rb, seq, look);
    CHECK(!look.on);
    c.cam_dy = -2, c.gear_step = 1;
    t.step(c, rb, seq, look);  // (the drag queued first: no view this frame)
    CHECK(!look.on && seq.busy());
    ntr::TouchSeq s2;
    Train u;
    ntr::VehicleIntent l;
    l.cam_dx = 5;
    u.step(l, rb, s2, look);
    u.step(gear(+1), rb, s2, look);
    int x, y;
    CHECK(!s2.step(x, y));  // (lifted for a frame first)
    CHECK(s2.step(x, y) && x == kLeverX);
}

// Reading the game: the train's pointer and the controller's signature, else nothing.
static void test_read() {
    const Addresses a = addresses_for("BKIE", 0);
    CHECK(a.train_ptr == 0x0213F558 && a.ctrl_offset == 0x80);
    CHECK(addresses_for("BKIP", 0).train_ptr == 0 && addresses_for("BKIP", 1).train_ptr == 0);
    std::map<uint32_t, uint32_t> mem;
    auto peek = [&](uint32_t addr) { return mem.count(addr) ? mem[addr] : 0u; };
    CHECK(!read(a, peek).valid);
    const uint32_t c = 0x022C9DAC;
    mem[a.train_ptr] = c - 0x80;
    CHECK(!read(a, peek).valid);  // (no signature)
    mem[c + 0x0C] = c + 0x10;
    mem[c + 0x1FC] = kSlow;
    mem[c + 0x354] = 0x00000001;
    mem[c + 0x33C] = 4;
    Readback r = read(a, peek);
    CHECK(r.valid && r.gear == kSlow && r.switch_shown && r.whistling);
    mem[c + 0x1FC] = 7;
    CHECK(!read(a, peek).valid);
    mem[c + 0x1FC] = kFast;
    mem[a.train_ptr] = 0xE8BD8010;  // (on foot: the overlay's place holds code)
    CHECK(!read(a, peek).valid);
    CHECK(!read(Addresses{}, peek).valid);
}

int main() {
    test_gear_steps();
    test_gear_quick_presses();
    test_reverse_detent();
    test_gear_readback();
    test_switch_queue();
    test_whistle();
    test_tap();
    test_look();
    test_read();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("train: all checks passed\n");
    return 0;
}
