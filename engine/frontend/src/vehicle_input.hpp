// Vehicle controls (the Phantom Hourglass ship, the Spirit Tracks train): what the player does with every input they
// have - both sticks, the triggers, buttons and keys, the mouse, the on-screen touch zones - blended into one intent
// per frame that each game's vehicle module (ph_boat, st_train) turns into the game's own controls. Plain data and
// logic, no SDL (tests/test_vehicle_input.cpp): the main loop fills a VehicleRaw from SDL, the game thread blends it.
#pragma once

#include <cstdint>

namespace ntr {

// What the player is driving, as the game's vehicle module detects it each frame.
enum class VehicleMode : uint8_t {
    None,         // on foot (or a screen with no vehicle): the vehicle controls do nothing
    Boat,         // the ship at sea
    BoatSalvage,  // the salvage arm
    BoatCannon,   // the ship's cannon game
    Train,        // the train on the rails
    Map,          // the sea chart or the rail map is open: the stylus draws the route, as on the DS
};
const char* vehicle_mode_name(VehicleMode m);
// The vehicle has on-screen touch controls of its own (touch_zones.hpp): the train only. The ship's controls are the
// game's own touch controls (its lever, Jump and Route buttons, a tap on the sea fires), so at sea the touch screen
// stays the stylus; its controller, keyboard and mouse controls are the vehicle controls.
inline bool vehicle_touch_controls(VehicleMode m) { return m == VehicleMode::Train; }

// The cannon's touch for the controller's pointer (the ship's sight, the train's reticle). On both vehicles a touch
// held at the touch screen's very edge (x 0 / 255, the top) turns the view (the games' own), so a shot aimed there
// turned the camera instead (Pixel 8, 2026-12-10); in widescreen the pointer can also be beside the DS's 256 pixels,
// where the game takes no touch. A pointer outside the safe box (x 16..239, y 12..191) is moved toward the cannon
// (`ox`,`oy`, DS pixels) along the line to it until it is inside: the shot keeps its direction on the ground or sea (a
// straight line there is straight on the screen) and lands nearer. Inside the box it is touched where it is.
constexpr int kSafeEdge = 16, kSafeTop = 12;
void edge_safe_touch(float ox, float oy, float sx, float sy, int& tx, int& ty);

// The player's buttons for a vehicle, whatever device they come from (a gamepad's, keys, an on-screen zone): bits of
// VehicleRaw::buttons. Which physical button sets which is each game's (the defaults in its vehicle module).
enum VehicleButton : uint32_t {
    kVbFire = 1u << 0,         // the cannon at the reticle
    kVbWhistle = 1u << 1,      // the train's whistle
    kVbJump = 1u << 2,         // the ship's jump
    kVbMap = 1u << 3,          // the sea chart / rail map
    kVbGearUp = 1u << 4,       // the train's lever one notch up / the ship's go
    kVbGearDown = 1u << 5,     // one notch down / stop
    kVbSwitchLeft = 1u << 6,   // the next junction to the left
    kVbSwitchRight = 1u << 7,  // ... to the right
    kVbSteerLeft = 1u << 8,    // digital steering (keys, D-pad), where the game steers
    kVbSteerRight = 1u << 9,
    kVbSteerUp = 1u << 10,
    kVbSteerDown = 1u << 11,
};

// One frame of the player's input, from every source. Sticks -1..1 with y down, triggers 0..1.
struct VehicleRaw {
    float lx = 0, ly = 0;  // left stick (every open pad: the one pushed farthest)
    float rx = 0, ry = 0;  // right stick
    float lt = 0, rt = 0;  // triggers (the farthest pulled)
    uint32_t buttons = 0;  // VehicleButton bits held, pads and keys
    float mouse_dx = 0, mouse_dy = 0;  // relative mouse motion this frame, window pixels
    bool mouse_left = false, mouse_right = false;
    // The touch zones (touch_zones.hpp, V3): the floating stick, buttons held, the viewport's camera drag this frame
    // (DS pixels) and its last tap.
    float touch_x = 0, touch_y = 0;
    uint32_t touch_buttons = 0;
    float touch_cam_dx = 0, touch_cam_dy = 0;
    // Where to aim (DS pixels on the touch screen): a viewport tap or the mouse pointer.
    float aim_x = 0, aim_y = 0;
    bool aim_valid = false;
    int throttle = -1;  // a gear chosen on the touch throttle rail (V3), -1 none
};

struct VehicleTuning {
    float dead_zone = 0.20f;           // radial, of a stick's full travel
    float trigger_on = 0.50f;          // a trigger pulled this far is a press...
    float trigger_off = 0.30f;         // ...and let back this far its release (no chatter at the threshold)
    float stick_cam_speed = 4.0f;      // camera units per frame at 60 fps with the right stick fully over
    float mouse_cam_scale = 0.25f;     // camera units per window pixel of mouse motion
    float cam_max = 16.0f;             // most camera units in one frame, all sources together
};

// What the player wants this frame.
struct VehicleIntent {
    float steer_x = 0, steer_y = 0;  // -1..1, y down (dead zone applied)
    float cam_dx = 0, cam_dy = 0;    // camera turn this frame, clamped to +-cam_max
    float aim_x = 0, aim_y = 0;
    bool aim_valid = false;
    int gear_step = 0;   // -1, 0, +1: the lever one notch, on the frame it is asked for
    int switch_dir = 0;  // -1 left, +1 right, 0 none: on the frame it is asked for
    int throttle = -1;   // a gear asked for outright (touch rail), -1 none
    bool fire = false, whistle = false, jump = false, map = false;                  // held
    bool fire_pressed = false, whistle_pressed = false, jump_pressed = false, map_pressed = false;  // went down
};

// What the vehicle HUD shows (each game draws it from its vehicle state).
struct VehicleHud {
    int gear = 0;               // the train: -1 reverse, 0 stop, 1-3 (or the ship: 0 stop, 1 go)
    bool reverse_armed = false; // stopped by the detent: one more step down enters reverse
    int queued_switch = 0;      // -1 / +1: the next junction's branch, chosen ahead
    bool reticle = false;       // the cannon's aim point is shown
};

// A stick through a radial dead zone: inside it 0, outside it rescaled so the edge of the zone is 0 and full travel 1.
void radial_dead_zone(float& x, float& y, float dead_zone);

// Blends a frame's VehicleRaw into a VehicleIntent. Keeps the last frame's buttons and triggers for the edges.
// - Buttons: every source OR'ed (pads, keys, touch zones, the mouse's buttons as fire).
// - Steering: the left stick or the touch stick, whichever is pushed farther (as the main loops do for Link's stick),
//   then the digital steering if it is farther still.
// - Camera: right stick (scaled by `dt`, seconds), mouse and touch drags summed, then clamped.
// - Gear: a trigger pulled past trigger_on (RT up, LT down) or a gear button going down, one step per press; both
//   ways at once cancel.
class VehicleInput {
public:
    explicit VehicleInput(VehicleTuning t = {}) : tuning_(t) {}
    VehicleIntent blend(const VehicleRaw& raw, float dt);
    void reset();  // (leaving the vehicle: no edges carried over to the next time)
    VehicleTuning& tuning() { return tuning_; }

private:
    VehicleTuning tuning_;
    uint32_t last_buttons_ = 0;
    bool lt_on_ = false, rt_on_ = false;
};

}  // namespace ntr
