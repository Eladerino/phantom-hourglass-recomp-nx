// The PC menu's own parts, shared by its input (menu.cpp) and its drawing (menu_draw.cpp): the look, small helpers
// and where everything is (Menu::Geometry). Not for other files.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

#include "menu.hpp"

namespace ntr {
namespace menu_detail {

// ---- the look: "chart and rail" -----------------------------------------------------------------------------------
// Ink navy panels, a brass accent, and the game's own colour: the sea for Phantom Hourglass, a signal's green for
// Spirit Tracks.
constexpr uint32_t kScrim = 0x8C000000, kPanel = 0xF6121A22, kRowsBg = 0xFF0B1219, kHelpBg = 0xFF16222E,
                   kSelection = 0xFF24405A, kTabBg = 0xFF1B2836, kChip = 0xFF070D13, kEdge = 0xFF2E4356,
                   kText = 0xFFEDF2F5, kMuted = 0xFFA9B8C4, kHelpText = 0xFFC7D3DD, kBrass = 0xFFE8B84B,
                   kInk = 0xFF161106, kSea = 0xFF5BC8D6, kSignal = 0xFF8FD07A, kDisabled = 0xFF5F7080,
                   kDanger = 0xFFFF8A7A, kModalScrim = 0x73000000;
// A switch that is off: its track and its knob (on: the game's colour and kText).
constexpr uint32_t kSwitchOff = 0xFF24323F, kSwitchOffKnob = 0xFF6D7C88;

// Sizes, in the design's unit (unit_for). Nothing the player has to read is under 14, but for words that repeat what
// is beside them (a badge, a switch's ON, a slot's time).
constexpr float kLabelInset = 44;  // (a row's label: after the pointer's room)
constexpr float kRowH = 44, kHeadH = 32, kFooterH = 56;
constexpr float kLabelPx = 18, kBadgePx = 12, kHeadPx = 14;
constexpr float kGlyphH = 28, kGlyphPx = 14, kArrowsW = 38, kHintPx = 16;  // (the footer's buttons and words)

inline uint32_t accent(const MenuState& s) { return s.game == MenuGame::SpiritTracks ? kSignal : kSea; }
inline uint32_t dim(uint32_t argb, float a) { return (uint32_t(float(argb >> 24) * a) << 24) | (argb & 0xFFFFFF); }

inline const char* game_title(const MenuState& s) {
    return s.game == MenuGame::SpiritTracks ? "SPIRIT TRACKS" : "PHANTOM HOURGLASS";
}

// The design's unit: 1 at 1280 x 720 (the Switch), larger windows larger, within limits.
inline float unit_for(float w, float h) { return std::clamp(std::min(w / 1280.0f, h / 720.0f), 0.72f, 2.4f); }

// The Trophies tab's filters, in order: all, the locked ones, the unlocked ones (Menu::ach_filter).
inline std::vector<const AchievementView*> filtered(const AchievementsSnapshot& snap, int filter) {
    std::vector<const AchievementView*> out;
    for (const auto& a : snap.items)
        if (filter == 0 || (filter == 2) == a.unlocked) out.push_back(&a);
    return out;
}
inline std::array<std::string, 3> filter_names(const AchievementsSnapshot& snap) {
    return {"All", "Locked " + std::to_string(std::max(0, snap.total_count - snap.unlocked_count)),
            "Unlocked " + std::to_string(snap.unlocked_count)};
}
// The totals, in their three sizes: "23", " / 67", "185 of 610 points".
inline std::array<std::string, 3> summary_words(const AchievementsSnapshot& snap) {
    return {std::to_string(snap.unlocked_count), "/ " + std::to_string(snap.total_count),
            std::to_string(snap.unlocked_points) + " of " + std::to_string(snap.total_points) + " points"};
}

// The shown tabs, in order.
inline std::vector<int> shown_tabs(const MenuState& s) {
    std::vector<int> t;
    for (int i = 0; i < kMenuTabs; i++)
        if (menu_tab_shown(MenuTab(i), s)) t.push_back(i);
    return t;
}

inline bool is_dev_row(int id) { return id >= kRowDev0 && id <= kRowDevLast; }
inline bool is_pad_bind(int id) { return id >= kRowPadBind0 && id <= kRowPadBindLast; }
inline bool is_key_bind(int id) { return id >= kRowKeyBind0 && id <= kRowKeyBindLast; }

// A developer row's choice that loses something asks first: Delete a dev state, Debug load.
inline bool dev_choice_asks(int id, int choice) {
    return (id == int(kRowDev0) + int(ntr::dev::kStateList) && choice == 5) || (id == int(kRowDev0) + int(ntr::dev::kActions) && choice == 1);
}
inline const char* dev_choice_question(int id) {
    return id == int(kRowDev0) + int(ntr::dev::kStateList) ? "Delete this dev state? It can't be brought back."
                                                  : "Load the debug state? Where you are now is lost.";
}

// What a binding row is waiting for: 0-11 a DS button, 12 Blow, 13 Lid.
inline int capture_of(int id) {
    if (is_pad_bind(id)) return id - kRowPadBind0;
    if (is_key_bind(id)) return id - kRowKeyBind0;
    if (id == kRowKeyBlow) return kDsButtons;
    if (id == kRowKeyLid) return kDsButtons + 1;
    return -1;
}

// A list open over the rows: its entries.
struct PopupEntry {
    std::string label;
    bool enabled = true;
    bool chosen = false;
    int choice = 0;  // what picking it gives choose_row (States: 0 Load, 1 Save here)
    // Trophies (Icons & reset): how it stands, at the right ("Saved", "12 / 67"), and what the help pane says of it.
    bool danger = false;
    std::string note{}, help{}, reason{};
};

// The Trophies tab's "Icons & reset" list: the icons' download, the key it needs, and Reset.
inline std::vector<PopupEntry> trophy_entries(const MenuState& s) {
    const char* const kNotHere = "Not on this system yet.";
    PopupEntry icons{"Download trophy icons", s.trophy_icons_ok && s.trophy_key && s.icons_state != 1, false, 0};
    icons.help = "Downloads each trophy's badge from RetroAchievements with your key, once, into the trophy-icons folder in "
                 "this game's data folder. The badges belong to their makers and stay on this computer. Without them the "
                 "list shows plain icons.";
    if (s.icons_state == 1) icons.note = std::to_string(s.icons_done) + " / " + std::to_string(s.icons_total);
    else if (s.icons_state == 2) {
        icons.note = "Done";
        if (s.icons_missing) icons.help += "\n\nDone (" + std::to_string(s.icons_missing) + " without a badge).";
    } else if (s.icons_state >= 3) {
        icons.note = "Failed";
        icons.help += s.icons_state == 3   ? "\n\nNo key saved, or it isn't a key."
                      : s.icons_state == 4 ? "\n\nRetroAchievements refused the key."
                      : s.icons_state == 5 ? "\n\nCould not reach RetroAchievements."
                                           : "\n\nThe download did not finish.";
    }
    if (!s.trophy_icons_ok) icons.reason = kNotHere;
    else if (!s.trophy_key) icons.reason = "Paste your RetroAchievements key first (below).", icons.note = "Needs the key";

    PopupEntry key{"RetroAchievements key", s.trophy_icons_ok, false, 1};
    key.note = s.trophy_key ? "Saved" : "Paste";
    key.help = "For the trophy icons: copy your Web API key (retroachievements.org, signed in: Settings, Keys), then choose "
               "this to paste it. It stays in this computer's settings file and is only sent to RetroAchievements.";
    if (!s.trophy_icons_ok) key.reason = kNotHere, key.note.clear();

    PopupEntry reset{"Reset trophies", s.achievements.unlocked_count > 0, false, 2};
    reset.danger = true;
    reset.help = "Locks every trophy again, on this device. It asks first.";
    if (!reset.enabled) reset.reason = "No trophy is unlocked yet.";
    return {icons, key, reset};
}

inline const MenuRow* find_row(const std::vector<MenuRow>& rows, int id) {
    for (const MenuRow& r : rows)
        if (r.id == id) return &r;
    return nullptr;
}

inline std::vector<PopupEntry> popup_entries(const Menu& m, const MenuState& s, const std::vector<MenuRow>& rows) {
    std::vector<PopupEntry> e;
    if (m.popup == Menu::kPopupTrophies) return trophy_entries(s);
    if (m.popup == Menu::kPopupSlot) {
        const bool used = !s.slot_time[size_t(std::clamp(s.slot, 1, kStateSlots) - 1)].empty();
        e.push_back({"Load this state", used, false, 0});
        e.push_back({used ? "Save over it" : "Save here", true, false, 1});
        return e;
    }
    const MenuRow* r = find_row(rows, m.popup);
    if (!r) return e;
    if (r->kind == RowKind::Stepper) {  // (its actions: Load, Keep, Delete...)
        for (size_t i = 3; i < r->choices.size(); i++)
            e.push_back({r->choices[i], i < r->enabled.size() && r->enabled[i], false, int(i)});
        return e;
    }
    for (size_t i = 0; i < r->choices.size(); i++)
        e.push_back({r->choices[i], i < r->enabled.size() ? bool(r->enabled[i]) : true, int(i) == r->chosen, int(i)});
    return e;
}

// ---- the footer's hints ---------------------------------------------------------------------------------------------

// A hint: its buttons (a DS button's name, "UPDOWN" / "LEFTRIGHT" for the D-pad's pairs), what it says, and the key a
// click on it sends.
struct Hint {
    std::vector<std::string> keys;
    std::string label;
    SDL_Scancode send = SDL_SCANCODE_UNKNOWN;
};

// A hint's button as the player knows it. The gamepad drives this menu by the bindings (the DS's A chooses wherever
// it is), so a DS button is named as the button it is on now, by this controller's own letters; the keyboard's keys are
// fixed.
inline std::string key_word(const std::string& k, bool pad, const MenuState& s) {
    if (k == "UPDOWN" || k == "LEFTRIGHT" || k == "Esc") return k;
    if (pad) {
        for (int ds = 0; ds < kDsButtons; ds++) {
            std::string name = kDsButtonNames[ds];
            for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
            if (name != k) continue;
            const int p = s.buttons.pad[size_t(ds)];
            if (p < 0) return k;  // (on no button)
            if (p == kPadStart) return "START";
            if (p == kPadBack) return "SELECT";
            return pad_label(s.pad_face, p);
        }
        return k;
    }
    if (k == "A") return "Enter";
    if (k == "B") return "Esc";
    if (k == "X") return "S";
    if (k == "Y") return "L";
    if (k == "L") return "PgUp";
    if (k == "R") return "PgDn";
    if (k == "START") return "F1";
    if (k == "SELECT") return "Del";
    return k;
}


}  // namespace menu_detail

// ---- geometry -----------------------------------------------------------------------------------------------------------

struct Menu::Geometry {
    float u = 1;
    bool narrow = false;  // a small or tall window: the whole window, the help under the rows
    ntr::Rect panel, header, tabs_bar, rows, help, footer, emblem;
    std::vector<int> tab_ids;
    std::vector<ntr::Rect> tabs;
    ntr::Rect tab_l, tab_r;
    // Rows (the setting tabs): each row's place, in the rows pane's own scrolled coordinates already applied.
    struct Box {
        ntr::Rect band;      // the row (its focus band)
        float section_y = -1;  // its section head's middle (-1: none)
        ntr::Rect value;     // the value chip / switch / verb
        ntr::Rect left, right;  // a choice's or stepper's arrows
        ntr::Rect verb;      // a stepper's action
        std::vector<ntr::Rect> chips;  // a row of buttons
        std::vector<std::string> lines;  // an Info row's read-out, when it takes its own lines
        bool visible = false;
    };
    std::vector<MenuRow> rows_data;
    int focus = -1;  // the row chosen, as shown (Menu::focus, or the first that can be chosen; -1: none)
    std::vector<Box> boxes;
    bool more_above = false, more_below = false;
    float scroll_total = 0, scroll_view = 0, scroll_at = 0;  // the list's length, how much shows, from where (one unit)
    // States
    std::array<ntr::Rect, kStateSlots> cards{}, thumbs{};
    ntr::Rect preview, state_buttons[3];  // the chosen slot's picture; Options, Save, Load
    // Trophies
    ntr::Rect ach_summary, ach_bar, ach_list;
    ntr::Rect ach_filter_bar, ach_filters[3];  // the filters: one control, its button's sign at its left
    std::vector<ntr::Rect> ach_items;  // the list's trophies shown
    std::vector<int> ach_index;        // ...which each is (the filtered list's index)
    // A list open
    ntr::Rect popup;
    std::vector<ntr::Rect> popup_items;
    // A question open
    ntr::Rect modal, modal_buttons[2];
    std::vector<std::string> modal_lines;
    // The footer
    std::vector<menu_detail::Hint> hints;
    std::vector<ntr::Rect> hint_rects;
};

}  // namespace ntr
