// The developer sandbox's save (frontend/src/dev_save.hpp): unpacking what tools/embed_dev_save.py packs, and the
// save file in the data folder that stands in when the build has none (no SDL, OpenGL or game needed).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#include "dev_save.hpp"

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

void record(std::vector<uint8_t>& p, uint8_t tag, uint32_t count) {
    p.push_back(tag);
    for (int i = 0; i < 4; i++) p.push_back(uint8_t(count >> (8 * i)));
}

void unpacking() {
    // 4 literal bytes, 300 of 0x00, 2 literal, 718 of 0xFF: 1024 bytes.
    std::vector<uint8_t> p;
    record(p, 0, 4);
    p.insert(p.end(), {1, 2, 3, 4});
    record(p, 1, 300);
    record(p, 0, 2);
    p.insert(p.end(), {9, 8});
    record(p, 2, 718);
    std::vector<uint8_t> out;
    CHECK(unpack_save(p.data(), p.size(), 1024, out));
    CHECK(out.size() == 1024);
    CHECK(out[0] == 1 && out[3] == 4 && out[4] == 0 && out[303] == 0 && out[304] == 9 && out[305] == 8);
    CHECK(out[306] == 0xFF && out[1023] == 0xFF);

    CHECK(!unpack_save(p.data(), p.size(), 1023, out) && out.empty());       // (more than the size given)
    CHECK(!unpack_save(p.data(), p.size(), 2048, out) && out.empty());       // (less than it)
    CHECK(!unpack_save(p.data(), p.size() - 2, 1024, out) && out.empty());   // (cut short in a record's header)
    CHECK(!unpack_save(p.data(), 7, 1024, out) && out.empty());              // (cut short in a literal)
    std::vector<uint8_t> bad;
    record(bad, 7, 1024);
    CHECK(!unpack_save(bad.data(), bad.size(), 1024, out) && out.empty());   // (an unknown record)
    std::vector<uint8_t> huge;
    record(huge, 1, 0xFFFFFFFFu);
    CHECK(!unpack_save(huge.data(), huge.size(), 1024, out) && out.empty()); // (a count past the size: no allocation)
    CHECK(unpack_save(nullptr, 0, 0, out) && out.empty());
}

void base_file() {
    const fs::path dir = fs::temp_directory_path() / "ntr_dev_save_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "dev");
    CHECK(base_save_file(dir) == dir / "dev" / "base.sav");
    if (has_embedded_save()) return;  // (a developer build: the build's save comes first)
    CHECK(sandbox_save(dir).empty());  // (no file)
    CHECK(!has_sandbox_save(dir));
    {
        std::ofstream f(base_save_file(dir), std::ios::binary);
        const std::vector<char> bytes(1000, 'x');  // (not a save chip's size)
        f.write(bytes.data(), std::streamsize(bytes.size()));
    }
    CHECK(sandbox_save(dir).empty());
    {
        std::ofstream f(base_save_file(dir), std::ios::binary | std::ios::trunc);
        const std::vector<char> bytes(8192, 'y');
        f.write(bytes.data(), std::streamsize(bytes.size()));
    }
    const std::vector<uint8_t> image = sandbox_save(dir);
    CHECK(image.size() == 8192 && image[0] == 'y' && image[8191] == 'y');
    CHECK(has_sandbox_save(dir));
}

}  // namespace

int main() {
    unpacking();
    base_file();
    if (failures) return std::fprintf(stderr, "%d check(s) failed\n", failures), 1;
    std::puts("dev_save: all checks passed");
    return 0;
}
