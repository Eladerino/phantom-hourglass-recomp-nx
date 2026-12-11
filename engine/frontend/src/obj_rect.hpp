// The sprites (OBJs) on a DS screen as rectangles, from the engine's OAM: what the touch menus' selector
// (menu_select.hpp) looks at to know which of the game's menus is open. Plain logic, no SDL
// (engine/tests/test_menu_select.cpp).
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace ntr {

// One shown sprite: its box (DS pixels, x1 / y1 past it; not clipped to the screen), and what tells pictures apart.
struct ObjRect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int palette = -1;  // its 4-bit palette (attr2 bits 12-15); -1 for a 256-colour or bitmap sprite
    int priority = 0;  // its BG priority (attr2 bits 10-11)
    int mode = 0;      // 0 normal, 1 semi-transparent, 3 bitmap
    bool affine = false;
    uint16_t a0 = 0, a1 = 0, a2 = 0;  // the raw entry (the debug log's)
    float w() const { return x1 - x0; }
    float h() const { return y1 - y0; }
};

// One OAM entry (attr0..2) as a rectangle, false if it shows nothing. The double-size flag of an affine sprite doubles
// its box (its rotation and scale are not applied: the box is the area it may draw in). Shape 3 is drawn 8x8 by
// melonDS, as here. A bitmap sprite with alpha 0 (attr2 bits 12-15) draws nothing. X is 9 bits, wrapping at 512; Y
// is 8 bits: a sprite at Y 192 or more is taken as above the screen (Y - 256), which is where a sprite of a game's
// menu bar or HUD is when it is partly off the top - a box partly off both edges at once is not represented.
inline bool obj_rect(uint16_t a0, uint16_t a1, uint16_t a2, ObjRect& out) {
    const bool affine = (a0 & 0x0100) != 0;
    if (!affine && (a0 & 0x0200)) return false;  // (hidden)
    const int mode = (a0 >> 10) & 3;
    if (mode == 2) return false;                        // (an OBJ window: draws nothing)
    if (mode == 3 && ((a2 >> 12) & 0xF) == 0) return false;  // (a bitmap sprite with alpha 0)
    const int shape = (a0 >> 14) & 3, size = (a1 >> 14) & 3;
    static constexpr int kW[4][4] = {{8, 16, 32, 64}, {16, 32, 32, 64}, {8, 8, 16, 32}, {8, 8, 8, 8}};
    static constexpr int kH[4][4] = {{8, 16, 32, 64}, {8, 8, 16, 32}, {16, 32, 32, 64}, {8, 8, 8, 8}};
    int w = kW[shape][size], h = kH[shape][size];
    if (affine && (a0 & 0x0200)) w *= 2, h *= 2;
    int x = a1 & 0x1FF, y = a0 & 0xFF;
    if (x >= 256) x -= 512;
    if (y >= 192) y -= 256;
    if (x + w <= 0 || x >= 256 || y + h <= 0 || y >= 192) return false;
    out.x0 = float(x), out.y0 = float(y), out.x1 = float(x + w), out.y1 = float(y + h);
    out.palette = (mode == 3 || (a0 & 0x2000)) ? -1 : (a2 >> 12) & 0xF;
    out.priority = (a2 >> 10) & 3;
    out.mode = mode, out.affine = affine;
    out.a0 = a0, out.a1 = a1, out.a2 = a2;
    return true;
}

// The shown sprites of one engine's OAM (`rd16(address)`: a halfword of the DS's memory; `base`: 0x07000000 engine
// A, 0x07000400 engine B), in OAM order.
template <class Read16>
inline void read_oam(Read16&& rd16, uint32_t base, std::vector<ObjRect>& out) {
    out.clear();
    for (uint32_t i = 0; i < 128; i++) {
        const uint32_t a = base + i * 8;
        ObjRect r;
        if (obj_rect(uint16_t(rd16(a)), uint16_t(rd16(a + 2)), uint16_t(rd16(a + 4)), r)) out.push_back(r);
    }
}

// A hash of a sprite list (the debug log writes a list again only when it changed).
inline uint32_t obj_hash(const std::vector<ObjRect>& objs) {
    uint32_t h = 2166136261u;
    for (const ObjRect& o : objs)
        for (uint16_t v : {o.a0, o.a1, o.a2}) h = (h ^ v) * 16777619u;
    return h;
}

// A sprite list as text, for the debug logs: per sprite its raw entry, box, palette, priority and mode.
inline std::string obj_list_text(const std::vector<ObjRect>& objs) {
    std::string out;
    char buf[96];
    for (const ObjRect& o : objs) {
        std::snprintf(buf, sizeof buf, " [%04x %04x %04x (%d,%d %dx%d) p%d r%d m%d%s]", o.a0, o.a1, o.a2, int(o.x0),
                      int(o.y0), int(o.w()), int(o.h()), o.palette, o.priority, o.mode, o.affine ? " aff" : "");
        out += buf;
    }
    return out;
}

}  // namespace ntr
