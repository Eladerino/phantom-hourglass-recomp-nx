// The menu's pictures, read from the player's own ROM as the game starts (menu.hpp's MenuArt): the game's emblem in
// the header and the row pointer. Nothing of the game's art is in this repository: only where each picture is in the
// ROM (a file, a cell of its sprite layout, which of the cell's pieces), below in rom_art.cpp. A ROM without them (an
// unknown release, a damaged file) gives none, and the menu draws its own.
//
// The pieces (the DS's file system, NARC archives, LZ compression, palettes, tiles and cells) are here for the tests.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "menu_model.hpp"

namespace ntr {

struct RomPicture {
    int w = 0, h = 0;
    std::vector<uint32_t> argb;  // 0xAARRGGBB rows (0: clear)
    bool empty() const { return w <= 0 || h <= 0; }
};

struct MenuPictures {
    std::array<RomPicture, kArtSlots> slot;  // (MenuArtSlot)
    std::array<std::string, 2> section{};    // the section heads kArtSection0 / 1 go beside
};

// The menu's pictures for `game` from its ROM (the whole .nds file).
MenuPictures menu_pictures(std::span<const uint8_t> rom, MenuGame game);

// The phone: the game keeps its pictures here as it starts, and the phone's menu (GameMenu.java) asks for them through
// android_bridge.cpp (nativeMenuPicture). Empty until then.
void publish_menu_pictures(const MenuPictures& pictures);
RomPicture published_menu_picture(int slot);

namespace rom_art {

// A file of the ROM's file system by its path ("Screen/Layout/FactoryS.bin"); empty if there is none.
std::span<const uint8_t> nds_file(std::span<const uint8_t> rom, const std::string& path);
// LZ10 / LZ11 data unpacked (anything else: as it is).
std::vector<uint8_t> unpack(std::span<const uint8_t> data);
// A NARC archive's files, by name (lower case); none if it is not one.
struct NarcFile {
    std::string name;
    std::vector<uint8_t> data;
};
std::vector<NarcFile> narc(std::span<const uint8_t> data);
// Cell `cell` of the sprite layout `stem` (stem.ncer, its tiles stem.ncgr, its colours stem.nclr or the archive's first
// palette), drawn: only the pieces (OAM entries) whose bits are set in `pieces` (0: all), cropped to what is drawn.
RomPicture cell(const std::vector<NarcFile>& files, const std::string& stem, int cell, uint32_t pieces = 0);
// Half the size, each pixel the average of four (a pixel shown where two or more of the four are).
RomPicture half_size(const RomPicture& p);
// A one pixel outline of `argb` around what is drawn (a pixel wider each side).
RomPicture outlined(const RomPicture& p, uint32_t argb);

}  // namespace rom_art
}  // namespace ntr
