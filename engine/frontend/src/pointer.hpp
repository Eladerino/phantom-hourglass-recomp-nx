// Button actions' pointer on the touch screen (both games' "Button actions" setting): where Link cannot move (the
// game's screens, a conversation and its choices, the map) the touch screen is played with it instead - the D-pad or
// the stick moves it, A touches there (held: drags, e.g. drawing on the map), B touches the screen's back arrow. With
// the item-aware aiming off ("Classic pointer", item_aim.hpp), an item held ready brings it too, on Link.
// Plain logic, no SDL (games/<game>/tests/test_actions.cpp). Each game's actions::Pointer is this one.
#pragma once

#include <algorithm>
#include <cstdint>

namespace ntr {

class Pointer {
public:
    struct Touch {
        bool on = false;    // the touch screen is touched this frame
        bool is_ds = false; // coordinates are already unshifted DS coordinates (not wide-view)
        int x = 0, y = 0;   // where (DS pixels, or wide-view pixels when !is_ds)
    };
    // One frame. `active`: Link cannot move now (else the pointer is hidden and touches nothing). `held`, `pressed`:
    // the player's DS buttons; `stick_x`, `stick_y`: the analog stick, -1..1 (y down; 0 if none). `item`: an item is
    // held (B is the item's then, not the back arrow). `wide_extra`: widescreen margin each side of the bottom screen
    // (0: none, or a game whose touches are never wide-view - Spirit Tracks).
    Touch step(bool active, uint32_t held, uint32_t pressed, float stick_x, float stick_y, bool item = false,
               int wide_extra = 0);
    void place(float x, float y) { x_ = std::clamp(x, 0.0f, 255.0f), y_ = std::clamp(y, 0.0f, 191.0f); }
    bool shown() const { return shown_; }
    // Drawn (and the touch screen brought up for it): a controller is connected, or the pointer's keys were used since
    // it came up (the keyboard, the phone's on-screen buttons). Touch and mouse players never see it otherwise.
    bool visible(bool controller) const { return shown_ && (controller || used_); }
    float x() const { return x_; }
    float y() const { return y_; }

    static constexpr int kBackX = 16, kBackY = 180;  // the back arrow, in the bottom left corner of the game's screens

private:
    bool shown_ = false;
    bool used_ = false;  // moved, touched or B since it came up
    float x_ = 128.0f, y_ = 96.0f;
    int dpad_frames_ = 0;  // frames the D-pad has been held (the pointer speeds up)
    int back_frames_ = 0;  // frames left of B's touch on the back arrow
};

}  // namespace ntr
