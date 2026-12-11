// Developer save states (the developer menu's "Dev states"): save states kept apart from the player's slots, each with
// a picture and a small description of where and how it was taken, so a place in the game or a bug can be come back
// to. They are files in <data>/dev_states/:
//
//   <id>.state   the save state (savestate.cpp's format, as the slots')
//   <id>.json    what it is: its name, when, the game, the place, and whether it was taken in the dev sandbox
//   <id>.png     both screens
//
// <id> is "YYYYMMDD-HHMMSS-<name>" (local time), so the files sort by when they were taken. A quick save is named
// "quick"; only the newest few of those are kept. The player's states/ folder is never read or written here.
//
// A state holds the cartridge's save memory, so one taken in the dev sandbox loads only there and one taken on the
// player's save only there (the frontends check the state's own mark, runtime.hpp: kStateSandbox); `sandbox` in the
// description is the same fact, for choosing which state to offer.
#pragma once

#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace ntr::dev {

// What a dev state's .json holds.
struct DevStateInfo {
    std::string id;       // the files' name, without an extension
    std::string name;     // "quick", or the name it was given
    std::string created;  // "YYYY-MM-DD HH:MM:SS", local time
    std::string game;     // "ph", "st"
    bool sandbox = false; // taken in the dev sandbox (on the dev save)
    int scene = -1;       // where the player was (the game's scene id; -1: none, e.g. the title screen)
    int room = -1;
};

struct DevState {
    std::filesystem::path file;  // the .state
    DevStateInfo info;           // from its .json; a state with none has its file name as id and name
};

inline constexpr int kQuickStatesKept = 5;
inline constexpr const char* kQuickStateName = "quick";

std::filesystem::path dev_states_dir(const std::filesystem::path& data_dir);

// A name as a file name's part: lower case letters, digits and '-', at most 40 characters; "state" if nothing is left.
std::string state_slug(const std::string& name);

// A new state's file: makes the folder, fills info.id and info.created from `now` and info.name, and returns the
// .state's path (not written yet). A second state in the same second gets "-2", "-3"... Empty if the folder cannot be
// made.
std::filesystem::path new_dev_state(const std::filesystem::path& dir, std::time_t now, DevStateInfo& info);

// The .json beside a .state.
bool write_dev_state_info(const std::filesystem::path& state_file, const DevStateInfo& info);
bool read_dev_state_info(const std::filesystem::path& state_file, DevStateInfo& info);

// The states in the folder, newest first.
std::vector<DevState> list_dev_states(const std::filesystem::path& dir);

// Removes the quick saves past the newest `keep` (their .state, .json and .png). Returns how many were removed.
int prune_quick_states(const std::filesystem::path& dir, int keep = kQuickStatesKept);

// One short line for the menu: "12-10 08:59 quick [sandbox] scene 53/0" (the date and minute it was taken, its name,
// where; the id when it has no date).
std::string dev_state_label(const DevStateInfo& info);

// Keeps a quick save: its .json is written again with the name "kept", so prune_quick_states() no longer removes it
// (the files keep their names, so it still sorts where it was taken). A state with no .json gets one. No change to a
// state that is already not a quick save. False if the state is not there or its .json cannot be written.
bool keep_dev_state(const std::filesystem::path& state_file);

// Removes a state's .state, .json and .png. False if the .state is still there.
bool delete_dev_state(const std::filesystem::path& state_file);

}  // namespace ntr::dev
