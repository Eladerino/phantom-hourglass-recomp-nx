// Phantom Hourglass's menu bars for the touch menus' selector (frontend/src/ph_menus.hpp), against the touch
// screen's sprites as measured (USA; boxes and palettes from the OAM of a late save and an early one): each bar is
// found with its buttons and only it, and the screens that are not a bar (the field with its scrolls, a map, the
// Collection, a conversation and its choices) are nothing.
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "ph_menus.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using ntr::ObjRect;
using Objs = std::vector<ObjRect>;

namespace {

ObjRect obj(float x, float y, float w, float h, int pal) {
    ObjRect o;
    o.x0 = x, o.y0 = y, o.x1 = x + w, o.y1 = y + h, o.palette = pal;
    return o;
}
// A w x h picture of one palette in 32-pixel pieces (as the game builds its buttons and panels).
void pic(Objs& v, float x, float y, float w, float h, int pal) {
    for (float py = y; py < y + h; py += 32)
        for (float px = x; px < x + w; px += 32)
            v.push_back(obj(px, py, std::min(32.0f, x + w - px), std::min(32.0f, y + h - py), pal));
}
void close_arrow(Objs& v, float x, int pal) { v.push_back(obj(x, 166, 16, 16, pal)), v.push_back(obj(x, 182, 16, 8, pal)); }
// The HUD at the top: hearts, the item in hand in its frame, the rupees.
void hud(Objs& v) {
    for (int i = 0; i < 6; i++) v.push_back(obj(float(i * 14), -1, 16, 16, 10));
    pic(v, 227, -1, 30, 30, 8), v.push_back(obj(234, 6, 16, 16, 9));
    v.push_back(obj(223, 27, 16, 16, 3)), v.push_back(obj(241, 27, 8, 16, 4));
}

// The land Menu bar: (early: no Sea Chart).
Objs land_menu(bool sea_chart) {
    Objs v;
    hud(v);
    pic(v, 0, 160, 256, 32, 3);  // (the bar)
    close_arrow(v, 3, 3);
    pic(v, 24, 165, 40, 24, 2);
    pic(v, 100, 162, 40, 32, 6);
    if (sea_chart) pic(v, 144, 162, 40, 32, 6);
    pic(v, 188, 162, 40, 32, 7);
    return v;
}
Objs boat_menu() {
    Objs v;
    hud(v);
    pic(v, 0, 160, 256, 32, 3);
    close_arrow(v, 3, 3);
    pic(v, 24, 165, 40, 24, 2);
    pic(v, 64, 162, 40, 32, 6);
    pic(v, 102, 162, 40, 32, 6);
    pic(v, 141, 162, 40, 32, 10);
    pic(v, 179, 162, 40, 32, 8);
    pic(v, 170, 162, 87, 32, 11);  // (the blue panel under Fish)
    pic(v, 217, 162, 40, 32, 11);
    return v;
}
// The Items bar: potions, seven slots (items in all but `empty`), counts, the frame around the item in hand.
Objs items(int empty = -1, bool potions = true) {
    Objs v;
    hud(v);
    pic(v, 0, 160, 56, 32, 11), v.push_back(obj(0, 160, 8, 32, 11));  // (the potions' panel)
    if (potions) v.push_back(obj(8, 170, 16, 16, 11)), v.push_back(obj(32, 170, 16, 16, 12));
    pic(v, 56, 160, 200, 32, 2);  // (the bar)
    for (int k = 0; k < 7; k++) {
        v.push_back(obj(float(57 + 25 * k), 162, 32, 32, 2));  // the slot's frame
        if (k != empty) v.push_back(obj(float(65 + 25 * k), 170, 16, 16, k == 3 ? 8 : 9));
    }
    for (float x : {94.0f, 101.0f}) v.push_back(obj(x, 178, 8, 16, 5));
    for (float x : {119.0f, 126.0f, 144.0f, 151.0f}) v.push_back(obj(x, 178, 8, 16, 4));
    v.push_back(obj(183, 163, 16, 16, 8)), v.push_back(obj(197, 163, 16, 16, 8));  // the frame around slot 5
    v.push_back(obj(183, 177, 16, 16, 8)), v.push_back(obj(197, 177, 16, 16, 8));
    close_arrow(v, 237, 2);
    return v;
}
// The field: the Menu and Items scrolls, closed.
Objs field() {
    Objs v;
    hud(v);
    pic(v, 0, 160, 56, 32, 3);
    pic(v, 200, 160, 56, 32, 2);
    return v;
}
// The island map's rail at the left (Memo, Erase, back), Link and the boat on it.
Objs island_map() {
    Objs v;
    pic(v, -1, 0, 32, 192, 3);
    pic(v, -1, 21, 32, 36, 6), pic(v, -1, 62, 32, 32, 7), pic(v, -1, 159, 32, 32, 7);
    v.push_back(obj(162, 137, 16, 16, 4)), v.push_back(obj(212, 144, 24, 16, 11));
    return v;
}
// The Collection's first page: panels, back, next page, the arrows.
Objs collection() {
    Objs v;
    pic(v, 24, 8, 192, 157, 1);
    pic(v, -2, 160, 32, 32, 2), pic(v, 226, 162, 32, 32, 0);
    pic(v, 3, 68, 16, 32, 3), pic(v, 236, 68, 16, 32, 3);
    return v;
}
// A conversation's window, and a choice's two frames beside it.
Objs dialogue(bool choice) {
    Objs v = field();
    pic(v, 16, 107, 224, 64, 15), pic(v, 16, 108, 224, 62, 14);
    if (choice) pic(v, 157, 78, 96, 32, 14), pic(v, 157, 104, 96, 32, 14);
    return v;
}

const char* found(const Objs& v, ntr::MenuMatch& m) { return ntr::find_panel(v, ph::menus::all(), m) ? m.panel->name : ""; }
std::vector<int> ids(const ntr::MenuMatch& m) {
    std::vector<int> r;
    for (const ntr::MenuTarget& t : m.targets) r.push_back(t.id);
    return r;
}

void bars() {
    ntr::MenuMatch m;
    // Land Menu, late: close, Save, Collection, Sea Chart, Map; starts on Save; B is the close arrow at (11, 178).
    CHECK(std::string(found(land_menu(true), m)) == "Menu");
    CHECK(ids(m) == (std::vector<int>{0, 1, 2, 3, 4}));
    CHECK(m.targets[size_t(m.initial)].id == 1 && m.back == 0);
    CHECK(int(m.targets[0].box.cx()) == 11 && int(m.targets[0].box.cy()) == 178);
    CHECK(int(m.targets[2].box.cx()) == 120 && int(m.targets[4].box.cx()) == 208);
    // Early: no Sea Chart.
    CHECK(std::string(found(land_menu(false), m)) == "Menu");
    CHECK(ids(m) == (std::vector<int>{0, 1, 2, 4}));
    // Boat Menu: its own bar (Collection at 64), Fish found over its blue panel.
    CHECK(std::string(found(boat_menu(), m)) == "Boat menu");
    CHECK(ids(m) == (std::vector<int>{0, 1, 2, 3, 4, 5, 6}));
    // Items: two potions, seven items, close; the counts and the frame are no buttons; starts on the item in hand.
    CHECK(std::string(found(items(), m)) == "Items");
    CHECK(m.targets.size() == 10);
    if (m.targets.size() == 10) {
        CHECK(int(m.targets[0].box.cx()) == 16 && int(m.targets[1].box.cx()) == 40);
        CHECK(int(m.targets[2].box.cx()) == 73 && int(m.targets[8].box.cx()) == 223 && int(m.targets[8].box.cy()) == 178);
        CHECK(int(m.targets[9].box.cx()) == 245 && m.back == 9);
        CHECK(m.targets[size_t(m.initial)].id == 2 + 5);  // (slot 5: the frame's)
    }
    // An empty slot is no button; no potions, none of theirs.
    CHECK(std::string(found(items(2), m)) == "Items" && m.targets.size() == 9);
    CHECK(std::string(found(items(-1, false), m)) == "Items" && m.targets.size() == 8);
}

void not_bars() {
    ntr::MenuMatch m;
    CHECK(!ntr::find_panel(field(), ph::menus::all(), m));
    CHECK(!ntr::find_panel(island_map(), ph::menus::all(), m));
    CHECK(!ntr::find_panel(collection(), ph::menus::all(), m));
    CHECK(!ntr::find_panel(dialogue(false), ph::menus::all(), m));
    CHECK(!ntr::find_panel(dialogue(true), ph::menus::all(), m));
    CHECK(!ntr::find_panel({}, ph::menus::all(), m));
    // A bar half slid in (8 pixels low): not yet.
    Objs v = land_menu(true);
    for (ObjRect& o : v)
        if (o.y0 > 100) o.y0 += 8, o.y1 += 8;
    CHECK(!ntr::find_panel(v, ph::menus::all(), m));
}

}  // namespace

int main() {
    bars();
    not_bars();
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("menus: ok\n");
    return 0;
}
