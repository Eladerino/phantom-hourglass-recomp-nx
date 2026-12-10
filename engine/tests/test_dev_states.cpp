// Developer save states (frontend/src/dev_states.hpp): their file names, the description beside each, the list newest
// first and the quick saves kept (no SDL, OpenGL or game needed).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "dev_states.hpp"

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

constexpr std::time_t kNoon = 1767268800;  // 2026-01-01 12:00:00 UTC (the same day in every time zone's morning or evening)

fs::path fresh_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    return dir;
}

// A state as the frontends write one: the id from new_dev_state, a .state, its .json and a .png.
fs::path make(const fs::path& dir, std::time_t when, const char* name, bool sandbox = false) {
    DevStateInfo info;
    info.name = name;
    info.game = "ph";
    info.sandbox = sandbox;
    info.scene = 11, info.room = 3;
    const fs::path file = new_dev_state(dir, when, info);
    CHECK(!file.empty());
    std::ofstream(file, std::ios::binary) << "NTRS";
    std::ofstream(fs::path(file).replace_extension(".png"), std::ios::binary) << "png";
    CHECK(write_dev_state_info(file, info));
    return file;
}

void slugs() {
    CHECK(state_slug("quick") == "quick");
    CHECK(state_slug("Temple B3: key door!") == "temple-b3-key-door");
    CHECK(state_slug("  ../..\\evil  ") == "evil");
    CHECK(state_slug("") == "state" && state_slug("***") == "state");
    CHECK(state_slug(std::string(100, 'a')).size() == 40);
}

void ids_and_info() {
    const fs::path dir = fresh_dir("ntr_test_dev_states_ids");
    DevStateInfo info;
    info.game = "st";
    info.sandbox = true;
    info.scene = 5;
    const fs::path file = new_dev_state(dir, kNoon, info);  // (no name: a quick save)
    CHECK(fs::is_directory(dir));
    CHECK(info.name == "quick" && info.id.size() == 21 && info.id.substr(15) == "-quick" && info.id[8] == '-');
    CHECK(info.id.rfind("202", 0) == 0 && info.created.size() == 19);
    CHECK(file == dir / (info.id + ".state") && !fs::exists(file));  // (the path only: nothing is written yet)
    std::ofstream(file, std::ios::binary) << "NTRS";
    DevStateInfo second;
    const fs::path file2 = new_dev_state(dir, kNoon, second);  // (the same second)
    CHECK(second.id == info.id + "-2" && file2 != file);

    info.name = "a \"quoted\" \\ name";
    CHECK(write_dev_state_info(file, info));
    DevStateInfo back;
    CHECK(read_dev_state_info(file, back));
    CHECK(back.id == info.id && back.name == info.name && back.created == info.created && back.game == "st");
    CHECK(back.sandbox && back.scene == 5 && back.room == -1);
    CHECK(!read_dev_state_info(dir / "none.state", back));
    std::ofstream(dir / "bad.json") << "not json";
    CHECK(!read_dev_state_info(dir / "bad.state", back));
    fs::remove_all(dir);
}

void listing_and_pruning() {
    const fs::path dir = fresh_dir("ntr_test_dev_states_list");
    CHECK(list_dev_states(dir).empty());  // (no folder yet)
    CHECK(prune_quick_states(dir) == 0);
    std::vector<fs::path> quick;
    for (int i = 0; i < 7; i++) quick.push_back(make(dir, kNoon + i * 60, "quick"));
    const fs::path named = make(dir, kNoon - 3600, "Before the boss", true);  // (older than every quick save)
    std::ofstream(dir / "loose.state", std::ios::binary) << "NTRS";           // (no .json: still listed)
    std::ofstream(dir / "notes.txt") << "not a state";

    std::vector<DevState> all = list_dev_states(dir);
    CHECK(all.size() == 9);
    CHECK(all.front().info.id == "loose" && all.front().info.name == "loose");  // ("l" sorts after the digits)
    CHECK(all[1].file == quick[6] && all[7].file == quick[0] && all[8].file == named);
    CHECK(all[8].info.name == "Before the boss" && all[8].info.sandbox && all[8].info.scene == 11 && all[8].info.room == 3);
    CHECK(!all[1].info.sandbox && all[1].info.game == "ph");

    CHECK(prune_quick_states(dir) == 2);  // (7 quick saves: the newest 5 stay)
    all = list_dev_states(dir);
    CHECK(all.size() == 7);
    CHECK(!fs::exists(quick[0]) && !fs::exists(quick[1]) && fs::exists(quick[2]) && fs::exists(quick[6]));
    CHECK(!fs::exists(fs::path(quick[0]).replace_extension(".json")) && !fs::exists(fs::path(quick[0]).replace_extension(".png")));
    CHECK(fs::exists(named) && fs::exists(dir / "loose.state") && fs::exists(dir / "notes.txt"));  // (only quick saves go)
    CHECK(prune_quick_states(dir) == 0);
    CHECK(prune_quick_states(dir, 1) == 4 && fs::exists(quick[6]) && !fs::exists(quick[5]));
    fs::remove_all(dir);
}

}  // namespace

int main() {
    CHECK(dev_states_dir("data") == fs::path("data") / "dev_states");
    slugs();
    ids_and_info();
    listing_and_pruning();
    if (failures) return std::fprintf(stderr, "%d check(s) failed\n", failures), 1;
    std::puts("dev_states: all checks passed");
    return 0;
}
