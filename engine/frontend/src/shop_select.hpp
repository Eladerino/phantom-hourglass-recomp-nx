// The controller's selector for a shop's wares: a highlight on one of the things for sale, the D-pad (or the stick)
// moves it from one to the next, A picks the highlighted one up - the game sees a stylus tap on it, as if the player
// had touched it. What follows (the shop's "Buy" / "No thanks" question) is the choice selector's (choice_select.hpp).
// The same in every game; plain logic, no SDL (engine/tests/test_shop_select.cpp).
//
// Each game finds its wares and says when the player is choosing among them (a shop open, nothing picked up yet,
// no answers on screen); this only moves the highlight and taps. Like the choice selector, its keys are neither the
// pointer's nor the game's while it is up (Out::keys: the game's main loop takes them away).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "choice_select.hpp"

namespace ntr {

// A thing for sale. `box`: where it is shown on the touch screen (DS pixels; with widescreen -extra..255 + extra
// across), for the highlight and for moving between them. `tap_x`, `tap_y`: where the game wants the touch (DS pixels
// 0..255, 0..191: the game's own idea of where the thing is). `id`: the same thing from frame to frame (the game's
// actor), so the highlight stays on it while the camera moves.
struct ShopWare {
    ChoiceBox box;
    int tap_x = 0, tap_y = 0;
    uint32_t id = 0;
};

class ShopSelect {
public:
    static constexpr uint32_t kMove = KeyUp | KeyDown | KeyLeft | KeyRight;
    static constexpr uint32_t kKeys = kMove | KeyA;  // the selector's keys: neither the pointer nor the game sees them
    static constexpr int kArmFrames = 20;  // A does nothing this long after the wares come (a mashed A skipping text)
    static constexpr int kTapFrames = 3;   // A's tap: the stylus down this many frames, then up (the game takes it as
                                           // the stylus lifted off the thing)
    static constexpr int kLostFrames = 6;  // the wares gone this long (a frame without them is not the end)
    static constexpr float kStickOn = 0.55f, kStickOff = 0.3f;  // the stick as the D-pad: pushed past, back under

    struct Out {
        bool active = false;  // the selector is up (its highlight drawn, the pointer put aside)
        bool touch = false;   // the touch screen is touched this frame, at x, y (DS pixels)
        int x = 0, y = 0;
        uint32_t keys = 0;    // the keys the pointer and the game must not see this frame
    };

    // One frame. `wares`: the things for sale now (empty: none, or the player not choosing). The player's DS buttons;
    // the stick (-1..1, y down).
    Out step(const std::vector<ShopWare>& wares, uint32_t held, uint32_t pressed, float stick_x = 0,
             float stick_y = 0) {
        Out o;
        if (!wares.empty()) {
            if (wares_.empty()) {  // (the wares come: the leftmost one, A not yet)
                arm_ = kArmFrames;
                swallow_ |= held & kKeys;  // (a key already held is not a press here)
                id_ = leftmost(wares);
            } else if (find(wares, id_) < 0) {  // (the highlighted one gone: the nearest to where it was)
                id_ = nearest(wares, last_x_, last_y_);
            }
            wares_ = wares, lost_ = 0;
        } else if (!wares_.empty() && tap_ == 0 && ++lost_ > kLostFrames) {
            wares_.clear();
        }
        swallow_ &= held;  // (a key the selector took stays away from the game until it is let go)
        if (tap_ > 0) {  // (the tap goes on, wherever the wares went)
            tap_--;
            o.touch = tap_ > 0, o.x = tap_x_, o.y = tap_y_;
            o.active = !wares_.empty() || tap_ > 0;
            o.keys = swallow_ | (held & kKeys) | (pressed & kKeys);
            swallow_ = o.keys & held;
            return o;
        }
        if (wares_.empty()) {
            stick_dir_ = 0;
            o.keys = swallow_;
            return o;
        }
        o.active = true;
        if (arm_ > 0) arm_--;
        // The stick as one of the four directions (the one it is pushed most), once per push.
        uint32_t dir = pressed & kMove;
        const float ax = std::fabs(stick_x), ay = std::fabs(stick_y);
        if (stick_dir_ == 0 && std::max(ax, ay) > kStickOn) {
            stick_dir_ = ax >= ay ? (stick_x > 0 ? KeyRight : KeyLeft) : (stick_y > 0 ? KeyDown : KeyUp);
            dir |= stick_dir_;
        } else if (std::max(ax, ay) < kStickOff) {
            stick_dir_ = 0;
        }
        int i = std::max(0, find(wares_, id_));
        if (dir & KeyLeft) i = next(wares_, i, -1, 0);
        if (dir & KeyRight) i = next(wares_, i, 1, 0);
        if (dir & KeyUp) i = next(wares_, i, 0, -1);
        if (dir & KeyDown) i = next(wares_, i, 0, 1);
        const ShopWare& w = wares_[size_t(i)];
        id_ = w.id, last_x_ = w.box.cx(), last_y_ = w.box.cy();
        if ((pressed & KeyA) && arm_ == 0) {
            tap_x_ = std::clamp(w.tap_x, 0, 255), tap_y_ = std::clamp(w.tap_y, 0, 191);
            tap_ = kTapFrames;
            o.touch = true, o.x = tap_x_, o.y = tap_y_;
        }
        o.keys = swallow_ | (held & kKeys) | (pressed & kKeys);
        swallow_ = o.keys & held;
        return o;
    }

    void reset() { *this = ShopSelect{}; }
    bool active() const { return !wares_.empty() || tap_ > 0; }
    // The highlighted thing's box (only while wares are known).
    bool highlighted(ChoiceBox& out) const {
        const int i = find(wares_, id_);
        if (i < 0) return false;
        out = wares_[size_t(i)].box;
        return true;
    }
    uint32_t highlighted_id() const { return wares_.empty() ? 0 : id_; }
    int count() const { return int(wares_.size()); }

    // The next one from `from` in a direction on the screen: (dx, 0) the nearest across that way (the next to the
    // right or left, however high), (0, dy) the nearest up or down that way, a step across counting half as much.
    // None that way: `from`.
    static int next(const std::vector<ShopWare>& wares, int from, int dx, int dy) {
        constexpr float kSame = 2.0f;  // (closer than this along the way asked: not that way)
        const ChoiceBox& a = wares[size_t(from)].box;
        int best = from;
        float best_score = 1e30f;
        for (size_t j = 0; j < wares.size(); j++) {
            if (int(j) == from) continue;
            const float ox = wares[j].box.cx() - a.cx(), oy = wares[j].box.cy() - a.cy();
            const float along = dx != 0 ? ox * float(dx) : oy * float(dy);
            const float across = dx != 0 ? std::fabs(oy) : std::fabs(ox);
            if (along < kSame) continue;
            // (across: the next one over that way, whatever its height; up / down: the nearest that way)
            const float score = dx != 0 ? along + across * 0.01f : along + across * 0.5f;
            if (score < best_score) best_score = score, best = int(j);
        }
        return best;
    }

private:
    static int find(const std::vector<ShopWare>& wares, uint32_t id) {
        for (size_t i = 0; i < wares.size(); i++)
            if (wares[i].id == id) return int(i);
        return -1;
    }
    static uint32_t leftmost(const std::vector<ShopWare>& wares) {
        size_t best = 0;
        for (size_t i = 1; i < wares.size(); i++)
            if (wares[i].box.cx() < wares[best].box.cx()) best = i;
        return wares[best].id;
    }
    static uint32_t nearest(const std::vector<ShopWare>& wares, float x, float y) {
        size_t best = 0;
        float d = 1e30f;
        for (size_t i = 0; i < wares.size(); i++) {
            const float e = std::hypot(wares[i].box.cx() - x, wares[i].box.cy() - y);
            if (e < d) d = e, best = i;
        }
        return wares[best].id;
    }
    std::vector<ShopWare> wares_;
    uint32_t id_ = 0;
    float last_x_ = 128, last_y_ = 96;
    int arm_ = 0;
    int lost_ = 0;
    int tap_ = 0;  // A's tap: frames left down after this one (0 after them: the stylus up)
    int tap_x_ = 0, tap_y_ = 0;
    uint32_t stick_dir_ = 0;  // the stick pushed as a direction (a D-pad key), until it comes back
    uint32_t swallow_ = 0;
};

// A thing's box on the touch screen from where the game shows it: its middle (`x`, `y`, DS pixels as the game's
// world-to-screen gives them) and its size there (`radius`, pixels), with the 3D picture `wide` times as wide as the
// DS's (widescreen: the game's camera sees (256 + 2 * extra) / 256 as much across; its own world-to-screen still gives
// 0..255, so a point away from the middle is shown further out by that much).
inline ChoiceBox ware_box(float x, float y, float radius, float wide = 1.0f) {
    const float r = std::clamp(radius, 8.0f, 28.0f);
    const float cx = 128.0f + (x - 128.0f) * std::max(1.0f, wide);
    return {cx - r, y - r, cx + r, y + r};
}

}  // namespace ntr
