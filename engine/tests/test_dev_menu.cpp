// The shared developer menu (frontend/src/dev_menu.hpp): its rows, their choices, the test state library and the
// debug overlay's layout at window sizes from a phone to 21:9 (no SDL, OpenGL or game needed).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "dev_menu.hpp"

static int failures = 0;
#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                                    \
        }                                                                                  \
    } while (0)

namespace fs = std::filesystem;
using namespace ntr::dev;

namespace {

void rows_shown() {
    State s;
    for (int r = 0; r < kRowCount; r++) CHECK(!row_shown(r, s));  // (not a developer: nothing)
    s.on = true;
    CHECK(row_shown(kSandbox, s) && row_shown(kStates, s) && row_shown(kJump, s) && row_shown(kOverlay, s) && row_shown(kSpeed, s) && row_shown(kActions, s));
    CHECK(!row_shown(kWarp, s) && !row_shown(kWarpPlace, s));  // (a game without warps: no warp rows)
    CHECK(!row_shown(kStateList, s));                           // (no dev states: no list)
    s.dev_state_labels = {"12-10 08:59 quick"};
    CHECK(row_shown(kStateList, s));
    s.warps = {"0 Sea", "11 Mercay Island"};
    CHECK(row_shown(kWarp, s) && row_shown(kWarpPlace, s));
    CHECK(!row_shown(-1, s) && !row_shown(kRowCount, s));
}

void sandbox() {
    State s;
    s.on = true;
    RowView v = row(kSandbox, s);  // (no dev save: nothing to choose)
    CHECK(v.choices.size() == 2 && v.enabled == std::vector<bool>({false, false}) && v.chosen == -1);
    CHECK(v.label.find("no dev save") != std::string::npos);
    CHECK(choose(kSandbox, 0, s) == Action::None && choose(kSandbox, 1, s) == Action::None);
    s.sandbox_save = true;
    v = row(kSandbox, s);
    CHECK(v.enabled == std::vector<bool>({true, false}) && v.choices[0] == "Load 100% dev save");
    CHECK(choose(kSandbox, 0, s) == Action::SandboxOn && s.action == Action::SandboxOn);
    CHECK(choose(kSandbox, 1, s) == Action::None);  // (not on: nothing to leave)
    s.sandbox = true;
    v = row(kSandbox, s);
    CHECK(v.enabled == std::vector<bool>({true, true}) && v.chosen == 0);
    CHECK(v.label.find("DEV SANDBOX SAVE") == 0);
    CHECK(choose(kSandbox, 0, s) == Action::SandboxOn);  // (again: the dev save afresh)
    CHECK(choose(kSandbox, 1, s) == Action::SandboxOff);
    CHECK(choose(kSandbox, 2, s) == Action::None);
}

void story_saves() {
    State s;
    s.on = true;
    CHECK(!row_shown(kSandboxSaves, s));  // (nothing imported: no row)
    CHECK(choose(kSandboxSaves, 3, s) == Action::None);
    s.sandbox_saves = {"01: Mercay Island", "07: Temple of Wind / before boss (Cyclok)", "25: Oshus's House"};
    CHECK(row_shown(kSandboxSaves, s));
    RowView v = row(kSandboxSaves, s);
    CHECK(v.choices.size() == 4 && v.choices[1] == "1 / 3" && v.enabled == std::vector<bool>({true, true, true, true}));
    CHECK(v.label == "Story saves");
    CHECK(!row_shown(kSandboxFile1, s));  // (no file lines given: no lines)
    s.sandbox_save_files = {{"File 1: Mercay Island", "File 2: Mercay Island, before setting sail"},
                            {"File 1: Temple of Wind", "File 2: Temple of Wind, before boss (Cyclok)"},
                            {"File 1: Oshus's House", ""}};
    CHECK(choose(kSandboxSaves, 0, s) == Action::Changed && s.sandbox_pick == 2);  // (< from the first: the last)
    CHECK(choose(kSandboxSaves, 2, s) == Action::Changed && s.sandbox_pick == 0);
    CHECK(choose(kSandboxSaves, 2, s) == Action::Changed && s.sandbox_pick == 1);
    CHECK(row(kSandboxSaves, s).choices[1] == "2 / 3");
    CHECK(row_shown(kSandboxFile1, s) && row_shown(kSandboxFile2, s));
    CHECK(row(kSandboxFile1, s).choices == std::vector<std::string>({"File 1: Temple of Wind"}) && row(kSandboxFile1, s).label.empty());
    CHECK(row(kSandboxFile2, s).choices[0] == "File 2: Temple of Wind, before boss (Cyclok)");
    CHECK(choose(kSandboxFile2, 0, s) == Action::LoadSandboxSave);  // (a file's line loads the save too)
    s.sandbox_pick = 2;
    CHECK(row_shown(kSandboxFile1, s) && !row_shown(kSandboxFile2, s));  // (no second file: no line)
    s.sandbox_pick = 1;
    CHECK(choose(kSandboxSaves, 3, s) == Action::LoadSandboxSave && s.action == Action::LoadSandboxSave);
    CHECK(choose(kSandboxSaves, 1, s) == Action::LoadSandboxSave);  // (the name loads too)
    State only;  // (story saves but no 100% save: the sandbox row says to pick one)
    only.on = true;
    only.sandbox_saves = {"01: Mercay Island"};
    CHECK(row(kSandbox, only).label.find("pick a story save") != std::string::npos);
}

void test_states() {
    State s;
    s.on = true;
    RowView v = row(kJump, s);
    CHECK(v.choices.size() == 4 && v.choices[1] == "No states in teststates/");
    CHECK(v.enabled == std::vector<bool>({false, false, false, false}));
    CHECK(choose(kJump, 3, s) == Action::None);
    s.test_states = {"Aboda", "Tower", "Train"};
    v = row(kJump, s);
    CHECK(v.choices[1] == "Aboda (1/3)");
    CHECK(choose(kJump, 0, s) == Action::Changed && s.test_state == 2);  // (back from the first: the last)
    CHECK(choose(kJump, 2, s) == Action::Changed && s.test_state == 0);
    CHECK(choose(kJump, 2, s) == Action::Changed && s.test_state == 1);
    CHECK(row(kJump, s).choices[1] == "Tower (2/3)");
    CHECK(choose(kJump, 3, s) == Action::LoadTestState && s.action == Action::LoadTestState);
    CHECK(choose(kJump, 1, s) == Action::LoadTestState);  // (the name loads it too)
}

void debug_rows() {
    State s;
    s.on = true;
    CHECK(row(kOverlay, s).chosen == 0);
    CHECK(choose(kOverlay, 1, s) == Action::Changed && s.overlay && row(kOverlay, s).chosen == 1);
    CHECK(choose(kSpeed, 3, s) == Action::Changed && s.speed == 3 && row(kSpeed, s).chosen == 3);
    CHECK(choose(kActions, 0, s) == Action::DebugSave);
    CHECK(choose(kActions, 1, s) == Action::DebugLoad);
    CHECK(choose(kActions, 2, s) == Action::ReportBug);
    CHECK(choose(kActions, 3, s) == Action::OpenLog);
}

void warp_rows() {
    const WarpEntry table[] = {{0, "sea", "Sea"}, {11, "isle_main", "Mercay Island"}, {28, "dngn_flame", "Temple of Fire"}};
    State s;
    s.on = true;
    s.warps = warp_labels(table);
    CHECK(s.warps.size() == 3 && s.warps[1] == "11 Mercay Island");
    RowView v = row(kWarp, s);
    CHECK(v.label == "Warp to (at the next exit)" && v.choices[1] == "0 Sea" && v.choices[3] == "Arm" && v.chosen == -1);
    CHECK(choose(kWarpPlace, 2, s) == Action::Changed && s.warp_room == 1);
    CHECK(choose(kWarpPlace, 0, s) == Action::Changed && choose(kWarpPlace, 0, s) == Action::Changed && s.warp_room == 255);
    CHECK(choose(kWarpPlace, 5, s) == Action::Changed && s.warp_entrance == 1);
    CHECK(choose(kWarp, 2, s) == Action::Changed && s.warp == 1 && s.warp_room == 0 && s.warp_entrance == 0);
    CHECK(choose(kWarp, 0, s) == Action::Changed && choose(kWarp, 0, s) == Action::Changed && s.warp == 2);
    CHECK(choose(kWarp, 1, s) == Action::None);  // (the name: nothing)
    CHECK(choose(kWarp, 3, s) == Action::WarpArm);
    s.warp_armed = true;
    v = row(kWarp, s);
    CHECK(v.label == "Warp to (armed: take any exit)" && v.choices[3] == "Cancel" && v.chosen == 3);
    CHECK(choose(kWarp, 3, s) == Action::WarpCancel);
    CHECK(row(kWarpPlace, s).choices[1] == "Map 0");
}

void library() {
    const fs::path dir = fs::temp_directory_path() / "ntr_test_dev_menu";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "teststates");
    std::ofstream(dir / "teststates" / "b_tower.state") << "x";
    std::ofstream(dir / "teststates" / "a_aboda.state") << "x";
    std::ofstream(dir / "teststates" / "a_aboda.txt") << "Aboda Village\r\nmore\n";
    std::ofstream(dir / "teststates" / "notes.txt") << "not a state";
    const std::vector<TestState> list = list_test_states(dir);
    CHECK(list.size() == 2);
    if (list.size() == 2) {
        CHECK(list[0].label == "Aboda Village" && list[0].file.filename() == "a_aboda.state");
        CHECK(list[1].label == "b_tower");
    }
    CHECK(list_test_states(dir / "none").empty());
    CHECK(find_test_state("b_tower", dir) == dir / "teststates" / "b_tower.state");
    CHECK(find_test_state("b_tower.state", dir) == dir / "teststates" / "b_tower.state");
    CHECK(find_test_state(dir / "teststates" / "a_aboda.state", dir) == dir / "teststates" / "a_aboda.state");
    CHECK(find_test_state("missing", dir).empty());
    fs::remove_all(dir, ec);
}

// Every line inside the window, none past its right or bottom edge; nothing lost but whole lines past the bottom.
void overlay_fits(float w, float h, float ui) {
    const std::vector<std::string> lines = {
        "Compute 4x  wide 21:9  layer bottom",
        "59.8 fps  frame 16.7 ms  game 4.2 ms  speed 1x  PAUSED",
        "course 11 isle_main (Mercay Island)  map 3",
        "warp armed: Temple of the Ocean King Lobby map 0 entrance 0 (take any exit)",
        "BKIP The Legend of Zelda: Spirit Tracks (Europe, Rev 1)  build v0.4.0 (abc1234)",
    };
    const OverlayLayout o = overlay_layout(lines, w, h, ui);
    CHECK(!o.lines.empty());
    CHECK(o.box.x >= 0 && o.box.y >= 0);
    CHECK(o.box.x + o.box.w <= w + 0.5f || o.box.w <= 8 * o.size + 8 * ui + 0.5f);  // (a tiny window: 8 columns)
    CHECK(o.box.y + o.box.h <= h + 0.5f || o.lines.size() == 1);
    size_t chars = 0;
    for (const auto& [at, text] : o.lines) {
        CHECK(at.x >= o.box.x && at.x + at.w <= o.box.x + o.box.w + 0.5f);
        CHECK(at.y >= o.box.y && at.y + at.h <= o.box.y + o.box.h + 0.5f);
        chars += text.size();
    }
    size_t total = 0;
    for (const std::string& l : lines) total += l.size();
    if (o.box.y + o.box.h < h - 40 * ui) CHECK(chars + o.lines.size() >= total);  // (all there, but the spaces cut)
}

void overlay() {
    // 4:3, 16:10, 16:9, 21:9, both screens stacked (tall), a phone (portrait and landscape), a small window, HiDPI.
    const float sizes[][3] = {{1024, 768, 1}, {1280, 800, 1}, {1920, 1080, 1}, {2560, 1080, 1}, {3440, 1440, 2},
                              {512, 768, 1},  {1080, 2400, 3}, {2400, 1080, 3}, {256, 192, 1},  {320, 240, 2}};
    for (const auto& s : sizes) overlay_fits(s[0], s[1], s[2]);
    // Wide enough: the lines as given, one each, at PH's metrics (10 px text, 4 px in from the edge).
    const OverlayLayout o = overlay_layout({"abc", "de"}, 1920, 1080, 1);
    CHECK(o.lines.size() == 2 && o.lines[0].second == "abc" && o.lines[1].second == "de");
    CHECK(o.box.x == 4 && o.box.y == 4 && o.box.w == 10 * 3 + 8 && o.box.h == 14 * 2 + 6);
    CHECK(o.lines[0].first.x == 8 && o.lines[0].first.y == 8 && o.lines[1].first.y == 22);
    // Narrow: wrapped at a space.
    const OverlayLayout n = overlay_layout({"aaaa bbbb cccc"}, 4 * 2 + 4 * 2 + 10 * 10, 600, 1);  // (10 columns)
    CHECK(n.lines.size() == 2 && n.lines[0].second == "aaaa bbbb" && n.lines[1].second == "cccc");
    CHECK(overlay_layout({}, 800, 600, 1).lines.empty());
}

void dev_states() {
    State s;
    s.on = true;
    RowView v = row(kStates, s);  // (none kept: only a save)
    CHECK(v.choices == std::vector<std::string>({"Quick save", "Quick load"}) && v.enabled == std::vector<bool>({true, false}));
    CHECK(v.label.find("none yet") != std::string::npos);
    CHECK(choose(kStates, 1, s) == Action::None);
    CHECK(choose(kStates, 0, s) == Action::DevQuickSave && s.action == Action::DevQuickSave);
    s.dev_states = 3;
    v = row(kStates, s);
    CHECK(v.enabled == std::vector<bool>({true, true}) && v.label.find("3 in dev_states") != std::string::npos);
    CHECK(choose(kStates, 1, s) == Action::DevQuickLoad);
}

// The flag diff row: only for a game that has it; Snapshot and Compare; the count once compared.
void flag_diff_row() {
    State s;
    s.on = true;
    CHECK(!row_shown(kFlagDiff, s));
    s.flag_diff = true;
    CHECK(row_shown(kFlagDiff, s));
    RowView v = row(kFlagDiff, s);
    CHECK(v.choices.size() == 2 && v.enabled[0] && v.enabled[1]);
    CHECK(choose(kFlagDiff, 0, s) == Action::FlagSnapshot && s.action == Action::FlagSnapshot);
    CHECK(choose(kFlagDiff, 1, s) == Action::FlagCompare);
    s.flag_changes = 3;
    CHECK(row(kFlagDiff, s).label.find("3 bits changed") != std::string::npos);
    s.on = false;
    CHECK(!row_shown(kFlagDiff, s));
}

void dev_state_list() {
    State s;
    s.on = true;
    RowView v = row(kStateList, s);  // (none: nothing to choose; the row is not shown then)
    CHECK(v.label.empty() && v.choices.size() == 6 && v.choices[1] == "No dev states");
    CHECK(v.enabled == std::vector<bool>({false, false, false, false, false, false}));
    for (int c = 0; c < 6; c++) CHECK(choose(kStateList, c, s) == Action::None);
    s.dev_state_labels = {"12-10 09:01 quick", "12-10 09:00 kept [sandbox] scene 53/0"};
    v = row(kStateList, s);
    CHECK(v.label.empty() && v.chosen == -1);
    CHECK(v.choices == std::vector<std::string>({"<", "12-10 09:01 quick (1/2)", ">", "Load", "Keep", "Delete"}));
    CHECK(v.enabled == std::vector<bool>({true, true, true, true, true, true}));
    CHECK(choose(kStateList, 0, s) == Action::Changed && s.dev_state == 1);  // (back from the first: the last)
    CHECK(row(kStateList, s).choices[1] == "12-10 09:00 kept [sandbox] scene 53/0 (2/2)");
    CHECK(choose(kStateList, 2, s) == Action::Changed && s.dev_state == 0);
    CHECK(choose(kStateList, 3, s) == Action::LoadDevState && s.action == Action::LoadDevState);
    CHECK(choose(kStateList, 1, s) == Action::LoadDevState);  // (the name loads it too)
    CHECK(choose(kStateList, 4, s) == Action::KeepDevState && s.action == Action::KeepDevState);
    CHECK(choose(kStateList, 5, s) == Action::DeleteDevState);
    CHECK(choose(kStateList, 6, s) == Action::None);
    s.dev_state_labels.pop_back();  // (one left: nothing to cycle through)
    s.dev_state = 1;               // (past the end, as after a delete: the last one)
    v = row(kStateList, s);
    CHECK(v.choices[1] == "12-10 09:01 quick (1/1)" && v.enabled == std::vector<bool>({false, true, false, true, true, true}));
    CHECK(choose(kStateList, 2, s) == Action::Changed && s.dev_state == 0);
}

}  // namespace

int main() {
    rows_shown();
    sandbox();
    story_saves();
    dev_states();
    dev_state_list();
    test_states();
    debug_rows();
    warp_rows();
    flag_diff_row();
    library();
    overlay();
    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::printf("dev menu: all checks passed\n");
    return failures ? 1 : 0;
}
