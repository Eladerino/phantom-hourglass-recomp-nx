// A save pack for the dev sandbox's story save library (dev_save.hpp: <data>/dev/saves/): a .zip with, for each game,
// a readme (its first line names the game: "PHANTOM HOURGLASS ..." or "SPIRIT TRACKS ...") and beside it one folder per
// save ("Saves07/<any name>.sav"). The readme lists what each save holds: "7-1: <place>" and "7-2: <place>" for the
// game's two files in Saves07, each followed by indented lines ("New: Bombs (10)"). The launcher's Settings > Advanced
// > "Dev saves" imports one; the games only read what it wrote. No SDL, OpenGL or game needed (tests/test_save_pack.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ntr::dev {

// Raw deflate (RFC 1951) into `out`; false if the data is not valid deflate or would come to more than `limit` bytes.
bool inflate(const uint8_t* data, size_t size, std::vector<uint8_t>& out, size_t limit);

struct ZipEntry {
    std::string name;  // the path in the zip, '/' between folders
    std::vector<uint8_t> data;
};
// The files of a zip whose names end in one of `extensions` (".sav", ".txt"; any case). Stored and deflated entries
// only (no zip64, no encryption). False, with `error` set, if the zip cannot be read.
bool read_zip(const std::vector<uint8_t>& zip, const std::vector<std::string>& extensions, std::vector<ZipEntry>& out,
              std::string& error);

// One numbered point of a readme ("7-1: Temple of Wind"), with its indented lines after it.
struct PackPoint {
    int save = 0;  // 7
    int file = 0;  // 1 or 2
    std::string place;
    std::vector<std::string> details;  // "New: Bombs (10)", "Note: ..." (tabs made spaces)
};
// The game a readme is for ("ph", "st"; "" if its first lines name neither) and its points.
std::string readme_game(const std::string& text);
std::vector<PackPoint> parse_readme(const std::string& text);

// What a save in the library is called (the first line of its .txt): "07: Temple of Wind / ..., before boss (Cyclok)".
std::string pack_label(int save, const std::vector<PackPoint>& points);

struct ImportResult {
    int ph = 0, st = 0;  // saves written for each game
    std::string error;   // set when nothing could be imported
};
// Writes each game's saves to <games_dir>/<ph|st>/dev/saves/NN.sav with NN.txt beside it (the label, then each file's
// place and details). A save already there with the same number is replaced; others are kept.
ImportResult import_save_pack(const std::vector<ZipEntry>& files, const std::filesystem::path& games_dir);
// The same from a .zip on disk.
ImportResult import_save_pack_zip(const std::filesystem::path& zip, const std::filesystem::path& games_dir);

}  // namespace ntr::dev
