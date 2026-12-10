// The controller's pointer (frontend/src/pointer.hpp): on demand with the right stick, its speed setting, and what it
// takes from the game. (The plain form - up while Link cannot move - is tested by each game's test_actions.cpp.)
#include <cstdint>
#include <cstdio>

#include "ntr/runtime.hpp"
#include "pointer.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using ntr::Pointer;

namespace {
Pointer::Input idle(bool needed = false) {
    Pointer::Input in;
    in.needed = needed;
    return in;
}
Pointer::Input right(float x, float y) {
    Pointer::Input in;
    in.right_x = x, in.right_y = y;
    return in;
}
}  // namespace

// The right stick brings it up where it is not needed, and moves it; a while unused, it goes again.
static void test_summon_idle() {
    Pointer p;
    p.step(idle());
    CHECK(!p.shown());
    p.step(right(0.1f, 0.0f));  // (resting: not pushed)
    CHECK(!p.shown());
    p.step(right(1.0f, 0.0f));
    CHECK(p.shown() && p.summoned() && p.x() > 128.0f);
    for (int i = 0; i < Pointer::kSummonIdleFrames - 1; i++) p.step(idle());
    CHECK(p.shown());
    p.step(idle());
    CHECK(!p.shown() && !p.summoned());
    // (used meanwhile: the wait starts again)
    p.step(right(1.0f, 0.0f));
    for (int i = 0; i < 100; i++) p.step(idle());
    Pointer::Input a = idle();
    a.held = ntr::KeyA, a.pressed = ntr::KeyA;
    CHECK(p.step(a).on);  // (A touches where it is)
    for (int i = 0; i < 100; i++) p.step(idle());
    CHECK(p.shown());
}

// B puts the summoned pointer away (it touches no back arrow then); where it is needed B is the back arrow.
static void test_summon_b() {
    Pointer p;
    p.step(right(0.0f, 1.0f));
    Pointer::Input b = idle();
    b.pressed = ntr::KeyB;
    CHECK(!p.step(b).on && !p.shown());
    Pointer q;
    Pointer::Input nb = idle(true);
    nb.pressed = ntr::KeyB;
    const Pointer::Touch t = q.step(nb);
    CHECK(q.shown() && t.on && t.x == Pointer::kBackX && t.y == Pointer::kBackY);
}

// Not allowed (Touch controls, the train's camera): the right stick does nothing; taken away, it goes.
static void test_summon_blocked() {
    Pointer p;
    Pointer::Input in = right(1.0f, 0.0f);
    in.can_summon = false;
    p.step(in);
    CHECK(!p.shown());
    p.step(right(1.0f, 0.0f));
    CHECK(p.shown());
    Pointer::Input off = idle();
    off.can_summon = false;
    p.step(off);
    CHECK(!p.shown());
}

// Needed as it is up on demand: it stays as long as it is needed, then goes at once.
static void test_summon_then_needed() {
    Pointer p;
    p.step(right(1.0f, 0.0f));
    p.step(idle(true));
    CHECK(p.shown() && !p.summoned());
    for (int i = 0; i < Pointer::kSummonIdleFrames + 10; i++) p.step(idle(true));
    CHECK(p.shown());
    p.step(idle(false));
    CHECK(!p.shown());
}

// Where it is needed both sticks move it (added, as far as one stick pushed all the way).
static void test_both_sticks() {
    Pointer p;
    Pointer::Input in = idle(true);
    in.right_x = 1.0f;
    p.step(in);
    const float by_right = p.x() - 128.0f;
    CHECK(by_right > 4.9f && by_right < 5.1f);
    Pointer q;
    Pointer::Input both = idle(true);
    both.stick_x = 1.0f, both.right_x = 1.0f;
    q.step(both);
    CHECK(q.x() - 128.0f > 4.9f && q.x() - 128.0f < 5.1f);  // (not twice as fast)
}

// The Pointer speed setting: Slow, Normal and Fast move it 60, 100 and 160 % as far.
static void test_speed() {
    float moved[3] = {};
    for (int s = 0; s < 3; s++) {
        Pointer p;
        p.set_speed(s);
        Pointer::Input in = idle(true);
        in.stick_x = 1.0f;
        p.step(in);
        moved[s] = p.x() - 128.0f;
    }
    CHECK(moved[0] > 2.9f && moved[0] < 3.1f);
    CHECK(moved[1] > 4.9f && moved[1] < 5.1f);
    CHECK(moved[2] > 7.9f && moved[2] < 8.1f);
    Pointer d;
    d.set_speed(2);
    Pointer::Input dp = idle(true);
    dp.held = ntr::KeyRight;
    d.step(dp);
    CHECK(d.x() - 128.0f > 2.3f && d.x() - 128.0f < 2.5f);  // (the D-pad: 1.5 x 1.6)
    d.set_speed(9);
    CHECK(d.speed() == 2);
}

// Its buttons: the game must not see these while it is up (main.cpp takes them away).
static void test_keys() {
    CHECK((Pointer::kKeys & ntr::KeyA) && (Pointer::kKeys & ntr::KeyB) && (Pointer::kKeys & ntr::KeyLeft));
    CHECK(!(Pointer::kKeys & (ntr::KeyL | ntr::KeyR | ntr::KeyX | ntr::KeyY | ntr::KeyStart | ntr::KeySelect)));
}

int main() {
    test_summon_idle();
    test_summon_b();
    test_summon_blocked();
    test_summon_then_needed();
    test_both_sticks();
    test_speed();
    test_keys();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("pointer: all checks passed\n");
    return 0;
}
