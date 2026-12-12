// The in-game menu's rows, as data (both games, one list): which tab and section each is in, its label, its help, its
// kind (a switch, a choice, an action...), its choices and the one in use, and what changing it does (when it applies,
// where it is kept). The PC menu (menu.hpp) lays these out and draws them; the phone's menu (GameMenu.java) shows the
// same tabs, labels and order (engine/tests/test_menu_model.cpp checks the list against menu_manifest.txt).
//
// Nothing here draws, reads files or knows SDL: build_rows() is a pure function of the menu's state (MenuState), so a
// test can walk every row of both games.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "achievement_view.hpp"
#include "button_map.hpp"
#include "dev_menu.hpp"
#include "layout.hpp"

namespace ntr {

constexpr int kStateSlots = 12;

// The game the menu is for: the rows only one game has (the ship, the train, the Spirit Flute) follow it.
enum class MenuGame { PhantomHourglass, SpiritTracks };

// What the menu shows and changes (the main thread builds it from the settings; the game thread draws from a copy).
struct MenuState {
    ntr::Layout layout = ntr::Layout::Bottom;
    bool gpu = false;          // the GPU (OpenGL) renderer, else the software one
    int scale = 4;             // the GPU renderer's internal resolution: 2, 4, 6 or 8
    bool smooth = false;       // smooth instead of sharp pixels
    bool fps = false;          // FPS counter
    bool fullscreen = false;
    bool gpu_failed = false;   // the GPU renderer could not start (the game is on the software one)
    int slot = 1;              // the save state slot chosen (1-12)
    std::array<std::string, kStateSlots> slot_time{};  // when each slot was saved ("" = empty)
    int fps_corner = 1;        // the FPS counter's corner of the picture (0 top left .. 3 bottom right)
    std::string resume_time;   // when the resume state (Continue) was written ("" = none)
    bool stick = false;        // a gamepad's left stick moves Link as an analog stick (else it is the D-pad)
    bool wide = false;         // widescreen (GPU and Compute renderers)
    int wide_mode = 1;         // with wide: 1 16:9, 2 21:9, 3 16:10
    int textures = 0;          // the 3D's textures (GPU renderer): 0 the DS's pixels, 1 smooth, 2 sharp, 3 xBR
    int fixes = 0;             // 3D fixes, bits: 1 fewer seams (GPU renderer), 2 stable textures
    bool interp = false;       // 3D at 60 fps by blending the game's 30 fps 3D (a test)
    bool compute = false;      // with gpu: the compute-shader renderer (texture filtering is unavailable)
    int language = -1;         // DS firmware language: -1 auto (system locale), 1 EN, 2 FR, 3 DE, 4 IT, 5 ES
    bool europe = false;       // a Europe ROM (AZEP, BKIP): also carries German and Italian
    bool hd_text = false;      // HD vector dialogue text (Inter Bold TrueType font)
    bool unpaced = false;      // developer option (testing only): no frame limit; not saved
    bool menu_pause = true;    // the game waits while the menu is open (off: it runs on behind it)
    bool dev_tab = false;      // the DEV tab shown (dev=1 in settings.ini; --dev shows it for one run too)
    bool subtitles = false;    // Top screen dialogue replicated as subtitles on touch screen
    bool minimap = true;       // the screen not shown, small in a corner (minimap.hpp); its row also opens its edit mode
    ntr::ButtonMap buttons = ntr::default_button_map();  // the pad editor's map (Controls: Gamepad buttons, Keyboard keys)
    // The controller in use: its face buttons' own letters (bottom, right, left, top; SDL_GamepadButtonLabel: 1 A, 2 B,
    // 3 X, 4 Y, 5 Cross, 6 Circle, 7 Square, 8 Triangle, 0 unknown). The footer and the bindings name the buttons so.
    std::array<int, 4> pad_face{1, 2, 3, 4};
    // Trophies: the icons' download (trophy_icons.hpp). A RetroAchievements Web API key saved; the download's state
    // (TrophyDownload::State), how far it is, and the trophies it found no badge for. trophy_icons_ok: it can run here.
    bool trophy_key = false, trophy_icons_ok = false;
    int icons_state = 0, icons_done = 0, icons_total = 0, icons_missing = 0;
    int pad_mode = 0;          // the controls: 0 Auto (a controller in use: the pointer, no on-screen buttons), 1 Controller, 2 Touch
    int pointer_speed = 1;     // the controller's pointer (pointer.hpp): 0 Slow, 1 Normal, 2 Fast
    bool choice_select = true;  // a conversation's choices with the D-pad / stick and A (choice_select.hpp)
    bool pad_play = true;      // Button actions: the game's actions on the buttons (<game>_actions.hpp)
    int train = 7;             // Spirit Tracks: the train's controls (st_train.hpp), bits: 1 on, 2 reverse detent, 4 queued switches
    bool auto_duet = false;    // Spirit Tracks: the Spirit Flute plays the player's part of a Lokomo duet (st_hooks.hpp)
    int flute_song = 0;        // Spirit Tracks: the song the "Play a song" row plays (FluteSong: while the flute is out)
    int boat = 1;              // Phantom Hourglass: the ship's controls (ph_boat.hpp), bits: 1 on
    int aim_mode = 0;  // Item aiming: 0 Item-aware (item_aim.hpp), 1 the Classic pointer for items too
    int aim_speed = 2;  // Aim speed: 0..4 (the stick drawing a path or moving the reticle; item_aim.hpp)
    int item_hold = 0;  // Item hold: 0 Hold (L / R held), 1 Toggle (a press holds the item ready until the next)
    bool rom_patched = false;  // a patched ROM whose own code plays Link (Button actions off; not one they take over from)
    AchievementsSnapshot achievements{};  // the Trophies tab (empty: the game has none yet, "Coming soon")
    // Developer only (--dev or dev=1 in settings.ini; never shown to players): the Dev tab's shared rows (the test
    // state library, the debug rows, the warp; dev_menu.hpp). A choice there gives MenuResult::Dev, with dev.action.
    ntr::dev::State dev;
    // What the Info tab reads out (set by the program; nothing here changes them).
    MenuGame game = MenuGame::PhantomHourglass;
    std::string build;         // the build's label ("v0.4.2 (abc1234)"; "" unknown)
    std::string rom_name;      // the ROM in use ("USA (AZEE)")
    float fps_now = 0;         // the game's frames a second now
    int latest_slot = 0;       // States: the slot saved last, by its file (1-12, 0: none; slot_time has no year)
};

// The pictures the menu can show from the player's own ROM (rom_art.hpp), as the presenter's UI images (slot = the
// index here). A picture missing (no ROM art): the menu draws its own instead.
enum MenuArtSlot { kArtEmblem0, kArtEmblem1, kArtEmblem2, kArtCursor, kArtSection0, kArtSection1, kArtSlots };
struct MenuArt {
    std::array<int, kArtSlots> w{}, h{};  // each picture's size in its own pixels (0: none)
    // The section heads the section pictures go beside ("TRAIN"; "": none).
    std::array<std::string, 2> section{};
    bool has(int slot) const { return slot >= 0 && slot < kArtSlots && w[size_t(slot)] > 0 && h[size_t(slot)] > 0; }
    // The emblem's frames, shown in turn (the hourglass's sand); 0: none.
    int emblem_frames() const { return has(kArtEmblem0) ? has(kArtEmblem1) ? has(kArtEmblem2) ? 3 : 2 : 1 : 0; }
    // The player's trophy icons (trophy_icons.hpp), one picture in the presenter's slot kArtTrophyIcons: its grid of
    // cells, and each trophy's cell by its number (-1 none; lock_cell: its locked look).
    static constexpr int kArtTrophyIcons = 7;
    static constexpr int kTrophyCell = 64;  // (a cell's side, in its own pixels: TrophyIcons::kCell)
    int trophy_cols = 0, trophy_rows = 0;
    std::vector<int> trophy_cell, trophy_lock_cell;
    int trophy_icon(int number, bool locked) const {
        const std::vector<int>& v = locked ? trophy_lock_cell : trophy_cell;
        return number >= 0 && size_t(number) < v.size() ? v[size_t(number)] : -1;
    }
};

enum class MenuResult { None, Changed, Quit, SaveState, LoadState, Continue, ResetAchievements, ReportBug, Dev,
                        MinimapEdit, FluteSong, Close, TrophyKey, TrophyIcons,  // (MinimapEdit: the menu closes into the minimap's edit mode)
                        PulseLid };  // (PulseLid: the menu closes and the DS's lid is shut for a moment)

// The tabs, in the order shown (L / R). Dev only with the developer flag.
enum class MenuTab { Game, Display, Graphics, Controls, States, Trophies, Dev, Info, Count };
constexpr int kMenuTabs = int(MenuTab::Count);
const char* menu_tab_name(MenuTab t);  // ("GAME", "DISPLAY"...)
const char* menu_tab_intro(MenuTab t);  // the tab's one line (the help pane's foot)
bool menu_tab_shown(MenuTab t, const MenuState& s);

// A tab's own pages: the Controls tab's two binding lists open from rows on it.
enum class MenuPage { Main, PadButtons, KeyboardKeys };

// The kinds of row.
enum class RowKind {
    Toggle,   // Off / On: a switch (Left / Right set it, A flips it)
    Choice,   // one of a list: a value chip (Left / Right step it, A opens the list)
    Action,   // A does it (a verb at the right when focused)
    Buttons,  // a few actions side by side (developer rows): Left / Right pick one, A does it
    Stepper,  // a staged pick (a song, a test state): Left / Right change the pick only, A does its action
    Capture,  // a binding: A waits for the new button or key
    Page,     // A opens one of the tab's pages
    Info,     // a read-out, not focusable
};

// When a change is seen, and where it is kept (the help pane's last lines).
enum class Applies { AtOnce, NextLaunch, Session, Action, Nothing };
enum class Kept { Settings, Session, Nothing, OwnFile };

// The stable ids of the rows (never an index: rows come and go with the game and the device).
enum MenuRowId {
    kRowResume, kRowContinue, kRowReport, kRowQuit, kRowLanguage, kRowMenuPause, kRowShip, kRowTrain, kRowTrainDetent, kRowTrainQueue,
    kRowAutoDuet, kRowFluteSong, kRowLid,
    kRowScreen, kRowFullscreen, kRowPicture, kRowHdText, kRowSubtitles, kRowMinimap, kRowMinimapEdit, kRowFps,
    kRowRenderer, kRowResolution, kRowTextures, kRowFixes, kRowFrameRate, kRowWide,
    kRowPadMode, kRowPadPlay, kRowStick, kRowPointerSpeed, kRowChoiceSelect, kRowAimMode, kRowAimSpeed, kRowItemHold,
    kRowPadLayout, kRowPadPage, kRowKeyLayout, kRowKeyPage, kRowBindReset,
    kRowPadBind0, kRowPadBindLast = kRowPadBind0 + kDsButtons - 1, kRowPadReset,
    kRowKeyBind0, kRowKeyBindLast = kRowKeyBind0 + kDsButtons - 1, kRowKeyBlow, kRowKeyLid, kRowKeyReset,
    kRowDev0, kRowDevLast = kRowDev0 + ntr::dev::kRowCount - 1,
    kRowInfoBuild, kRowInfoRom, kRowInfoFps, kRowInfoButtons, kRowInfoMenu, kRowUnpaced, kRowDevTab,
    kMenuRowCount
};

struct MenuRow {
    int id = -1;
    const char* key = "";       // a stable name ("display.screen": tests, the manifest, the phone's mirror)
    std::string section;        // the section head it is under ("" : under the one before)
    std::string label;
    std::string help;           // what it changes, in a sentence or two
    std::string reason;         // why it can't be used now ("" : it can)
    RowKind kind = RowKind::Info;
    std::vector<std::string> choices;
    int chosen = -1;            // the choice in use (-1: none lit)
    std::vector<bool> enabled;  // per choice
    std::string value;          // Info: the read-out; Capture: what it is bound to; Stepper: the pick
    std::string verb;           // Action / Stepper / Page: what A does ("Resume", "Load", "Open")
    std::string badge;          // "RESTART", "TEST", "SESSION", "PC" ("" : none)
    Applies applies = Applies::AtOnce;
    Kept kept = Kept::Settings;
    bool danger = false;        // A asks first (a modal: Cancel is the default)
    std::string confirm;        // the modal's question
    std::string confirm_verb;   // its button ("Quit")
    bool usable() const { return reason.empty(); }
    bool focusable() const { return kind != RowKind::Info; }
};

// The rows of a tab (or a page of it), in order, the ones this game and this device have. `capture`: the binding waiting
// for its button (-1: none). States and Trophies have no rows (their own layouts).
// A gamepad button (kPad*) as the controller in use names it: a face button by its letter ("A", "Cross"; else
// "Bottom"...), the others as pad_short ("LB", "Start", "D-Up").
std::string pad_label(const std::array<int, 4>& face, int pad);

std::vector<MenuRow> build_rows(const MenuState& s, MenuTab tab, MenuPage page, int capture = -1);
// A row's choice: changes `s`, and says what the program must do. Choice rows take a choice index; Toggle 0 / 1;
// Action, Page and Capture ignore it (Page and Capture are the menu's own: None); Buttons and Stepper take the chip's
// index as in dev_menu.hpp.
MenuResult choose_row(int id, int choice, MenuState& s);

// The words shown for a scancode (the menu sets this to SDL's names; tests leave the default "Key 42").
extern std::string (*menu_key_name)(int scancode);

// The help pane's "Applies" and "Kept" lines.
const char* applies_text(Applies a);
const char* kept_text(Kept k);

}  // namespace ntr
