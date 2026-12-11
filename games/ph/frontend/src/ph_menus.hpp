// Phantom Hourglass's menu bars at the bottom of the touch screen, for the touch menus' selector (menu_select.hpp),
// as measured on the touch screen's OAM (USA, a late save and an early one): the Menu bar on land and on the boat,
// and the Items bar. Each bar slides over the Menu or Items scroll and Link still walks while it is open.
//
// Every place below is a sprite's box in DS pixels (x, y, w, h) and its palette. A button is there when its picture
// is (Sea Chart only later in the game; the boat's Slate, Salvage and Fish as they are found; an item slot with an
// item in it), and the bar is that bar only when its fixed buttons are (land and boat bars differ in where Collection
// is). Not yet measured, so never matched: other languages, the Save screen, shops, the temple's floor picker.
#pragma once

#include <vector>

#include "menu_select.hpp"

namespace ph::menus {

// A button whose picture is its box: highlighted and tapped there.
inline ntr::MenuButton button(int palette, float x, float y, float w, float h, bool required = false,
                              bool back = false) {
    ntr::MenuButton b;
    b.shows = {palette, x, y, w, h};
    b.box = b.shows.box();
    b.required = required, b.back = back;
    return b;
}

// The Menu bar on land: close arrow, Save, Collection, Sea Chart (later), Map.
inline ntr::MenuPanel land_menu() {
    ntr::MenuPanel p;
    p.name = "Menu";
    p.buttons = {
        button(3, 3, 166, 16, 24, true, true),  // close arrow (two sprites, 16x16 over 16x8)
        button(2, 24, 165, 40, 24, true),       // Save
        button(6, 100, 162, 40, 32, true),      // Collection
        button(6, 144, 162, 40, 32),            // Sea Chart
        button(7, 188, 162, 40, 32, true),      // Map
    };
    return p;
}

// The Menu bar at sea: close arrow, Save, Collection, Sea Chart, then Slate, Salvage and Fish as they are found.
inline ntr::MenuPanel boat_menu() {
    ntr::MenuPanel p;
    p.name = "Boat menu";
    p.buttons = {
        button(3, 3, 166, 16, 24, true, true),  // close arrow
        button(2, 24, 165, 40, 24, true),       // Save
        button(6, 64, 162, 40, 32, true),       // Collection
        button(6, 102, 162, 40, 32),            // Sea Chart
        button(10, 141, 162, 40, 32),           // Slate
        button(8, 179, 162, 40, 32),            // Salvage
        button(11, 217, 162, 40, 32),           // Fish (past the screen's edge by a pixel)
    };
    return p;
}

// The Items bar: two potions at the left, seven item slots on a 25-pixel pitch, the close arrow at the right. A slot
// counts when an item's 16x16 icon is in it (the count digits under it are not buttons); the slots' 32x32 frames
// tell the bar is open (at least four, whatever is in them). The highlight starts on the item in hand (its frame:
// four palette 8 sprites, 30x30 around it).
inline ntr::MenuPanel items() {
    ntr::MenuPanel p;
    p.name = "Items";
    const auto slot_button = [](float icon_x, float icon_y) {
        ntr::MenuButton b;
        b.shows = {-1, icon_x, icon_y, 16, 16};
        b.box = {icon_x - 4, icon_y - 4, icon_x + 20, icon_y + 20};
        return b;
    };
    p.buttons.push_back(slot_button(8, 170));   // potion 1
    p.buttons.push_back(slot_button(32, 170));  // potion 2
    for (int k = 0; k < 7; k++) {
        p.buttons.push_back(slot_button(float(65 + 25 * k), 170));
        p.some.push_back({-1, float(57 + 25 * k), 162, 32, 32});  // its frame
    }
    p.some_needed = 4;
    p.buttons.push_back(button(2, 237, 166, 16, 24, true, true));  // close arrow
    p.frame_palette = 8;
    return p;
}

inline const std::vector<ntr::MenuPanel>& all() {
    static const std::vector<ntr::MenuPanel> panels = {land_menu(), boat_menu(), items()};
    return panels;
}

}  // namespace ph::menus
