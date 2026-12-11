// Button actions for Spirit Tracks (the "Button actions" setting, on by default; in a game built from a USA D-pad
// patched ROM they take over from the patch's own code, patch_takes_over below; off for another patched one). On the field the buttons play Link natively (st_pad.cpp: the D-pad patch's controls as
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

// A game built from a patched ROM where Button actions take over from the patch's own code (the ROM's SHA-1, lower-case
// hex): at each place its patch changes, st_pad.cpp runs the clean code instead while they are on. d0k3's D-pad patch
// v0.9c on the USA dump, and its D-pad + QoL version (the same ARM9; the QoL part is in the ARM7, ST-PORT.md). The
// European PT-BR D-pad patch is not checked: it keeps its own controls.
inline bool patch_takes_over(const char* sha1_hex) {
    static const char* const kChecked[] = {
        "6a63d88702c34da626e273dfca4931d52ac4551b",  // USA, D-pad patch v0.9c
        "6896c1db2b3a725cb991f711a875fc2228b7620e",  // USA, D-pad + QoL patch v0.9c
    };
    if (!sha1_hex) return false;
    for (const char* s : kChecked) {
        const char* a = s;
        const char* b = sha1_hex;
        while (*a && (*b | 0x20) == *a) a++, b++;
        if (!*a && !*b) return true;
    }
    return false;
}

// A hook in place of the flag-setting instruction before a conditional branch (`branch`, the branch's ARM word): the Z
// flag to set so that the branch is taken when `taken` (what the clean code's own test and branch would do). The patch
// may have turned the branch the other way round (beq for bne).
inline uint32_t z_for_branch(uint32_t branch, bool taken) {
    const uint32_t cond = branch >> 28;  // (0: EQ, taken on Z; 1: NE, taken on not Z)
    return (cond == 0x0) == taken ? 1u : 0u;
}

}  // namespace st::actions
