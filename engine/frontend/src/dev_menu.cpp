// The developer menu both games share (dev_menu.hpp).
#include "dev_menu.hpp"

#include <algorithm>
#include <fstream>

namespace fs = std::filesystem;

namespace ntr::dev {

bool row_shown(int row, const State& s) {
    if (!s.on || row < 0 || row >= kRowCount) return false;
    if (row == kWarp || row == kWarpPlace) return !s.warps.empty();  // (a game without warps yet: no warp rows)
    if (row == kFlagDiff) return s.flag_diff;
    if (row == kStateList) return !s.dev_state_labels.empty();
    if (row == kSandboxSaves) return !s.sandbox_saves.empty();
    if (row == kSandboxFile1 || row == kSandboxFile2) {  // (the chosen story save's two files, a line each)
        const int n = int(s.sandbox_saves.size());
        if (n == 0 || int(s.sandbox_save_files.size()) != n) return false;
        return !s.sandbox_save_files[size_t(std::clamp(s.sandbox_pick, 0, n - 1))][row == kSandboxFile1 ? 0 : 1].empty();
    }
    return true;
}

RowView row(int row, const State& s) {
    switch (row) {
        // The dev sandbox: the game starts again on the dev save (a 100% save), and saves go to the sandbox's own
        // file; "My save" starts it again on the player's. The player's save file is not written while it is on.
        case kSandbox:
            // (short labels: beside the chips, a long one is shrunk until it cannot be read)
            return {s.sandbox ? "DEV SANDBOX SAVE (yours is safe)"
                              : s.sandbox_save ? "Dev sandbox (a 100% save)"
                              : !s.sandbox_saves.empty() ? "Dev sandbox: pick a story save"
                                                         : "Dev sandbox (no dev save)",
                    {s.sandbox ? "Load 100% again" : "Load 100% dev save", "Back to my save"},
                    s.sandbox ? 0 : -1,
                    {s.sandbox_save, s.sandbox}};
        // The story save library (dev/saves/, dev_save.hpp): a save at each point of the game, one by one; Load starts
        // the game again on it in the dev sandbox.
        case kSandboxSaves: {
            const int n = int(s.sandbox_saves.size());
            const int at = n ? std::clamp(s.sandbox_pick, 0, n - 1) : 0;
            // (the chips: short; the save's places are the two lines under it, kSandboxFile1 / 2)
            const std::string name = n ? std::to_string(at + 1) + " / " + std::to_string(n) : std::string("none");
            return {"Story saves", {"<", name, ">", "Load"}, -1, {n > 1, n > 0, n > 1, n > 0}};
        }
        case kSandboxFile1:
        case kSandboxFile2: {
            const int n = int(s.sandbox_saves.size());
            if (n == 0 || int(s.sandbox_save_files.size()) != n) return {"", {""}, -1, {false}};
            const std::string& line = s.sandbox_save_files[size_t(std::clamp(s.sandbox_pick, 0, n - 1))][row == kSandboxFile1 ? 0 : 1];
            return {"", {line}, -1, {true}};
        }
        // Dev states (dev_states.hpp): a save state of this moment kept apart from the player's slots (the newest few
        // quick saves are kept), and the newest one taken on the save the game is on now.
        case kStates:
            return {s.dev_states > 0 ? "Dev states (" + std::to_string(s.dev_states) + " in dev_states/)"
                                     : std::string("Dev states (none yet)"),
                    {"Quick save", "Quick load"},
                    -1,
                    {true, s.dev_states > 0}};
        // The dev states one by one (newest first): previous, the chosen one, next; load it, keep it (a quick save is
        // no longer among the few that are replaced) or delete it.
        case kStateList: {
            const int n = int(s.dev_state_labels.size());
            const int at = n ? std::clamp(s.dev_state, 0, n - 1) : 0;
            const std::string name = n ? s.dev_state_labels[size_t(at)] + " (" + std::to_string(at + 1) + "/" +
                                             std::to_string(n) + ")"
                                       : std::string("No dev states");
            return {"", {"<", name, ">", "Load", "Keep", "Delete"}, -1, {n > 1, n > 0, n > 1, n > 0, n > 0, n > 0}};
        }
        // Jump to a test state (teststates/ in the data folder): previous, the chosen one, next, load it.
        case kJump: {
            const int n = int(s.test_states.size());
            const int at = n ? std::clamp(s.test_state, 0, n - 1) : 0;
            const std::string name = n ? s.test_states[size_t(at)] + " (" + std::to_string(at + 1) + "/" +
                                             std::to_string(n) + ")"
                                       : std::string("No states in teststates/");
            return {"Jump to (test states)", {"<", name, ">", "Load"}, -1, {n > 1, n > 0, n > 1, n > 0}};
        }
        // Debug: the overlay (live info), the speed, and a debug state slot, a bug report and the log. (The pause, F10
        // pause / run and F7 one frame, is on the keyboard: the paused game thread draws the menu.)
        case kOverlay: return {"Debug overlay", {"Off", "On"}, s.overlay ? 1 : 0, {true, true}};
        case kSpeed: return {"Game speed", {"1x", "2x", "4x", "Max"}, std::clamp(s.speed, 0, 3), {true, true, true, true}};
        case kActions:
            return {"", {"Debug save", "Debug load", "Bug report", "Open log"}, -1, {true, true, true, true}};
        // The flag diff: a copy of the game's flag words, then which bits changed since (written to the log; the count
        // here). For finding the bit an item, an event or a track sets: snapshot, do it in the game, compare.
        case kFlagDiff: {
            const std::string label = s.flag_changes < 0 ? std::string("Flag diff (snapshot, play, compare; see the log)")
                                                         : "Flag diff: " + std::to_string(s.flag_changes) +
                                                               " bits changed (see the log)";
            return {label, {"Snapshot", "Compare"}, -1, {true, true}};
        }
        // Warp: the destination (previous, its name, next), then arm / cancel; the room (map) and entrance in it.
        // Armed, the next exit the player takes leads there instead.
        case kWarp: {
            const int n = int(s.warps.size());
            const int at = n ? std::clamp(s.warp, 0, n - 1) : 0;
            const std::string name = n ? s.warps[size_t(at)] : std::string("No destinations");
            return {s.warp_armed ? "Warp to (armed: take any exit)" : "Warp to (at the next exit)",
                    {"<", name, ">", s.warp_armed ? "Cancel" : "Arm"},
                    s.warp_armed ? 3 : -1,
                    {n > 1, false, n > 1, n > 0}};
        }
        case kWarpPlace:
            return {"",
                    {"Map -", "Map " + std::to_string(s.warp_room), "Map +", "Entr. -",
                     "Entrance " + std::to_string(s.warp_entrance), "Entr. +"},
                    -1,
                    {true, false, true, true, false, true}};
        default: return {};
    }
}

Action choose(int row, int choice, State& s) {
    Action a = Action::Changed;
    switch (row) {
        case kSandbox:
            a = choice == 0 && s.sandbox_save ? Action::SandboxOn : choice == 1 && s.sandbox ? Action::SandboxOff
                                                                                             : Action::None;
            break;
        case kSandboxSaves: {
            const int n = int(s.sandbox_saves.size());
            if (n == 0) a = Action::None;
            else if (choice == 0 || choice == 2) s.sandbox_pick = (std::clamp(s.sandbox_pick, 0, n - 1) + (choice == 0 ? n - 1 : 1)) % n;
            else a = Action::LoadSandboxSave;  // (the name or Load)
            break;
        }
        case kSandboxFile1:
        case kSandboxFile2: a = s.sandbox_saves.empty() ? Action::None : Action::LoadSandboxSave; break;
        case kStates:
            a = choice == 0 ? Action::DevQuickSave : choice == 1 && s.dev_states > 0 ? Action::DevQuickLoad : Action::None;
            break;
        case kStateList: {
            const int n = int(s.dev_state_labels.size());
            if (n == 0) a = Action::None;
            else if (choice == 0 || choice == 2) s.dev_state = (std::clamp(s.dev_state, 0, n - 1) + (choice == 0 ? n - 1 : 1)) % n;
            else if (choice == 1 || choice == 3) a = Action::LoadDevState;  // (the name or Load)
            else if (choice == 4) a = Action::KeepDevState;
            else if (choice == 5) a = Action::DeleteDevState;
            else a = Action::None;
            break;
        }
        case kJump: {
            const int n = int(s.test_states.size());
            if (n == 0) a = Action::None;
            else if (choice == 0 || choice == 2) s.test_state = (std::clamp(s.test_state, 0, n - 1) + (choice == 0 ? n - 1 : 1)) % n;
            else a = Action::LoadTestState;  // (the name or Load)
            break;
        }
        case kOverlay: s.overlay = choice == 1; break;
        case kSpeed: s.speed = std::clamp(choice, 0, 3); break;
        case kActions:
            a = choice == 0 ? Action::DebugSave : choice == 1 ? Action::DebugLoad : choice == 2 ? Action::ReportBug
                                                                                                 : Action::OpenLog;
            break;
        case kFlagDiff: a = choice == 0 ? Action::FlagSnapshot : Action::FlagCompare; break;
        case kWarp: {
            const int n = int(s.warps.size());
            if (n == 0) a = Action::None;
            else if (choice == 0 || choice == 2) {
                s.warp = (std::clamp(s.warp, 0, n - 1) + (choice == 0 ? n - 1 : 1)) % n;
                s.warp_room = s.warp_entrance = 0;
            } else if (choice == 3) a = s.warp_armed ? Action::WarpCancel : Action::WarpArm;
            else a = Action::None;
            break;
        }
        case kWarpPlace:
            if (choice == 0) s.warp_room = (s.warp_room + 255) % 256;
            if (choice == 2) s.warp_room = (s.warp_room + 1) % 256;
            if (choice == 3) s.warp_entrance = (s.warp_entrance + 255) % 256;
            if (choice == 5) s.warp_entrance = (s.warp_entrance + 1) % 256;
            break;
        default: a = Action::None; break;
    }
    s.action = a;
    return a;
}

const char* hint() { return "Testing only. F10 pause / run, F7 one frame while paused."; }

std::vector<std::string> warp_labels(std::span<const WarpEntry> warps) {
    std::vector<std::string> out;
    out.reserve(warps.size());
    for (const WarpEntry& w : warps) out.push_back(std::to_string(w.scene) + " " + w.label);
    return out;
}

std::vector<TestState> list_test_states(const fs::path& data_dir) {
    std::vector<TestState> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(data_dir / "teststates", ec)) {
        if (!e.is_regular_file(ec) || e.path().extension() != ".state") continue;
        TestState t{e.path(), e.path().stem().string()};
        fs::path txt = e.path();
        txt.replace_extension(".txt");
        if (std::ifstream f(txt); f) {
            std::string line;
            if (std::getline(f, line) && !line.empty()) {
                if (line.back() == '\r') line.pop_back();
                if (!line.empty()) t.label = line;
            }
        }
        out.push_back(std::move(t));
    }
    std::sort(out.begin(), out.end(), [](const TestState& a, const TestState& b) { return a.file < b.file; });
    return out;
}

fs::path find_test_state(const fs::path& arg, const fs::path& data_dir) {
    std::error_code ec;
    fs::path f = arg;
    if (!fs::exists(f, ec)) f = data_dir / "teststates" / arg;
    if (!fs::exists(f, ec) && f.extension() != ".state") f += ".state";
    return fs::exists(f, ec) ? f : fs::path();
}

OverlayLayout overlay_layout(const std::vector<std::string>& lines, float win_w, float win_h, float ui) {
    OverlayLayout o;
    o.size = 10 * ui;
    const float margin = 4 * ui, inset = 4 * ui, step = o.size + 4 * ui;
    // As many characters as the window has room for (at least a few, in a tiny window), and as many lines.
    const size_t columns = size_t(std::max(8.0f, (win_w - 2 * (margin + inset)) / o.size));
    const size_t rows = size_t(std::max(1.0f, (win_h - 2 * (margin + inset)) / step));
    std::vector<std::string> wrapped;
    for (const std::string& line : lines) {
        std::string rest = line;
        while (rest.size() > columns) {
            size_t cut = rest.rfind(' ', columns);
            if (cut == std::string::npos || cut == 0) cut = columns;
            wrapped.push_back(rest.substr(0, cut));
            rest.erase(0, rest[cut] == ' ' ? cut + 1 : cut);
        }
        wrapped.push_back(rest);
    }
    if (wrapped.size() > rows) wrapped.resize(rows);
    size_t longest = 1;
    for (const std::string& l : wrapped) longest = std::max(longest, l.size());
    o.box = {margin, margin, o.size * float(longest) + 2 * inset, step * float(wrapped.size()) + 6 * ui};
    for (size_t i = 0; i < wrapped.size(); i++)
        o.lines.push_back({ntr::Rect{margin + inset, margin + inset + float(i) * step, o.size * float(wrapped[i].size()), o.size},
                           wrapped[i]});
    return o;
}

}  // namespace ntr::dev
