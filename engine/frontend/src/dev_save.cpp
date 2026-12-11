// The developer sandbox's save (dev_save.hpp).
#include "dev_save.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

#ifdef NTR_DEV_SAVE
// The generated source (tools/embed_dev_save.py), built into this program.
extern "C" {
extern const unsigned char ntr_dev_save[];
extern const size_t ntr_dev_save_packed_size;
extern const size_t ntr_dev_save_raw_size;
}
#endif

namespace ntr::dev {

namespace fs = std::filesystem;

bool unpack_save(const uint8_t* packed, size_t packed_size, size_t raw_size, std::vector<uint8_t>& out) {
    out.clear();
    if (raw_size > (64u << 20)) return false;  // (no save chip is that large)
    out.reserve(raw_size);
    size_t at = 0;
    bool ok = true;
    while (ok && at < packed_size) {
        if (packed_size - at < 5) {
            ok = false;
            break;
        }
        const uint8_t tag = packed[at];
        const size_t count = size_t(packed[at + 1]) | size_t(packed[at + 2]) << 8 | size_t(packed[at + 3]) << 16 |
                             size_t(packed[at + 4]) << 24;
        at += 5;
        if (count > raw_size - out.size()) {
            ok = false;
        } else if (tag == 0) {
            if (count > packed_size - at) {
                ok = false;
            } else {
                out.insert(out.end(), packed + at, packed + at + count);
                at += count;
            }
        } else if (tag == 1 || tag == 2) {
            out.insert(out.end(), count, tag == 1 ? uint8_t(0x00) : uint8_t(0xFF));
        } else {
            ok = false;
        }
    }
    if (!ok || out.size() != raw_size) {
        out.clear();
        return false;
    }
    return true;
}

bool has_embedded_save() {
#ifdef NTR_DEV_SAVE
    return true;
#else
    return false;
#endif
}

fs::path base_save_file(const fs::path& data_dir) { return data_dir / "dev" / "base.sav"; }

bool has_sandbox_save(const fs::path& data_dir) {
    if (has_embedded_save()) return true;
    std::error_code ec;
    const auto n = fs::file_size(base_save_file(data_dir), ec);
    return !ec && n >= 512 && (n & (n - 1)) == 0;
}

std::vector<uint8_t> sandbox_save(const fs::path& data_dir) {
    std::vector<uint8_t> image;
#ifdef NTR_DEV_SAVE
    if (unpack_save(ntr_dev_save, ntr_dev_save_packed_size, ntr_dev_save_raw_size, image)) return image;
#endif
    return read_save_image(base_save_file(data_dir));
}

std::vector<uint8_t> read_save_image(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return {};
    std::vector<uint8_t> image(std::istreambuf_iterator<char>(f), {});
    const size_t n = image.size();
    if (n < 512 || (n & (n - 1)) != 0) return {};
    return image;
}

fs::path sandbox_save_dir(const fs::path& data_dir) { return data_dir / "dev" / "saves"; }

std::vector<SandboxSave> list_sandbox_saves(const fs::path& data_dir) {
    std::vector<SandboxSave> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(sandbox_save_dir(data_dir), ec)) {
        if (!e.is_regular_file(ec) || e.path().extension() != ".sav") continue;
        const auto n = e.file_size(ec);
        if (ec || n < 512 || (n & (n - 1)) != 0) continue;
        SandboxSave s{e.path(), e.path().stem().string()};
        fs::path txt = e.path();
        txt.replace_extension(".txt");
        if (std::ifstream t(txt); t) {
            std::string line;
            for (bool first = true; std::getline(t, line); first = false) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (first && !line.empty()) s.label = line;
                if (line.rfind("File 1: ", 0) == 0 && s.file1.empty()) s.file1 = line;
                if (line.rfind("File 2: ", 0) == 0 && s.file2.empty()) s.file2 = line;
            }
        }
        out.push_back(std::move(s));
    }
    std::sort(out.begin(), out.end(), [](const SandboxSave& a, const SandboxSave& b) { return a.file.filename() < b.file.filename(); });
    return out;
}

}  // namespace ntr::dev
