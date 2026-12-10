// The controller's selector for a conversation's choices ("Yes" / "No", "I'm good." / "Yeah."): Up / Down (the D-pad
// or the stick) highlights an answer, A chooses it. The game only ever sees a stylus tap on the chosen answer's box,
// so it works on any ROM, clean or patched, with or without Button actions. The same in every game; plain logic, no
// SDL (engine/tests/test_choice_select.cpp).
//
// The answers are found among the text boxes the game shows on the touch screen (each game's text_boxes, DS pixels):
// two to four one-line boxes of the same height, lined up one under the other (or side by side), the question's
// own box being taller or wider. Each game decides when a conversation is on (find_choices' caller), so a menu's
// labels are not taken for answers. While the selector is up the pointer (pointer.hpp) does not also take the D-pad,
// the stick or A (keys(): the game's main loop takes them away from the pointer and the game).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "layout.hpp"
#include "ntr/runtime.hpp"

namespace ntr {

// A text box, DS pixels (x1, y1 past the box).
struct ChoiceBox {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float w() const { return x1 - x0; }
    float h() const { return y1 - y0; }
    float cx() const { return (x0 + x1) * 0.5f; }
    float cy() const { return (y0 + y1) * 0.5f; }
};

// The answers among `boxes` (the touch screen's text boxes), top to bottom (or left to right); empty if there is no
// clear set of them. `others`: text boxes shown elsewhere (the other screen), which may hold the question.
// `need_question`: answers count only with another text box shown too (a game with no surer sign of a conversation).
inline std::vector<ChoiceBox> find_choices(const std::vector<ChoiceBox>& boxes, int others = 0,
                                           bool need_question = false) {
    constexpr float kMaxLine = 32.0f, kMinSide = 8.0f, kMaxWidth = 200.0f, kAlign = 4.0f, kSameH = 2.0f;
    std::vector<ChoiceBox> line;  // (one line of text, not the width of a dialogue box)
    for (const ChoiceBox& b : boxes)
        if (b.h() >= kMinSide && b.h() <= kMaxLine && b.w() >= kMinSide && b.w() <= kMaxWidth) line.push_back(b);
    // (the same box drawn twice in a frame is one)
    std::sort(line.begin(), line.end(), [](const ChoiceBox& a, const ChoiceBox& b) {
        return a.y0 != b.y0 ? a.y0 < b.y0 : a.x0 < b.x0;
    });
    line.erase(std::unique(line.begin(), line.end(), [](const ChoiceBox& a, const ChoiceBox& b) {
                   return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
               }), line.end());
    const auto same_h = [&](const ChoiceBox& a, const ChoiceBox& b) { return std::fabs(a.h() - b.h()) <= kSameH; };
    // A stack: each under the last, its left edge, right edge or middle lined up with it, close below it.
    const auto under = [&](const ChoiceBox& a, const ChoiceBox& b) {
        const bool aligned = std::fabs(a.x0 - b.x0) <= kAlign || std::fabs(a.x1 - b.x1) <= kAlign ||
                             std::fabs(a.cx() - b.cx()) <= kAlign;
        const float gap = b.y0 - a.y1;
        return same_h(a, b) && aligned && gap >= -1.0f && gap <= std::max(a.h(), 16.0f);
    };
    // A row: side by side at the same height, close beside it.
    const auto beside = [&](const ChoiceBox& a, const ChoiceBox& b) {
        const float gap = b.x0 - a.x1;
        return same_h(a, b) && std::fabs(a.y0 - b.y0) <= kSameH && gap >= -1.0f && gap <= 48.0f;
    };
    std::vector<std::vector<ChoiceBox>> groups;
    std::vector<bool> used(line.size(), false);
    for (size_t i = 0; i < line.size(); i++) {  // stacks (sorted by y: each next one is further down)
        if (used[i]) continue;
        std::vector<size_t> g{i};
        for (size_t j = i + 1; j < line.size(); j++)
            if (!used[j] && under(line[g.back()], line[j])) g.push_back(j);
        if (g.size() < 2) continue;
        std::vector<ChoiceBox> out;
        for (size_t k : g) used[k] = true, out.push_back(line[k]);
        groups.push_back(std::move(out));
    }
    {  // rows, among what is left (left to right)
        std::vector<size_t> rest;
        for (size_t i = 0; i < line.size(); i++)
            if (!used[i]) rest.push_back(i);
        std::sort(rest.begin(), rest.end(), [&](size_t a, size_t b) { return line[a].x0 < line[b].x0; });
        std::vector<bool> taken(rest.size(), false);
        for (size_t i = 0; i < rest.size(); i++) {
            if (taken[i]) continue;
            std::vector<size_t> g{i};
            for (size_t j = i + 1; j < rest.size(); j++)
                if (!taken[j] && beside(line[rest[g.back()]], line[rest[j]])) g.push_back(j);
            if (g.size() < 2) continue;
            std::vector<ChoiceBox> out;
            for (size_t k : g) taken[k] = true, used[rest[k]] = true, out.push_back(line[rest[k]]);
            groups.push_back(std::move(out));
        }
    }
    // One clear set of two to four: more sets, or a longer list, is a menu's.
    if (groups.size() != 1 || groups[0].size() > 4) return {};
    if (need_question && int(boxes.size()) - int(groups[0].size()) + others <= 0) return {};
    return groups[0];
}

// The answers written as lines of one box (Phantom Hourglass's "Yes" / "No": one box beside the question's, an answer
// on each line), when there are no separate boxes for them: a box no wider than an answer bubble holding two to four
// lines of one height, one under the other. Each answer is its line across the box's width (where its bubble is).
// `lines`: the lines of text on the touch screen (each game's text_lines). Empty if there is not exactly one such box,
// or (with `need_question`) no other text box is shown (`others`: on the other screen).
inline std::vector<ChoiceBox> find_choice_lines(const std::vector<ChoiceBox>& boxes, const std::vector<ChoiceBox>& lines,
                                                int others = 0, bool need_question = false) {
    constexpr float kMaxBox = 160.0f, kMaxLine = 32.0f, kSameH = 2.0f, kPad = 2.0f;
    std::vector<ChoiceBox> unique;
    for (const ChoiceBox& b : boxes) {
        bool dup = false;
        for (const ChoiceBox& u : unique) dup |= u.x0 == b.x0 && u.y0 == b.y0 && u.x1 == b.x1 && u.y1 == b.y1;
        if (!dup) unique.push_back(b);
    }
    std::vector<ChoiceBox> found;
    int sets = 0;
    for (const ChoiceBox& box : unique) {
        if (box.w() < 8.0f || box.w() > kMaxBox) continue;
        std::vector<ChoiceBox> rows;
        for (const ChoiceBox& l : lines) {
            if (l.cx() < box.x0 || l.cx() >= box.x1 || l.cy() < box.y0 || l.cy() >= box.y1) continue;
            if (l.h() < 4.0f || l.h() > kMaxLine) continue;
            bool dup = false;
            for (const ChoiceBox& r : rows) dup |= std::fabs(r.y0 - l.y0) < 1.0f;
            if (!dup) rows.push_back(l);
        }
        if (rows.size() < 2 || rows.size() > 4) continue;
        std::sort(rows.begin(), rows.end(), [](const ChoiceBox& a, const ChoiceBox& b) { return a.y0 < b.y0; });
        bool ok = true;
        for (size_t i = 1; i < rows.size(); i++)
            ok &= std::fabs(rows[i].h() - rows[0].h()) <= kSameH && rows[i].y0 >= rows[i - 1].y1 - 1.0f;
        if (!ok) continue;
        sets++;
        found.clear();
        for (const ChoiceBox& r : rows) found.push_back({box.x0, r.y0 - kPad, box.x1, r.y1 + kPad});
    }
    if (sets != 1) return {};
    if (need_question && int(unique.size()) - 1 + others <= 0) return {};
    return found;
}

// The answers on the touch screen: separate boxes (find_choices), else lines of one box (find_choice_lines).
inline std::vector<ChoiceBox> find_answers(const std::vector<ChoiceBox>& boxes, const std::vector<ChoiceBox>& lines,
                                           int others = 0, bool need_question = false) {
    std::vector<ChoiceBox> a = find_choices(boxes, others, need_question);
    if (a.empty()) a = find_choice_lines(boxes, lines, others, need_question);
    return a;
}

// The highlight on answer `b` (DS pixels) as drawn on the touch screen shown at `screen` (`extra`: its wide pixels
// each side; `moves`: the HUD clusters the widescreen moved, the answer going with its cluster): a light fill and a
// frame, dark edged as the pointer's ring. Up to kHighlightRects rectangles to fill in order; returns how many.
struct HighlightRect {
    Rect r;
    uint32_t argb = 0;
};
constexpr int kHighlightRects = 9;
inline int choice_highlight(const ChoiceBox& b, const Rect& screen, int extra, HighlightRect out[kHighlightRects],
                            const HudMove* moves = nullptr, int count = 0) {
    float dx = 0;
    for (int i = 0; i < count; i++) {
        const HudMove& m = moves[i];
        if (b.cy() >= float(m.y0) && b.cy() < float(m.y1) && b.cx() >= float(m.x0) && b.cx() < float(m.x1)) {
            dx = float(m.dx);
            break;
        }
    }
    const float sx = screen.w / (256.0f + 2.0f * float(extra)), sy = screen.h / 192.0f;
    const float u = std::max(1.0f, sy);  // one DS pixel
    const float x0 = screen.x + (b.x0 + dx + float(extra)) * sx, x1 = screen.x + (b.x1 + dx + float(extra)) * sx;
    const float y0 = screen.y + b.y0 * sy, y1 = screen.y + b.y1 * sy;
    int n = 0;
    out[n++] = {{x0, y0, x1 - x0, y1 - y0}, 0x38FFFFFFu};
    const auto frame = [&](float grow, float t, uint32_t argb) {
        const float l = x0 - grow, r = x1 + grow, top = y0 - grow, bot = y1 + grow;
        out[n++] = {{l, top, r - l, t}, argb};
        out[n++] = {{l, bot - t, r - l, t}, argb};
        out[n++] = {{l, top, t, bot - top}, argb};
        out[n++] = {{r - t, top, t, bot - top}, argb};
    };
    frame(3.0f * u, 3.0f * u, 0xC0000000u);
    frame(2.0f * u, 1.0f * u, 0xFFFFFFFFu);
    return n;
}

// The message whose page A turns in a cutscene (ChoiceSelect::step's `message`): the touch screen's biggest text box,
// or, with the message on the other screen, the touch screen's middle (a tap anywhere turns the page).
inline ChoiceBox message_box(const std::vector<ChoiceBox>& touch_screen) {
    ChoiceBox best{120, 88, 136, 104};
    float area = 0;
    for (const ChoiceBox& b : touch_screen)
        if (b.w() * b.h() > area) area = b.w() * b.h(), best = b;
    return best;
}

class ChoiceSelect {
public:
    static constexpr uint32_t kMove = KeyUp | KeyDown | KeyLeft | KeyRight;
    static constexpr uint32_t kKeys = kMove | KeyA;  // the selector's keys: neither the pointer nor the game sees them
    static constexpr int kArmFrames = 20;   // A does nothing this long after the answers come (a mashed A skipping text)
    static constexpr int kTapFrames = 3;    // A's tap: the stylus down this many frames, then up
    static constexpr int kLostFrames = 6;   // the answers gone this long (a frame without them is not the end)
    static constexpr float kStickOn = 0.55f, kStickOff = 0.3f;  // the stick as Up / Down: pushed past, back under

    struct Out {
        bool active = false;  // the selector is up (its highlight drawn, the pointer put aside)
        bool touch = false;   // the touch screen is touched this frame, at x, y (DS pixels)
        int x = 0, y = 0;
        uint32_t keys = 0;    // the keys the pointer and the game must not see this frame
    };

    // One frame. `answers`: find_choices' result now (empty: none, or the selector not wanted); the player's DS
    // buttons; the stick (-1..1, y down). `message`: a message to turn the page of with A when there are no answers
    // (in a cutscene, where there is no pointer: A taps it, and the game does not also see that A), or none.
    Out step(const std::vector<ChoiceBox>& answers, uint32_t held, uint32_t pressed, float stick_x = 0,
             float stick_y = 0, const ChoiceBox* message = nullptr) {
        Out o;
        if (!answers.empty()) {
            if (answers.size() != answers_.size()) {  // (new answers: the first one, A not yet)
                index_ = 0, arm_ = kArmFrames;
                swallow_ |= held & kKeys;  // (a key already held is not a press here)
            }
            answers_ = answers, lost_ = 0;
        } else if (!answers_.empty() && tap_ == 0 && ++lost_ > kLostFrames) {
            answers_.clear();
        }
        // A key the selector took stays away from the game until it is let go.
        swallow_ &= held;
        if (tap_ > 0) {  // (the tap goes on, wherever the answers went)
            tap_--;
            o.touch = tap_ > 0, o.x = tap_x_, o.y = tap_y_;
            if (tap_ == 0) answers_.clear(), stick_dir_ = 0;
            o.active = !answers_.empty() || tap_ > 0;
            o.keys = swallow_ | (held & kKeys) | (pressed & kKeys);
            swallow_ = o.keys & held;
            return o;
        }
        if (answers_.empty()) {
            index_ = 0, stick_dir_ = 0;
            if (message) {  // (A alone: the D-pad and the stick stay the game's)
                if (pressed & KeyA) start_tap(*message, o);
                o.keys = swallow_ | (held & KeyA) | (pressed & KeyA);
                swallow_ = o.keys & held;
                return o;
            }
            o.keys = swallow_;
            return o;
        }
        o.active = true;
        if (arm_ > 0) arm_--;
        const int n = int(answers_.size());
        const bool row = n >= 2 && std::fabs(answers_[0].y0 - answers_[1].y0) < 2.0f;
        // Up / Left: the one before; Down / Right: the one after (no wrapping).
        int step_by = 0;
        if (pressed & (KeyUp | KeyLeft)) step_by--;
        if (pressed & (KeyDown | KeyRight)) step_by++;
        const float s = row ? stick_x : stick_y;
        if (stick_dir_ == 0 && std::fabs(s) > kStickOn) stick_dir_ = s > 0 ? 1 : -1, step_by += stick_dir_;
        else if (std::fabs(s) < kStickOff) stick_dir_ = 0;
        index_ = std::clamp(index_ + step_by, 0, n - 1);
        if ((pressed & KeyA) && arm_ == 0) start_tap(answers_[size_t(index_)], o);
        o.keys = swallow_ | (held & kKeys) | (pressed & kKeys);
        swallow_ = o.keys & held;
        return o;
    }

    void reset() { *this = ChoiceSelect{}; }
    bool active() const { return !answers_.empty() || tap_ > 0; }
    // The highlighted answer (only while active() and answers are known).
    bool highlighted(ChoiceBox& out) const {
        if (answers_.empty()) return false;
        out = answers_[size_t(std::clamp(index_, 0, int(answers_.size()) - 1))];
        return true;
    }
    int index() const { return index_; }
    int count() const { return int(answers_.size()); }

private:
    // A's tap on `b`'s middle: down this frame and the next kTapFrames - 1, then up.
    void start_tap(const ChoiceBox& b, Out& o) {
        tap_x_ = std::clamp(int(std::lround(b.cx())), 0, 255);
        tap_y_ = std::clamp(int(std::lround(b.cy())), 0, 191);
        tap_ = kTapFrames;
        o.active = true, o.touch = true, o.x = tap_x_, o.y = tap_y_;
    }
    std::vector<ChoiceBox> answers_;
    int index_ = 0;
    int arm_ = 0;
    int lost_ = 0;
    int tap_ = 0;  // A's tap: frames left down after this one (0 after them: the stylus up)
    int tap_x_ = 0, tap_y_ = 0;
    int stick_dir_ = 0;  // the stick pushed as a direction (-1, 1), until it comes back
    uint32_t swallow_ = 0;
};

}  // namespace ntr
