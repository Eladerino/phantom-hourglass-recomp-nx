// Where the cartridge's save memory is written when the game saves: the player's file, or (developer only) the dev
// sandbox's own file. Every write of a save goes through SaveSink::write, so the one switch here decides which file
// it is: while the sandbox is on, the player's file is never opened for writing.
//
// The sandbox (the developer menu's "Load 100% Dev Save"): the game runs on a save that is not the player's. Entering
// it records what the player's file holds; leaving it checks the file still holds that. A process always starts on the
// player's file. No SDL, OpenGL or game needed (tests/test_save_sink.cpp).
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ntr {

enum class SaveTarget { Real, Sandbox };

class SaveSink {
public:
    // Writes `data` to `file` (the frontend's write_file_atomic); false if it could not.
    using Writer = std::function<bool(const std::filesystem::path& file, const std::vector<uint8_t>& data)>;

    // `real`: the player's save file. `sandbox`: the dev sandbox's (<data>/dev/sandbox.sav). `read_only`: nothing is
    // ever written (--read-only-save, tests).
    SaveSink(std::filesystem::path real, std::filesystem::path sandbox, bool read_only, Writer writer);

    SaveTarget target() const { return target_; }
    bool sandboxed() const { return target_ == SaveTarget::Sandbox; }
    // The file a write goes to now.
    const std::filesystem::path& path() const { return sandboxed() ? sandbox_ : real_; }
    const std::filesystem::path& real_path() const { return real_; }
    const std::filesystem::path& sandbox_path() const { return sandbox_; }

    // The game saved: `data` goes to the current target's file. `keep_previous` (the first save since a save state was
    // loaded): the file as it was is copied beside it first (.bak-before-state); only for the player's file. False if
    // the file could not be written.
    bool write(const std::vector<uint8_t>& data, bool keep_previous);

    // Turns the sandbox on: records what the player's file holds now. The caller writes any pending save of the
    // player's first (write()), then restarts the game on the sandbox's save memory. No effect if it is on already.
    void enter_sandbox();
    // Turns the sandbox off. True if the player's file holds what it held at enter_sandbox(); `detail` says what was
    // compared (for the log) either way. True, with nothing compared, if the sandbox was not on.
    bool exit_sandbox(std::string* detail = nullptr);
    // While the sandbox is on: the player's file still holds what it held at enter_sandbox(). True when it is off.
    bool real_unchanged() const;

private:
    // What a file holds, enough to tell a change: whether it exists, its size and a hash of its bytes.
    struct Print {
        bool exists = false;
        uint64_t size = 0;
        uint64_t hash = 0;
        bool operator==(const Print& o) const { return exists == o.exists && size == o.size && hash == o.hash; }
    };
    static Print print_of(const std::filesystem::path& file);
    static std::string describe(const Print& p);

    std::filesystem::path real_, sandbox_;
    bool read_only_ = false;
    Writer writer_;
    SaveTarget target_ = SaveTarget::Real;
    Print real_at_enter_;
};

}  // namespace ntr
