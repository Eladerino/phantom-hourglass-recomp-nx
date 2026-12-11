// The dev sandbox's save pack (frontend/src/save_pack.hpp): inflate, the zip reader, the readme and the import.
#include "save_pack.hpp"
#include "dev_save.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
            std::exit(1);                                                     \
        }                                                                     \
    } while (0)

using namespace ntr::dev;
namespace fs = std::filesystem;

namespace {

// (python: zlib.compressobj(level, DEFLATED, -15) of the text each test names)
const std::vector<uint8_t> kFixed = {0x0b, 0x49, 0xcd, 0x2d, 0xc8, 0x49, 0x55, 0xc8, 0x4f, 0x53, 0x08, 0xcf, 0xcc, 0x4b, 0x01, 0x00};
const std::vector<uint8_t> kStored = {0x01, 0x0e, 0x00, 0xf1, 0xff, 0x54, 0x65, 0x6d, 0x70, 0x6c, 0x65, 0x20, 0x6f, 0x66, 0x20, 0x57, 0x69, 0x6e, 0x64};
const std::vector<uint8_t> kDynamic = {0x8d, 0xd5, 0x4b, 0x6a, 0x03, 0x31, 0x10, 0x04, 0xd0, 0xfd, 0x9c, 0x62, 0x2e, 0x60, 0x50, 0xb7, 0xfe, 0x59, 0x66, 0x95, 0x65, 0x20, 0x27, 0xb0, 0xc3, 0x10, 0x1b, 0x3c, 0x1e, 0x70, 0x9c, 0xe4, 0xfa, 0x31, 0x44, 0x02, 0xc5, 0x25, 0x0a, 0xed, 0x9b, 0xe2, 0x81, 0xba, 0xd4, 0xb2, 0x93, 0xa7, 0xf9, 0xf5, 0xbc, 0x7f, 0x5f, 0xe6, 0xcb, 0xd7, 0x7a, 0x58, 0xae, 0xb3, 0x99, 0x7f, 0x4e, 0xb7, 0xe3, 0x7c, 0xba, 0x2d, 0xeb, 0xfc, 0xbc, 0xad, 0x87, 0xcf, 0x49, 0x76, 0xfa, 0x30, 0x13, 0xff, 0xcd, 0x6c, 0xeb, 0x72, 0xdd, 0x5f, 0x3e, 0x26, 0x85, 0x2c, 0x69, 0xe6, 0xde, 0x8e, 0xdb, 0xf7, 0x72, 0xbe, 0x0f, 0x3d, 0x86, 0xa5, 0x66, 0xe8, 0x65, 0xbf, 0xde, 0xc3, 0x26, 0x0b, 0x49, 0x0a, 0x2a, 0x0b, 0x41, 0xb9, 0xab, 0x72, 0x90, 0x65, 0x51, 0xe5, 0x20, 0x4c, 0x0c, 0xb2, 0x3c, 0x44, 0x39, 0x60, 0x79, 0x4c, 0x92, 0xae, 0x2b, 0x40, 0x98, 0x47, 0x57, 0xc0, 0x34, 0x45, 0x57, 0x84, 0xa8, 0x00, 0xae, 0x08, 0x49, 0xa6, 0xcb, 0x4a, 0x90, 0x15, 0x91, 0x95, 0x90, 0x85, 0xaa, 0x0c, 0x49, 0x09, 0x54, 0x19, 0x82, 0xb4, 0xab, 0x12, 0x03, 0x61, 0x19, 0x59, 0xf7, 0x29, 0x25, 0x6f, 0x5d, 0x5c, 0x22, 0xb8, 0xa7, 0x9d, 0xa5, 0xc7, 0xad, 0x77, 0x7d, 0x5a, 0x67, 0xed, 0x3b, 0x7b, 0x2f, 0xb8, 0xf8, 0xbe, 0x63, 0xc3, 0xcd, 0x17, 0x5c, 0x7d, 0xc1, 0xdd, 0x0f, 0x7d, 0x9b, 0xa3, 0xf5, 0xae, 0x34, 0x47, 0x0b, 0x5e, 0x69, 0x9e, 0xd6, 0xbb, 0xc8, 0x3c, 0xad, 0x77, 0x23, 0x0b, 0xb4, 0xe2, 0x55, 0x16, 0x68, 0xc9, 0xab, 0x2c, 0xd2, 0x8a, 0x17, 0x59, 0xe4, 0x15, 0x6f, 0x68, 0x89, 0xd6, 0xbc, 0xd2, 0x12, 0x2f, 0x7a, 0xb5, 0x65, 0x5a, 0xf3, 0x62, 0xcb, 0xbc, 0xe6, 0xcd, 0x17, 0x6b, 0x68, 0xd5, 0xeb, 0x1f, 0x6b, 0x68, 0xd9, 0x0b, 0x4d, 0x85, 0x56, 0xfd, 0x8f, 0xa6, 0x42, 0xab, 0xde, 0xc8, 0x94, 0xd6, 0xbd, 0xca, 0x94, 0x16, 0xbe, 0xca, 0x2c, 0x6d, 0x7b, 0x91, 0x59, 0x5a, 0xf6, 0x46, 0xe6, 0x78, 0xdf, 0x2b, 0xcd, 0xd1, 0xc2, 0x57, 0x9a, 0xe7, 0x6d, 0x2f, 0x36, 0x4f, 0xcb, 0xde, 0xd8, 0x02, 0xef, 0x7b, 0xb5, 0x05, 0x5a, 0xf8, 0x6a, 0x8b, 0x03, 0xc7, 0x5c, 0xe3, 0xe8, 0x35, 0x4f, 0x43, 0xe7, 0x3c, 0x8d, 0xdc, 0x73, 0xcd, 0x03, 0x07, 0x5d, 0xf3, 0xe0, 0x45, 0xb7, 0x66, 0xe4, 0xa4, 0x5b, 0x33, 0x74, 0xd3, 0x7f, 0x01};

std::string dynamic_text() {
    static const char* items[] = {"Bombs", "Boomerang", "Shovel", "Hammer"};
    std::string t;
    char line[96];
    for (int i = 0; i < 60; i++) {
        std::snprintf(line, sizeof line, "%d-%d: Place number %d with item %s\n", i / 2 + 1, i % 2 + 1, i * 7 % 13, items[i % 4]);
        t += line;
    }
    return t;
}

void put16(std::vector<uint8_t>& v, uint32_t x) { v.push_back(uint8_t(x)), v.push_back(uint8_t(x >> 8)); }
void put32(std::vector<uint8_t>& v, uint32_t x) { put16(v, x & 0xFFFF), put16(v, x >> 16); }

// A zip of the given entries (method 0 stored, 8 deflated: data is then raw deflate of usize bytes).
struct In {
    std::string name;
    int method;
    std::vector<uint8_t> data;
    uint32_t usize;
};
std::vector<uint8_t> make_zip(const std::vector<In>& files) {
    std::vector<uint8_t> z, dir;
    for (const In& f : files) {
        const uint32_t local = uint32_t(z.size());
        put32(z, 0x04034b50), put16(z, 20), put16(z, 0), put16(z, uint32_t(f.method)), put32(z, 0), put32(z, 0);
        put32(z, uint32_t(f.data.size())), put32(z, f.usize), put16(z, uint32_t(f.name.size())), put16(z, 0);
        z.insert(z.end(), f.name.begin(), f.name.end());
        z.insert(z.end(), f.data.begin(), f.data.end());
        put32(dir, 0x02014b50), put16(dir, 20), put16(dir, 20), put16(dir, 0), put16(dir, uint32_t(f.method));
        put32(dir, 0), put32(dir, 0), put32(dir, uint32_t(f.data.size())), put32(dir, f.usize);
        put16(dir, uint32_t(f.name.size())), put16(dir, 0), put16(dir, 0), put16(dir, 0), put16(dir, 0), put32(dir, 0);
        put32(dir, local);
        dir.insert(dir.end(), f.name.begin(), f.name.end());
    }
    const uint32_t at = uint32_t(z.size());
    z.insert(z.end(), dir.begin(), dir.end());
    put32(z, 0x06054b50), put16(z, 0), put16(z, 0), put16(z, uint32_t(files.size())), put16(z, uint32_t(files.size()));
    put32(z, uint32_t(dir.size())), put32(z, at), put16(z, 0);
    return z;
}

std::vector<uint8_t> bytes(const std::string& s) { return {s.begin(), s.end()}; }

void inflate_blocks() {
    std::vector<uint8_t> out;
    CHECK(inflate(kFixed.data(), kFixed.size(), out, 1 << 20) && std::string(out.begin(), out.end()) == "Temple of Wind");
    CHECK(inflate(kStored.data(), kStored.size(), out, 1 << 20) && std::string(out.begin(), out.end()) == "Temple of Wind");
    CHECK(inflate(kDynamic.data(), kDynamic.size(), out, 1 << 20) && std::string(out.begin(), out.end()) == dynamic_text());
    CHECK(!inflate(kDynamic.data(), kDynamic.size(), out, 100));            // (over the limit)
    CHECK(!inflate(kDynamic.data(), kDynamic.size() / 2, out, 1 << 20));    // (cut short)
    const uint8_t bad[] = {0x07};                                           // (block type 3)
    CHECK(!inflate(bad, 1, out, 1 << 20));
}

void zip_reader() {
    const std::vector<uint8_t> zip = make_zip({{"Pack/readme.txt", 0, bytes("hello"), 5},
                                               {"Pack/Saves01/A.sav", 8, kFixed, 14},
                                               {"Pack/cover.png", 0, bytes("png"), 3},
                                               {"Pack/Saves02/", 0, {}, 0}});
    std::vector<ZipEntry> files;
    std::string err;
    CHECK(read_zip(zip, {".sav", ".TXT"}, files, err));
    CHECK(files.size() == 2 && files[0].name == "Pack/readme.txt" && files[1].name == "Pack/Saves01/A.sav");
    CHECK(std::string(files[1].data.begin(), files[1].data.end()) == "Temple of Wind");
    CHECK(!read_zip(bytes("not a zip at all, just some text that is long enough"), {".sav"}, files, err) && !err.empty());
    std::vector<uint8_t> cut = zip;
    cut.resize(cut.size() - 30);
    CHECK(!read_zip(cut, {".sav"}, files, err));
}

const char* kReadme =
    "PHANTOM HOURGLASS Saves by someone\r\n"
    "------\r\n\r\n"
    "1-1: Mercay Island, before first entering Temple of the Ocean King\r\n"
    "\tNew:\tOshus's Sword\r\n\r\n"
    "1-2: Mercay Island, before setting sail with Linebeck\r\n"
    "\tNew:\tSouthwest Sea Chart\r\n"
    "\t\tWooden Shield\r\n\r\n"
    "7-1: Temple of Wind\r\n"
    "\tNew:\tBombs (10)\r\n\r\n"
    "7-2: Temple of Wind, before boss (Cyclok)\r\n"
    "\tNote:\tGo west\r\n";

void readme() {
    CHECK(readme_game(kReadme) == "ph");
    CHECK(readme_game("SPIRIT TRACKS Saves by someone\n") == "st");
    CHECK(readme_game("a list of things\n").empty());
    const std::vector<PackPoint> p = parse_readme(kReadme);
    CHECK(p.size() == 4);
    CHECK(p[0].save == 1 && p[0].file == 1 && p[0].place == "Mercay Island, before first entering Temple of the Ocean King");
    CHECK(p[0].details == std::vector<std::string>({"New: Oshus's Sword"}));
    CHECK(p[1].details == std::vector<std::string>({"New: Southwest Sea Chart", "New: Wooden Shield"}));
    CHECK(p[3].save == 7 && p[3].file == 2 && p[3].details == std::vector<std::string>({"Note: Go west"}));
    CHECK(pack_label(7, p) == "07: Temple of Wind / before boss (Cyclok)");
    CHECK(pack_label(1, p) ==
          "01: Mercay Island, before first entering Temple of the Ocean King / Mercay Island, before setting sail with Linebeck");
    CHECK(pack_label(3, p) == "03");
}

void import() {
    const fs::path dir = fs::temp_directory_path() / "ntr_test_save_pack";
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::vector<uint8_t> save(512, 0xFF);
    save[0] = 0x42;
    std::vector<ZipEntry> files = {{"Zelda/PH/PH Saves.txt", bytes(kReadme)},
                                   {"Zelda/PH/Saves07/ZELDA_DS PH.sav", save},
                                   {"Zelda/PH/Saves01/ZELDA_DS PH.sav", save},
                                   {"Zelda/PH/Saves02/odd.sav", std::vector<uint8_t>(300, 0)},   // (not a save chip's size)
                                   {"Zelda/PH/Saves03/deeper/x.sav", save},                      // (not a SavesNN folder's)
                                   {"Zelda/ST/ST Saves.txt", bytes("SPIRIT TRACKS Saves\n1-1: Castle Town\n")},
                                   {"Zelda/ST/Saves01/SPIRITTRACKS.sav", save}};
    ImportResult r = import_save_pack(files, dir);
    CHECK(r.error.empty() && r.ph == 2 && r.st == 1);
    CHECK(fs::file_size(dir / "ph" / "dev" / "saves" / "07.sav") == 512 && fs::exists(dir / "st" / "dev" / "saves" / "01.sav"));
    std::ifstream t(dir / "ph" / "dev" / "saves" / "07.txt");
    std::string first;
    std::getline(t, first);
    CHECK(first == "07: Temple of Wind / before boss (Cyclok)");
    const std::vector<SandboxSave> lib = list_sandbox_saves(dir / "ph");
    CHECK(lib.size() == 2 && lib[0].file.filename() == "01.sav" && lib[1].label == "07: Temple of Wind / before boss (Cyclok)");
    CHECK(read_save_image(lib[1].file) == save);
    CHECK(lib[1].file1 == "File 1: Temple of Wind" && lib[1].file2 == "File 2: Temple of Wind, before boss (Cyclok)");
    r = import_save_pack({{"x/notes.txt", bytes("nothing here\n")}}, dir);
    CHECK(r.ph + r.st == 0 && !r.error.empty());
    fs::remove_all(dir, ec);
}

}  // namespace

int main() {
    inflate_blocks();
    zip_reader();
    readme();
    import();
    std::printf("save pack: all checks passed\n");
    return 0;
}
