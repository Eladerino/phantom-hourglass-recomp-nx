#include "st_aim.hpp"

#include <cstdio>

#include "ntr/runtime.hpp"
#include "st_hooks.hpp"

namespace st::aim {
namespace {
constexpr uint32_t kPlayerManager = 0x027E0CE0;  // data_027e0ce0 (DTCM): UnkStruct_027e0ce0*
constexpr uint32_t kEquippedItem = 0x04;         // its mEquippedItem (ItemFlag)

bool guest(uint32_t a) { return a - 0x02000000u < 0x400000u; }

int g_item = -1, g_overlay = -1;
bool g_out = false;
float g_ax = -1, g_ay = -1;
}  // namespace

ntr::AimCtx context(const std::function<uint32_t(uint32_t)>& peek32, uint32_t held, bool link_free,
                    const uint32_t* loaded, int count) {
    ntr::AimCtx c;
    const uint32_t pm = peek32(kPlayerManager);
    c.item = guest(pm) ? int(int32_t(peek32(pm + kEquippedItem))) : -1;
    g_overlay = 0;
    if (const uint32_t ov = overlay_of(c.item))
        for (int i = 0; i < count; i++)
            if (loaded[i] == ov) g_overlay = 1;
    c.item_out = link_free && (held & (ntr::KeyL | ntr::KeyR));
    g_item = c.item, g_out = c.item_out;
    int lx = 0, ly = 0;
    c.anchor_valid = st::link_on_screen(lx, ly);
    // (not known - a ROM whose hooks are not in: the middle of the screen, a little low, where the camera keeps him)
    c.anchor_x = c.anchor_valid ? float(lx) : 128.0f, c.anchor_y = c.anchor_valid ? float(ly) : 100.0f;
    g_ax = c.anchor_valid ? c.anchor_x : -1, g_ay = c.anchor_valid ? c.anchor_y : -1;
    c.origin_x = c.anchor_x, c.origin_y = c.anchor_y;
    if (!st::link_facing(c.facing_x, c.facing_y)) c.facing_x = 0, c.facing_y = -1;
    if (!c.item_out) return c;
    c.profile = profile_of(c.item);
    switch (c.item) {
        case kWhirlwind: c.radius_px = 32, c.needs_mic = true; break;
        case kBow: c.radius_px = 48, c.range_px = 96; break;
        case kBombs: c.radius_px = 24, c.range_px = 72, c.throws = true; break;
        case kBoomerang: c.range_px = 128; break;
        case kWhip: c.range_px = 64; break;
        case kSandRod: c.range_px = 64, c.move_while_down = false; break;  // (walking while painting: to check in game)
        default: break;
    }
    return c;
}

std::string debug_text() {
    char b[160];
    std::snprintf(b, sizeof b, "item %d out %d overlay %d link %.0f,%.0f", g_item, g_out ? 1 : 0, g_overlay,
                  double(g_ax), double(g_ay));
    return b;
}

}  // namespace st::aim
