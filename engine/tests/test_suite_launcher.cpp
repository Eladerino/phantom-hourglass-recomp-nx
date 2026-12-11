#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "pc_updater.hpp"
#include "suite_settings.hpp"

namespace fs = std::filesystem;

static void test_updater() {
    using namespace ntr::updater;
    assert(clean_version("v0.1.0-pre1 (abc1234)") == "0.1.0-pre1");
    assert(clean_version("v0.2.0-dirty") == "0.2.0");
    assert(compare_versions("0.1.0-pre1", "0.1.0-pre2") < 0);
    assert(compare_versions("0.1.0-pre2", "0.1.0") < 0);
    assert(compare_versions("0.2.0", "0.1.9") > 0);
    assert(compare_versions("0.1.0", "0.1.0") == 0);

    const std::string json = R"([
      {"tag_name":"ph-v9.9.9","prerelease":false,"draft":false,"html_url":"https://x/ph","assets":[{"name":"PhantomTracks-windows.zip","browser_download_url":"https://x/ph.zip","size":100}]},
      {"tag_name":"suite-v0.1.0-pre2","prerelease":true,"draft":false,"html_url":"https://x/pre2","assets":[{"name":"PhantomTracks-windows.zip","browser_download_url":"https://x/pre2.zip","size":100},{"name":"PhantomTracks-x86_64.AppImage","browser_download_url":"https://x/pre2.AppImage","size":200}]},
      {"tag_name":"suite-v0.2.0","prerelease":false,"draft":true,"html_url":"https://x/draft","assets":[{"name":"PhantomTracks-windows.zip","browser_download_url":"https://x/draft.zip","size":100}]},
      {"tag_name":"suite-v0.1.0","prerelease":false,"draft":false,"html_url":"https://x/rel","assets":[{"name":"PhantomTracks-windows.zip","browser_download_url":"https://x/rel.zip","size":100},{"name":"PhantomTracks-x86_64.AppImage","browser_download_url":"https://x/rel.AppImage","size":200}]}
    ])";

    // Prerelease build sees prerelease + stable (and prefers newer stable 0.1.0 over 0.1.0-pre2)
    auto r_pre = find_release(json, "v0.1.0-pre1 (deadbeef)", Platform::Windows);
    assert(r_pre.has_value());
    assert(r_pre->tag == "suite-v0.1.0");
    assert(r_pre->asset_name == "PhantomTracks-windows.zip");

    // Stable build ignores prereleases and drafts
    auto r_stable = find_release(json, "v0.1.0 (deadbeef)", Platform::Windows);
    assert(!r_stable.has_value());

    // Linux selects AppImage
    auto r_lin = find_release(json, "v0.1.0-pre1", Platform::Linux);
    assert(r_lin.has_value());
    assert(r_lin->asset_name == "PhantomTracks-x86_64.AppImage");

    // The one-file Windows release: PhantomTracks.exe, chosen over a zip in the same release
    const std::string json_exe = R"([
      {"tag_name":"suite-v0.1.1","prerelease":false,"draft":false,"html_url":"https://x/r","assets":[{"name":"PhantomTracks-windows.zip","browser_download_url":"https://x/r.zip","size":100},{"name":"PhantomTracks.exe","browser_download_url":"https://x/r.exe","size":300},{"name":"PhantomTracks.apk","browser_download_url":"https://x/r.apk","size":400}]}
    ])";
    auto r_exe = find_release(json_exe, "v0.1.0 (deadbeef)", Platform::Windows);
    assert(r_exe.has_value());
    assert(r_exe->asset_name == "PhantomTracks.exe");
    auto r_exe_lin = find_release(json_exe, "v0.1.0", Platform::Linux);
    assert(!r_exe_lin.has_value());  // (no AppImage in that release; never the .exe or .apk)

    assert(sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    assert(sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    assert(sha256_hex(std::string(1000, 'a')) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3");
    const std::string sums =
        "1111111111111111111111111111111111111111111111111111111111111111  PhantomTracks.apk\r\n"
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD *dist/PhantomTracks-windows.zip\n";
    assert(expected_sha256(sums, "PhantomTracks-windows.zip") ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert(expected_sha256(sums, "PhantomTracks-x86_64.AppImage").empty());
}

static void test_suite_settings() {
    using namespace ntr::suite_cfg;
    std::error_code ec;
    const fs::path tmp = fs::temp_directory_path() / "pt_suite_cfg_test";
    fs::remove_all(tmp, ec);
    const fs::path shared = tmp / "shared.ini";
    const fs::path ph = tmp / "games" / "ph" / "settings.ini";
    const fs::path st = tmp / "games" / "st" / "settings.ini";
    const std::vector<fs::path> games = {ph, st};

    // Scope 0 writes shared.ini and propagates to both games
    write_scoped_key(shared, games, 0, "renderer", "compute");
    assert(merged_for_game(shared, ph)["renderer"] == "compute");
    assert(merged_for_game(shared, st)["renderer"] == "compute");

    // Scope 2 overrides ST only
    write_scoped_key(shared, games, 2, "renderer", "opengl");
    assert(merged_for_game(shared, ph)["renderer"] == "compute");
    assert(merged_for_game(shared, st)["renderer"] == "opengl");
    assert(load_ini(shared)["renderer"] == "compute");

    // Scope 0 update propagates to PH (which matched old shared), but preserves ST's override
    write_scoped_key(shared, games, 0, "renderer", "software");
    assert(merged_for_game(shared, ph)["renderer"] == "software");
    assert(merged_for_game(shared, st)["renderer"] == "opengl");

    // Restore defaults on ST resets ST back to shared.ini ("software")
    restore_scoped_keys(shared, games, 2, {{"renderer", "compute"}});
    assert(merged_for_game(shared, st)["renderer"] == "software");

    // Games write every key: before shared.ini has a key, a game's own value is not an override
    {
        std::map<std::string, std::string> g = {{"scale", "2"}};
        save_ini(ph, g);
        save_ini(st, g);
        write_scoped_key(shared, games, 0, "scale", "6");
        assert(merged_for_game(shared, ph)["scale"] == "6");
        assert(merged_for_game(shared, st)["scale"] == "6");
    }
    // PH saves the OpenGL renderer as "gpu", the launcher as "opengl": the same value, not an override
    write_scoped_key(shared, games, 0, "renderer", "opengl");
    {
        auto g = load_ini(ph);
        g["renderer"] = "gpu";
        save_ini(ph, g);
    }
    write_scoped_key(shared, games, 0, "renderer", "compute");
    assert(merged_for_game(shared, ph)["renderer"] == "compute");

    fs::remove_all(tmp, ec);
}

int main() {
    test_updater();
    test_suite_settings();
    std::puts("test_suite_launcher: ok");
    return 0;
}
