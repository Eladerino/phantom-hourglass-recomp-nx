// The ship at sea with buttons, keys and the mouse (the "Ship controls" setting, on by default, whatever the ROM): go
// and stop, the jump, the cannon, the sea chart and the view, each done as the player would do it with the stylus
// (touch_seq.hpp: a tap on the Go / Stop lever, on the jump button, on the sea, on Route; a touch held at the screen's
// edge). The ship keeps to the route drawn on the chart, as on the DS: there is no free steering.
//
// Measured 2026-12-10 on the USA release with scripted touches from a save state at sea (the PC build):
// - The lever (Go above, Stop below, x 216-256, y 67-135) is one switch: a tap anywhere on it flips it, whichever
//   half. So the controls read which way it is before tapping (Readback).
// - Its state is in the game's sprite buffer in main RAM (where it builds the OAM): the lit half is a sprite at x 222,
//   palette 8 (Go, y 87 and 103) or palette 9 (Stop, y 111 and 127). No other sprite matches, at sea or elsewhere.
// - The jump button (bottom centre, 128,183): a tap jumps (Link's height -180 -> 1057 -> 2437 over 16 frames).
// - The cannon fires toward a tapped point of the view; taps 15 frames apart each fire.
// - Held at (4,150), (252,150), (128,4), (128,150) the view turns left, right, up, down; none of them touches the
//   lever or the buttons.
// - Route (240,183) opens the chart on the touch screen; the lever is gone meanwhile (the stylus draws: Map mode).
// Not measured: the Ghost Ship chase (the ship steered with an on-screen wheel; no save state there yet). The lever is
// not shown there, so the controls step aside and the wheel is the stylus's (finger, mouse, the controller's pointer).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "touch_seq.hpp"
#include "vehicle_input.hpp"

namespace ph::boat {

// Where the ship's screen takes its touches (DS pixels).
constexpr int kLeverX = 237, kLeverGoY = 97, kLeverStopY = 120;  // the lever's two halves (either flips it)
constexpr int kJumpX = 128, kJumpY = 183;                        // the jump button
constexpr int kRouteX = 240, kRouteY = 183;                      // Route: the sea chart
constexpr int kAheadX = 128, kAheadY = 80;                       // the cannon's shot straight ahead (the Fire button)
constexpr int kLookStart = 3, kLookMinHold = 12, kLookGap = 4;  // the view: frames asked before it touches, frames it stays down
constexpr int kLookLeft[2] = {4, 150}, kLookRight[2] = {252, 150}, kLookUp[2] = {128, 4}, kLookDown[2] = {128, 150};
constexpr int kTapFrames = 3;        // a tap on the game's buttons (two frames is enough for the cannon)
constexpr int kLeverSettle = 20;     // frames after a tap on the lever before it is read again
constexpr int kFireGap = 15;         // frames between two shots (the cannon takes taps this far apart)

// The release's sprite buffer (zero: not verified for the release, nothing is read).
struct Addresses {
    uint32_t oam_lo = 0, oam_hi = 0;  // main RAM: the range scanned for the lever's sprite
    uint32_t salvage = 0;             // main RAM: the salvage arm's slider (USA, Europe; 0: not measured)
    uint32_t chart = 0;               // main RAM: a byte, 1 while the deck's own touch screen is up (USA; 0: not measured)
};
Addresses addresses_for(const std::string& game_code, int revision);  // "AZEE" USA, "AZEP" Europe (two states)
void set_release(const std::string& game_code, int revision);
const Addresses& release_addresses();

// What the game shows of the ship this frame.
struct Readback {
    bool valid = false;  // the release's addresses are known (else nothing below is)
    bool lever = false;  // the Go / Stop lever is on the touch screen (sailing, not the chart or a scene)
    bool going = false;  // ...on Go
};
// Reads it through `peek` (a 32-bit read of the game's memory).
Readback read(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek);

// The cannon's tap for the controller's sight. Tested on the Pixel 8, 2026-12-10: a tap at the touch screen's very edge
// (x 0 or 255, y near 0) is the game's "turn the view" strip, so a shot there turned the camera and went off at an
// angle. In widescreen the sight can also be beside the DS's 256 pixels, where the game takes no touch. So a sight
// outside the safe box below is moved toward the cannon (`ox`,`oy`: Link on the deck, DS pixels) along the line to it
// until it is inside: the shot keeps its direction on the sea (a straight line on the sea is straight on the screen)
// and lands nearer. A sight inside the box is tapped where it is.
constexpr int kSightEdge = ntr::kSafeEdge, kSightTop = ntr::kSafeTop;  // the safe box: x 16..239, y 12..191 (vehicle_input.hpp)
void sight_tap(float ox, float oy, float sx, float sy, int& tx, int& ty);

// What the ship's controls are for this frame, from the course (ph_warp.hpp: 0 the sea) and the lever: the ship
// (Boat), the stylus's own (Map: the chart, a scene at sea, the Ghost Ship's wheel), or nothing (None).
// `deck`: the deck's own touch screen up (read_deck: 1, 0, -1 not known). Down, the touch screen is the stylus's even
// with the lever still read (the slate with a route set). The caller also gives 0 with the 3D on the top screen
// (POWCNT1): the chart opened from Route leaves the deck's flag up (and the lever in the sprite buffer), but takes the
// 3D up top; the deck and the slate keep it below. Without a route the deck shows no lever, but it is still the ship (the
// view, the cannon), not the stylus's chart. (The screens do not tell: the chart keeps the 3D where it was.)
ntr::VehicleMode mode(int course, const Readback& rb, int deck = -1);

// The ship's controls, one frame at a time (pure: tests/test_boat.cpp).
class Boat {
public:
    // One frame on the ship: the player's intent and the game's state -> the touches to make, queued on `seq`, and
    // `look` (the view's touch this frame, when `seq` has nothing).
    void step(const ntr::VehicleIntent& in, const Readback& rb, ntr::TouchSeq& seq, ntr::TouchPoint& look);
    void reset();
    ntr::VehicleHud hud() const;
    bool going() const { return going_; }  // as last known (read back, else as last asked)
    int wanted() const { return want_; }   // -1 none, 0 stop, 1 go: asked for, not shown yet

private:
    void start(ntr::TouchSeq& seq);

    bool going_ = false;
    int want_ = -1;
    int attempts_ = 0;    // taps on the lever for want_ (read back: given up after two)
    int settle_ = 0;      // frames until the lever is read again
    int fire_wait_ = 0;   // frames until the cannon takes another shot
    bool looking_ = false;
    int look_frames_ = 0;  // frames the stick has asked for the view in a row (a blip is not a touch)
    const int* last_look_ = kLookLeft;
    int look_held_ = 0;    // frames the view's touch has been down (released early it reads as a tap: a shot)
};

// The salvage arm (the minigame at sea): one slider on the touch screen, the handle dragged left and right steers the
// arm, up and down speeds it or slows it. Measured on USA (five states, the handle at each end): the slider's object
// keeps the handle's offset from its centre, x -50..50 and y -10..10 (down +), at `salvage` + 4 and + 8, with
// `salvage` - 0x10 pointing at `salvage` + 0x760 (its own list) while it is up. Drawn at kSlideX,kSlideY + offset.
constexpr int kSlideX = 126, kSlideY = 172, kSlideW = 50, kSlideH = 10;
struct SalvageRead {
    bool on = false;
    int x = 0, y = 0;  // the handle's offset, DS pixels
};
// Not the deck: the touch screen is the stylus's (the chart, the slate, salvage, a scene). USA: the byte at 0x02060D78
// is 1 while the deck's own screen is up (Menu, Route; the lever with a route), 0 for the chart, the slate, salvage
// and Linebeck talking (14 states). Europe: 0x02063100, the same (7 states: the deck with and without a route, the chart,
// the slate with and without one; salvage and talking not measured). Not measured: -1 (as before).
int read_deck(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek);  // 1 up, 0 not, -1 unknown
SalvageRead read_salvage(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek);

// The stick is the handle: where it points, the handle goes (at rest: back to the middle, then let go). A touch held
// from the handle where it is, slid toward the stick's place a few pixels a frame (a jump would miss the handle).
class Salvage {
public:
    ntr::TouchPoint step(const SalvageRead& rd, float stick_x, float stick_y);
    void reset() { down_ = false; }
    bool down() const { return down_; }

private:
    bool down_ = false;
    float x_ = 0, y_ = 0;  // the touch, as an offset from the slider's centre
};

}  // namespace ph::boat
