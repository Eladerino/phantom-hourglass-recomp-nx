// Button actions for Spirit Tracks (the "Button actions" setting, on by default; off for a ROM with the D-pad patch,
// whose own code plays it). On the field the buttons play Link natively (st_pad.cpp: the D-pad patch's controls as
// hooks). Where Link cannot move (the game's screens, a conversation and its choices, the map, the train), the touch
// screen is played with a pointer instead (Pointer below): the D-pad or the stick moves it, A touches there (held:
// drags, e.g. drawing on the map or pulling the train's lever), B touches the screen's back arrow. The game itself
// never sees the face buttons, nor the D-pad without Select (Layout below), so they never act twice.
//
// Whether Link can move: the game's touch movement (func_ov017_020be44c, st_pad_field in st_pad.cpp) is told each
// field update whether the player controls Link now; not called, or told no, the pointer shows.
//
// The pointer is the engine's, shared with Phantom Hourglass (pointer.hpp).
#pragma once

#include <algorithm>
#include <cstdint>

#include "pointer.hpp"

namespace st::actions {

// What the game itself still sees of the buttons (as in Phantom Hourglass, its ph_actions.hpp: keep the two alike).
// It must not see the face buttons or the D-pad (they would also open its screens, as on a DS: Y the menu bar, B the
// map, A a message's next page or the rail map, the D-pad the rail screen, the characters' switch, the menu bar, the
// map), except the D-pad with Select held; Select alone is passed on when it is let go without the D-pad (a tap: the
// Collection), and Select + Up is the Collection too. Select + Start never reaches it (the program's menu). L, R and
// Start do: L or R takes out the item, Start pauses.
class Layout {
public:
    // One frame: the buttons the player holds and pressed (DS bits) -> what goes to the game as buttons.
    void step(uint32_t& held, uint32_t& pressed);
    void reset();  // the buttons went elsewhere meanwhile (the program's menu)

private:
    bool select_down_ = false, select_used_ = false;  // Select held, and the D-pad pressed meanwhile
    int select_tap_ = 0;                               // frames left of a Select let go alone
};

// The pointer on the touch screen, where Link cannot move (see above): the engine's (pointer.hpp), shared with
// Phantom Hourglass. In widescreen it reaches the margins too (a moved HUD button: main.cpp maps the touch back).
using Pointer = ntr::Pointer;

// Spirit Tracks only (below): the screens where the buttons play differently.
//
// The game's screen, from the overlays it has loaded (gOverlayManager: 18 slots of OverlayIndex, zeldaret/st
// include/System/OverlayManager.hpp). On the train the pointer's B touches nothing: the bottom left corner is "Route"
// there (16,182), not a back arrow. On the Spirit Flute the D-pad or stick slides the flute (Flute below) and L, R or
// X blows (as d0k3's QoL patch: L or R).
enum class Screen { Other, Train, Flute };
constexpr uint32_t kOverlayTrain = 30, kOverlayPanFlute = 11, kOverlayPlayerPanFlute = 109;  // (OverlayIndex)
constexpr int kOverlaySlots = 18;
Screen screen_of(const uint32_t* loaded, int count);

// The Spirit Flute with buttons: Left / Right (or the stick) held drags its pipes, from the middle of the screen, so
// the pipe on that side comes under Link's mouth (the pipes slide the other way: Right drags left). Let go: the drag
// ends, the pipe stays. (Measured 2026-11-30: a 48-pixel drag moves about one pipe; the hand and the line on the top
// screen show which.)
class Flute {
public:
    struct PipeResult {
        int pipe = -1;
        bool blow = false;
    };

    static constexpr int kPipeCount = 6;
    static constexpr int kSongCount = 5;  // 0 Awakening, 1 Healing, 2 Birds, 3 Light, 4 Discovery

    // One frame on the flute's screen: the touch to make (on while a direction is held). `stick_x`: -1..1.
    Pointer::Touch step(uint32_t held, float stick_x);
    // One frame for the 6-pipe accessibility bar (`target_pipe`: 0..5, -1 none) or active auto-play song.
    PipeResult step_pipe(int target_pipe);
    void start_song(int song_index);
    void stop_song();
    bool song_playing() const { return song_idx_ >= 0; }
    void reset();

    static constexpr int kY = 130;  // (on the pipes, clear of the back arrow)

private:
    bool dragging_ = false;
    float x_ = 128.0f;

    int song_idx_ = -1;
    int song_note_ = 0;
    int song_len_ = 0;
    int song_blow_frames_ = 0;
    int song_pause_frames_ = 0;
};

}  // namespace st::actions
