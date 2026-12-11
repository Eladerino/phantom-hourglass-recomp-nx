// The developer menu both games share (--dev, or dev=1 in settings.ini; never shown to players; ENGINE-PLAN F2b-F2g,
// issue #129). It is the Settings page's Dev category on the PC menu (menu.hpp): the test state library, the debug
// rows (overlay, game speed, debug save / load, bug report, log) and, for a game that has them, the warp rows.
//
// What is game-specific comes through ntr::dev::Adapter, which each game implements (<game>_dev.cpp) and returns from
// ntr::game::dev_tools() (game.hpp): where the player is, the warp destinations, the debug overlay's game lines. The
// rows, their input and the overlay's layout are here, once, so both games show the same menu.
//
// Layout: everything is placed from the window's size and the `ui` scale (the menu's own geometry, and
// overlay_layout() below), so it holds at every aspect ratio (4:3, 16:10, 16:9, 21:9, joined or both screens, small
// windows).
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "layout.hpp"

namespace ntr::dev {

// ---- what a game gives the menu --------------------------------------------------------------------------------------

// Where the player is, as the game's adapter last read it.
struct Where {
    int scene = -1;  // the game's scene (course) id; -1: none (the title screen, file select)
    int room = -1;   // the room (map) in it; -1: unknown
};

// A warp destination the menu lists (the adapter's own table).
struct WarpEntry {
    int scene = 0;            // the game's scene (course) id
    const char* name = "";    // its internal name ("isle_main")
    const char* label = "";   // what players call it ("Mercay Island")
};

// How a warp is taken. Armed: the next exit the player takes (a door, stairs, a map's edge) leads there instead, so the
// game's own transition loads the place.
enum class WarpMode { Armed };

class Adapter {
public:
    virtual ~Adapter() = default;
    // Developer mode on or off for this run (--dev / dev=1), once at start: off, the adapter reads and logs nothing.
    virtual void set_on(bool on) {}
    // Once a frame, on the game thread: reads what the menu and overlay show (guest memory, read only).
    virtual void frame(const std::function<uint32_t(uint32_t)>& peek32) = 0;
    virtual Where where() const = 0;
    // The game's lines for the debug overlay (where the player is, a warp armed...), after the engine's own.
    virtual void overlay_lines(std::vector<std::string>& out) const = 0;

    // Warps (none: the menu shows no warp rows).
    virtual std::span<const WarpEntry> warps() const { return {}; }
    // A destination by number or internal name ("11", "isle_main"): its index in warps(), or -1.
    virtual int find_warp(const std::string& text) const { return -1; }
    // Warps to warps()[index], `room` and `entrance` in it. False (and why) if it cannot now.
    virtual bool warp(int index, int room, int entrance, WarpMode mode, std::string& why_not) {
        why_not = "no warps in this game yet";
        return false;
    }
    virtual void cancel_warp() {}
    virtual bool warp_armed() const { return false; }

    // The flag diff (an inspector for finding which bit an item, event or track sets): a copy of the game's flag
    // words now, then the bits that changed since, as lines ("items[1] bit 6: 0 -> 1"). A game without it: none (the
    // menu shows no flag diff row). Called on the main thread; frame() keeps the words it reads.
    virtual bool has_flag_diff() const { return false; }
    virtual void flag_snapshot() {}
    virtual std::vector<std::string> flag_compare() { return {}; }
};

// ---- the Dev category's rows (the PC menu) ---------------------------------------------------------------------------

// What a choice asks the program to do (MenuResult::Dev; the program reads State::action).
enum class Action { None, Changed, LoadTestState, DebugSave, DebugLoad, ReportBug, OpenLog, WarpArm, WarpCancel,
                    SandboxOn, SandboxOff, DevQuickSave, DevQuickLoad, FlagSnapshot, FlagCompare, LoadDevState,
                    KeepDevState, DeleteDevState, LoadSandboxSave };

// What the Dev category shows and changes: part of ntr::MenuState. The main thread builds it (menu_state()); the game
// thread draws the menu from a copy.
struct State {
    bool on = false;                       // --dev or dev=1: the rows below are shown
    bool sandbox = false;                  // the dev sandbox is on: the game is on the dev save (save_sink.hpp)
    bool sandbox_save = false;             // there is a dev save to start it on (dev_save.hpp)
    std::vector<std::string> sandbox_saves;  // the story save library, dev/saves/ (labels; list_sandbox_saves())
    std::vector<std::array<std::string, 2>> sandbox_save_files;  // each one's two files ("File 1: Temple of Wind")
    int sandbox_pick = 0;                  // the one chosen
    int dev_states = 0;                    // how many dev states are kept (dev_states.hpp)
    std::vector<std::string> dev_state_labels;  // the dev states, newest first (labels: dev_state_label())
    int dev_state = 0;                     // the one chosen
    std::vector<std::string> test_states;  // the test state library (labels; list_test_states())
    int test_state = 0;                    // the one chosen
    bool overlay = false;                  // the debug overlay
    int speed = 0;                         // the game's speed: 0 1x, 1 2x, 2 4x, 3 unlimited
    std::vector<std::string> warps;        // the warp destinations (labels: warp_labels(Adapter::warps()))
    int warp = 0, warp_room = 0, warp_entrance = 0;  // the destination chosen (an index into warps)
    bool warp_armed = false;
    bool flag_diff = false;                // the game has the flag diff (Adapter::has_flag_diff)
    int flag_changes = -1;                 // the last compare's count of changed bits (-1: no snapshot yet / not compared)
    Action action = Action::None;          // set by choose()
};

// The rows, in the order shown (each game's menu.cpp places them in its Dev category).
enum Row { kSandbox, kSandboxSaves, kSandboxFile1, kSandboxFile2, kStates, kStateList, kJump, kOverlay, kSpeed, kActions, kFlagDiff, kWarp, kWarpPlace, kRowCount };

// A row as the menu lays it out: its label (over or beside its chips), its choices (one choice: a button), the one lit
// (-1: none) and which can be chosen.
struct RowView {
    std::string label;
    std::vector<std::string> choices;
    int chosen = -1;
    std::vector<bool> enabled;
};

bool row_shown(int row, const State& s);
RowView row(int row, const State& s);
// A row's choice (a click on its chip, or Left / Right / Enter): changes `s`, and returns (and keeps in s.action)
// what the program must do. A button row (kActions) acts for any choice; the others only for enabled ones.
Action choose(int row, int choice, State& s);
// The Dev category's hint line (the bottom of the menu) while the developer rows are shown.
const char* hint();
// The labels of an adapter's warps, as the Warp row shows them ("11 Mercay Island").
std::vector<std::string> warp_labels(std::span<const WarpEntry> warps);

// ---- the test state library: teststates/*.state in the data folder ---------------------------------------------------

struct TestState {
    std::filesystem::path file;
    std::string label;  // the first line of a .txt of the same name beside it, else the file name
};
// Sorted by file name.
std::vector<TestState> list_test_states(const std::filesystem::path& data_dir);
// --load-state FILE: a path, or a name in teststates/ (".state" may be left out); empty if there is no such file.
std::filesystem::path find_test_state(const std::filesystem::path& arg, const std::filesystem::path& data_dir);

// ---- the debug overlay -----------------------------------------------------------------------------------------------

// The overlay's box and lines, top left of the window: lines longer than the window is wide wrap (at a space where
// there is one), and lines past the window's height are left out, so it fits any window.
struct OverlayLayout {
    ntr::Rect box;
    float size = 0;  // the text's size (8x8 characters at `size` pixels)
    std::vector<std::pair<ntr::Rect, std::string>> lines;
};
OverlayLayout overlay_layout(const std::vector<std::string>& lines, float win_w, float win_h, float ui);

template <class Gl>
void draw_overlay(Gl& gl, const std::vector<std::string>& lines, float win_w, float win_h, float ui) {
    const OverlayLayout o = overlay_layout(lines, win_w, win_h, ui);
    if (o.lines.empty()) return;
    gl.fill(o.box, 0xB0000000u);
    for (const auto& [at, text] : o.lines) gl.text(at.x, at.y, o.size, text, 0xFFFFFF80u);
}

}  // namespace ntr::dev
