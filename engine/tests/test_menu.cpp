// The PC menu both games share: its rows (menu_model.hpp) and its input (menu.hpp), without a window or OpenGL.
//  - the rows' manifest (tests/menu_manifest.txt): every row each game has, by its stable key, kind and label, so a
//    row lost or renamed shows up here first (`test_menu --write <file>` writes it afresh);
//  - every row the menu had before its tabs (the old categories' rows), still there;
//  - what choosing a row changes, and what a row that can't be used says;
//  - the keys, the gamepad's buttons (as the main loop turns them into keys) and the mouse: tabs, rows, lists,
//    questions (Cancel first), the binding pages, the states and the trophies;
//  - a long run of random input on every tab, at window sizes from a phone to 21:9, never leaving the menu broken.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "hd_text.hpp"
#include "menu.hpp"
#include "menu_detail.hpp"
#include "ui_text.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

static int failures = 0;
#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                                    \
        }                                                                                  \
    } while (0)

using namespace ntr;

// The menu's text is measured with the game's font (Inter Bold), as in the game.
namespace {
std::vector<unsigned char> g_font_data;
stbtt_fontinfo g_font;
bool g_font_ok = false;
}  // namespace

namespace ntr::game {
const stbtt_fontinfo* hd_font_info() { return g_font_ok ? &g_font : nullptr; }
}  // namespace ntr::game

namespace {

void load_font() {
#ifdef MENU_TEST_FONT
    std::ifstream f(MENU_TEST_FONT, std::ios::binary);
    g_font_data.assign(std::istreambuf_iterator<char>(f), {});
    g_font_ok = !g_font_data.empty() && stbtt_InitFont(&g_font, g_font_data.data(), 0);
#endif
    if (!g_font_ok) std::fprintf(stderr, "note: no font; the text is measured at a fixed width\n");
}

const char* kind_name(RowKind k) {
    switch (k) {
        case RowKind::Toggle: return "toggle";
        case RowKind::Choice: return "choice";
        case RowKind::Action: return "action";
        case RowKind::Buttons: return "buttons";
        case RowKind::Stepper: return "stepper";
        case RowKind::Capture: return "capture";
        case RowKind::Page: return "page";
        case RowKind::Info: return "info";
    }
    return "?";
}

const char* page_name(MenuPage p) {
    return p == MenuPage::PadButtons ? "pad" : p == MenuPage::KeyboardKeys ? "keys" : "main";
}

// A state with everything a row can depend on present: a developer, a Europe ROM, states, trophies, lists.
MenuState full_state(MenuGame game) {
    MenuState s;
    s.game = game;
    s.gpu = true;
    s.europe = true;
    s.resume_time = "12-11 18:02";
    s.slot_time[0] = "12-11 17:40";
    s.slot_time[3] = "12-10 09:12";
    s.build = "v1.0.0 (abc1234)";
    s.rom_name = game == MenuGame::SpiritTracks ? "USA (BKIE)" : "USA (AZEE)";
    s.fps_now = 59.8f;
    s.achievements.total_count = 3;
    s.achievements.unlocked_count = 1;
    for (int i = 0; i < 3; i++) {
        AchievementView a;
        a.number = i + 1;
        a.id = "t" + std::to_string(i + 1);
        a.title = "Trophy " + std::to_string(i + 1);
        a.description = "Something done";
        a.unlocked = i == 0;
        s.achievements.items.push_back(a);
    }
    s.dev.on = true;
    s.dev.sandbox_save = true;
    s.dev.sandbox_saves = {"Story: Temple of the Ocean King"};
    s.dev.sandbox_save_files = {{"ocean_king.sav", "ocean_king.json"}};
    s.dev.test_states = {"Mercay: start", "Temple: B1"};
    s.dev.dev_states = 2;
    s.dev.dev_state_labels = {"12-10 08:59 quick", "12-10 09:30 boss"};
    if (game == MenuGame::PhantomHourglass) s.dev.warps = {"0 Sea", "11 Mercay Island"};
    s.dev.flag_diff = true;
    return s;
}

const MenuPage kPages[] = {MenuPage::Main, MenuPage::PadButtons, MenuPage::KeyboardKeys};

// The manifest's lines for one game: "<game> <tab> <page> <key> <kind> <label>".
std::vector<std::string> manifest_lines(MenuGame game) {
    std::vector<std::string> out;
    const MenuState s = full_state(game);
    const char* g = game == MenuGame::SpiritTracks ? "st" : "ph";
    for (int t = 0; t < kMenuTabs; t++) {
        for (MenuPage p : kPages) {
            if (p != MenuPage::Main && MenuTab(t) != MenuTab::Controls) continue;
            for (const MenuRow& r : build_rows(s, MenuTab(t), p)) {
                std::string label = r.label;
                if (r.kind == RowKind::Info) label = r.label;  // (an Info row's read-out changes; its label does not)
                out.push_back(std::string(g) + " " + menu_tab_name(MenuTab(t)) + " " + page_name(p) + " " + r.key + " " +
                              kind_name(r.kind) + " " + label);
            }
        }
    }
    return out;
}

std::vector<std::string> all_manifest() {
    std::vector<std::string> a = manifest_lines(MenuGame::PhantomHourglass);
    const std::vector<std::string> b = manifest_lines(MenuGame::SpiritTracks);
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

[[maybe_unused]] void manifest(const char* path) {
    std::ifstream f(path);
    CHECK(f.good());
    std::vector<std::string> want;
    for (std::string line; std::getline(f, line);)
        if (!line.empty() && line[0] != '#') want.push_back(line);
    const std::vector<std::string> have = all_manifest();
    const std::set<std::string> want_set(want.begin(), want.end()), have_set(have.begin(), have.end());
    for (const std::string& w : want)
        if (!have_set.count(w)) std::fprintf(stderr, "manifest: row gone: %s\n", w.c_str()), failures++;
    for (const std::string& h : have)
        if (!want_set.count(h)) std::fprintf(stderr, "manifest: row not in the manifest: %s\n", h.c_str()), failures++;
    CHECK(want == have || want_set != have_set);  // (the same rows: also in the same order)
    if (want_set == have_set && want != have) std::fprintf(stderr, "manifest: rows in another order\n"), failures++;
}

// Every row is complete: a key, a label, help for what can be chosen, sensible choices; keys never repeat in a game.
void rows_complete() {
    for (MenuGame game : {MenuGame::PhantomHourglass, MenuGame::SpiritTracks}) {
        for (int variant = 0; variant < 4; variant++) {
            MenuState s = full_state(game);
            if (variant == 1) s = MenuState{}, s.game = game;  // (the defaults: no developer, a USA ROM)
            if (variant == 2) s.gpu = false, s.rom_patched = true, s.minimap = false, s.train = 0;
            if (variant == 3) s.gpu_failed = true, s.gpu = false, s.compute = false, s.layout = Layout::Both;
            std::set<std::string> keys;
            for (int t = 0; t < kMenuTabs; t++) {
                if (!menu_tab_shown(MenuTab(t), s)) {
                    CHECK(MenuTab(t) == MenuTab::Dev && !s.dev.on);
                    continue;
                }
                for (MenuPage p : kPages) {
                    if (p != MenuPage::Main && MenuTab(t) != MenuTab::Controls) continue;
                    const std::vector<MenuRow> rows = build_rows(s, MenuTab(t), p);
                    if (MenuTab(t) != MenuTab::States && MenuTab(t) != MenuTab::Trophies) CHECK(!rows.empty());
                    if (!rows.empty()) CHECK(!rows[0].section.empty());  // (the first row starts a section)
                    for (const MenuRow& r : rows) {
                        CHECK(r.key && *r.key);
                        CHECK(!r.label.empty());
                        CHECK(keys.insert(r.key).second);
                        if (!keys.count(r.key)) std::fprintf(stderr, "  (key %s)\n", r.key);
                        if (r.focusable()) CHECK(!r.help.empty());
                        if (r.kind == RowKind::Toggle) CHECK(r.chosen == 0 || r.chosen == 1);
                        if (r.kind == RowKind::Choice) {
                            CHECK(r.choices.size() >= 2);
                            CHECK(r.chosen >= -1 && r.chosen < int(r.choices.size()));
                            CHECK(r.enabled.empty() || r.enabled.size() == r.choices.size());
                        }
                        if (r.kind == RowKind::Buttons) CHECK(!r.choices.empty() && r.enabled.size() == r.choices.size());
                        if (r.kind == RowKind::Stepper) CHECK(r.choices.size() >= 4 && r.enabled.size() == r.choices.size());
                        if (r.danger) CHECK(!r.confirm.empty() && !r.confirm_verb.empty());
                    }
                }
            }
        }
    }
}

bool has_key(const std::vector<std::string>& lines, const std::string& game, const std::string& key) {
    for (const std::string& l : lines) {
        std::istringstream in(l);
        std::string g, tab, page, k;
        in >> g >> tab >> page >> k;
        if (g == game && k == key) return true;
    }
    return false;
}

// The rows of the menu before its tabs (its Game, Picture, Controls, Buttons, Keyboard, Achievements and Developer
// categories), each still somewhere.
void old_rows_kept() {
    const std::vector<std::string> m = all_manifest();
    for (const char* g : {"ph", "st"}) {
        for (const char* k : {
                 "game.resume", "game.continue", "game.report", "game.quit",  // (Resume / Continue / Report a bug / Quit)
                 "game.language", "game.lid",                                  // Language (restart), the DS lid
                 "display.screen", "display.fullscreen", "display.picture",    // Screen, Fullscreen, Picture
                 "display.hd_text", "display.subtitles",                       // HD text, Top text on touch
                 "display.minimap", "display.minimap_edit",                    // Minimap (F6), its edit mode
                 "display.fps",                                                // FPS counter (and its corner)
                 "graphics.renderer", "graphics.resolution", "graphics.textures", "graphics.fixes",
                 "graphics.frame_rate", "graphics.wide",                       // Renderer .. Widescreen
                 "controls.mode", "controls.pad_play", "controls.stick",       // Controls, Button actions, left stick
                 "controls.pointer_speed", "controls.choice_select",           // Pointer speed, Choices with D-pad
                 "controls.aim_mode", "controls.aim_speed", "controls.item_hold",
                 "controls.pad_layout", "controls.pad_page", "controls.key_layout", "controls.key_page",
                 "controls.reset",                                             // Reset all buttons and keys
                 "bind.pad_reset", "bind.key_reset", "bind.blow", "bind.lid",  // (the pages' resets, Blow, the lid)
                 "info.unpaced",                                               // 3D frame rate unpaced (testing)
             }) {
            if (!has_key(m, g, k)) std::fprintf(stderr, "old row missing in %s: %s\n", g, k), failures++;
        }
        for (int b = 0; b < kDsButtons; b++) {  // (each DS button: its gamepad button and its key)
            std::string name = kDsButtonNames[b];
            for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
            CHECK(has_key(m, g, "bind.pad." + name));
            CHECK(has_key(m, g, "bind.key." + name));
        }
        for (int d = 0; d < ntr::dev::kRowCount; d++) {  // (the developer rows, as dev_menu.hpp has them)
            MenuState s = full_state(std::string(g) == "st" ? MenuGame::SpiritTracks : MenuGame::PhantomHourglass);
            if (!ntr::dev::row_shown(d, s.dev)) continue;
            bool found = false;
            for (const MenuRow& r : build_rows(s, MenuTab::Dev, MenuPage::Main)) found |= r.id == kRowDev0 + d;
            if (!found) std::fprintf(stderr, "dev row %d missing in %s\n", d, g), failures++;
        }
    }
    CHECK(has_key(m, "ph", "ship.controls"));  // Ship: controller controls
    CHECK(!has_key(m, "st", "ship.controls"));
    for (const char* k : {"train.controls", "train.detent", "train.queue", "flute.duet", "flute.song"}) {
        CHECK(has_key(m, "st", k));  // Train: button controls, stop before reverse, choose switch ahead; the flute
        CHECK(!has_key(m, "ph", k));
    }
}

const MenuRow* row_of(const std::vector<MenuRow>& rows, int id) {
    for (const MenuRow& r : rows)
        if (r.id == id) return &r;
    return nullptr;
}

const MenuRow* find(const MenuState& s, int id) {
    static std::vector<MenuRow> keep;
    for (int t = 0; t < kMenuTabs; t++)
        for (MenuPage p : kPages) {
            keep = build_rows(s, MenuTab(t), p);
            if (const MenuRow* r = row_of(keep, id)) return r;
        }
    return nullptr;
}

// What a row's choice changes (as the old menu did), and the rows that can't be used and why.
void choices() {
    MenuState s;
    CHECK(choose_row(kRowFullscreen, 1, s) == MenuResult::Changed && s.fullscreen);
    CHECK(choose_row(kRowScreen, 2, s) == MenuResult::Changed && s.layout == Layout(2));
    CHECK(choose_row(kRowFps, 3, s) == MenuResult::Changed && s.fps && s.fps_corner == 2);
    CHECK(choose_row(kRowFps, 0, s) == MenuResult::Changed && !s.fps);
    CHECK(choose_row(kRowQuit, 0, s) == MenuResult::Quit);
    CHECK(choose_row(kRowResume, 0, s) == MenuResult::Close);
    CHECK(choose_row(kRowReport, 0, s) == MenuResult::ReportBug);
    CHECK(choose_row(kRowContinue, 0, s) == MenuResult::None);  // (nothing to continue from)
    s.resume_time = "12-11 18:00";
    CHECK(choose_row(kRowContinue, 0, s) == MenuResult::Continue);

    // Language: Auto, English, French, Spanish (USA), and German, Italian (Europe).
    CHECK(choose_row(kRowLanguage, 3, s) == MenuResult::Changed && s.language == 5);
    CHECK(choose_row(kRowLanguage, 4, s) == MenuResult::None && s.language == 5);
    s.europe = true;
    CHECK(choose_row(kRowLanguage, 3, s) == MenuResult::Changed && s.language == 3);
    CHECK(choose_row(kRowLanguage, 0, s) == MenuResult::Changed && s.language == -1);

    // The renderers: software has no resolution, textures or widescreen.
    s.gpu = false;
    CHECK(choose_row(kRowResolution, 2, s) == MenuResult::None);
    CHECK(choose_row(kRowWide, 2, s) == MenuResult::None && !s.wide);
    CHECK(choose_row(kRowTextures, 3, s) == MenuResult::None);
    CHECK(choose_row(kRowRenderer, 1, s) == MenuResult::Changed && s.gpu && !s.compute);
    CHECK(choose_row(kRowResolution, 3, s) == MenuResult::Changed && s.scale == 6);
    CHECK(choose_row(kRowWide, 2, s) == MenuResult::Changed && s.wide && s.wide_mode == 1);  // (16:9)
    CHECK(choose_row(kRowWide, 0, s) == MenuResult::Changed && !s.wide);
    CHECK(choose_row(kRowRenderer, 2, s) == MenuResult::Changed && s.gpu && s.compute);
    CHECK(choose_row(kRowTextures, 1, s) == MenuResult::None);  // (compute: no texture filtering)
    s.gpu_failed = true;
    s.gpu = s.compute = false;
    CHECK(choose_row(kRowRenderer, 1, s) == MenuResult::None && !s.gpu);
    {
        const MenuRow* r = find(s, kRowRenderer);
        CHECK(r && r->enabled.size() == 3 && r->enabled[0] && !r->enabled[1]);
    }

    // The minimap's edit mode: only with the minimap shown and one screen.
    s.minimap = true, s.layout = Layout::Bottom;
    CHECK(choose_row(kRowMinimapEdit, 0, s) == MenuResult::MinimapEdit);
    s.layout = Layout::Both;
    CHECK(choose_row(kRowMinimapEdit, 0, s) == MenuResult::None);
    {
        const MenuRow* r = find(s, kRowMinimapEdit);
        CHECK(r && !r->usable());
    }

    // Button actions: a patched ROM plays Link itself.
    s.rom_patched = true;
    CHECK(choose_row(kRowPadPlay, 1, s) == MenuResult::None);
    {
        const MenuRow* r = find(s, kRowPadPlay);
        CHECK(r && !r->usable() && r->chosen == 0);
    }

    // The train's two options only with its controls on.
    s.game = MenuGame::SpiritTracks;
    s.train = 7;
    CHECK(choose_row(kRowTrainDetent, 0, s) == MenuResult::Changed && s.train == 5);
    CHECK(choose_row(kRowTrain, 0, s) == MenuResult::Changed && s.train == 4);
    CHECK(choose_row(kRowTrainQueue, 0, s) == MenuResult::None && s.train == 4);
    {
        const MenuRow* r = find(s, kRowTrainQueue);
        CHECK(r && !r->usable());
    }
    // The flute: Left / Right pick a song (round), A plays it.
    s.flute_song = 0;
    CHECK(choose_row(kRowFluteSong, 0, s) == MenuResult::Changed && s.flute_song == 4);
    CHECK(choose_row(kRowFluteSong, 2, s) == MenuResult::Changed && s.flute_song == 0);
    CHECK(choose_row(kRowFluteSong, 3, s) == MenuResult::FluteSong);
    CHECK(choose_row(kRowAutoDuet, 1, s) == MenuResult::Changed && s.auto_duet);

    // The ship (Phantom Hourglass).
    s.game = MenuGame::PhantomHourglass;
    s.boat = 1;
    CHECK(choose_row(kRowShip, 0, s) == MenuResult::Changed && s.boat == 0);

    // The button map: layouts, resets.
    s.buttons = ntr::xbox_button_map();
    CHECK(choose_row(kRowPadLayout, 0, s) == MenuResult::Changed && s.buttons.pad == ntr::nintendo_button_map().pad);
    CHECK(choose_row(kRowPadLayout, 2, s) == MenuResult::None);
    ntr::apply_wasd_keys(s.buttons);
    CHECK(choose_row(kRowKeyReset, 0, s) == MenuResult::Changed);
    {
        ntr::ButtonMap d = s.buttons;
        ntr::apply_default_keys(d);
        CHECK(d.key == s.buttons.key);
    }
    CHECK(choose_row(kRowBindReset, 0, s) == MenuResult::Changed);
    CHECK(s.buttons.pad == ntr::default_button_map().pad && s.buttons.key == ntr::default_button_map().key);

    // A developer row's choice says what it asks for.
    MenuState d = full_state(MenuGame::PhantomHourglass);
    CHECK(choose_row(int(kRowDev0) + int(ntr::dev::kSandbox), 0, d) == MenuResult::Dev && d.dev.action == ntr::dev::Action::SandboxOn);
    CHECK(choose_row(kMenuRowCount + 5, 0, d) == MenuResult::None);
}

// A few keys at once (as the main loop gives them).
MenuResult keys(Menu& m, MenuState& s, std::initializer_list<SDL_Scancode> list) {
    MenuResult last = MenuResult::None;
    for (SDL_Scancode k : list) last = m.key(k, s);
    return last;
}

int focus_id(const Menu& m, const MenuState& s) {
    const std::vector<MenuRow> r = m.rows(s);
    return m.focus >= 0 && m.focus < int(r.size()) ? r[size_t(m.focus)].id : -1;
}

void focus_on(Menu& m, MenuState& s, MenuTab tab, int id) {
    m.tab = int(tab);
    m.reset();
    const std::vector<MenuRow> r = m.rows(s);
    for (size_t i = 0; i < r.size(); i++)
        if (r[i].id == id) m.focus = int(i);
    CHECK(focus_id(m, s) == id);
}

void input() {
    MenuState s = full_state(MenuGame::PhantomHourglass);
    s.dev.on = false;
    Menu m;
    m.open = true;

    // L / R: the tabs, round (no Dev tab without the developer flag).
    CHECK(m.on_tab(MenuTab::Game));
    keys(m, s, {SDL_SCANCODE_PAGEUP});
    CHECK(m.on_tab(MenuTab::Info));
    keys(m, s, {SDL_SCANCODE_PAGEUP});
    CHECK(m.on_tab(MenuTab::Trophies));  // (not Dev)
    keys(m, s, {SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_PAGEDOWN});
    CHECK(m.on_tab(MenuTab::Game));
    s.dev.on = true;
    keys(m, s, {SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEUP});
    CHECK(m.on_tab(MenuTab::Dev));
    s.dev.on = false;

    // Up / Down: the rows that can be chosen, round; a tab starts on its first.
    m.tab = int(MenuTab::Game);
    m.focus = 0;
    CHECK(focus_id(m, s) == kRowResume);
    keys(m, s, {SDL_SCANCODE_UP});
    CHECK(m.rows(s)[size_t(m.focus)].focusable());
    keys(m, s, {SDL_SCANCODE_DOWN});
    CHECK(focus_id(m, s) == kRowResume);
    keys(m, s, {SDL_SCANCODE_END});
    CHECK(m.focus == int(m.rows(s).size()) - 1 || !m.rows(s).back().focusable());
    keys(m, s, {SDL_SCANCODE_HOME});
    CHECK(focus_id(m, s) == kRowResume);
    m.tab = int(MenuTab::Info);  // (Info: read-outs, and the one row that can be chosen)
    m.focus = 0;
    keys(m, s, {SDL_SCANCODE_DOWN});
    CHECK(m.rows(s)[size_t(m.focus)].focusable());

    // A: Resume closes; Quit asks, with Cancel first.
    focus_on(m, s, MenuTab::Game, kRowResume);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::None && !m.open);
    m.open = true;
    focus_on(m, s, MenuTab::Game, kRowQuit);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::None && m.modal == kRowQuit && m.modal_pick == 0);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::None && m.modal == -1 && m.open);  // (Cancel)
    keys(m, s, {SDL_SCANCODE_RETURN, SDL_SCANCODE_RIGHT});
    CHECK(m.modal_pick == 1);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::Quit);
    keys(m, s, {SDL_SCANCODE_RETURN, SDL_SCANCODE_ESCAPE});  // (B: the question goes, the menu stays)
    CHECK(m.modal == -1 && m.open);

    // A toggle: Left / Right set it, A flips it.
    focus_on(m, s, MenuTab::Display, kRowFullscreen);
    s.fullscreen = false;
    CHECK(keys(m, s, {SDL_SCANCODE_RIGHT}) == MenuResult::Changed && s.fullscreen);
    CHECK(keys(m, s, {SDL_SCANCODE_RIGHT}) == MenuResult::None && s.fullscreen);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::Changed && !s.fullscreen);

    // A choice: Left / Right step it (no wrapping), A opens its list (the choice in use first), B closes the list.
    focus_on(m, s, MenuTab::Display, kRowScreen);
    s.layout = Layout::Bottom;  // (Touch, Top, Both)
    CHECK(keys(m, s, {SDL_SCANCODE_LEFT}) == MenuResult::None && s.layout == Layout::Bottom);
    CHECK(keys(m, s, {SDL_SCANCODE_RIGHT}) == MenuResult::Changed && s.layout == Layout::Top);
    keys(m, s, {SDL_SCANCODE_RETURN});
    CHECK(m.popup == kRowScreen && m.popup_pick == int(Layout::Top));
    keys(m, s, {SDL_SCANCODE_ESCAPE});
    CHECK(m.popup == -1 && m.open && s.layout == Layout::Top);
    keys(m, s, {SDL_SCANCODE_RETURN, SDL_SCANCODE_DOWN});
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::Changed && s.layout == Layout::Both && m.popup == -1);

    // A list skips what can't be chosen (the renderer that failed).
    s.gpu_failed = true, s.gpu = false;
    focus_on(m, s, MenuTab::Graphics, kRowRenderer);
    keys(m, s, {SDL_SCANCODE_RETURN, SDL_SCANCODE_DOWN});
    CHECK(m.popup_pick == 0);
    keys(m, s, {SDL_SCANCODE_ESCAPE});
    CHECK(keys(m, s, {SDL_SCANCODE_RIGHT}) == MenuResult::None && !s.gpu);
    s.gpu_failed = false, s.gpu = true;

    // The binding pages: A opens one, A waits for the button, the button binds it, B goes back to the row that
    // opened the page; Esc while waiting cancels.
    focus_on(m, s, MenuTab::Controls, kRowPadPage);
    keys(m, s, {SDL_SCANCODE_RETURN});
    CHECK(m.page == MenuPage::PadButtons);
    CHECK(m.rows(s)[size_t(m.focus)].kind == RowKind::Capture);
    const int first = m.rows(s)[size_t(m.focus)].id - kRowPadBind0;
    keys(m, s, {SDL_SCANCODE_RETURN});
    CHECK(m.capture == first);
    CHECK(keys(m, s, {SDL_SCANCODE_DOWN}) == MenuResult::None && m.capture == first);  // (waiting: keys do nothing)
    CHECK(m.bind_input(SDL_GAMEPAD_BUTTON_LEFT_STICK, 0, s) == MenuResult::None && m.capture == first);  // (reserved)
    CHECK(m.bind_input(SDL_GAMEPAD_BUTTON_NORTH, 0, s) == MenuResult::Changed && m.capture == -1);
    CHECK(s.buttons.pad[size_t(first)] == SDL_GAMEPAD_BUTTON_NORTH);
    keys(m, s, {SDL_SCANCODE_RETURN});
    CHECK(m.bind_input(-1, SDL_SCANCODE_ESCAPE, s) == MenuResult::None && m.capture == -1);
    keys(m, s, {SDL_SCANCODE_ESCAPE});
    CHECK(m.page == MenuPage::Main && m.open && focus_id(m, s) == kRowPadPage);
    focus_on(m, s, MenuTab::Controls, kRowKeyPage);
    keys(m, s, {SDL_SCANCODE_RETURN, SDL_SCANCODE_RETURN});
    CHECK(m.page == MenuPage::KeyboardKeys && m.capture >= 0);
    CHECK(m.bind_input(SDL_GAMEPAD_BUTTON_SOUTH, 0, s) == MenuResult::None && m.capture >= 0);  // (keys only there)
    CHECK(m.bind_input(-1, SDL_SCANCODE_U, s) == MenuResult::Changed && m.capture == -1);
    keys(m, s, {SDL_SCANCODE_ESCAPE});
    CHECK(m.page == MenuPage::Main && focus_id(m, s) == kRowKeyPage);
    // B at the top closes the menu; Start (F1) closes it from anywhere.
    keys(m, s, {SDL_SCANCODE_ESCAPE});
    CHECK(!m.open);
    m.open = true;
    focus_on(m, s, MenuTab::Controls, kRowPadPage);
    keys(m, s, {SDL_SCANCODE_RETURN, SDL_SCANCODE_RETURN, SDL_SCANCODE_F1});
    CHECK(!m.open && m.capture == -1 && m.page == MenuPage::Main);
    m.open = true;

    // States: the slot moves round the grid; A gives its options; X saves (asking over a used slot); Y loads.
    m.tab = int(MenuTab::States);
    m.reset();
    s.slot = 1;
    CHECK(keys(m, s, {SDL_SCANCODE_LEFT}) == MenuResult::Changed && s.slot == 12);
    CHECK(keys(m, s, {SDL_SCANCODE_DOWN}) == MenuResult::Changed && s.slot == 4);
    CHECK(keys(m, s, {SDL_SCANCODE_L}) == MenuResult::LoadState);
    CHECK(keys(m, s, {SDL_SCANCODE_S}) == MenuResult::None && m.modal == Menu::kAskOverwrite && m.modal_pick == 0);
    CHECK(keys(m, s, {SDL_SCANCODE_RIGHT, SDL_SCANCODE_RETURN}) == MenuResult::SaveState);
    s.slot = 2;
    CHECK(keys(m, s, {SDL_SCANCODE_L}) == MenuResult::None);  // (nothing to load)
    CHECK(keys(m, s, {SDL_SCANCODE_S}) == MenuResult::SaveState && m.modal == -1);
    keys(m, s, {SDL_SCANCODE_RETURN});
    CHECK(m.popup == Menu::kPopupSlot && m.popup_pick == 1);  // (an empty slot: "Save here")
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::SaveState);
    s.slot = 1;
    keys(m, s, {SDL_SCANCODE_RETURN});
    CHECK(m.popup == Menu::kPopupSlot && m.popup_pick == 0);  // ("Load this state")
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::LoadState);

    // Trophies: X goes through the filters (All, Locked, Unlocked), Left / Right too; the list holds only trophies.
    m.tab = int(MenuTab::Trophies);
    m.reset();
    m.ach_focus = 0;
    keys(m, s, {SDL_SCANCODE_S});
    CHECK(m.ach_filter == 1 && menu_detail::filtered(s.achievements, m.ach_filter).size() == 2);  // (Locked)
    keys(m, s, {SDL_SCANCODE_S});
    CHECK(m.ach_filter == 2 && menu_detail::filtered(s.achievements, m.ach_filter).size() == 1);  // (Unlocked)
    keys(m, s, {SDL_SCANCODE_S, SDL_SCANCODE_RIGHT});
    CHECK(m.ach_filter == 1);
    keys(m, s, {SDL_SCANCODE_LEFT, SDL_SCANCODE_END});
    CHECK(m.ach_filter == 0 && m.ach_focus == 2);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::None && m.modal == -1 && m.popup == -1);
    // Select: Icons & reset. Without a key it starts on the key; the list stays open after the paste and the download.
    s.trophy_icons_ok = true, s.trophy_key = false;
    keys(m, s, {SDL_SCANCODE_DELETE});
    CHECK(m.popup == Menu::kPopupTrophies && m.popup_pick == 1);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::TrophyKey && m.popup == Menu::kPopupTrophies);
    keys(m, s, {SDL_SCANCODE_UP});
    CHECK(m.popup_pick == 0 && keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::None);  // (no key saved)
    s.trophy_key = true;
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::TrophyIcons && m.popup == Menu::kPopupTrophies);
    s.icons_state = 1;  // (running: not again)
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::None);
    s.icons_state = 0;
    keys(m, s, {SDL_SCANCODE_DELETE});
    CHECK(m.popup == -1 && m.open);
    // ...and Reset asks first, with Cancel chosen.
    keys(m, s, {SDL_SCANCODE_DELETE, SDL_SCANCODE_UP, SDL_SCANCODE_RETURN});
    CHECK(m.modal == Menu::kAskResetTrophies && m.modal_pick == 0 && m.popup == -1);
    CHECK(keys(m, s, {SDL_SCANCODE_RETURN}) == MenuResult::None && m.modal == -1);  // (Cancel)
    CHECK(keys(m, s, {SDL_SCANCODE_DELETE, SDL_SCANCODE_UP, SDL_SCANCODE_RETURN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RETURN}) ==
          MenuResult::ResetAchievements);
    MenuState none = s;
    none.achievements = {};
    CHECK(keys(m, none, {SDL_SCANCODE_DOWN, SDL_SCANCODE_DELETE, SDL_SCANCODE_RETURN}) == MenuResult::None && m.modal == -1 && m.popup == -1);

    // The developer's rows that lose something ask first.
    MenuState d = full_state(MenuGame::PhantomHourglass);
    focus_on(m, d, MenuTab::Dev, int(kRowDev0) + int(ntr::dev::kActions));
    m.chip = 0;
    keys(m, d, {SDL_SCANCODE_RIGHT});
    CHECK(m.chip == 1);
    CHECK(keys(m, d, {SDL_SCANCODE_RETURN}) == MenuResult::None && m.modal == Menu::kAskDevChoice);
    CHECK(keys(m, d, {SDL_SCANCODE_RIGHT, SDL_SCANCODE_RETURN}) == MenuResult::Dev &&
          d.dev.action == ntr::dev::Action::DebugLoad);
}

// The gamepad's held direction: one step at once, a pause, then steps while held.
void repeat() {
    MenuRepeat r;
    CHECK(r.step(2, 1000) == SDL_SCANCODE_DOWN);
    CHECK(r.step(2, 1100) == SDL_SCANCODE_UNKNOWN);
    CHECK(r.step(2, 1379) == SDL_SCANCODE_UNKNOWN);
    CHECK(r.step(2, 1380) == SDL_SCANCODE_DOWN);
    CHECK(r.step(2, 1400) == SDL_SCANCODE_UNKNOWN);
    CHECK(r.step(2, 1470) == SDL_SCANCODE_DOWN);
    CHECK(r.step(1, 1480) == SDL_SCANCODE_UP);  // (another way: at once)
    CHECK(r.step(0, 1490) == SDL_SCANCODE_UNKNOWN);
    CHECK(r.step(3, 1500) == SDL_SCANCODE_LEFT);
    CHECK(r.step(4, 1501) == SDL_SCANCODE_RIGHT);
}

// The mouse, at window sizes from a phone to 21:9: a row under it is chosen, a click on a tab shows it, a click
// beside the panel closes the menu.
void mouse() {
    const float sizes[][2] = {{1280, 720}, {1920, 1080}, {2560, 1080}, {800, 1280}, {640, 360}, {3840, 2160}, {1024, 768}};
    for (const auto& wh : sizes) {
        const float w = wh[0], h = wh[1];
        MenuState s = full_state(MenuGame::SpiritTracks);
        Menu m;
        m.open = true;
        // Somewhere along the left of the window's middle there is a row (the rows pane).
        int chosen = 0;
        for (float y = h * 0.2f; y < h * 0.8f; y += 4) {
            const int before = m.focus;
            m.hover(w * 0.3f, y, w, h, 1, s);
            if (m.focus != before) chosen++;
            CHECK(m.rows(s)[size_t(m.focus)].focusable());
        }
        CHECK(chosen > 2);
        // The tabs: clicking along the top finds every one of them.
        std::set<int> seen;
        for (float y = 0; y < h * 0.4f; y += 3)
            for (float x = 0; x < w; x += 6) {
                Menu t;
                t.open = true;
                t.click(x, y, w, h, 1, s);
                if (t.open) seen.insert(t.tab);
            }
        CHECK(int(seen.size()) == 8);  // (all, with Dev)
        // A click in a corner of the window (beside the panel, unless the panel fills the window) closes it.
        Menu c;
        c.open = true;
        c.click(1, 1, w, h, 1, s);
        if (w / std::clamp(std::min(w / 1280.0f, h / 720.0f), 0.72f, 2.4f) >= 860 && h <= w) CHECK(!c.open);
    }
}

}  // namespace

// Where everything is, at window sizes from a small one to 21:9, with the gamepad's words and the keyboard's: nothing
// over another thing, nothing out of its pane. (Menu's own geometry: its friend.)
namespace ntr {
struct MenuLayoutTest {
    static bool inside(const Rect& a, const Rect& b) {
        return a.x >= b.x - 1 && a.y >= b.y - 1 && a.x + a.w <= b.x + b.w + 1 && a.y + a.h <= b.y + b.h + 1;
    }
    static void one(Menu& m, const MenuState& s, float w, float h) {
        using namespace menu_detail;
        const Menu::Geometry g = m.geometry(s, w, h);
        const int before = failures;
        for (const Rect& r : g.hint_rects) CHECK(inside(r, g.footer));
        for (size_t i = 1; i < g.hint_rects.size(); i++) CHECK(g.hint_rects[i].x >= g.hint_rects[i - 1].x + g.hint_rects[i - 1].w);
        CHECK(g.hint_rects.size() == g.hints.size() && !g.hints.empty());
        CHECK(g.rows.h > 0 && g.rows.y + g.rows.h <= g.footer.y && g.help.y + g.help.h <= g.footer.y);
        for (size_t i = 0; i < g.boxes.size(); i++) {
            const auto& b = g.boxes[i];
            const MenuRow& r = g.rows_data[i];
            const float end = b.band.x + kLabelInset * g.u + ui_text_width(kLabelPx * g.u, r.label) +
                              (r.badge.empty() ? 0 : ui_text_width(kBadgePx * g.u, r.badge) + 24 * g.u);
            const float value = b.left.w > 0 ? b.left.x : b.value.x;
            if (b.value.w > 0 && b.lines.empty()) CHECK(end <= value + 1 && inside(b.value, b.band));
            for (const Rect& c : b.chips) CHECK(inside(c, b.band));
            if (int(i) == g.focus) CHECK(b.visible);
        }
        if (g.more_above || g.more_below) CHECK(g.scroll_total > g.scroll_view && g.scroll_at <= g.scroll_total - g.scroll_view + 1);
        if (m.on_tab(MenuTab::Trophies)) {  // (the totals, the filters, the bar, the list, from the top down)
            const bool beside = g.ach_filter_bar.y < g.ach_summary.y + g.ach_summary.h;
            CHECK(inside(g.ach_summary, g.rows) && inside(g.ach_filter_bar, g.rows));
            if (beside) CHECK(g.ach_summary.x + g.ach_summary.w <= g.ach_filter_bar.x);
            for (const Rect& r : g.ach_filters) CHECK(inside(r, g.ach_filter_bar));
            CHECK(g.ach_bar.y >= g.ach_filter_bar.y + g.ach_filter_bar.h && !g.ach_items.empty());
            for (size_t i = 0; i < g.ach_items.size(); i++) CHECK(inside(g.ach_items[i], g.ach_list));
            CHECK(std::count(g.ach_index.begin(), g.ach_index.end(), m.ach_focus) == 1);
            CHECK(std::any_of(g.hints.begin(), g.hints.end(), [](const Hint& x) { return x.label == "Filter"; }) || m.popup >= 0);
            CHECK(std::any_of(g.hints.begin(), g.hints.end(), [](const Hint& x) { return x.label == "Icons & reset"; }) || m.popup >= 0);
        }
        if (m.popup >= 0) CHECK(inside(g.popup, g.panel));
        if (m.modal >= 0) CHECK(inside(g.modal, g.panel));
        if (failures != before)
            std::fprintf(stderr, "  (tab %s page %d focus %d, %.0f x %.0f, %s)\n", menu_tab_name(m.current()), int(m.page), m.focus, w, h,
                         m.pad_hints ? "gamepad" : "keyboard");
    }
    static void run() {
        const float sizes[][2] = {{1280, 720}, {1920, 1080}, {2560, 1080}, {800, 1280}, {960, 540}, {3840, 2160}, {1024, 768}, {700, 600}};
        for (const auto& wh : sizes)
            for (MenuGame game : {MenuGame::PhantomHourglass, MenuGame::SpiritTracks})
                for (bool pad : {true, false}) {
                    MenuState s = full_state(game);
                    while (s.achievements.items.size() < 67) s.achievements.items.push_back(s.achievements.items.back());
                    s.achievements.total_count = 67, s.achievements.unlocked_points = 185, s.achievements.total_points = 610;
                    Menu m;
                    m.open = true, m.pad_hints = pad;
                    m.tab = int(MenuTab::Trophies);
                    for (m.ach_focus = 0; m.ach_focus < 67; m.ach_focus += 11) one(m, s, wh[0], wh[1]);
                    m.ach_focus = 0, m.popup = Menu::kPopupTrophies;
                    one(m, s, wh[0], wh[1]);
                    for (int t = 0; t < kMenuTabs; t++)
                        for (MenuPage page : kPages) {
                            if (page != MenuPage::Main && MenuTab(t) != MenuTab::Controls) continue;
                            m.tab = t;
                            m.reset();
                            m.page = page;
                            const int n = std::max(1, int(m.rows(s).size()));
                            for (m.focus = 0; m.focus < n; m.focus++) one(m, s, wh[0], wh[1]);
                            m.focus = 0;
                        }
                }
    }
};
}  // namespace ntr

namespace {

// Random input on every tab and window: the menu stays whole (its focus a row that can be chosen, at most one of a
// list, a question and a binding open at once).
void fuzz() {
    std::mt19937 rng(1234);
    const SDL_Scancode kKeys[] = {SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_RETURN,
                                  SDL_SCANCODE_ESCAPE, SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_S,
                                  SDL_SCANCODE_L, SDL_SCANCODE_HOME, SDL_SCANCODE_END, SDL_SCANCODE_TAB, SDL_SCANCODE_DELETE};
    for (int run = 0; run < 40; run++) {
        MenuState s = full_state(run % 2 ? MenuGame::SpiritTracks : MenuGame::PhantomHourglass);
        if (run % 3 == 0) s.dev.on = false;
        if (run % 5 == 0) s.achievements = {};
        const float w = float(400 + rng() % 3000), h = float(300 + rng() % 1800);
        Menu m;
        m.open = true;
        for (int i = 0; i < 3000; i++) {
            const int what = int(rng() % 10);
            if (what < 7) {
                const MenuResult r = m.key(kKeys[rng() % (sizeof kKeys / sizeof kKeys[0])], s);
                if (r == MenuResult::Quit || r == MenuResult::Dev) m.open = true;
            } else if (what == 7) {
                m.hover(float(rng() % int(w)), float(rng() % int(h)), w, h, 1, s);
            } else if (what == 8) {
                m.click(float(rng() % int(w)), float(rng() % int(h)), w, h, 1, s);
            } else if (m.capture >= 0) {
                m.bind_input(rng() % 2 ? int(rng() % 15) : -1, int(4 + rng() % 40), s);
            } else {
                m.wheel(rng() % 2 ? 1.0f : -1.0f, s);
            }
            if (!m.open) {
                m.open = true;
                m.reset();
            }
            s.dev.action = ntr::dev::Action::None;
            CHECK(menu_tab_shown(m.current(), s));
            CHECK(int(m.popup >= 0) + int(m.modal >= 0) + int(m.capture >= 0) <= 1);
            const std::vector<MenuRow> rows = m.rows(s);
            if (!rows.empty() && m.popup < 0 && m.modal < 0 && m.capture < 0 && !m.on_tab(MenuTab::States) &&
                !m.on_tab(MenuTab::Trophies) && (m.focus < 0 || m.focus >= int(rows.size()))) {
                std::fprintf(stderr, "fuzz: focus %d of %zu rows on tab %d\n", m.focus, rows.size(), m.tab);
                failures++;
                m.focus = 0;
            }
            CHECK(s.slot >= 1 && s.slot <= kStateSlots);
        }
    }
}

// The buttons the menu names: the footer's for a DS button follow the bindings and the controller's own letters, and
// so do the Gamepad buttons page's values.
void button_words() {
    using menu_detail::key_word;
    MenuState s = full_state(MenuGame::PhantomHourglass);
    const auto pad_value = [&](const char* key) {
        for (const MenuRow& r : build_rows(s, MenuTab::Controls, MenuPage::PadButtons))
            if (std::string(r.key) == key) return r.value;
        return std::string("(no row)");
    };
    // (an Xbox controller, the Xbox layout)
    CHECK(key_word("A", true, s) == "A" && key_word("B", true, s) == "B" && key_word("L", true, s) == "LB");
    CHECK(key_word("START", true, s) == "START" && key_word("A", false, s) == "Enter");
    CHECK(pad_value("bind.pad.a") == "A (bottom)" && pad_value("bind.pad.l") == "LB");
    // (the Nintendo layout on it: the DS's A is the right button, B there)
    s.buttons = ntr::nintendo_button_map();
    CHECK(key_word("A", true, s) == "B" && key_word("B", true, s) == "A");
    CHECK(pad_value("bind.pad.a") == "B (right)");
    // (a Nintendo controller, the Nintendo layout: A where it says A)
    s.pad_face = {2, 1, 4, 3};
    CHECK(key_word("A", true, s) == "A" && key_word("X", true, s) == "X");
    CHECK(pad_value("bind.pad.a") == "A (right)");
    // (a PlayStation controller; a button moved; one on nothing)
    s.buttons = ntr::default_button_map(), s.pad_face = {5, 6, 7, 8};
    CHECK(key_word("A", true, s) == "Cross" && pad_value("bind.pad.y") == "Triangle (top)");
    s.buttons.pad[size_t(ntr::kDsL)] = ntr::kPadLeft;
    CHECK(key_word("L", true, s) == "D-Left" && pad_value("bind.pad.l") == "D-Left");
    s.buttons.pad[size_t(ntr::kDsR)] = -1;
    CHECK(key_word("R", true, s) == "R");
    // (a controller whose letters are unknown: where the buttons are)
    s.pad_face = {0, 0, 0, 0};
    CHECK(key_word("A", true, s) == "Bottom" && pad_value("bind.pad.a") == "Bottom");
}

}  // namespace

int main(int argc, char** argv) {
    load_font();
    if (argc == 3 && std::strcmp(argv[1], "--write") == 0) {
        std::ofstream f(argv[2]);
        f << "# The PC menu's rows, both games (engine/tests/test_menu.cpp): <game> <tab> <page> <key> <kind> <label>.\n"
             "# A row added, moved or renamed: write this again with `test_menu --write <this file>`, and say why in the "
             "change.\n";
        for (const std::string& l : all_manifest()) f << l << "\n";
        return f.good() ? 0 : 1;
    }
#ifdef MENU_MANIFEST
    manifest(MENU_MANIFEST);
#endif
    rows_complete();
    old_rows_kept();
    choices();
    input();
    repeat();
    mouse();
    MenuLayoutTest::run();
    fuzz();
    button_words();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("menu: all checks passed\n");
    return 0;
}
