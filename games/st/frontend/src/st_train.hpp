// The train with buttons, keys and the mouse (the "Train controls" setting, on by default, whatever the ROM: a D-pad
// patched one's own code never sees the buttons they take on the train): the lever's gears, the
// whistle, the rail switch and the view, each done as the player would do it with the stylus (touch_seq.hpp: a drag
// on the lever, a pull on the cord, a slide of the switch's handle, a touch held at the screen's edge). The game's own
// state is read back where the release's addresses are verified (USA so far, below); elsewhere the module keeps its
// own count of the gear, and a junction's switch is slid at once instead of queued.
//
// Measured 2026-12-08 on the USA release with scripted touches from save states (the PC build), the same at 4:3,
// 16:9, 21:9 and 16:10: touches are DS pixels, the renderer moves the gear box and the cord out to the edge in
// widescreen, not where the game takes their touches.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "touch_seq.hpp"
#include "vehicle_input.hpp"

namespace st::train {

// The gears, as the game numbers them (the index of its TrainSpeedPreset entry).
enum Gear : int { kReverse = 0, kStop = 1, kSlow = 2, kFast = 3 };

// Where the train's screen takes its touches (DS pixels).
constexpr int kLeverX = 246;
constexpr int kNotchY[4] = {133, 118, 103, 87};  // reverse, stop, slow, fast (each notch's centre: a drag starts there)
// Where a drag to each notch ends: Fast only takes when the drag goes past its notch (ending at 87 it stays in Slow;
// at 80 and above it shifts, measured 2026-12-09).
constexpr int kNotchDragY[4] = {133, 118, 103, 76};
constexpr int kCordX = 231, kCordTopY = 20, kCordPulledY = 60;  // the whistle's cord, pulled down
constexpr int kSwitchY = 165, kSwitchLeftX = 100, kSwitchRightX = 152;  // the rail switch's handle, slid either way
// Held there, the view turns that way (the game's own: "touch and hold at the screen's edge"). (128,150) rather than
// the bottom edge: the switch's handle, the Route and Menu buttons are along it.
constexpr int kLookLeft[2] = {4, 96}, kLookRight[2] = {252, 96}, kLookUp[2] = {128, 4}, kLookDown[2] = {128, 150};

constexpr int kDragFrames = 10, kHoldFrames = 6;  // a drag of the lever or the switch, then held at its end
constexpr int kDetentFrames = 20;                  // at Stop this long before a step down enters Reverse
constexpr int kDetentCueFrames = 120;              // the HUD's "Down: reverse" after a step down stopped at Stop

// The game's train, read from its memory (zero `train_ptr`: not verified for the release, nothing is read). Main RAM
// only: the frontend's reads of DTCM came back wrong in a test run, so the DTCM pointers to it are not used.
struct Addresses {
    uint32_t train_ptr = 0;    // main RAM word (the train overlay's data): the train's object while on the train
    uint32_t ctrl_offset = 0;  // its controller, at this offset in it
};
// The addresses for a release ("BKIE": USA verified; the European releases none yet).
Addresses addresses_for(const std::string& game_code, int revision);

// The release being played (set once at start, from the ROM), and its addresses.
void set_release(const std::string& game_code, int revision);
const Addresses& release_addresses();

// What the game shows of the train this frame.
struct Readback {
    bool valid = false;         // the controller was found (else the rest is unknown)
    int gear = -1;              // Gear
    bool switch_shown = false;  // the rail switch's handle is up (a fork ahead)
    bool whistling = false;
};
// Reads it through `peek` (a 32-bit read of the game's memory).
Readback read(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek);

struct Options {
    bool reverse_detent = true;   // a step down stops at Stop first (kDetentFrames), so braking cannot slip into Reverse
    bool queued_switches = true;  // a switch asked for before the fork is slid when its handle comes up
};

// The train's controls, one frame at a time (pure: tests/test_train.cpp).
class Train {
public:
    // One frame on the train: the player's intent and the game's state -> the touches to make, queued on `seq` (a
    // gear, the whistle, the switch), and `look` (the view's touch this frame, when `seq` has nothing).
    void step(const ntr::VehicleIntent& in, const Readback& rb, ntr::TouchSeq& seq, ntr::TouchPoint& look);
    void reset();  // off the train: the next trip starts at Stop
    ntr::VehicleHud hud() const;
    int gear() const { return gear_; }  // as last known (read back, else as set)
    int target() const { return target_; }
    int queued_switch() const { return queued_; }
    Options& options() { return options_; }

private:
    void start(ntr::TouchSeq& seq);  // a new gesture: lifted first if the view's touch was down

    Options options_;
    int gear_ = kStop;       // the gear as last known
    int target_ = kStop;     // the gear asked for
    bool want_ = false;      // target_ still to be made
    int attempts_ = 0;       // drags made for target_ (read back: tried again once if the gear did not move)
    int stop_frames_ = kDetentFrames;  // frames at Stop (the detent; a trip starts at rest, so a step down reverses)
    int cue_frames_ = 0;     // frames left of the detent's cue
    int queued_ = 0;         // -1 / +1: the switch asked for
    bool whistle_ = false;   // the cord is being held down
    bool looking_ = false;   // the view's touch was down last frame
    bool readback_ = false;  // the last frame's state was read back
};

}  // namespace st::train
