// LidPulse: the one-tap lid (ntr::pulse_lid_close), stepped once per emulated frame, and how it combines with the
// held lid (ntr::set_lid_closed) as the runtime's end_frame applies them.
#include <cstdio>
#include <thread>
#include <vector>

#include "lid_pulse.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

// How many frames in a row, from now, the pulse holds the lid closed.
int closed_frames(ntr::LidPulse& p, int max = 1000) {
    int n = 0;
    while (n < max && p.step()) n++;
    return n;
}

void test_idle_is_open() {
    ntr::LidPulse p;
    CHECK(!p.step());
    CHECK(p.left() == 0);
}

void test_pulse_closes_for_exactly_n_frames() {
    for (int n : {2, 12, 30, 90}) {
        ntr::LidPulse p;
        p.start(n);
        CHECK(closed_frames(p) == n);
        CHECK(!p.step());  // open again, and stays open
        CHECK(!p.step());
    }
}

void test_short_pulse_has_a_minimum() {
    ntr::LidPulse p;
    p.start(0);
    CHECK(closed_frames(p) == ntr::LidPulse::kMinFrames);
    p.start(-5);
    CHECK(closed_frames(p) == ntr::LidPulse::kMinFrames);
}

void test_repeated_taps_extend_never_shorten() {
    ntr::LidPulse p;
    p.start(12);
    for (int i = 0; i < 5; i++) CHECK(p.step());  // 7 left
    p.start(12);                                  // a second tap: 12 from now
    CHECK(closed_frames(p) == 12);

    p.start(30);
    for (int i = 0; i < 5; i++) CHECK(p.step());  // 25 left
    p.start(4);                                   // a shorter pulse does not cut a longer one short
    CHECK(closed_frames(p) == 25);
}

void test_or_with_held_lid() {
    // end_frame: closed = held || pulse. A hold outlasting the pulse keeps it shut; a pulse outlasting a short hold too.
    ntr::LidPulse p;
    std::vector<bool> closed;
    p.start(10);
    for (int f = 0; f < 40; f++) {
        const bool held = f >= 5 && f < 25;
        const bool pulse = p.step();
        closed.push_back(held || pulse);
    }
    for (int f = 0; f < 40; f++) CHECK(closed[size_t(f)] == (f < 25));

    ntr::LidPulse q;
    q.start(20);
    int shut = 0;
    for (int f = 0; f < 40; f++) {
        const bool held = f < 3;
        const bool pulse = q.step();  // (stepped every frame, held or not, as end_frame does)
        if (held || pulse) shut++;
    }
    CHECK(shut == 20);
}

void test_taps_from_another_thread() {
    // The frontend's thread taps while the emulation steps: the pulse never runs longer than the last tap asked.
    ntr::LidPulse p;
    std::thread tapper([&] {
        for (int i = 0; i < 2000; i++) p.start(8);
    });
    for (int i = 0; i < 4000; i++) {
        p.step();
        CHECK(p.left() >= 0 && p.left() <= 8);
    }
    tapper.join();
    CHECK(closed_frames(p, 100) <= 8);
    CHECK(!p.step());
}

}  // namespace

int main() {
    test_idle_is_open();
    test_pulse_closes_for_exactly_n_frames();
    test_short_pulse_has_a_minimum();
    test_repeated_taps_extend_never_shorten();
    test_or_with_held_lid();
    test_taps_from_another_thread();
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("lid_pulse: all tests passed\n");
    return 0;
}
