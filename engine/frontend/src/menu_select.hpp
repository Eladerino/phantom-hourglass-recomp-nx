// The controller's selector for a game's touch-screen menu bars (Phantom Hourglass's Menu and Items bars): while a
// bar is open, the D-pad moves a highlight from button to button, A taps the button and B taps the bar's close
// arrow. The left stick stays the game's (Link still walks with a bar open). As with the choice selector
// (choice_select.hpp) the game only sees a stylus tap on a button.
//
// Which bar is open is known from the touch screen's sprites (obj_rect.hpp: each game reads its touch screen's OAM
// where it flushes its OAM managers, the HD text's hook), against each bar's measured picture (MenuPanel): the
// sprites of its buttons, each of a palette, at its place. Nothing else is taken for a menu: a screen with no
// matching panel has no selector, so the playfield, maps, conversations and the game's full screens are left alone.
// Each game also says when the selector may look at all (a controller, no scene, the pointer not called up).
//
// The sprites are read before the game sends its next ones (up to a flush old, a flush every three frames in
// Phantom Hourglass's adventure), so a panel counts only once it has been seen in two snapshots, its buttons are
// taken from the newest one, and A and B tap only while the newest snapshot still shows the panel.
// Plain logic, no SDL (engine/tests/test_menu_select.cpp).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "choice_select.hpp"
#include "obj_rect.hpp"
#include "ntr/runtime.hpp"

namespace ntr {

// A piece of a panel's picture: the sprites of `palette` (-1: any) lying inside the box (DS pixels: x, y, w, h)
// give, together, that box (within `tol` pixels each side). Sprites reaching out of the box are not its pieces (the
// bar behind a button, the next button).
struct ObjAnchor {
    int palette = -1;
    float x = 0, y = 0, w = 0, h = 0;
    ChoiceBox box() const { return {x, y, x + w, y + h}; }
};

inline bool anchor_found(const std::vector<ObjRect>& objs, const ObjAnchor& a, float tol = 3.0f) {
    const float ex0 = a.x - tol, ey0 = a.y - tol, ex1 = a.x + a.w + tol, ey1 = a.y + a.h + tol;
    bool any = false;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (const ObjRect& o : objs) {
        if (a.palette >= 0 && o.palette != a.palette) continue;
        if (o.x0 < ex0 || o.y0 < ey0 || o.x1 > ex1 || o.y1 > ey1) continue;
        if (!any) x0 = o.x0, y0 = o.y0, x1 = o.x1, y1 = o.y1, any = true;
        else x0 = std::min(x0, o.x0), y0 = std::min(y0, o.y0), x1 = std::max(x1, o.x1), y1 = std::max(y1, o.y1);
    }
    return any && std::fabs(x0 - a.x) <= tol && std::fabs(y0 - a.y) <= tol && std::fabs(x1 - (a.x + a.w)) <= tol &&
           std::fabs(y1 - (a.y + a.h)) <= tol;
}

// A button of a panel: shown when its picture is there; highlighted at `box` and tapped at its middle.
struct MenuButton {
    ObjAnchor shows;
    ChoiceBox box;
    bool required = false;  // the panel is not this one without it
    bool back = false;      // the panel's close arrow: B taps it
};

// A bar or panel, as measured: its buttons left to right, and what else must be there to be sure it is this one.
struct MenuPanel {
    const char* name = "";
    std::vector<MenuButton> buttons;
    std::vector<ObjAnchor> some;  // pieces of which at least `some_needed` must be there (an item bar's slots)
    int some_needed = 0;
    // The button the highlight starts on: the one with a frame of this palette around it (the item in hand), else
    // the first one that is not the close arrow.
    int frame_palette = -1;
    float frame_size = 30;
};

// A panel found on the screen: the buttons shown, by their index in the panel.
struct MenuTarget {
    int id = 0;
    ChoiceBox box;
};
struct MenuMatch {
    const MenuPanel* panel = nullptr;
    std::vector<MenuTarget> targets;
    int initial = 0;  // index in targets
    int back = -1;    // index in targets of the close arrow, -1 none
};

// `panel` against the sprites: true, and its buttons in `out`, if every required button and enough of `some` are there.
inline bool match_panel(const std::vector<ObjRect>& objs, const MenuPanel& panel, MenuMatch& out) {
    out = {};
    int some = 0;
    for (const ObjAnchor& a : panel.some) some += anchor_found(objs, a) ? 1 : 0;
    if (some < panel.some_needed) return false;
    for (size_t i = 0; i < panel.buttons.size(); i++) {
        const MenuButton& b = panel.buttons[i];
        if (!anchor_found(objs, b.shows)) {
            if (b.required) return false;
            continue;
        }
        if (b.back) out.back = int(out.targets.size());
        out.targets.push_back({int(i), b.box});
    }
    if (out.targets.empty()) return false;
    out.panel = &panel;
    out.initial = -1;
    if (panel.frame_palette >= 0)
        for (size_t i = 0; i < out.targets.size() && out.initial < 0; i++) {
            const ChoiceBox& b = out.targets[i].box;
            const float s = panel.frame_size;
            if (anchor_found(objs, {panel.frame_palette, b.cx() - s * 0.5f, b.cy() - s * 0.5f, s, s}))
                out.initial = int(i);
        }
    for (size_t i = 0; i < out.targets.size() && out.initial < 0; i++)
        if (int(i) != out.back) out.initial = int(i);
    if (out.initial < 0) out.initial = 0;
    return true;
}

// The one panel of `panels` the sprites show; none (false) if none does, or more than one would (never a guess).
inline bool find_panel(const std::vector<ObjRect>& objs, const std::vector<MenuPanel>& panels, MenuMatch& out) {
    out = {};
    int found = 0;
    for (const MenuPanel& p : panels) {
        MenuMatch m;
        if (match_panel(objs, p, m)) found++, out = m;
    }
    if (found != 1) out = {};
    return found == 1;
}

// The button from `from` in a direction (dx, dy: one of them -1 or 1), or -1 if there is none that way: the nearest
// one ahead, a button straight ahead before one off to the side.
inline int menu_neighbour(const std::vector<MenuTarget>& t, int from, int dx, int dy) {
    if (from < 0 || from >= int(t.size())) return -1;
    const float fx = t[size_t(from)].box.cx(), fy = t[size_t(from)].box.cy();
    int best = -1;
    float best_score = 0;
    for (int i = 0; i < int(t.size()); i++) {
        if (i == from) continue;
        const float ex = t[size_t(i)].box.cx() - fx, ey = t[size_t(i)].box.cy() - fy;
        const float along = ex * float(dx) + ey * float(dy), side = std::fabs(ex * float(dy) - ey * float(dx));
        if (along < 2.0f || side > along * 2.5f) continue;  // (behind, beside, or well off to the side)
        const float score = along + side * 2.0f;
        if (best < 0 || score < best_score) best = i, best_score = score;
    }
    return best;
}

class MenuSelect {
public:
    static constexpr uint32_t kMove = KeyUp | KeyDown | KeyLeft | KeyRight;
    static constexpr uint32_t kKeys = kMove | KeyA | KeyB;  // the selector's keys while a panel is open
    static constexpr int kSettle = 2;        // snapshots showing the panel before the selector takes it
    static constexpr int kArmFrames = 8;     // A and B do nothing this long after it takes it (the opening press)
    static constexpr int kTapFrames = 3;     // a tap: the stylus down this many frames, then up
    static constexpr int kLostFrames = 6;    // frames a panel may be missing (an animation) before it is gone
    static constexpr int kStaleFrames = 15;  // frames with no new snapshot before the last one no longer counts
    static constexpr int kRepeatDelay = 16;  // a direction held: steps again after this many frames ...
    static constexpr int kRepeatEvery = 5;   // ... then every this many

    // A left stick set to the D-pad reads as directions held in the player's buttons, and the stick still walks
    // Link: the selector is given the buttons' own directions only (buttons_held), never the stick's, so walking
    // with a bar open does not also move the highlight. While a bar is the selector's those stick directions are
    // still kept from the game (stick_keys), as the D-pad's are; Select held, they are the game's screens' as ever.
    static uint32_t buttons_held(uint32_t held, uint32_t buttons) {
        return (held & ~kMove) | (held & buttons & kMove);
    }
    static uint32_t stick_keys(bool active, bool select) { return active && !select ? kMove : 0; }

    struct In {
        bool wanted = false;               // the selector may look (the game's conditions); off: gone at once
        const MenuMatch* match = nullptr;  // the panel the newest snapshot shows (null or no panel: none)
        uint32_t seq = 0;                  // the newest snapshot's number (the panel settles over two)
        uint32_t held = 0, pressed = 0;    // the player's DS buttons (held by buttons_held: no stick directions)
        bool select = false;               // Select held: the D-pad is the game's (Select + D-pad, its screens)
        bool touching = false;             // a finger or the mouse on the touch screen: the selector does not tap
    };
    using Out = ChoiceSelect::Out;

    Out step(const In& in) {
        Out o;
        // (a tap goes on if the panel went - it was started on a panel that was there - but not once the game says
        // no: a conversation, a cutscene; the stylus is lifted then)
        if (tap_ > 0 && !in.wanted) tap_ = 0;
        if (tap_ > 0) {
            tap_--;
            o.touch = tap_ > 0, o.x = tap_x_, o.y = tap_y_;
        }
        // (a snapshot too old - the game stopped sending its sprites - shows nothing)
        if (in.seq != age_seq_) age_seq_ = in.seq, age_ = 0;
        else if (age_ <= kStaleFrames) age_++;
        const bool seen = in.wanted && in.match && in.match->panel && age_ <= kStaleFrames;
        if (!in.wanted) {
            drop();
        } else if (seen) {
            if (in.match->panel != panel_) {
                drop();
                panel_ = in.match->panel, targets_ = in.match->targets, settle_ = 1, last_seq_ = in.seq;
                focus_ = in.match->targets[size_t(in.match->initial)].id;
                back_ = in.match->back >= 0 ? in.match->targets[size_t(in.match->back)].id : -1;
            } else {
                const ChoiceBox was = focus_box();
                targets_ = in.match->targets;
                if (index_of(focus_) < 0) focus_ = nearest(was.cx(), was.cy());
                if (in.seq != last_seq_) settle_++, last_seq_ = in.seq;
            }
            lost_ = 0;
        } else if (panel_ && ++lost_ > kLostFrames) {
            drop();
        }
        const bool ready = panel_ && settle_ >= kSettle;
        const bool opening = ready && !ready_;
        ready_ = ready;
        if (opening) ignore_ = in.held & kKeys, arm_ = kArmFrames, repeat_ = 0;  // (the keys held: not presses here)
        swallow_ |= ignore_;
        swallow_ &= in.held, ignore_ &= in.held;
        o.active = ready || tap_ > 0;
        if (!ready) {
            o.keys = swallow_;
            return o;
        }
        if (in.select) {  // (Select + D-pad: the game's own screens; the selector waits)
            o.keys = swallow_ & ~kMove;
            swallow_ = o.keys;
            repeat_ = 0;
            return o;
        }
        if (arm_ > 0) arm_--;
        const bool live = seen && !opening;  // (the newest snapshot shows the panel; not the frame it came)
        if (live) {
            const uint32_t dir = in.held & kMove & ~ignore_;
            int dx = 0, dy = 0;
            uint32_t step = in.pressed & kMove & ~ignore_;
            if (dir) {
                repeat_++;
                if (repeat_ >= kRepeatDelay && (repeat_ - kRepeatDelay) % kRepeatEvery == 0) step |= dir;
            } else {
                repeat_ = 0;
            }
            if (step & KeyLeft) dx = -1;
            else if (step & KeyRight) dx = 1;
            else if (step & KeyUp) dy = -1;
            else if (step & KeyDown) dy = 1;
            if (dx || dy) {
                const int n = menu_neighbour(targets_, index_of(focus_), dx, dy);
                if (n >= 0) focus_ = targets_[size_t(n)].id;
            }
            if (arm_ == 0 && tap_ == 0 && !in.touching) {
                if ((in.pressed & KeyA) && !(ignore_ & KeyA)) start_tap(focus_box(), o);
                else if ((in.pressed & KeyB) && !(ignore_ & KeyB) && index_of(back_) >= 0)
                    start_tap(targets_[size_t(index_of(back_))].box, o);
            }
        }
        o.keys = swallow_ | (in.held & kKeys) | (in.pressed & kKeys);
        swallow_ = o.keys & in.held;
        return o;
    }

    // The game was started again or a state loaded: nothing shown before counts. (Keys still held stay away from
    // the game until let go.)
    void reset() {
        const uint32_t keep = swallow_;
        *this = MenuSelect{};
        swallow_ = keep;
    }
    bool active() const { return ready_ || tap_ > 0; }
    const MenuPanel* panel() const { return ready_ ? panel_ : nullptr; }
    bool highlighted(ChoiceBox& out) const {
        if (!ready_ || index_of(focus_) < 0) return false;
        out = focus_box();
        return true;
    }
    int focus() const { return focus_; }  // the highlighted button's index in its panel

private:
    void drop() {
        panel_ = nullptr, targets_.clear(), settle_ = 0, lost_ = 0, focus_ = back_ = -1, repeat_ = 0, ready_ = false;
    }
    int index_of(int id) const {
        for (size_t i = 0; i < targets_.size(); i++)
            if (targets_[i].id == id) return int(i);
        return -1;
    }
    ChoiceBox focus_box() const {
        const int i = index_of(focus_);
        return i >= 0 ? targets_[size_t(i)].box : ChoiceBox{};
    }
    int nearest(float x, float y) const {
        int best = -1;
        float d = 0;
        for (const MenuTarget& t : targets_) {
            const float e = std::hypot(t.box.cx() - x, t.box.cy() - y);
            if (best < 0 || e < d) d = e, best = t.id;
        }
        return best;
    }
    void start_tap(const ChoiceBox& b, Out& o) {
        tap_x_ = std::clamp(int(std::lround(b.cx())), 0, 255);
        tap_y_ = std::clamp(int(std::lround(b.cy())), 0, 191);
        tap_ = kTapFrames;
        o.active = true, o.touch = true, o.x = tap_x_, o.y = tap_y_;
    }
    const MenuPanel* panel_ = nullptr;
    std::vector<MenuTarget> targets_;
    int focus_ = -1, back_ = -1;  // button indexes in the panel
    int settle_ = 0, lost_ = 0, arm_ = 0, repeat_ = 0;
    uint32_t last_seq_ = 0;
    bool ready_ = false;
    int tap_ = 0, tap_x_ = 0, tap_y_ = 0;
    uint32_t age_seq_ = 0;  // the snapshot last seen ...
    int age_ = 0;           // ... and frames since it came
    uint32_t swallow_ = 0;  // keys kept from the game until let go
    uint32_t ignore_ = 0;   // keys held when the panel was taken: not input until let go
};

// The pointer and the selector with a bar open: one of them has the D-pad, A and B. The right stick brings the
// pointer up (pointer.hpp) and the selector waits while it is up. The selector takes the bar back when the pointer
// is put away (B, or a while unused), when the D-pad is pressed (not with Select: Select + D-pad stays the game's
// screens), or when a bar opens - the pointer's own tap on Menu or Items opened it: the highlight comes up at once,
// or as soon as the right stick is let go if it was still pushed then (within kFreshFrames). The pointer goes then
// (put_away) and the right stick brings it back. The keys held at that moment stay away from the game and the
// selector until let go, so the press that hands the bar over is not also a step, nor Link's run.
class MenuYield {
public:
    static constexpr float kRight = 0.3f;    // the right stick pushed this far: the pointer's (its summon)
    static constexpr int kGoneFrames = 6;    // a bar missing this long, then shown: it opened (not a blink)
    static constexpr int kFreshFrames = 45;  // a bar that opened with the right stick pushed: taken if let go by then

    struct In {
        float right_x = 0, right_y = 0;  // the right stick (0 where it is not the pointer's)
        bool pointer_up = false;         // the pointer the right stick brought is up (not one up by itself)
        bool looking = true;             // the selector's other conditions hold (else nothing is known of bars)
        bool bar = false;                // a bar is open (a panel found while looking)
        bool select = false;             // Select held: the D-pad is the game's screens
        uint32_t held = 0, pressed = 0;  // the player's DS buttons (held by buttons_held, as the selector's)
    };
    struct Out {
        bool yield = false;     // the selector waits (the pointer has the bar)
        bool put_away = false;  // the pointer goes this frame (the selector takes the bar)
        bool opened = false;    // ... because a bar opened (else: the D-pad)
        uint32_t keys = 0;      // keys kept from the game and the selector until let go
    };

    Out step(const In& in) {
        Out o;
        // (a bar opened: missing a while it was looked for, then there - not one seen again after a conversation, an
        // item held ready and so on, where it was not looked for)
        if (in.looking) {
            if (in.bar && gone_ >= kGoneFrames) fresh_ = kFreshFrames;
            else if (fresh_ > 0) fresh_--;
            gone_ = in.bar ? 0 : std::min(gone_ + 1, kGoneFrames);
        }
        if (!in.bar) fresh_ = 0;
        const bool dpad = (in.pressed & MenuSelect::kMove) && !in.select;
        if (std::hypot(in.right_x, in.right_y) > kRight) {
            yield_ = true;
        } else if (!in.pointer_up) {
            yield_ = false, fresh_ = 0;
        } else if (yield_ && in.bar && (dpad || fresh_ > 0)) {
            yield_ = false, o.put_away = true, o.opened = !dpad, fresh_ = 0;
            hold_ |= (in.held | in.pressed) & (in.select ? MenuSelect::kKeys & ~MenuSelect::kMove : MenuSelect::kKeys);
        }
        hold_ &= in.held | (o.put_away ? in.pressed : 0u);
        o.yield = yield_, o.keys = hold_;
        return o;
    }
    // A state loaded: no bar counts as opened before it; the pointer keeps what it had (if it is still up, the
    // selector still waits), and keys held stay away until let go.
    void reset() {
        const uint32_t keep = hold_;
        const bool yield = yield_;
        *this = MenuYield{};
        hold_ = keep, yield_ = yield, gone_ = 0;
    }
    bool yielding() const { return yield_; }

private:
    bool yield_ = false;
    int gone_ = kGoneFrames;  // frames since a bar was last open
    int fresh_ = 0;           // frames left in which a bar that just opened is taken from the pointer
    uint32_t hold_ = 0;
};

}  // namespace ntr
