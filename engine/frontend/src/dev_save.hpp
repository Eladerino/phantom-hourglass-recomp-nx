// The developer sandbox's save (the developer menu's "Load 100% Dev Save"): a save image the game starts on while the
// sandbox is on (save_sink.hpp). It comes from the build, when the build was given one (NTR_DEV_SAVE: a developer's
// own save file packed by tools/embed_dev_save.py; never in a release), else from <data>/dev/base.sav, a save file the
// developer put there. No SDL, OpenGL or game needed (tests/test_dev_save.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace ntr::dev {

// Unpacks a save image packed by tools/embed_dev_save.py: records of a tag byte (0 literal, 1 run of 0x00, 2 run of
// 0xFF), a little-endian u32 count, and for a literal that many bytes. False (and `out` empty) if the data is cut
// short, has an unknown record, or does not come to `raw_size` bytes.
bool unpack_save(const uint8_t* packed, size_t packed_size, size_t raw_size, std::vector<uint8_t>& out);

// Whether this build has a save in it.
bool has_embedded_save();
// <data>/dev/base.sav: the save file used when the build has none.
std::filesystem::path base_save_file(const std::filesystem::path& data_dir);
// Whether sandbox_save() would give one (looks at the file's size only: for the menu, every frame).
bool has_sandbox_save(const std::filesystem::path& data_dir);
// The sandbox's save image: the build's, else base_save_file()'s contents; empty if there is neither (or the file is
// not a save chip's image: a power of two bytes, at least 512).
std::vector<uint8_t> sandbox_save(const std::filesystem::path& data_dir);

}  // namespace ntr::dev
