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
// Link holds a block (a rock, a box, a crate): both interact sites refresh it whether the buttons' hooks are on or
// not (ph_pad_push, ph_pad_push_hold), so it counts with Button actions off too. The controller's needed pointer
// stays away then (main.cpp), as the D-pad and the stick are the block's.
bool holding_block();

// A block held: what the buttons' way (the world's angle, 0x10000 a turn) asks of it, with Link facing `facing` (at
// the block): towards it within 45 degrees a push, away from it a pull, 67.5 to 112.5 degrees off either side
// letting go, else nothing (between: a slip of the stick does not drop it).
enum GrabStep { kGrabNone, kGrabPush, kGrabPull, kGrabLetGo };
inline GrabStep grab_step(int way, int facing) {
    int off = (way - facing) & 0xFFFF;
    if (off > 0x8000) off = 0x10000 - off;  // 0 (towards the block) .. 0x8000 (away)
    if (off <= 0x2000) return kGrabPush;
    if (off >= 0x6000) return kGrabPull;
    if (off >= 0x3000 && off <= 0x5000) return kGrabLetGo;
    return kGrabNone;
}

// A shop's ware or button as the game takes it (ph_shop_ware): the box on the touch screen where a touch is on it (DS
// pixels, x1 y1 past it - found with the game's own touch checks), a 2D button (Buy, Quit) or a ware, and a ware held
// up to look at.
struct ShopWareSpot {
    uint32_t actor = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool button = false;
    bool raised = false;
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
extern "C" int ph_pad_push(NtrCpu* c);      // LinkStateInteract (block held, ov005): bl PlayerControl::func_020b0778
extern "C" int ph_pad_push_hold(NtrCpu* c); // LinkStateInteract (a push step, ov005): bl CheckNotTouching
