// Where the game's saves are written (frontend/src/save_sink.hpp): the player's file, or the dev sandbox's. The point
// of these: while the sandbox is on, nothing is written to the player's file (no SDL, OpenGL or game needed).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "save_sink.hpp"

static int failures = 0;
#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                                    \
        }                                                                                  \
    } while (0)

namespace fs = std::filesystem;
using ntr::SaveSink;
using ntr::SaveTarget;

namespace {

std::vector<fs::path> g_written;  // every file the sink asked to have written, in order

bool put(const fs::path& file, const std::vector<uint8_t>& data) {
    g_written.push_back(file);
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    return bool(f);
}

std::vector<uint8_t> get(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

fs::path fresh_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "saves");
    return dir;
}

void real_by_default() {
    const fs::path dir = fresh_dir("ntr_save_sink_real");
    const fs::path real = dir / "saves" / "game.sav", box = dir / "dev" / "sandbox.sav";
    g_written.clear();
    SaveSink sink(real, box, false, put);
    CHECK(sink.target() == SaveTarget::Real && !sink.sandboxed());
    CHECK(sink.path() == real);
    CHECK(sink.write({1, 2, 3}, false));
    CHECK(g_written.size() == 1 && g_written[0] == real);
    CHECK(get(real) == std::vector<uint8_t>({1, 2, 3}));
    CHECK(!fs::exists(box));
    // The first save after a save state was loaded: the file as it was is kept beside it.
    CHECK(sink.write({4, 5}, true));
    CHECK(get(real) == std::vector<uint8_t>({4, 5}));
    CHECK(get(fs::path(real.string() + ".bak-before-state")) == std::vector<uint8_t>({1, 2, 3}));
    CHECK(sink.real_unchanged());  // (the sandbox is off: nothing to compare)
    std::string detail;
    CHECK(sink.exit_sandbox(&detail) && !detail.empty());  // (not on: no effect)
    CHECK(sink.target() == SaveTarget::Real);
}

void sandbox_never_writes_the_real_file() {
    const fs::path dir = fresh_dir("ntr_save_sink_box");
    const fs::path real = dir / "saves" / "game.sav", box = dir / "dev" / "sandbox.sav";
    put(real, {9, 9, 9, 9});
    g_written.clear();
    SaveSink sink(real, box, false, put);
    sink.enter_sandbox();
    CHECK(sink.sandboxed() && sink.path() == box);
    CHECK(sink.write({1}, false));
    CHECK(sink.write({1, 2}, true));  // (keep_previous: not for the sandbox, and not a copy of the player's file)
    sink.enter_sandbox();             // (on already: what the player's file held is not recorded anew)
    CHECK(sink.write({1, 2, 3}, false));
    for (const fs::path& f : g_written) CHECK(f == box);
    CHECK(g_written.size() == 3);
    CHECK(get(box) == std::vector<uint8_t>({1, 2, 3}));
    CHECK(get(real) == std::vector<uint8_t>({9, 9, 9, 9}));
    CHECK(!fs::exists(fs::path(real.string() + ".bak-before-state")));
    CHECK(sink.real_unchanged());
    std::string detail;
    CHECK(sink.exit_sandbox(&detail));
    CHECK(detail.find("as it was") != std::string::npos);
    CHECK(sink.target() == SaveTarget::Real && sink.path() == real);
    // Back on the player's file: a save goes there again.
    CHECK(sink.write({7}, false));
    CHECK(g_written.back() == real && get(real) == std::vector<uint8_t>({7}));
}

void a_change_of_the_real_file_is_noticed() {
    const fs::path dir = fresh_dir("ntr_save_sink_changed");
    const fs::path real = dir / "saves" / "game.sav", box = dir / "dev" / "sandbox.sav";
    put(real, {1, 2, 3, 4});
    SaveSink sink(real, box, false, put);
    sink.enter_sandbox();
    put(real, {1, 2, 3, 5});  // (something else wrote it: same size, other bytes)
    CHECK(!sink.real_unchanged());
    std::string detail;
    CHECK(!sink.exit_sandbox(&detail));
    CHECK(detail.find("CHANGED") != std::string::npos);
    CHECK(sink.target() == SaveTarget::Real);  // (off all the same)

    // No file at all when the sandbox starts (a first run): still none after is "unchanged"; one appearing is not.
    const fs::path none = dir / "saves" / "none.sav";
    SaveSink first(none, box, false, put);
    first.enter_sandbox();
    CHECK(first.real_unchanged());
    put(none, {0});
    CHECK(!first.real_unchanged());
    CHECK(!first.exit_sandbox());
}

void read_only_writes_nothing() {
    const fs::path dir = fresh_dir("ntr_save_sink_ro");
    const fs::path real = dir / "saves" / "game.sav", box = dir / "dev" / "sandbox.sav";
    g_written.clear();
    SaveSink sink(real, box, true, put);
    CHECK(sink.write({1}, true));
    sink.enter_sandbox();
    CHECK(sink.write({2}, false));
    CHECK(g_written.empty() && !fs::exists(real) && !fs::exists(box));
}

}  // namespace

int main() {
    real_by_default();
    sandbox_never_writes_the_real_file();
    a_change_of_the_real_file_is_noticed();
    read_only_writes_nothing();
    if (failures) return std::fprintf(stderr, "%d check(s) failed\n", failures), 1;
    std::puts("save_sink: all checks passed");
    return 0;
}
