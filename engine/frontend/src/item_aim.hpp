// Item-aware aiming (both games, with Button actions): while an item is held ready, the item's own way of being used
// on the touch screen, made from the gamepad's or the mouse's input, anchored on Link - instead of Button actions'
// pointer (pointer.hpp), which stays for everything else (the game's screens, the map, a conversation) and for every
// item with the "Classic pointer" setting.
//
//   Radial   (Bow, Bombs, Whirlwind)          the right stick turns the aim around Link; RT held: the pen there,
//                                              let go: it lifts (the arrow flies; the Whirlwind blows first)
//   Path     (Boomerang, Bombchu)             RT: the pen down on Link, the right stick draws, let go: thrown
//   Reticle  (Grappling Hook, Hammer, Shovel, Whip)  a reticle kept near Link; RT tapped: a tap there; held, moved,
//                                              let go: a drag (a tightrope between two pegs)
//   Brush    (Sand Wand)                       RT held: painting at the reticle; LT: sand under Link's feet
//
// Use: RT (or A, or the mouse's left button); quick action: LT (or the right button); cancel: B. Aim: the right
// stick, or the mouse over the touch screen (absolute: where it is, is where it aims).
//
// Each game's adapter (ph_aim.cpp, st_aim.cpp) reads the item and where Link is from the game into an AimCtx every
// frame; the Host gives the player's input as an AimRaw; step() returns the touch, through a StrokeEmitter
// (stroke.hpp) so the game sees every press, move and lift. Plain logic, no SDL (tests/test_item_aim.cpp).
#pragma once

#include <cstdint>

#include "aim_hud.hpp"
#include "stroke.hpp"
#include "touch_seq.hpp"

namespace ntr {

enum class AimProfile : uint8_t { None, Radial, Path, Reticle, Brush };
const char* aim_profile_name(AimProfile p);

// The game's side, every frame (the adapter's). DS pixels of the touch screen; directions are unit vectors, y down.
struct AimCtx {
    AimProfile profile = AimProfile::None;  // None: the Classic pointer
    int item = -1;                          // the game's own item number (the debug line)
    bool item_out = false;                  // held ready
    float anchor_x = 128, anchor_y = 96;    // Link on the touch screen
    bool anchor_valid = false;              // ... known (else the screen's middle)
    float origin_x = 128, origin_y = 96;    // where the game measures the aim from (Radial)
    float facing_x = 0, facing_y = -1;      // the way Link faces, on the screen
    float radius_px = 40;                   // Radial: the pen's distance from the origin
    float range_px = 96;                    // the farthest the reticle (or a bomb) goes from Link
    float max_step = 0;                     // the pen's speed cap for this item (0: StrokeEmitter's)
    bool needs_mic = false;                 // Radial: blows on release (the Whirlwind)
    bool throws = false;                    // Radial: a tap at the aim instead of a hold (bombs; LT drops at Link)
    bool hold_charges = false;              // Reticle: held still is a charge (the Hammer), not a drag
    bool move_while_down = false;           // Link may walk while the pen is down
    static constexpr int kMaxTargets = 8;
    int target_count = 0;                   // things to snap to (pegs, switches), DS pixels
    float target_x[kMaxTargets] = {}, target_y[kMaxTargets] = {};
};

// The player's side, every frame. Sticks -1..1, y down; triggers 0..1; the mouse in DS pixels of the touch screen,
// widescreen margins included (x may be -extra..255 + extra: only directions are taken from beyond the DS's 256).
struct AimRaw {
    float lx = 0, ly = 0, rx = 0, ry = 0;
    float lt = 0, rt = 0;
    bool a_held = false, b_pressed = false;
    float mouse_x = 0, mouse_y = 0;
    bool mouse_valid = false;  // the mouse is over the touch screen
    bool mouse_left = false, mouse_right = false;
};

struct AimTuning {
    float dead_zone = 0.20f;      // radial, of a stick's travel
    float trigger_on = 0.50f;     // a trigger this far is held...
    float trigger_off = 0.30f;    // ...and let go back this far
    float trace_speed = 4.0f;     // Path: pixels a frame, the stick all the way (the aim speed setting)
    float reticle_speed = 4.0f;   // Reticle, Brush: the same for the reticle
    float slow_factor = 0.5f;     // LT held while drawing, or near a target
    float snap_radius = 12.0f;    // a target this near slows the pen and pulls it in
    int blow_frames = 30;         // the Whirlwind's blow after the release
};
// The aim speed setting's five steps (0..4, 2 the default) -> pixels a frame.
float aim_speed_px(int step);

struct AimOut {
    TouchPoint touch;            // the touch screen this frame
    bool blow = false;           // the microphone's blow sample this frame
    bool suppress_move = false;  // the stick must not walk Link this frame (the pen is down)
    AimHud hud;
};

// The Item hold setting's Toggle: a press of L or R holds the item ready - that button kept held for the game - until
// it is pressed again, or Link cannot move for a while (a screen, a conversation, a cutscene). Hold: as the buttons
// are. `item_keys`: the DS's L and R bits.
class ItemHold {
public:
    static constexpr int kLetGo = 20;  // frames Link may not move (an item's own action) before the latch lets go
    // One frame: the player's buttons -> what the game gets (the latched button added to `held`; while one is
    // latched, L and R's presses are the latch's own, not the game's).
    void step(bool toggle, bool link_free, uint32_t item_keys, uint32_t& held, uint32_t& pressed);
    bool latched() const { return key_ != 0; }

private:
    uint32_t key_ = 0;  // the button kept held, 0 none
    int not_free_ = 0;
};

class ItemAim {
public:
    // Profiles done so far: any other falls back to the Classic pointer.
    static bool supports(AimProfile p);

    AimOut step(const AimCtx& ctx, const AimRaw& raw, const AimTuning& tune);
    // The aiming handed back to the pointer (no item, a screen, the setting): the pen up at once, all forgotten.
    void reset();
    AimProfile profile() const { return profile_; }

private:
    // One frame's input, read once (the edges against the last frame).
    struct In {
        bool use = false, use_pressed = false, use_released = false;
        bool quick = false, quick_pressed = false;
        bool cancel = false;
        bool slow = false;          // LT held (with the stick drawing: slower)
        float ax = 0, ay = 0, am = 0;  // the aim stick past its dead zone (direction, 0..1 magnitude)
        bool mouse = false;         // the mouse is the aim
        float mx = 0, my = 0;
    };
    In read(const AimCtx& ctx, const AimRaw& raw, const AimTuning& tune);
    void radial(const AimCtx& ctx, const In& in, const AimTuning& tune, AimOut& out);
    void path(const AimCtx& ctx, const In& in, const AimTuning& tune, AimOut& out);
    void reticle(const AimCtx& ctx, const In& in, const AimTuning& tune, AimOut& out);
    void brush(const AimCtx& ctx, const In& in, const AimTuning& tune, AimOut& out);
    void trail_add(float x, float y);

    AimProfile profile_ = AimProfile::None;
    StrokeEmitter pen_;
    bool rt_on_ = false, lt_on_ = false;  // the triggers past their hysteresis
    bool use_ = false, quick_ = false;     // last frame's
    bool mouse_src_ = false;
    float mouse_last_x_ = -1000, mouse_last_y_ = -1000;
    // Radial
    float dir_x_ = 0, dir_y_ = -1;
    bool dir_kept_ = false;  // turned by the stick or the mouse during this hold (kept when the stick springs back)
    int blow_left_ = 0;
    bool hold_cancelled_ = false;  // B during this hold: nothing more until the use button is let go
    // Path, Reticle, Brush
    float want_x_ = 128, want_y_ = 96;
    bool drawing_ = false, walking_back_ = false;
    float ret_dx_ = 0, ret_dy_ = -24;  // the reticle, from Link
    bool ret_set_ = false;              // (placed in front of Link when the item comes out)
    int held_frames_ = 0;               // frames RT has been held this time
    bool held_moved_ = false;           // the reticle moved while held (a drag, not a tap)
    int tap_left_ = 0;                  // frames more a quick tap keeps the pen down (a 4-frame tap)
    // The reticle's point (from Link while the pen is up, kept to the reach and the screen), and the stick or mouse
    // moving it (Reticle, Brush).
    void move_reticle(const AimCtx& c, const In& in, const AimTuning& t, bool fixed);
    float trail_x_[AimHud::kTrail] = {}, trail_y_[AimHud::kTrail] = {};
    int trail_n_ = 0;
};

}  // namespace ntr
