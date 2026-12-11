#include "ph_aim.hpp"

#include <cstdio>

#include "ntr/runtime.hpp"
#include "ph_pad_hooks.hpp"
#include "ph_temple.hpp"

namespace ph::aim {
namespace {
constexpr uint32_t kItemManager = 0x027E0FB4;    // gItemManager (DTCM): ItemManager*
constexpr uint32_t kPlayerControl = 0x027E0FB8;  // gPlayerControl (DTCM): PlayerControl*
constexpr uint32_t kEquippedItem = 0x00;         // ItemManager::mEquippedItem (ItemFlag)
constexpr uint32_t kUsingEquipItem = 0x79;       // PlayerControl::mUsingEquipItem (bool)

bool guest(uint32_t a) { return a - 0x02000000u < 0x400000u; }

int g_item = -1, g_using = -1;
bool g_out = false;
float g_ax = -1, g_ay = -1;
}  // namespace

ntr::AimCtx context(const std::function<uint32_t(uint32_t)>& peek32, uint32_t held, bool link_free) {
    ntr::AimCtx c;
    const uint32_t im = peek32(kItemManager);
    c.item = guest(im) ? int(int32_t(peek32(im + kEquippedItem))) : -1;
    const uint32_t pc = peek32(kPlayerControl);
    g_using = guest(pc) ? int((peek32(pc + (kUsingEquipItem & ~3u)) >> (8 * (kUsingEquipItem & 3))) & 0xFF) : -1;
    c.item_out = link_free && (held & (ntr::KeyL | ntr::KeyR));
    g_item = c.item, g_out = c.item_out;
    int lx = 0, ly = 0;
    c.anchor_valid = ph::padhooks::link_on_screen(lx, ly);
    if (c.anchor_valid) c.anchor_x = float(lx), c.anchor_y = float(ly);
    g_ax = c.anchor_valid ? c.anchor_x : -1, g_ay = c.anchor_valid ? c.anchor_y : -1;
    // (where the game measures an aim from: the screen's middle, the plan's lead - compare with Link in the debug line)
    c.origin_x = 128, c.origin_y = 96;
    if (!ph::padhooks::link_facing(c.facing_x, c.facing_y)) c.facing_x = 0, c.facing_y = -1;
    // The temple's hall: L and R are the floor picker's (ph_temple.hpp).
    if (!c.item_out || !ph::temple::picker_text().empty()) return c;
    c.profile = profile_of(c.item);
    switch (c.item) {
        case kBow: c.radius_px = 48, c.range_px = 96; break;
        case kBombBag: c.radius_px = 24, c.range_px = 72, c.throws = true; break;
        case kBoomerang: c.range_px = 128; break;
        case kBombchuBag: c.range_px = 128, c.max_step = 4; break;  // (its path: points 1 unit apart at least)
        case kGrapplingHook: c.range_px = 96; break;
        case kHammer: c.range_px = 128, c.hold_charges = true; break;  // (40 was much too short to play with)
        case kShovel: c.range_px = 24; break;
        default: break;
    }
    return c;
}

std::string debug_text() {
    char b[160];
    std::snprintf(b, sizeof b, "item %d out %d using %d link %.0f,%.0f", g_item, g_out ? 1 : 0, g_using, double(g_ax),
                  double(g_ay));
    return b;
}

}  // namespace ph::aim
