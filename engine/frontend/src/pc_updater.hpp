// GitHub release checker & self-updater for Phantom Tracks PC launcher.
// Mirrors UpdateCheck.java semantics: suite-v* tags, prerelease inclusion iff current version contains '-',
// 6-hour background throttle, platform asset selection (.zip on Windows, .AppImage on Linux).
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace ntr::updater {

enum class Platform { Windows, Linux };

struct ReleaseInfo {
    std::string tag;          // e.g. "suite-v0.2.0"
    std::string version;      // e.g. "0.2.0" (stripped "suite-v" prefix)
    std::string html_url;     // release page URL
    std::string asset_name;   // e.g. "PhantomTracks-windows.zip"
    std::string asset_url;    // browser_download_url
    uint64_t asset_size = 0;
    std::string sums_url;     // the release's SHA256SUMS.txt (the download is checked against it)
    bool prerelease = false;
};

// SHA-256 as lowercase hex, of a string / of a file ("" if it cannot be read).
std::string sha256_hex(const std::string& data);
std::string sha256_file_hex(const std::filesystem::path& p);
// The hash SHA256SUMS.txt (`sha256sum` format) lists for `asset_name` (lowercase hex), or "" if none.
std::string expected_sha256(const std::string& sums, const std::string& asset_name);

// Pure helper (unit-testable without network): parses GitHub /releases JSON array and returns the newest
// matching release newer than `current_version`, or std::nullopt if up to date / none found.
std::optional<ReleaseInfo> find_release(const std::string& json, const std::string& current_version,
                                        Platform platform);

// Strips leading 'v', trailing " (commit)" / "-dirty" build metadata, returning the clean version string
// (e.g. "v0.1.0-pre1 (abc1234)" -> "0.1.0-pre1").
std::string clean_version(const std::string& build_label);

// Compares two version strings (e.g. "0.1.0-pre1" vs "0.1.0" vs "0.2.0").
// Returns >0 if a > b, <0 if a < b, 0 if equal.
int compare_versions(const std::string& a, const std::string& b);

enum class State {
    Idle,
    Checking,
    UpToDate,
    Available,
    Downloading,
    ReadyToInstall,
    Error,
};

struct Status {
    State state = State::Idle;
    std::optional<ReleaseInfo> release;
    float progress = 0.0f;  // 0..1 while downloading
    std::string message;
    std::filesystem::path downloaded_file;
};

// Fetches GitHub releases synchronously (intended to be called from a background thread).
std::optional<ReleaseInfo> check_now(const std::string& current_version, std::string& error_out);

// Downloads `rel.asset_url` to `dest_dir / rel.asset_name` with progress callback (0..1).
bool download_release(const ReleaseInfo& rel, const std::filesystem::path& dest_dir,
                      const std::function<void(float)>& on_progress, std::string& error_out);

// Applies a downloaded update (.zip on Windows, .AppImage on Linux) and relaunches if possible.
// If the install directory is not writable or unsupported, falls back to opening `rel.html_url`.
// Returns true if the caller should exit so the updater script/relaunch can take over.
bool apply_and_relaunch(const ReleaseInfo& rel, const std::filesystem::path& downloaded_file,
                        std::string& error_out);

}  // namespace ntr::updater
