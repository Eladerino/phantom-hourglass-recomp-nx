// The PC's menu (F1 or Esc, Select + Start or Guide on a gamepad), shared by both games: a panel in the middle of the
// window over the game, with the game's name and emblem on top, its tabs (L / R), the chosen tab's rows on the left,
// what the chosen row does on the right, and the buttons that work now along the bottom. The rows are data
// (menu_model.hpp): this lays them out, draws them, and turns keys, gamepad buttons and the mouse into their choices.
//
// The main thread handles its input; the game thread draws it from a copy of this object (both from the same
// geometry).
#pragma once

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "menu_model.hpp"

namespace ntr {

class GlPresenter;

// Held-direction repeat for the menu: the first step at once, then after a pause, steps while it is held (the D-pad,
// the left stick, a held arrow key).
struct MenuRepeat {
    int dir = 0;        // 0 none, 1 up, 2 down, 3 left, 4 right
    uint64_t next = 0;  // when the next repeat is due (ms)
    // `want`: the direction held now (0 none). Returns the key for this moment (SDL_SCANCODE_UNKNOWN: none).
    SDL_Scancode step(int want, uint64_t now_ms);
};

// A controller's face buttons' own letters, bottom, right, left, top (SDL_GamepadButtonLabel; MenuState::pad_face):
// A B X Y on most, B A Y X on a Nintendo controller, Cross Circle Square Triangle on a PlayStation one.
// (Inline: the menu's tests link no SDL.)
inline std::array<int, 4> menu_pad_face(SDL_Gamepad* pad) {
    std::array<int, 4> face{1, 2, 3, 4};  // (no controller: the Xbox letters, as the bindings start)
    if (!pad) return face;
    for (int i = 0; i < 4; i++)
        face[size_t(i)] = int(SDL_GetGamepadButtonLabel(pad, SDL_GamepadButton(SDL_GAMEPAD_BUTTON_SOUTH + i)));
    return face;
}

// What the menu's drawing keeps from one frame to the next (the focus band on its way to the row chosen, the scroll
// bar lit while the list moves). Whoever draws the menu owns it: the menu it draws is a fresh copy every time.
// `{}`: the menu just opened.
struct MenuMotion {
    uint64_t opened_at = 0;     // when the menu opened (ms): it fades in
    int body = -1;              // the tab and page shown, and when they came (0: with the menu): they fade in
    uint64_t body_at = 0;
    bool still = false;         // the system asks for less motion: all of it at once
    int where = -1;             // the tab and page it is for, and the window: another one, and everything is at once in place
    float win_w = 0, win_h = 0;
    ntr::Rect from, to;         // the focus band: where it set off, where it goes
    uint64_t band_at = 0;       // ...and when (ms)
    float scroll = -1;          // the list's place, and when it last moved (0: not since it was shown)
    uint64_t scroll_at = 0;
};

class Menu {
public:
    bool open = false;
    int tab = 0;                     // the tab shown (MenuTab)
    MenuPage page = MenuPage::Main;  // the Controls tab's binding pages
    int focus = 0;                   // the row chosen (an index into the tab's rows); States: unused (the slot is s.slot)
    int capture = -1;                // a binding waiting for its button or key: 0-11 the DS's buttons, 12 Blow, 13 Lid
    int chip = 0;                    // a row of buttons (developer rows): the one chosen
    int popup = -1;                  // a list open over the rows: the row's id, or kPopupSlot (-1: none)
    int popup_pick = 0;              // the entry chosen in it
    int modal = -1;                  // a question open: the row's id, or kAsk* (-1: none)
    int modal_arg = 0;               // ...the choice it asks about (a developer row's)
    int modal_pick = 0;              // 0 Cancel (the default), 1 the action
    int ach_filter = 0;              // Trophies: 0 All, 1 Locked, 2 Unlocked
    int ach_focus = 0;               // Trophies: the trophy chosen in the list
    // The mouse: the row the list stays scrolled to while it points (pointing chooses a row, it doesn't scroll; the
    // wheel, keys and buttons do). -1: none, the list follows the row chosen. pin_where: the tab and page it is for.
    int scroll_pin = -1, ach_scroll_pin = -1, pin_where = -1;
    bool pad_hints = false;          // the footer names the gamepad's buttons (else the keyboard's keys)
    std::array<int, 4> pad_face{1, 2, 3, 4};  // the controller last pressed: its face buttons' letters (menu_pad_face)

    static constexpr int kPopupSlot = 1 << 20;        // States: a slot's Load / Save here
    static constexpr int kPopupTrophies = kPopupSlot + 1;  // Trophies: the icons' download, their key, Reset
    static constexpr int kAskOverwrite = 1 << 21;     // States: save over a slot that has a state
    static constexpr int kAskResetTrophies = (1 << 21) + 1;
    static constexpr int kAskDevChoice = (1 << 21) + 2;  // a developer row's choice that loses something (modal_arg)

    MenuTab current() const { return MenuTab(tab); }
    bool on_tab(MenuTab t) const { return tab == int(t); }
    // Opened (or closed): back to the first level, nothing waiting (the tab stays).
    void reset();

    MenuResult key(SDL_Scancode key, MenuState& s);
    // While `capture` waits: the gamepad button (or -1) or key (or 0) pressed. Esc cancels; a reserved pad button
    // (L3, R3, Guide) is ignored, so the editor keeps waiting.
    MenuResult bind_input(int pad, int scancode, MenuState& s);
    // A click at window pixel (x, y); a click beside the panel closes it.
    MenuResult click(float x, float y, float win_w, float win_h, float ui, MenuState& s);
    // The mouse moved to (x, y): the row under it is chosen.
    void hover(float x, float y, float win_w, float win_h, float ui, const MenuState& s);
    // Mouse wheel (positive y = up): the row chosen moves, the rows scroll with it.
    void wheel(float delta_y, const MenuState& s);
    // `now_ms`: the clock (the emblem's frames, what moves). `thumbnail(slot, where)` draws a slot's picture (slot
    // 0-11). `motion`: kept by the caller between frames (null: nothing moves).
    void draw(GlPresenter& gl, const MenuState& s, float win_w, float win_h, float ui, const MenuArt& art, uint64_t now_ms,
              const std::function<void(int, const ntr::Rect&)>& thumbnail, MenuMotion* motion = nullptr) const;

    // The rows of the tab and page shown (the tests, and the main thread's checks).
    std::vector<MenuRow> rows(const MenuState& s) const { return build_rows(s, current(), page, capture); }

private:
    friend struct MenuLayoutTest;  // (engine/tests/test_menu.cpp: nothing overlaps, at every window size)
    struct Geometry;
    Geometry geometry(const MenuState& s, float win_w, float win_h) const;
    void go_tab(int dir, const MenuState& s);
    MenuResult click_at(float x, float y, float win_w, float win_h, float ui, MenuState& s);
    int pin_key() const { return tab * 8 + int(page); }
    void pin(const Geometry& g);  // the mouse points: keep the list where it is (scroll_pin)
    void unpin() { scroll_pin = ach_scroll_pin = pin_where = -1; }
    void first_focus(const std::vector<MenuRow>& r);
    void move_focus(int dir, const std::vector<MenuRow>& r);
    MenuResult activate(const MenuRow& row, MenuState& s);
    MenuResult step(const MenuRow& row, int dir, MenuState& s);
    MenuResult pick_popup(int entry, MenuState& s);
    MenuResult answer_modal(MenuState& s);
    MenuResult back();
    MenuResult states_key(SDL_Scancode key, MenuState& s);
    MenuResult trophies_key(SDL_Scancode key, MenuState& s);
    MenuResult result(MenuResult r);  // (Close: closes)
};

}  // namespace ntr
