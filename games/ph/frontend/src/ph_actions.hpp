// Button actions for Phantom Hourglass (the "Button actions" setting): the game is played with the stylus only - the
// DS's buttons just open screens - so the buttons are given Link's moves natively, on a clean ROM of any region:
//
//   D-pad          run (with Y held: walk)              Select + D-pad   the D-pad's own screens (menu, items, map)
//   A              talk, look, pick up, throw, attack in front; a message: its next page (B too)
//   A + D-pad      roll that way
//   A on a block   hold it: then the D-pad towards it pushes, away pulls, to the side (or B) lets go
//   B              wide slash;  B + D-pad  long slash;  Y + B (or X)  spin attack
//   L, R, Start    as the DS's (hold an item, pause / skip);  Select alone, Select + Up: the Collection
//   Select + Start the program's menu (main.cpp; on the phone GameActivity.java) - never the Collection
//
// Where Link cannot move (the game's screens, a conversation, a choice, the map), the touch screen is played with a
// pointer instead (Pointer below): the D-pad or the stick moves it, A touches there (held: drags, e.g. drawing on the
// map), B touches the screen's back arrow. Holding L or R (an item held, ready) brings it too, on Link: A draws the
// boomerang's path, aims the bow, places a bomb.
//
// The same layout as StraDaMa's D-pad patch, so a patched ROM and a clean one play alike; on the USA D-pad patched ROM
// this takes over from the patch's code (ph_pad_hooks.hpp, patch_takes_over), on other patched ROMs that code does it
// and this steps aside. It is our own code at the points in the game where it decides what a touch does
// (ph_pad_hooks.cpp, frontend/config/<code>/hooks.txt "at" hooks): the movement, the sword's stroke, the spin, the
// roll, a touch in front of Link, a message's page.
//
// Here: what the game itself still sees of the buttons. It must not see the face buttons or the D-pad (they would also
// open its screens, as on a DS), except the D-pad with Select held; Select alone is passed on when it is let go
// without the D-pad (a tap), and Select + Up is the Collection too.
#pragma once

#include <algorithm>
#include <cstdint>

#include "pointer.hpp"

namespace ph::actions {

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
// Spirit Tracks.
using Pointer = ntr::Pointer;

}  // namespace ph::actions
