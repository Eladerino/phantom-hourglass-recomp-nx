// Where the cartridge's save memory is written (save_sink.hpp).
#include "save_sink.hpp"

#include <cstdio>
#include <fstream>
#include <utility>

namespace ntr {

namespace fs = std::filesystem;

SaveSink::SaveSink(fs::path real, fs::path sandbox, bool read_only, Writer writer)
    : real_(std::move(real)), sandbox_(std::move(sandbox)), read_only_(read_only), writer_(std::move(writer)) {}

bool SaveSink::write(const std::vector<uint8_t>& data, bool keep_previous) {
    if (read_only_) return true;
    if (sandboxed()) {
        // (The player's file is not touched here, not even to keep a copy of it.)
        std::error_code ec;
        fs::create_directories(sandbox_.parent_path(), ec);
        return writer_(sandbox_, data);
    }
    if (keep_previous) {
        std::error_code ec;
        fs::copy_file(real_, fs::path(real_.string() + ".bak-before-state"), fs::copy_options::overwrite_existing, ec);
    }
    return writer_(real_, data);
}

void SaveSink::enter_sandbox() {
    if (sandboxed()) return;
    real_at_enter_ = print_of(real_);
    target_ = SaveTarget::Sandbox;
}

bool SaveSink::exit_sandbox(std::string* detail) {
    if (!sandboxed()) {
        if (detail) *detail = "the sandbox was not on";
        return true;
    }
    const Print now = print_of(real_);
    const bool same = now == real_at_enter_;
    if (detail)
        *detail = same ? "the save file is as it was (" + describe(now) + ")"
                       : "the save file CHANGED during the sandbox: was " + describe(real_at_enter_) + ", now " + describe(now);
    target_ = SaveTarget::Real;
    return same;
}

bool SaveSink::real_unchanged() const { return !sandboxed() || print_of(real_) == real_at_enter_; }

SaveSink::Print SaveSink::print_of(const fs::path& file) {
    Print p;
    std::ifstream f(file, std::ios::binary);
    if (!f) return p;
    p.exists = true;
    uint64_t h = 1469598103934665603ull;  // FNV-1a, 64 bits: a tripwire for changes, not a signature
    char buf[65536];
    for (;;) {
        f.read(buf, sizeof buf);
        const std::streamsize n = f.gcount();
        if (n <= 0) break;
        for (std::streamsize i = 0; i < n; i++) {
            h ^= uint8_t(buf[i]);
            h *= 1099511628211ull;
        }
        p.size += uint64_t(n);
    }
    p.hash = h;
    return p;
}

std::string SaveSink::describe(const Print& p) {
    if (!p.exists) return "no file";
    char text[64];
    std::snprintf(text, sizeof text, "%llu bytes, %016llx", static_cast<unsigned long long>(p.size),
                  static_cast<unsigned long long>(p.hash));
    return text;
}

}  // namespace ntr
