// Button actions, in the game (ph_actions.hpp says what they do): "at" hooks on the instructions where Phantom
// Hourglass decides what the stylus does (frontend/config/<code>/hooks.txt). Each does that instruction's own work
// and then, while Button actions are on, what the buttons ask for. Written from the decomp (zeldaret/ph) and the
// places StraDaMa's D-pad patch showed; our own code (the patch has no licence and none of it is used here).
#pragma once

#include <cstdint>
#include <vector>

#include "ntr/recomp.h"

namespace ph::padhooks {

void set_release(bool europe);  // AZEP: the Europe release's addresses
void set_active(bool on);       // Button actions on, and the ROM's own code not a patch of this
void set_debug(bool on);
bool debug();        // log A's presses and taps (PH_PAD_DEBUG, or pad-debug.txt in the data folder)
// Each frame, before the game runs: the DS buttons the player holds and pressed (before ph::actions::Layout takes
// them from the game).
void set_buttons(uint32_t held, uint32_t pressed);
// The analog stick (-1..1, y down; 0 0 at rest), before set_buttons: Link goes exactly that way, walking when it is
// pushed a little; it also counts as the D-pad's direction (a roll, a long slash).
void set_stick(float x, float y);
// A's tap in front of Link (ph_pad_interact): true, and where (DS pixels), while the touch screen should be touched.
bool tap(int& x, int& y);
// Where Link was on the touch screen when he last could move (DS pixels); false: not known yet.
bool link_on_screen(int& x, int& y);
// The way Link faced on the touch screen then (a unit vector, y down); false: not known yet.
bool link_facing(float& x, float& y);

// A shop's ware as the game shows it (ph_shop_ware): where it is on the touch screen (the game's own world-to-screen,
// DS pixels - where it takes a touch on it), its size there (pixels), held up to look at, and the camera's aspect
// ratio (4.12; 0x1555 the DS's 4:3, wider with widescreen).
struct ShopWareSpot {
    uint32_t actor = 0;
    int x = 0, y = 0, radius = 8;
    bool raised = false;
    uint32_t aspect = 0x1555;
};
// The wares seen in the last frames (none: not in a shop), and the shopkeeper's state then (ActorItemSellerBase
// +0x474: 2 while the player chooses; -1 not known).
bool shop_wares(std::vector<ShopWareSpot>& out, int& seller_state);

}  // namespace ph::padhooks

extern "C" int ph_pad_move(NtrCpu* c);      // PlayerControl::func_020b7924: bl InitTouchMovement
extern "C" int ph_pad_slash(NtrCpu* c);     // PlayerControl::func_020b0b0c: mov r0, #0 (no sword stroke)
extern "C" int ph_pad_spin(NtrCpu* c);      // TouchGesture::Update: strb r1, [r0, #4] (the circle drawn)
extern "C" int ph_pad_roll(NtrCpu* c);      // LinkStateRoll::vfunc_20: bl (the stylus asks for a roll)
extern "C" int ph_pad_interact(NtrCpu* c);  // PlayerControl::func_020b7924: strh r1, [r4, #0x62]
extern "C" int ph_pad_dialog(NtrCpu* c);    // UnkStruct_020397f8::vfunc_44: ldrh r1, [r0, #0x34] (a message)
extern "C" void ph_shop_ware(NtrCpu* c);    // ActorShopItemBase::vfunc_14 (before): a shop's ware, each frame
