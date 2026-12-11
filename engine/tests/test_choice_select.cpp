// The dialogue choice selector (frontend/src/choice_select.hpp): finding the answers among the text boxes, Up / Down,
// A's tap, and the keys kept from the game.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "choice_select.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using ntr::ChoiceBox;
using ntr::ChoiceSelect;

namespace {
// Spirit Tracks's "Do you want to hear how to drive the train again?": two answer bubbles on the right, the
// question's two lines below them.
const ChoiceBox kQuestion{8, 136, 248, 176};
const ChoiceBox kGood{152, 72, 248, 88};
const ChoiceBox kYeah{152, 104, 248, 120};

std::vector<ChoiceBox> answers() { return {kGood, kYeah}; }

void find() {
    // The two answers, top first, whatever order the game drew them in.
    std::vector<ChoiceBox> got = ntr::find_choices({kQuestion, kYeah, kGood});
    CHECK(got.size() == 2);
    if (got.size() == 2) CHECK(got[0].y0 == kGood.y0 && got[1].y0 == kYeah.y0);
    // Right edges lined up, widths differing (Phantom Hourglass's "Yes" / "No" sized to their words).
    got = ntr::find_choices({{200, 60, 248, 76}, {184, 84, 248, 100}});
    CHECK(got.size() == 2);
    // Side by side.
    got = ntr::find_choices({{40, 150, 100, 166}, {140, 150, 200, 166}});
    CHECK(got.size() == 2);
    if (got.size() == 2) CHECK(got[0].x0 == 40);
    // The question alone, or one line of it: no answers.
    CHECK(ntr::find_choices({kQuestion}).empty());
    CHECK(ntr::find_choices({kQuestion, kGood}).empty());
    // Not lined up, or of other heights: not a set.
    CHECK(ntr::find_choices({{20, 40, 80, 56}, {150, 80, 230, 96}}).empty());
    CHECK(ntr::find_choices({{150, 40, 230, 56}, {150, 64, 230, 88}}).empty());
    // A long list (a menu): no.
    CHECK(ntr::find_choices({{20, 20, 100, 36}, {20, 40, 100, 56}, {20, 60, 100, 76}, {20, 80, 100, 96},
                             {20, 100, 100, 116}}).empty());
    // Two sets: unclear, no.
    CHECK(ntr::find_choices({kGood, kYeah, {8, 20, 60, 36}, {8, 44, 60, 60}}).empty());
    // A box drawn twice in a frame is one.
    CHECK(ntr::find_choices({kGood, kGood, kYeah}).size() == 2);
    // The question needed: here (on this screen or the other one), or not.
    CHECK(ntr::find_choices({kGood, kYeah}, 0, true).empty());
    CHECK(ntr::find_choices({kGood, kYeah}, 1, true).size() == 2);
    CHECK(ntr::find_choices({kQuestion, kGood, kYeah}, 0, true).size() == 2);
}

// Steps `frames` frames with the answers up and nothing pressed.
void idle(ChoiceSelect& c, int frames) {
    for (int i = 0; i < frames; i++) c.step(answers(), 0, 0);
}

void select_and_tap() {
    ChoiceSelect c;
    ChoiceSelect::Out o = c.step(answers(), 0, 0);
    CHECK(o.active && !o.touch && c.index() == 0);
    // A right as the answers come (mashing through the text): nothing chosen, and the game does not see it.
    o = c.step(answers(), ntr::KeyA, ntr::KeyA);
    CHECK(!o.touch && (o.keys & ntr::KeyA));
    idle(c, ChoiceSelect::kArmFrames);
    // Down: the second; Down again: still the second (no wrapping); Up: the first; Down.
    o = c.step(answers(), ntr::KeyDown, ntr::KeyDown);
    CHECK(c.index() == 1 && (o.keys & ntr::KeyDown));
    c.step(answers(), 0, 0);
    c.step(answers(), ntr::KeyDown, ntr::KeyDown);
    CHECK(c.index() == 1);
    c.step(answers(), ntr::KeyUp, ntr::KeyUp);
    CHECK(c.index() == 0);
    c.step(answers(), ntr::KeyDown, ntr::KeyDown);
    ChoiceBox h;
    CHECK(c.highlighted(h) && h.y0 == kYeah.y0);
    // A: a tap on "Yeah." for kTapFrames frames, then the stylus up; A held meanwhile is not the game's.
    o = c.step(answers(), ntr::KeyA, ntr::KeyA);
    CHECK(o.touch && o.x == 200 && o.y == 112 && (o.keys & ntr::KeyA));
    for (int i = 1; i < ChoiceSelect::kTapFrames; i++) {
        o = c.step({}, ntr::KeyA, 0);  // (the answers gone already: the tap goes on)
        CHECK(o.touch && o.x == 200 && o.y == 112);
    }
    o = c.step({}, ntr::KeyA, 0);
    CHECK(!o.touch && (o.keys & ntr::KeyA));
    // Still held after the selector went: still not the game's, until let go.
    o = c.step({}, ntr::KeyA, 0);
    CHECK(!o.active && (o.keys & ntr::KeyA));
    o = c.step({}, 0, 0);
    o = c.step({}, ntr::KeyA, ntr::KeyA);
    CHECK(o.keys == 0);  // (a new press, no selector: the game's)
}

void stick() {
    ChoiceSelect c;
    idle(c, 1);
    // Pushed down: one step, however long it stays; back, then down again: another.
    c.step(answers(), 0, 0, 0.0f, 0.9f);
    c.step(answers(), 0, 0, 0.0f, 0.9f);
    CHECK(c.index() == 1);
    c.step(answers(), 0, 0, 0.0f, 0.0f);
    c.step(answers(), 0, 0, 0.0f, -0.9f);
    CHECK(c.index() == 0);
    // Side by side: the stick's X.
    ChoiceSelect r;
    const std::vector<ChoiceBox> row{{40, 150, 100, 166}, {140, 150, 200, 166}};
    r.step(row, 0, 0);
    r.step(row, 0, 0, 0.0f, 0.9f);
    CHECK(r.index() == 0);
    r.step(row, 0, 0, 0.9f, 0.0f);
    CHECK(r.index() == 1);
}

void lost() {
    ChoiceSelect c;
    idle(c, 2);
    c.step(answers(), ntr::KeyDown, ntr::KeyDown);
    // A few frames without the answers (a frame's text not drawn): still up, still the second.
    for (int i = 0; i < ChoiceSelect::kLostFrames; i++) CHECK(c.step({}, 0, 0).active);
    CHECK(c.step(answers(), 0, 0).active && c.index() == 1);
    // Gone for good: down, and the keys are the game's again.
    for (int i = 0; i <= ChoiceSelect::kLostFrames; i++) c.step({}, 0, 0);
    const ChoiceSelect::Out o = c.step({}, ntr::KeyDown, ntr::KeyDown);
    CHECK(!o.active && o.keys == 0);
    // A key held when the answers come is kept from the game until let go, and is no press for them.
    ChoiceSelect d;
    ChoiceSelect::Out p = d.step(answers(), ntr::KeyDown, 0);
    CHECK(d.index() == 0 && (p.keys & ntr::KeyDown));
    // Not the selector's keys: the game's.
    p = d.step(answers(), ntr::KeyB | ntr::KeyL, ntr::KeyB);
    CHECK((p.keys & (ntr::KeyB | ntr::KeyL)) == 0);
}
// Phantom Hourglass's Yes / No (as logged in game: "Eh? You want to leave this island?"): the question's box and one
// box beside it with an answer on each line.
void lines() {
    const std::vector<ChoiceBox> boxes{{16, 127, 240, 167}, {166, 29, 246, 125}};
    const std::vector<ChoiceBox> lines{{24, 131, 200, 147}, {24, 149, 120, 165},  // the question's two lines
                                       {196, 44, 216, 60}, {198, 92, 214, 108}};  // "Yes", "No"
    // No separate boxes for them...
    CHECK(ntr::find_choices(boxes, 0, true).empty());
    // ... the lines of the narrow box: each across the box's width.
    std::vector<ChoiceBox> got = ntr::find_answers(boxes, lines, 0, true);
    CHECK(got.size() == 2);
    if (got.size() == 2) {
        CHECK(got[0].x0 == 166 && got[0].x1 == 246 && got[0].y0 < 60 && got[0].y1 > 44);
        CHECK(got[1].y0 < 108 && got[1].y1 > 92);
        CHECK(got[0].cx() == 206);
    }
    // The question's box alone (its lines too): no answers (too wide to be a bubble).
    CHECK(ntr::find_answers({boxes[0]}, {lines[0], lines[1]}, 0, true).empty());
    // The answers' box alone, nothing else shown: not taken (no question), unless the question is on the other screen.
    CHECK(ntr::find_answers({boxes[1]}, {lines[2], lines[3]}, 0, true).empty());
    CHECK(ntr::find_answers({boxes[1]}, {lines[2], lines[3]}, 1, true).size() == 2);
    // One line in it (a sign's single line): no.
    CHECK(ntr::find_answers(boxes, {lines[0], lines[1], lines[2]}, 0, true).empty());
    // Lines of other heights: no.
    CHECK(ntr::find_answers(boxes, {lines[2], {198, 92, 214, 124}}, 0, true).empty());
    // Separate boxes come first (Spirit Tracks's bubbles).
    CHECK(ntr::find_answers({kQuestion, kGood, kYeah}, {}, 0, true).size() == 2);
}

// A cutscene's message, no answers: A taps it (the game not seeing that A), the D-pad stays the game's.
void message() {
    ChoiceSelect c;
    const ChoiceBox m = ntr::message_box({kGood, kQuestion});
    CHECK(m.y0 == kQuestion.y0);  // (the biggest)
    const ChoiceBox mid = ntr::message_box({});
    CHECK(mid.cx() == 128.0f && mid.cy() == 96.0f);  // (on the other screen: the touch screen's middle)
    ChoiceSelect::Out o = c.step({}, ntr::KeyDown, ntr::KeyDown, 0, 0, &m);
    CHECK(!o.touch && o.keys == 0);
    o = c.step({}, ntr::KeyA, ntr::KeyA, 0, 0, &m);
    CHECK(o.touch && o.x == 128 && o.y == 156 && (o.keys & ntr::KeyA));
    for (int i = 1; i < ChoiceSelect::kTapFrames; i++) CHECK(c.step({}, ntr::KeyA, 0, 0, 0, &m).touch);
    o = c.step({}, ntr::KeyA, 0, 0, 0, &m);
    CHECK(!o.touch && (o.keys & ntr::KeyA));  // (still held: not the game's)
    c.step({}, 0, 0, 0, 0, &m);
    // Each press a page: the next A taps again.
    CHECK(c.step({}, ntr::KeyA, ntr::KeyA, 0, 0, &m).touch);
    // Answers come: they come first (A not yet, as ever).
    ChoiceSelect d;
    o = d.step(answers(), ntr::KeyA, ntr::KeyA, 0, 0, &m);
    CHECK(!o.touch && o.active);
    // No message: A is the game's.
    ChoiceSelect e;
    CHECK(e.step({}, ntr::KeyA, ntr::KeyA).keys == 0);
}

// A conversation that stays open while the player taps around (a shop): the games pass no message while the pointer is
// up, so A is the pointer's there - and the page's again once the pointer is put away. Answers still take A.
void pointer_in_conversation() {
    const ChoiceBox m = ntr::message_box({kQuestion});
    ChoiceSelect c;
    c.step({}, 0, 0, 0, 0, &m);  // (the pointer away: the page's)
    ChoiceSelect::Out o = c.step({}, ntr::KeyA, ntr::KeyA, 0, 0, nullptr);  // (the pointer up)
    CHECK(!o.touch && !o.active && o.keys == 0);
    o = c.step({}, ntr::KeyA, 0, 0, 0, nullptr);
    CHECK(!o.touch && o.keys == 0);  // (held: still the pointer's)
    c.step({}, 0, 0, 0, 0, nullptr);
    o = c.step({}, ntr::KeyA, ntr::KeyA, 0, 0, &m);  // (the pointer put away: A turns the page again)
    CHECK(o.touch && (o.keys & ntr::KeyA));
    // A held from the page into the pointer: the selector's until let go, so the pointer does not also tap.
    ChoiceSelect d;
    d.step({}, ntr::KeyA, ntr::KeyA, 0, 0, &m);
    o = d.step({}, ntr::KeyA, 0, 0, 0, nullptr);
    CHECK(o.keys & ntr::KeyA);
    for (int i = 0; i < ChoiceSelect::kTapFrames + 1; i++) d.step({}, 0, 0, 0, 0, nullptr);
    CHECK(d.step({}, ntr::KeyA, ntr::KeyA, 0, 0, nullptr).keys == 0);
    // Answers on screen: the selector's, pointer or not.
    ChoiceSelect e;
    o = e.step(answers(), ntr::KeyA, ntr::KeyA, 0, 0, nullptr);
    CHECK(o.active && (o.keys & ntr::KeyA));
}
}  // namespace

int main() {
    message();
    pointer_in_conversation();
    lines();
    find();
    select_and_tap();
    stick();
    lost();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("choice_select: all passed\n");
    return 0;
}
