// The vehicle controls on a touch screen (phones, tablets, touch PCs, the Steam Deck): every finger at once, each
// owned by the zone it went down on until it lifts. Over the picture a few drawn controls (the train's throttle rail,
// its whistle, the switch's arrows; the ship's floating stick), the rest of the touch screen the game's view: a quick
// tap there is a tap for the game (the cannon fires at it, the game's buttons take it), a drag turns the camera.
// "Classic stylus" makes the touch screen the stylus again, the drawn controls still working beside it.
//
// One VehicleLayout (rectangles in window pixels) is both what the fingers hit and what is drawn, the way the menu's
// Geometry is. Plain logic, no SDL (tests/test_touch_zones.cpp): the main loop feeds the fingers in and hands the
// result to the game thread through a VehicleTouchLink; the game thread draws the layout with draw_vehicle_layout.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "layout.hpp"
#include "vehicle_input.hpp"

namespace ntr {

enum class ZoneKind : uint8_t {
    None,
    LeftControl,    // a floating stick: where the finger went down is its centre (the ship's steering)
    ThrottleRail,   // a column of notches: the notch under the finger is the gear asked for (the train's lever)
    Button,         // held while the finger is down on it (wherever it slides after)
    Viewport,       // the game's view: a tap is the game's (aim, fire), a drag turns the camera
    DsPassthrough,  // the stylus, as without the vehicle controls ("Classic stylus", the sea chart, the rail map)
};

struct Zone {
    ZoneKind kind = ZoneKind::None;
    Rect rect;                    // window pixels
    uint32_t button = 0;          // Button: its VehicleButton bit
    bool toggle = false;          // Button: each touch flips it on or off (latched), not held; not sent to the game
    std::string label;            // drawn on it (Button)
    int notches = 0;              // ThrottleRail: how many (notch 0 at the bottom)
    std::array<const char*, 4> notch_labels{};  // ThrottleRail: each notch's, bottom up
};

// The player's choices for the overlay (the phone's menu: NativeInput; the PC: defaults until V5's settings).
struct VehicleOverlay {
    float scale = 1.0f;          // the drawn controls' size
    float opacity = 0.6f;        // and how solid they are drawn
    bool throttle_left = false;  // the throttle rail on the left (the buttons then on the right)
    bool classic_stylus = false; // the touch screen is the stylus (DsPassthrough), not the view
};

struct VehicleLayout {
    static constexpr int kMaxZones = 8;
    std::array<Zone, kMaxZones> zones{};
    int count = 0;
    float ds_px = 1.0f;     // window pixels per DS pixel on the touch screen (the thresholds are in DS pixels)
    float opacity = 0.6f;
    Rect touch;             // the touch screen as shown (window pixels)

    bool add(const Zone& z);
    // The zone at a window point: the first in order (the drawn controls come before the view under them); -1 none.
    int hit(float x, float y) const;
    int find(ZoneKind kind, uint32_t button = 0) const;  // the first zone of that kind (and button); -1 none
};

// The layout for a vehicle mode, in a window `win_w` x `win_h` with the touch screen shown at `touch` (w 0: not
// shown: only drawn controls, no view). None: no zones at all.
VehicleLayout vehicle_layout(VehicleMode mode, float win_w, float win_h, const Rect& touch, const VehicleOverlay& o);

struct TouchTuning {
    float tap_ds = 12.0f;      // a touch in the view that moves less than this (DS pixels)...
    uint64_t tap_ms = 180;     // ...and lifts within this is a tap; anything else a camera drag
    float stick_ds = 24.0f;    // the floating stick's full travel (DS pixels)
};

// What the fingers did, for the game thread.
struct TouchOutput {
    float stick_x = 0, stick_y = 0;  // the floating stick, -1..1 (y down)
    uint32_t buttons = 0;            // VehicleButton bits held
    float cam_dx = 0, cam_dy = 0;    // the view dragged (DS pixels) since the last take()
    int throttle = -1;               // a notch moved to on the rail since the last take() (-1 none)
    int taps = 0;                    // taps in the view since the last take()...
    float tap_x = 0, tap_y = 0;      // ...the last one's point (window pixels)
    bool stylus = false;             // the passthrough finger is down...
    float stylus_x = 0, stylus_y = 0;  // ...there (window pixels)
};

class TouchZones {
public:
    static constexpr int kMaxFingers = 10;

    explicit TouchZones(TouchTuning t = {}) : tuning_(t) {}

    // The layout for fingers that go down from now on (a finger already down keeps the zone it went down on).
    void set_layout(const VehicleLayout& l) { layout_ = l; }
    const VehicleLayout& layout() const { return layout_; }

    // A finger's events, window pixels, `ms` a clock in milliseconds. A finger that goes down on no zone is not
    // tracked; one past kMaxFingers neither.
    void down(uint64_t id, float x, float y, uint64_t ms);
    void move(uint64_t id, float x, float y, uint64_t ms);
    void up(uint64_t id, float x, float y, uint64_t ms);
    void cancel(uint64_t id);  // (lifted without effect: no tap)
    void clear();              // every finger forgotten (the vehicle left), the pending output and toggles too

    // The output: what is held now, and what happened since the last take() (then cleared).
    TouchOutput take();
    const TouchOutput& peek() const { return out_; }

    int fingers() const;
    uint32_t held_zones() const;  // bit i: a finger is on zone i of the layout it went down on (for drawing)
    int rail_notch() const;       // the notch a finger holds on the rail, -1 none
    uint32_t latched() const { return latched_; }  // the toggle buttons on (VehicleButton bits)
    // The floating stick while held: its centre and the finger (window pixels).
    bool stick(float& cx, float& cy, float& x, float& y) const;

private:
    struct Finger {
        bool used = false;
        uint64_t id = 0;
        int zone = -1;  // index in the layout at the time it went down
        Zone z;         // (a copy: the layout may change while the finger is down)
        float ds_px = 1.0f;
        float x0 = 0, y0 = 0, x = 0, y = 0;
        uint64_t t0 = 0;
        bool drag = false;  // Viewport: it became a camera drag
        int notch = -1;     // ThrottleRail
        bool stylus = false;  // DsPassthrough: it is the stylus (the first such finger only)
    };
    Finger* find(uint64_t id);
    void update_held();
    int notch_at(const Finger& f, float y) const;

    TouchTuning tuning_;
    VehicleLayout layout_;
    std::array<Finger, kMaxFingers> fingers_{};
    TouchOutput out_;
    uint32_t latched_ = 0;
};

// What the game thread draws of the zones: the layout, and what the fingers hold on it.
struct VehicleDraw {
    VehicleLayout layout;
    uint32_t held_zones = 0;
    int rail_notch = -1;
    uint32_t latched = 0;              // the toggle buttons on
    bool stick = false;                // the floating stick is held...
    float stick_cx = 0, stick_cy = 0;  // ...its centre
    float stick_x = 0, stick_y = 0;    // ...and the finger
};

// The main thread's fingers to the game thread. The main thread publishes after its events each turn; the game thread
// takes once a frame (what happened since adds up meanwhile, so nothing is lost when the two run at different rates).
class VehicleTouchLink {
public:
    // Main thread: `out` (just taken from `z`), its taps' point already in DS pixels (`tap_ds_x/y`). `on`: the zones
    // are in use (off: the game thread gets nothing and draws nothing; what was pending is dropped).
    void publish(bool on, const TouchZones& z, const TouchOutput& out, int tap_ds_x, int tap_ds_y);
    // Game thread, once a frame: into the vehicle's raw input (stick, buttons, camera, throttle, a tap as fire at
    // its point). False when the zones are off.
    bool take(VehicleRaw& raw);
    // Game thread, to draw. False when the zones are off.
    bool drawn(VehicleDraw& d);
    bool on() const { return on_.load(); }

private:
    std::atomic<bool> on_{false};
    std::mutex mutex_;
    float stick_x_ = 0, stick_y_ = 0;
    uint32_t buttons_ = 0;
    float cam_dx_ = 0, cam_dy_ = 0;
    int throttle_ = -1;
    int taps_ = 0, tap_x_ = 0, tap_y_ = 0;
    VehicleDraw draw_;
};

// Draws the zones' controls (not the view: it is the game's picture) with `fill` (a box, ARGB) and `text` (8x8
// letters, one square each, at a size). `rail_gear`: the notch the game's gear is at (-1 unknown), lit on the rail.
using FillFn = std::function<void(const Rect&, uint32_t)>;
using TextFn = std::function<void(float x, float y, float size, const std::string&, uint32_t)>;
void draw_vehicle_layout(const VehicleDraw& d, int rail_gear, const FillFn& fill, const TextFn& text);

}  // namespace ntr
