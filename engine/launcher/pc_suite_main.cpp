// Phantom Tracks Universal PC Launcher.
// One app for Phantom Hourglass and Spirit Tracks, with unified All-games vs per-game settings,
// GitHub release updater, test-state launching, and isolated per-game runtime processes.
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "bug_report.hpp"
#include "button_map.hpp"
#include "embedded_toolchain.hpp"
#include "game_builder.hpp"
#include "ntr/game_registry.hpp"
#include "ntr/rom.hpp"
#include "pc_launcher.hpp"
#ifdef NTR_RUNTIME_PACK
#include "runtime_pack.hpp"
#endif
#include "vehicle_binds.hpp"
#include "pc_updater.hpp"
#include "save_pack.hpp"
#include "suite_settings.hpp"
#ifdef NTR_PC_CLANG
#include "pc_optimizer.hpp"
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

namespace suite {
extern const unsigned char kHdFontData[];
extern const size_t kHdFontSize;
extern const unsigned char kSuiteIconData[];
extern const size_t kSuiteIconDataSize;
extern const unsigned char kPhCoverData[];
extern const size_t kPhCoverDataSize;
extern const unsigned char kStCoverData[];
extern const size_t kStCoverDataSize;
}  // namespace suite

namespace fs = std::filesystem;

#ifdef _WIN32
namespace ntr {
std::string win_pick_rom(std::string& error);
std::string win_pick_zip(std::string& error);
std::string win_exe_path();
}  // namespace ntr
#endif

#ifndef NTR_BUILD_LABEL
#define NTR_BUILD_LABEL "dev"
#endif

namespace {

constexpr const char* kGitHubUrl = "https://github.com/dguillot-gh/phantom-tracks";
constexpr int64_t kUpdateThrottleSec = 6 * 3600;

std::string u8(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path suite_default_data_root() {
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata)
        return fs::u8path(appdata) / "PhantomTracks";
    return fs::current_path() / "PhantomTracksData";
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::u8path(home) / "Library" / "Application Support" / "PhantomTracks";
    return fs::current_path() / "PhantomTracksData";
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        return fs::u8path(xdg) / "PhantomTracks";
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::u8path(home) / ".local" / "share" / "PhantomTracks";
    return fs::current_path() / "PhantomTracksData";
#endif
}

fs::path legacy_pc_data_dir(const ntr::GameDescriptor& g) {
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata)
        return fs::u8path(appdata) / g.legacy_pc_vendor / g.legacy_pc_folder;
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::u8path(home) / "Library" / "Application Support" / g.legacy_pc_vendor / g.legacy_pc_folder;
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        return fs::u8path(xdg) / g.legacy_pc_vendor / g.legacy_pc_folder;
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::u8path(home) / ".local" / "share" / g.legacy_pc_vendor / g.legacy_pc_folder;
#endif
    return {};
}

std::string module_filename(const ntr::GameDescriptor& g) {
#ifdef _WIN32
    return std::string(g.module_stem) + ".dll";
#elif defined(__APPLE__)
    return std::string("lib") + g.module_stem + ".dylib";
#else
    return std::string("lib") + g.module_stem + ".so";
#endif
}

std::string exe_filename(const char* stem) {
#ifdef _WIN32
    return std::string(stem) + ".exe";
#else
    return std::string(stem);
#endif
}

fs::path current_exe_dir() {
#ifdef _WIN32
    const std::string p = ntr::win_exe_path();
    if (!p.empty()) return fs::u8path(p).parent_path();
#elif defined(__linux__)
    std::error_code ec;
    const fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !p.empty()) return p.parent_path();
#endif
    return fs::current_path();
}

std::string current_exe_sha1() {
    std::error_code ec;
    fs::path exe;
#ifdef _WIN32
    const std::string p = ntr::win_exe_path();
    if (!p.empty()) exe = fs::u8path(p);
#elif defined(__linux__)
    exe = fs::read_symlink("/proc/self/exe", ec);
#endif
    if (exe.empty() || !fs::is_regular_file(exe, ec)) return "";
    std::ifstream f(exe, std::ios::binary);
    if (!f) return "";
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return ntr::to_hex(ntr::sha1(buf));
}

std::vector<uint8_t> read_bytes(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

fs::path kept_rom(const fs::path& game_dir, const ntr::GameDescriptor& g) {
    std::error_code ec;
    const fs::path rom_dir = game_dir / "rom";
    if (!fs::is_directory(rom_dir, ec)) return {};
    const fs::path primary = rom_dir / g.rom_filename;
    if (fs::is_regular_file(primary, ec)) return primary;
    for (const auto& e : fs::directory_iterator(rom_dir, ec)) {
        if (e.is_regular_file(ec) && e.path().extension() == ".nds") return e.path();
    }
    return {};
}

std::vector<std::string> list_test_states(const fs::path& game_dir) {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path dir = game_dir / "teststates";
    if (!fs::is_directory(dir, ec)) return out;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.is_regular_file(ec)) out.push_back(u8(e.path().filename()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string format_mtime(const fs::path& p) {
    std::error_code ec;
    const auto ft = fs::last_write_time(p, ec);
    if (ec) return "";
    const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    const std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
    return buf;
}

std::string pick_rom_dialog(std::string& error) {
#ifdef _WIN32
    return ntr::win_pick_rom(error);
#else
    FILE* pipe = popen("zenity --file-selection --title=\"Select Nintendo DS ROM\" --file-filter=\"NDS ROMs (*.nds) | *.nds\" 2>/dev/null", "r");
    if (!pipe) {
        error = "No file picker available (install zenity or drag and drop the .nds file onto the window).";
        return "";
    }
    char buf[4096] = {};
    std::string out;
    if (fgets(buf, sizeof(buf), pipe)) out = buf;
    pclose(pipe);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
#endif
}

// The dev sandbox's save pack (Settings > Advanced > Dev saves, save_pack.hpp): a .zip; "" when cancelled.
std::string pick_save_pack_dialog(std::string& error) {
#ifdef _WIN32
    return ntr::win_pick_zip(error);
#else
    FILE* pipe = popen("zenity --file-selection --title=\"Select a save pack (.zip)\" --file-filter=\"Save pack (*.zip) | *.zip\" 2>/dev/null", "r");
    if (!pipe) {
        error = "No file picker available (install zenity).";
        return "";
    }
    char buf[4096] = {};
    std::string out;
    if (fgets(buf, sizeof(buf), pipe)) out = buf;
    pclose(pipe);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
#endif
}

void open_folder_in_os(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    std::string cmd = "open \"" + u8(dir) + "\" &";
    std::system(cmd.c_str());
#else
    std::string cmd = "xdg-open \"" + u8(dir) + "\" >/dev/null 2>&1 &";
    std::system(cmd.c_str());
#endif
}

bool build_game_with_progress(ntr::launcher::Window& win, const ntr::launcher::View& view, const ntr::GameDescriptor& g,
                              const fs::path& game_dir, const fs::path& rom_path, const fs::path& mod_path,
                              const std::string& exe_id) {
    std::error_code ec;
    const fs::path assets_dir = game_dir / "toolchain_tmp";
    const fs::path work_dir = game_dir / "build_work";

    std::atomic<int> stage{0};       // 0=Unpack, 1=Recompile, 2=Compile, 3=Link
    std::atomic<int> sub_prog{0};
#ifdef NTR_PC_CLANG
    std::atomic<bool> using_clang{ntr::pc_opt_available()};
#else
    std::atomic<bool> using_clang{false};
#endif
    std::atomic<bool> done{false};
    std::string build_err;

    std::thread worker([&]() {
        stage = 0;
        sub_prog = 0;
        const std::string unpack_err = ntr::unpack_toolchain(u8(assets_dir));
        if (!unpack_err.empty()) {
            build_err = unpack_err;
            done = true;
            return;
        }
        sub_prog = 100;

#ifdef NTR_PC_CLANG
        if (ntr::pc_opt_available()) {
            stage = 1;
            sub_prog = 0;
            const fs::path opt = ntr::pc_opt_dir(game_dir);
            const fs::path gen = opt / "gen";
            build_err = ntr::build_game_for(g.id, u8(rom_path), u8(assets_dir), u8(mod_path), u8(work_dir), sub_prog,
                                            u8(gen), false);
            if (build_err.empty()) {
                fs::create_directories(opt, ec);
                fs::rename(assets_dir / "tcc" / "include", opt / "inc", ec);
                fs::rename(assets_dir / "rt", opt / "rt", ec);
                using_clang = true;
                stage = 2;
                sub_prog = 0;
                build_err = ntr::pc_clang_build(game_dir, mod_path, sub_prog);
                if (!build_err.empty()) {
                    using_clang = false;
                    stage = 1;
                    sub_prog = 0;
                    build_err = ntr::build_game_for(g.id, u8(rom_path), u8(assets_dir), u8(mod_path), u8(work_dir),
                                                    sub_prog, "", true);
                }
            }
        } else
#endif
        {
            stage = 1;
            sub_prog = 0;
            build_err = ntr::build_game_for(g.id, u8(rom_path), u8(assets_dir), u8(mod_path), u8(work_dir), sub_prog,
                                            "", true);
        }
        if (build_err.empty()) {
            stage = 3;
            sub_prog = 100;
        }
        done = true;
    });

    const uint64_t t0 = SDL_GetTicks();
    while (!done) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_WINDOW_RESIZED || e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                win.on_resize_event();
            }
        }

        const int st = stage.load();
        const int sp = std::clamp(sub_prog.load(), 0, 100);
        const bool clang = using_clang.load();

        int display_stage = st;
        int pct = 0;
        std::string stage_label;

        if (st == 0) {
            display_stage = 0;
            pct = sp * 4 / 100;
            stage_label = "Unpacking build toolchain...";
        } else if (clang) {
            if (st == 1) {
                display_stage = 1;
                pct = 4 + sp * 16 / 100;
                stage_label = "Recompiling ROM to C...";
            } else if (sp >= 95 || st == 3) {
                display_stage = 3;
                pct = st == 3 ? 100 : 96;
                stage_label = "Linking optimized game module...";
            } else {
                display_stage = 2;
                pct = 20 + sp * 75 / 95;
                stage_label = "Compiling with Clang (-O2)...";
            }
        } else {
            if (sp < 20) {
                display_stage = 1;
                pct = 4 + sp * 16 / 20;
                stage_label = "Recompiling ROM to C...";
            } else if (sp < 95) {
                display_stage = 2;
                pct = 20 + (sp - 20) * 75 / 75;
                stage_label = "Compiling C modules with TinyCC...";
            } else {
                display_stage = 3;
                pct = (st == 3) ? 100 : 96;
                stage_label = "Linking game module...";
            }
        }

        ntr::launcher::BuildProgress bp;
        bp.title = "Building " + std::string(g.title);
        bp.stage_label = stage_label;
        bp.compiler_tag = clang ? "Clang -O2" : "TinyCC";
        bp.footer_note = "Built once on this device. Your saves and settings are preserved.";
        bp.stage_index = display_stage;
        bp.percent = std::clamp(pct, 0, 100);
        bp.elapsed_sec = (SDL_GetTicks() - t0) / 1000;
        bp.accent = g.accent_rgb;
        if (std::strcmp(g.id, "ph") == 0) {
            bp.cover_png = suite::kPhCoverData;
            bp.cover_png_size = suite::kPhCoverDataSize;
        } else {
            bp.cover_png = suite::kStCoverData;
            bp.cover_png_size = suite::kStCoverDataSize;
        }
        win.render_build_progress(view, bp);
        SDL_Delay(16);
    }
    worker.join();
    fs::remove_all(assets_dir, ec);
    fs::remove_all(work_dir, ec);

    if (!build_err.empty()) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Build failed", build_err.c_str(), nullptr);
        return false;
    }
    if (!exe_id.empty()) {
        const fs::path id_path = game_dir / "game" / (std::string(g.module_stem) + ".id");
        fs::create_directories(id_path.parent_path(), ec);
        std::ofstream(id_path) << exe_id << '\n';
    }
    return true;
}

// Where the game programs packed into this exe are written: <data>/runtime/<this launcher's sha1> (set in main).
fs::path g_runtime_dir;

#ifdef NTR_RUNTIME_PACK
// The one-file Windows release carries PhantomHourglass.exe and SpiritTracks.exe inside PhantomTracks.exe: each is
// written out once per launcher build (a new build gets a new folder, and older builds' folders are removed).
fs::path unpack_runtime_exe(const std::string& name) {
    if (g_runtime_dir.empty()) return {};
    for (int i = 0; i < ntr::kRuntimePackCount; i++) {
        const ntr::RuntimePackEntry& e = ntr::kRuntimePack[i];
        if (name != e.name) continue;
        const fs::path out = g_runtime_dir / name;
        const auto size = uintmax_t(e.end - e.begin);
        std::error_code ec;
        if (fs::is_regular_file(out, ec) && fs::file_size(out, ec) == size) return out;
        fs::create_directories(g_runtime_dir, ec);
        fs::path part = out;
        part += ".part";
        {
            std::ofstream f(part, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(e.begin), std::streamsize(size));
            if (!f) return {};
        }
        fs::rename(part, out, ec);
        if (ec) return {};
        for (const auto& d : fs::directory_iterator(g_runtime_dir.parent_path(), ec))
            if (d.path() != g_runtime_dir) fs::remove_all(d.path(), ec);  // (in use: kept, removed next time)
        return out;
    }
    return {};
}
#endif

fs::path find_runtime_exe(const ntr::GameDescriptor& g) {
    const fs::path dir = current_exe_dir();
    const std::string name = exe_filename(g.runtime_exe);
#ifdef NTR_RUNTIME_PACK
    if (const fs::path packed = unpack_runtime_exe(name); !packed.empty()) return packed;
#endif
    std::error_code ec;
    if (fs::is_regular_file(dir / name, ec)) return dir / name;
    const fs::path dev = dir.parent_path() / (std::string("runtime-") + g.id) / name;
    if (fs::is_regular_file(dev, ec)) return dev;
    const fs::path dev_fe = dir.parent_path() / (std::string("runtime-") + g.id) / "frontend" / name;
    if (fs::is_regular_file(dev_fe, ec)) return dev_fe;
    const fs::path dev_rel = dir.parent_path().parent_path() / (std::string("runtime-") + g.id) / name;
    if (fs::is_regular_file(dev_rel, ec)) return dev_rel;
    const fs::path dev_rel_fe = dir.parent_path().parent_path() / (std::string("runtime-") + g.id) / "frontend" / name;
    if (fs::is_regular_file(dev_rel_fe, ec)) return dev_rel_fe;
    return {};
}

int spawn_and_wait(const fs::path& exe, const std::vector<std::string>& args) {
#ifdef _WIN32
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    for (const std::string& a : args) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, a.c_str(), -1, nullptr, 0);
        std::wstring wa(n > 0 ? n - 1 : 0, L'\0');
        if (n > 1) MultiByteToWideChar(CP_UTF8, 0, a.c_str(), -1, wa.data(), n);
        cmd += L" \"" + wa + L"\"";
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return int(code);
#else
    const pid_t pid = fork();
    if (pid == 0) {
        std::vector<char*> argv;
        std::string exe_s = u8(exe);
        argv.push_back(exe_s.data());
        std::vector<std::string> copy = args;
        for (auto& s : copy) argv.push_back(s.data());
        argv.push_back(nullptr);
        execvp(exe_s.c_str(), argv.data());
        _exit(127);
    }
    if (pid < 0) return -1;
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

bool copy_legacy_install(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    if (!fs::is_directory(src, ec)) return false;
    fs::create_directories(dst, ec);
    for (const char* sub : {"rom", "saves", "states"}) {
        if (fs::is_directory(src / sub, ec)) {
            fs::create_directories(dst / sub, ec);
            fs::copy(src / sub, dst / sub, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
        }
    }
    if (fs::is_regular_file(src / "settings.ini", ec) && !fs::exists(dst / "settings.ini", ec)) {
        fs::copy_file(src / "settings.ini", dst / "settings.ini", fs::copy_options::skip_existing, ec);
    }
    std::ofstream(dst / "imported.marker") << "1\n";
    return true;
}

bool is_on(const std::string& v) { return v == "1" || v == "on"; }

std::vector<ntr::launcher::Option> build_options(const std::map<std::string, std::string>& cfg,
                                                 const std::map<std::string, std::string>& shared_cfg,
                                                 bool unpaced_run, int scope,
                                                 const std::string& update_status, const std::string& game_id = "") {
    using ntr::launcher::Category;
    using Kind = ntr::launcher::Option::Kind;
    auto get = [&](const char* k, const char* def) {
        auto it = cfg.find(k);
        return (it != cfg.end() && !it->second.empty()) ? it->second : std::string(def);
    };
    auto get_shared = [&](const char* k, const char* def) {
        auto it = shared_cfg.find(k);
        return (it != shared_cfg.end() && !it->second.empty()) ? it->second : std::string(def);
    };

    const std::string layout = get("layout", "bottom");
    const int layout_idx = layout == "top" ? 1 : layout == "both" ? 2 : 0;

    const std::string ren = get("renderer", "compute");
    const int ren_idx = ren == "software" ? 0 : (ren == "opengl" || ren == "gpu") ? 1 : 2;
    const bool gpu = ren_idx != 0;
    const bool gl = ren_idx == 1;

    const std::string scale = get("scale", "4");
    const int scale_idx = scale == "2" ? 0 : scale == "6" ? 2 : scale == "8" ? 3 : 1;

    const std::string tex = get("textures", "0");
    const int tex_idx = (tex == "1" || tex == "smooth") ? 1
                        : (tex == "2" || tex == "sharp") ? 2
                        : (tex == "3" || tex == "xbr") ? 3 : 0;

    const std::string wide = get("wide", "");
    const std::string wide_mode = get("wide_mode", "off");
    int wide_idx = 0;
    if (gpu && (wide.empty() || is_on(wide))) {
        if (wide_mode == "3" || wide_mode == "16:10") wide_idx = 1;
        else if (wide_mode == "1" || wide_mode == "16:9") wide_idx = 2;
        else if (wide_mode == "2" || wide_mode == "21:9") wide_idx = 3;
    }

    const int fps_corner = std::clamp(std::atoi(get("fps_corner", "1").c_str()), 0, 3);
    const int fixes = std::clamp(std::atoi(get("fixes", "0").c_str()), 0, 3);
    const int pad_mode = std::clamp(std::atoi(get("pad_mode", "0").c_str()), 0, 2);

    const std::string lang = get("language", "auto");
    int lang_idx = 0;
    if (lang == "ja") lang_idx = 1;
    else if (lang == "en") lang_idx = 2;
    else if (lang == "fr") lang_idx = 3;
    else if (lang == "de") lang_idx = 4;
    else if (lang == "it") lang_idx = 5;
    else if (lang == "es") lang_idx = 6;

    const int slot_idx = std::clamp(std::atoi(get("slot", "1").c_str()) - 1, 0, 11);
    std::vector<std::string> slots;
    for (int s = 1; s <= 12; s++) slots.push_back("Slot " + std::to_string(s));

    const bool auto_upd = get_shared("update_auto", "1") != "0";

    std::vector<ntr::launcher::Option> opts = {
        // Display (0)
        {"Screen layout", {"Touch", "Top", "Both"}, layout_idx, {true, true, true}, Kind::Stepper, int(Category::Display), "", "layout"},
        {"Fullscreen", {"Off", "On"}, is_on(get("fullscreen", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Display), "", "fullscreen"},
        {"FPS counter", {"Off", "On"}, is_on(get("fps", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Display), "", "fps"},
        {"FPS corner", {"Top left", "Top right", "Bottom left", "Bottom right"}, fps_corner, {}, Kind::Stepper, int(Category::Display), "", "fps_corner"},
        {"Subtitles", {"Off", "On"}, is_on(get("subtitles", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Display), "Mirror top-screen dialogue on touch screen", "subtitles"},
        {"HD text", {"Off", "On"}, is_on(get("hd_text", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Display), "Render dialogue with embedded Inter font", "hd_text"},

        // Graphics (1)
        {"Renderer", {"Software", "OpenGL", "Compute"}, ren_idx, {true, true, true}, Kind::Stepper, int(Category::Graphics), "", "renderer"},
        {"Resolution", {"2x", "4x", "6x", "8x"}, scale_idx, {gpu, gpu, gpu, gpu}, Kind::Stepper, int(Category::Graphics), "Internal 3D resolution", "scale"},
        {"3D textures", {"Pixels", "Smooth", "Sharp", "xBR"}, gl ? tex_idx : 0, {true, gl, gl, gl}, Kind::Stepper, int(Category::Graphics), "OpenGL renderer only", "textures"},
        {"Screen filter", {"Sharp pixels", "Smooth"}, is_on(get("smooth", "0")) ? 1 : 0, {}, Kind::Stepper, int(Category::Graphics), "", "smooth"},
        {"3D fixes", {"Off", "Fewer seams", "Stable textures", "Both"}, fixes, {}, Kind::Stepper, int(Category::Graphics), "Reduce polygon seams or texture warp", "fixes"},
        {"Widescreen", {"4:3", "16:10", "16:9", "21:9"}, wide_idx, {true, gpu, gpu, gpu}, Kind::Stepper, int(Category::Graphics), "", "wide"},
        {"3D frame rate", {"30 fps", "60 fps"}, is_on(get("interpolate", "0")) ? 1 : 0, {}, Kind::Stepper, int(Category::Graphics), "Interpolate 3D motion", "interpolate"},

        // Controls (2)
        {"Input mode", {"Auto", "Controller", "Touch"}, pad_mode, {}, Kind::Stepper, int(Category::Controls), "", "pad_mode"},
        {"Button actions", {"Off", "On"}, get("pad_play", "1") != "0" ? 1 : 0, {}, Kind::Toggle, int(Category::Controls), "Sword, roll, and talk on face buttons", "pad_play"},
        {"Analog stick movement", {"Off", "On"}, is_on(get("stick", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Controls), "Move with the left analog stick", "stick"},
        {"Pointer speed", {"Slow", "Normal", "Fast"}, std::clamp(std::atoi(get("pointer_speed", "1").c_str()), 0, 2), {}, Kind::Stepper, int(Category::Controls), "Controller pointer (right stick brings it up)", "pointer_speed"},
        {"Choices with D-pad", {"Off", "On"}, get("choice_select", "1") == "0" ? 0 : 1, {}, Kind::Toggle, int(Category::Controls), "Up / Down picks an answer, A chooses it", "choice_select"},

        // Game (3)
        {"Firmware language", {"Auto", "Japanese", "English", "French", "German", "Italian", "Spanish"}, lang_idx, {}, Kind::Stepper, int(Category::Game), "", "language"},
        {"Save state slot", slots, slot_idx, {}, Kind::Stepper, int(Category::Game), "", "slot"},

        // Launcher (4)
        {"Check for updates automatically", {"Off", "On"}, auto_upd ? 1 : 0, {}, Kind::Toggle, int(Category::Launcher), "Check GitHub releases every 6 hours", "update_auto"},
        {"Check for updates now", {"Check now"}, 0, {}, Kind::Action, int(Category::Launcher), update_status, "check_updates"},

        // Advanced (6)
        {"Dev menu", {"Off", "On"}, is_on(get("dev", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Advanced), "Enable in-game Dev menu and test states", "dev"},
        {"Performance log", {"Off", "On"}, is_on(get("perf_log", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Advanced), "Write frame timing summary to log", "perf_log"},
        {"Frame pacing (session)", {"60 fps", "Unpaced"}, unpaced_run ? 1 : 0, {}, Kind::Stepper, int(Category::Advanced), "Testing only; not saved across restarts", "unpaced"},
    };
    // The dev sandbox's story saves (save_pack.hpp): only with the Dev menu on; the games list them on their Dev page.
    if (is_on(get("dev", "0")))
        opts.push_back({"Dev saves", {"Import .zip"}, 0, {}, Kind::Action, int(Category::Advanced),
                        "A save pack for the Dev menu's Story saves (both games)", "dev_saves_import"});

    // The vehicles with a controller and the keyboard (vehicle_input.hpp): each game's own; All games shows both.
    if (game_id.empty() || game_id == "st")
        opts.push_back({"Train controls", {"Off", "On"}, get("train_controls", "1") == "0" ? 0 : 1, {}, Kind::Toggle,
                        int(Category::Controls), "Lever, switch and whistle on the controller and keys", "train_controls"});
    if (game_id.empty() || game_id == "st")
        opts.push_back({"Spirit Flute Auto Duet", {"Off", "On"}, is_on(get("auto_duet", "0")) ? 1 : 0, {}, Kind::Toggle,
                        int(Category::Game), "Plays your part of the Lokomo duets", "auto_duet"});
    if (game_id.empty() || game_id == "ph")
        opts.push_back({"Ship controls", {"Off", "On"}, get("ship_controls", "1") == "0" ? 0 : 1, {}, Kind::Toggle,
                        int(Category::Controls), "Go, stop, jump, cannon and view on the controller and keys", "ship_controls"});
    if (scope == 0 || scope == 1) {
        opts.push_back({"Join dual-screen 3D (PH test)", {"Off", "On"}, is_on(get("join_screens", "0")) ? 1 : 0, {}, Kind::Toggle, int(Category::Game), "", "join_screens"});
    }
    return opts;
}

std::vector<std::pair<std::string, std::string>> defaults_for_category(int category) {
    using ntr::launcher::Category;
    switch (static_cast<Category>(category)) {
        case Category::Display:
            return {{"layout", "bottom"}, {"fullscreen", "0"}, {"fps", "0"},
                    {"fps_corner", "1"}, {"subtitles", "0"}, {"hd_text", "0"}};
        case Category::Graphics:
            return {{"renderer", "compute"}, {"scale", "4"}, {"textures", "0"}, {"smooth", "0"},
                    {"fixes", "0"}, {"wide", "0"}, {"wide_mode", "1"}, {"interpolate", "0"}};
        case Category::Controls:
            return {{"pad_mode", "0"}, {"pad_play", "1"}, {"stick", "0"}, {"pointer_speed", "1"}, {"choice_select", "1"},
                    {"train_controls", "1"}, {"ship_controls", "1"},
                    {"pad_map", ntr::pad_map_string(ntr::default_button_map())},
                    {"key_map", ntr::key_map_string(ntr::default_button_map())},
                    {"blow_key", "16"}, {"lid_key", "6"}};
        case Category::Game:
            return {{"language", "auto"}, {"slot", "1"}, {"join_screens", "0"}, {"auto_duet", "0"}};
        case Category::Launcher:
            return {{"update_auto", "1"}};
        case Category::Advanced:
            return {{"dev", "0"}, {"perf_log", "0"}};
        default:
            return {};
    }
}

void build_launch_args(std::vector<std::string>& args, const std::map<std::string, std::string>& cfg,
                       const ntr::GameDescriptor& g, bool unpaced_run, bool continue_flag,
                       const std::string& load_state_path) {
    if (continue_flag) args.push_back("--continue");
    auto it = cfg.find("renderer");
    if (it != cfg.end() && !it->second.empty()) {
        args.push_back("--renderer");
        if (it->second == "software") args.push_back("software");
        else if (it->second == "compute") args.push_back("compute");
        else args.push_back(std::strcmp(g.id, "st") == 0 ? "opengl" : "gpu");
    }
    it = cfg.find("scale");
    if (it != cfg.end() && (it->second == "2" || it->second == "4" || it->second == "6" || it->second == "8")) {
        args.push_back("--scale");
        args.push_back(it->second);
    }
    const auto wide_it = cfg.find("wide");
    const bool wide_enabled = wide_it == cfg.end() || is_on(wide_it->second);
    it = cfg.find("wide_mode");
    if (wide_enabled && it != cfg.end()) {
        if (it->second == "1" || it->second == "16:9") args.push_back("--wide");
        else if (it->second == "2" || it->second == "21:9") args.push_back("--wide21");
        else if (it->second == "3" || it->second == "16:10") args.push_back("--wide1610");
    }
    it = cfg.find("textures");
    if (it != cfg.end() && !it->second.empty()) {
        const std::string& tv = it->second;
        const char* tex_arg = (tv == "1" || tv == "smooth") ? "smooth"
                              : (tv == "2" || tv == "sharp") ? "sharp"
                              : (tv == "3" || tv == "xbr") ? "xbr" : "pixels";
        args.push_back("--textures");
        args.push_back(tex_arg);
    }
    it = cfg.find("fixes");
    if (it != cfg.end() && !it->second.empty()) {
        args.push_back("--fixes");
        args.push_back(it->second);
    }
    it = cfg.find("language");
    if (it != cfg.end() && !it->second.empty()) {
        args.push_back("--language");
        args.push_back(it->second);
    }
    auto get_on = [&](const char* k) {
        auto f = cfg.find(k);
        return f != cfg.end() && is_on(f->second);
    };
    if (get_on("fullscreen")) args.push_back("--fullscreen");
    if (get_on("hd_text")) args.push_back("--hd-text");
    if (get_on("interpolate")) args.push_back("--interpolate");
    if (unpaced_run) args.push_back("--unpaced");
    if (get_on("perf_log")) args.push_back("--perf-log");
    if (g.has_dev_tools && (get_on("dev") || !load_state_path.empty())) args.push_back("--dev");
    if (g.has_dev_tools && !load_state_path.empty()) {
        args.push_back("--load-state");
        args.push_back(load_state_path);
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    fs::path data_root = suite_default_data_root();
    std::string cli_game;
    bool cli_continue = false;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--data-dir" && i + 1 < argc) data_root = fs::u8path(argv[++i]);
        else if (a == "--game" && i + 1 < argc) cli_game = argv[++i];
        else if (a == "--continue") cli_continue = true;
    }

    const auto games = ntr::game::registry();
    if (games.empty()) return 1;

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return 1;

    const std::string exe_id = current_exe_sha1();
    if (!exe_id.empty()) g_runtime_dir = data_root / "runtime" / exe_id.substr(0, 12);
    int selected = 0;
    int settings_scope = 0;  // 0 = All games (shared), 1..N = specific game
    bool unpaced_run = false;
    if (!cli_game.empty()) {
        for (size_t i = 0; i < games.size(); i++)
            if (cli_game == games[i].id) selected = int(i);
    }

    // Direct CLI launch (--game <id> --continue)
    if (!cli_game.empty() && cli_continue) {
        const auto& g = games[size_t(selected)];
        const fs::path gdir = data_root / "games" / g.id;
        const fs::path rom = kept_rom(gdir, g);
        const fs::path mod = gdir / "game" / module_filename(g);
        const fs::path exe = find_runtime_exe(g);
        if (!rom.empty() && fs::exists(mod) && !exe.empty()) {
            // The player's settings, as Play/Continue passes them.
            const auto merged = ntr::suite_cfg::merged_for_game(data_root / "shared.ini", gdir / "settings.ini");
            std::vector<std::string> args = {u8(rom), "--no-launcher", "--data-dir", u8(gdir), "--module", u8(mod)};
            build_launch_args(args, merged, g, false, true, "");
            const int rc = spawn_and_wait(exe, args);
            SDL_Quit();
            return rc;
        }
    }

    ntr::launcher::Window win("Phantom Tracks", suite::kHdFontData, suite::kHdFontSize);
    if (!win.ok()) {
        SDL_Quit();
        return 1;
    }

    const fs::path shared_ini_path = data_root / "shared.ini";
    std::vector<fs::path> game_inis;
    for (const auto& g : games) game_inis.push_back(data_root / "games" / g.id / "settings.ini");

    // Updater shared state
    // (held by the background check / download threads too, which are detached: they may still be running when the
    // launcher exits, so they share it by pointer and copy everything else they use, never main's locals)
    struct UpdateShared {
        std::mutex mtx;
        ntr::updater::Status status;
    };
    const auto upd = std::make_shared<UpdateShared>();
    auto start_update_check = [&](bool force) {
        {
            std::lock_guard<std::mutex> lk(upd->mtx);
            if (upd->status.state == ntr::updater::State::Checking ||
                upd->status.state == ntr::updater::State::Downloading)
                return;
            if (!force) {
                const auto sh = ntr::suite_cfg::load_ini(shared_ini_path);
                if (auto it = sh.find("update_auto"); it != sh.end() && it->second == "0") return;
                if (auto it = sh.find("update_last_check"); it != sh.end()) {
                    const int64_t last = std::atoll(it->second.c_str());
                    const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                                            std::chrono::system_clock::now().time_since_epoch())
                                            .count();
                    if (now - last < kUpdateThrottleSec) return;
                }
            }
            upd->status.state = ntr::updater::State::Checking;
            upd->status.message = "Checking for updates...";
        }
        std::thread([upd, shared_ini_path]() {
            std::string err;
            const auto rel = ntr::updater::check_now(NTR_BUILD_LABEL, err);
            const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
            auto sh = ntr::suite_cfg::load_ini(shared_ini_path);
            sh["update_last_check"] = std::to_string(now);
            ntr::suite_cfg::save_ini(shared_ini_path, sh);

            std::lock_guard<std::mutex> lk(upd->mtx);
            if (!err.empty()) {
                upd->status.state = ntr::updater::State::Error;
                upd->status.message = err;
            } else if (rel) {
                upd->status.state = ntr::updater::State::Available;
                upd->status.release = rel;
                upd->status.message = "Update v" + rel->version + " available";
            } else {
                upd->status.state = ntr::updater::State::UpToDate;
                upd->status.release.reset();
                upd->status.message = "Up to date (" + std::string(NTR_BUILD_LABEL) + ")";
            }
        }).detach();
    };

    start_update_check(false);
    std::string toast_msg;

    for (;;) {
        std::error_code ec;
        const auto shared_cfg = ntr::suite_cfg::load_ini(shared_ini_path);

        ntr::launcher::View view;
        view.app_name = "Phantom Tracks";
        view.version = NTR_BUILD_LABEL;
        view.selected_game = selected;
        view.settings_scope = settings_scope;
        view.suite_settings = true;
        view.suite_icon_png = suite::kSuiteIconData;
        view.suite_icon_png_size = suite::kSuiteIconDataSize;
        view.toast = toast_msg;
        toast_msg.clear();

        {
            std::lock_guard<std::mutex> lk(upd->mtx);
            view.launcher_update_status = upd->status.message;
            view.update_available = (upd->status.state == ntr::updater::State::Available ||
                                     upd->status.state == ntr::updater::State::Downloading);
            view.update_downloading = (upd->status.state == ntr::updater::State::Downloading);
            view.update_ready = (upd->status.state == ntr::updater::State::ReadyToInstall);
            view.update_progress = upd->status.progress;
            if (upd->status.release) view.update_banner = "Update v" + upd->status.release->version;
        }

        for (size_t i = 0; i < games.size(); i++) {
            const auto& g = games[i];
            const fs::path gdir = data_root / "games" / g.id;
            const fs::path rom = kept_rom(gdir, g);
            const fs::path mod = gdir / "game" / module_filename(g);
            const fs::path legacy = legacy_pc_data_dir(g);
            const bool has_legacy = !legacy.empty() && fs::is_directory(legacy, ec) &&
                                    !fs::exists(gdir / "imported.marker", ec) &&
                                    (!kept_rom(legacy, g).empty() || fs::is_directory(legacy / "saves", ec));

            ntr::launcher::GameEntry ge;
            ge.id = g.id;
            ge.short_name = g.short_name;
            ge.series = g.series;
            ge.title = g.title;
            ge.subtitle = g.subtitle ? g.subtitle : "";
            ge.art = g.art_id;
            ge.accent = g.accent_rgb;
            ge.installed = !rom.empty();
            ge.can_play = ge.installed && fs::is_regular_file(mod, ec);
            if (std::strcmp(g.id, "ph") == 0) {
                ge.cover_png = suite::kPhCoverData;
                ge.cover_png_size = suite::kPhCoverDataSize;
            } else {
                ge.cover_png = suite::kStCoverData;
                ge.cover_png_size = suite::kStCoverDataSize;
            }
            if (ge.installed) {
                const uintmax_t sz = fs::file_size(rom, ec) / (1024 * 1024);
                ge.rom_line = u8(rom.filename()) + ", " + std::to_string(sz) + " MB";
            }
            if (ge.can_play) {
                const uintmax_t msz = fs::file_size(mod, ec) / (1024 * 1024);
                ge.game_line = "Built (" + std::to_string(msz) + " MB)";
            } else {
                ge.game_line = ge.installed ? "Ready to build from ROM" : "Not installed";
            }
            const fs::path resume_path = gdir / "states" / "resume.state";
            if (fs::is_regular_file(resume_path, ec)) ge.resume_time = format_mtime(resume_path);
            ge.can_import_legacy = has_legacy;
            if (has_legacy) ge.legacy_import_line = u8(legacy);
            view.games.push_back(std::move(ge));
        }

        const auto& active_desc = games[size_t(selected)];
        const auto& active_ge = view.games[size_t(selected)];
        const fs::path active_dir = data_root / "games" / active_desc.id;
        view.short_name = active_ge.short_name;
        view.series = active_ge.series;
        view.title = active_ge.title;
        view.subtitle = active_ge.subtitle;
        view.art = active_ge.art;
        view.accent = active_ge.accent;
        view.rom_line = active_ge.rom_line;
        view.game_line = active_ge.game_line;
        view.data_dir = u8(active_dir);
        view.resume_time = active_ge.resume_time;
        view.can_play = active_ge.can_play;

        const auto active_merged = ntr::suite_cfg::merged_for_game(shared_ini_path, active_dir / "settings.ini");
        const auto scoped_cfg = (settings_scope == 0)
                                    ? shared_cfg
                                    : ntr::suite_cfg::merged_for_game(shared_ini_path, game_inis[size_t(settings_scope - 1)]);

        view.options = build_options(scoped_cfg, shared_cfg, unpaced_run, settings_scope, view.launcher_update_status,
                                     settings_scope == 0 ? std::string() : std::string(games[size_t(settings_scope - 1)].id));
        view.has_controls = true;
        view.buttons = ntr::default_button_map();
        // On foot is one map for every game (shared.ini; before it had one, the scope's)
        const auto& foot_cfg = shared_cfg.count("pad_map") ? shared_cfg : scoped_cfg;
        if (auto it = foot_cfg.find("pad_map"); it != foot_cfg.end() && !it->second.empty())
            ntr::parse_pad_map(it->second, view.buttons);
        if (auto it = foot_cfg.find("key_map"); it != foot_cfg.end() && !it->second.empty())
            ntr::parse_key_map(it->second, view.buttons);
        if (auto it = foot_cfg.find("blow_key"); it != foot_cfg.end() && !it->second.empty()) {
            const int sc = std::atoi(it->second.c_str());
            if (sc >= 0 && sc < 512) view.buttons.blow_key = sc;
        }
        if (auto it = foot_cfg.find("lid_key"); it != foot_cfg.end() && !it->second.empty()) {
            const int sc = std::atoi(it->second.c_str());
            if (sc >= 0 && sc < 512) view.buttons.lid_key = sc;
        }

        // The Controller Mapping page's Train / Boat: Spirit Tracks's and Phantom Hourglass's own settings.ini.
        view.vehicle_pages = false;
        for (size_t gi = 0; gi < games.size(); gi++) {
            const std::string gid = games[gi].id;
            const int set = gid == "st" ? int(ntr::VehicleSet::Train) : gid == "ph" ? int(ntr::VehicleSet::Boat) : -1;
            if (set < 0) continue;
            view.vehicle_pages = true;
            const auto gcfg = ntr::suite_cfg::load_ini(game_inis[gi]);
            const ntr::VehicleSet vs = ntr::VehicleSet(set);
            view.vehicle_binds[size_t(set)] = ntr::default_vehicle_binds(vs);
            if (auto it = gcfg.find(ntr::vehicle_set_key(vs)); it != gcfg.end() && !it->second.empty())
                ntr::parse_vehicle_binds(it->second, vs, view.vehicle_binds[size_t(set)]);
        }

        auto dev_it = active_merged.find("dev");
        view.dev_enabled = (dev_it != active_merged.end() && is_on(dev_it->second));
        if (view.dev_enabled) view.test_states = list_test_states(active_dir);

        const ntr::launcher::Action act = win.run(view);
        if (act == ntr::launcher::Action::Quit) break;
        if (act == ntr::launcher::Action::SelectGame) {
            selected = std::clamp(view.selected_game, 0, int(games.size()) - 1);
            continue;
        }
        if (act == ntr::launcher::Action::ChangeScope) {
            settings_scope = std::clamp(view.settings_scope, 0, int(games.size()));
            continue;
        }
        if (act == ntr::launcher::Action::OpenGitHub) {
            SDL_OpenURL(kGitHubUrl);
            continue;
        }
        if (act == ntr::launcher::Action::RestoreDefaults) {
            const auto defs = defaults_for_category(win.active_category());
            if (!defs.empty()) {
                ntr::suite_cfg::restore_scoped_keys(shared_ini_path, game_inis, settings_scope, defs);
                toast_msg = "Defaults restored";
            }
            continue;
        }
        if (act == ntr::launcher::Action::DownloadUpdate) {
            std::optional<ntr::updater::ReleaseInfo> rel;
            {
                std::lock_guard<std::mutex> lk(upd->mtx);
                if (upd->status.state == ntr::updater::State::Available && upd->status.release) {
                    rel = upd->status.release;
                    upd->status.state = ntr::updater::State::Downloading;
                    upd->status.progress = 0.0f;
                    upd->status.message = "Downloading update...";
                }
            }
            if (rel) {
                std::thread([upd, upd_dir = data_root / "updates", rel = *rel]() {
                    std::string err;
                    const bool ok = ntr::updater::download_release(
                        rel, upd_dir,
                        [&](float p) {
                            std::lock_guard<std::mutex> lk(upd->mtx);
                            upd->status.progress = p;
                        },
                        err);
                    std::lock_guard<std::mutex> lk(upd->mtx);
                    if (ok) {
                        upd->status.state = ntr::updater::State::ReadyToInstall;
                        upd->status.downloaded_file = upd_dir / rel.asset_name;
                        upd->status.message = "Update ready to install";
                    } else {
                        upd->status.state = ntr::updater::State::Error;
                        upd->status.message = err.empty() ? "Download failed" : err;
                    }
                }).detach();
            }
            continue;
        }
        if (act == ntr::launcher::Action::ApplyUpdate) {
            std::optional<ntr::updater::ReleaseInfo> rel;
            fs::path file;
            {
                std::lock_guard<std::mutex> lk(upd->mtx);
                rel = upd->status.release;
                file = upd->status.downloaded_file;
            }
            if (rel) {
                std::string err;
                if (ntr::updater::apply_and_relaunch(*rel, file, err)) {
                    break;
                }
                if (!err.empty()) toast_msg = err;
            }
            continue;
        }
        if (act == ntr::launcher::Action::Changed && win.changed_option >= 0 &&
            size_t(win.changed_option) < view.options.size()) {
            const auto& opt = view.options[size_t(win.changed_option)];
            const int chosen = opt.chosen;
            const std::string& key = opt.key;

            if (key == "unpaced") {
                unpaced_run = (chosen == 1);
            } else if (key == "dev_saves_import") {
                std::string err;
                const std::string zip = pick_save_pack_dialog(err);
                if (!zip.empty()) {
                    const ntr::dev::ImportResult r = ntr::dev::import_save_pack_zip(fs::u8path(zip), data_root / "games");
                    if (!r.error.empty()) err = "Dev saves: " + r.error;
                    else toast_msg = "Dev saves: " + std::to_string(r.ph) + " PH and " + std::to_string(r.st) + " ST story saves imported";
                    std::fprintf(stderr, "dev saves: %s -> PH %d, ST %d %s\n", zip.c_str(), r.ph, r.st, r.error.c_str());
                }
                if (!err.empty()) toast_msg = err;
            } else if (key == "check_updates") {
                start_update_check(true);
            } else if (key == "update_auto") {
                auto sh = ntr::suite_cfg::load_ini(shared_ini_path);
                sh["update_auto"] = (chosen == 1) ? "1" : "0";
                ntr::suite_cfg::save_ini(shared_ini_path, sh);
            } else if (key == "layout") {
                ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "layout",
                                                 chosen == 1 ? "top" : chosen == 2 ? "both" : "bottom");
            } else if (key == "renderer") {
                ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "renderer",
                                                 chosen == 0 ? "software" : chosen == 1 ? "opengl" : "compute");
            } else if (key == "scale") {
                static constexpr const char* kScales[] = {"2", "4", "6", "8"};
                ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "scale",
                                                 kScales[std::clamp(chosen, 0, 3)]);
            } else if (key == "wide") {
                ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "wide",
                                                 chosen != 0 ? "1" : "0");
                if (chosen == 1)
                    ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "wide_mode", "3");
                else if (chosen == 2)
                    ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "wide_mode", "1");
                else if (chosen == 3)
                    ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "wide_mode", "2");
            } else if (key == "language") {
                static constexpr const char* kLangs[] = {"auto", "ja", "en", "fr", "de", "it", "es"};
                ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "language",
                                                 kLangs[std::clamp(chosen, 0, 6)]);
            } else if (key == "slot") {
                ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, "slot",
                                                 std::to_string(std::clamp(chosen + 1, 1, 12)));
            } else if (!key.empty()) {
                ntr::suite_cfg::write_scoped_key(shared_ini_path, game_inis, settings_scope, key,
                                                 std::to_string(chosen));
            }
            continue;
        }
        if (act == ntr::launcher::Action::ControlsChanged) {
            for (size_t gi = 0; gi < games.size(); gi++) {  // (the vehicles' buttons: their own game's file)
                const std::string gid = games[gi].id;
                const int set = gid == "st" ? int(ntr::VehicleSet::Train) : gid == "ph" ? int(ntr::VehicleSet::Boat) : -1;
                if (set < 0) continue;
                const ntr::VehicleSet vs = ntr::VehicleSet(set);
                auto gcfg = ntr::suite_cfg::load_ini(game_inis[gi]);
                const std::string want = ntr::vehicle_binds_string(view.vehicle_binds[size_t(set)], vs);
                if (gcfg[ntr::vehicle_set_key(vs)] == want) continue;
                gcfg[ntr::vehicle_set_key(vs)] = want;
                ntr::suite_cfg::save_ini(game_inis[gi], gcfg);
            }
            {  // On foot: one map for every game, whatever the scope (shared.ini and each game's settings.ini)
                const std::pair<const char*, std::string> foot[] = {
                    {"pad_map", ntr::pad_map_string(view.buttons)},
                    {"key_map", ntr::key_map_string(view.buttons)},
                    {"blow_key", std::to_string(view.buttons.blow_key)},
                    {"lid_key", std::to_string(view.buttons.lid_key)}};
                auto sh = ntr::suite_cfg::load_ini(shared_ini_path);
                for (const auto& [k, v] : foot) sh[k] = v;
                ntr::suite_cfg::save_ini(shared_ini_path, sh);
                for (const auto& gp : game_inis) {
                    auto gc = ntr::suite_cfg::load_ini(gp);
                    for (const auto& [k, v] : foot) gc[k] = v;
                    ntr::suite_cfg::save_ini(gp, gc);
                }
            }
            continue;
        }
        if (act == ntr::launcher::Action::OpenFolder) {
            open_folder_in_os(active_dir);
            continue;
        }
        if (act == ntr::launcher::Action::ReportBug) {
            const fs::path rom = kept_rom(active_dir, active_desc);
            const auto get_cfg = [&](const char* k, const char* def) {
                auto it = active_merged.find(k);
                return it != active_merged.end() && !it->second.empty() ? it->second : std::string(def);
            };
            ntr::BugReportInfo info{
                active_dir,
                "none",
                "(no ROM yet)",
                "-",
                get_cfg("renderer", "compute") + " " + get_cfg("scale", "4") + "x",
            };
            if (!rom.empty()) {
                const std::vector<uint8_t> bytes = read_bytes(rom);
                const ntr::Sha1Digest digest = ntr::sha1(bytes);
                const ntr::KnownRom* k = ntr::find_known_rom(digest);
                info.rom_sha1 = ntr::to_hex(digest);
                info.rom_code = k && k->game_code ? k->game_code
                                : bytes.size() >= 16 ? std::string(reinterpret_cast<const char*>(&bytes[12]), 4) : "?";
                info.rom_release = k && k->description ? k->description : "(unknown ROM)";
            }
            std::string err;
            const fs::path report = ntr::write_bug_report(info, err);
            if (!report.empty()) ntr::open_bug_report(report, info, err);
            if (!err.empty()) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Bug report", err.c_str(), nullptr);
            }
            continue;
        }
        if (act == ntr::launcher::Action::ImportLegacy) {
            const fs::path legacy = legacy_pc_data_dir(active_desc);
            if (copy_legacy_install(legacy, active_dir)) {
                const fs::path rom = kept_rom(active_dir, active_desc);
                if (!rom.empty()) {
                    build_game_with_progress(win, view, active_desc, active_dir, rom,
                                             active_dir / "game" / module_filename(active_desc), exe_id);
                }
                toast_msg = "Legacy saves imported";
            }
            continue;
        }
        if (act == ntr::launcher::Action::Uninstall) {
            const SDL_MessageBoxButtonData buttons[] = {
                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Uninstall (keep saves)"},
            };
            const std::string msg = "Remove ROM and built game for " + std::string(active_desc.title) +
                                    "?\n\nYour saves and save states in " + u8(active_dir) + " will be kept.";
            SDL_MessageBoxData mbd{};
            mbd.flags = SDL_MESSAGEBOX_WARNING;
            mbd.title = "Uninstall game";
            mbd.message = msg.c_str();
            mbd.numbuttons = 2;
            mbd.buttons = buttons;
            int btn = 0;
            if (SDL_ShowMessageBox(&mbd, &btn) && btn == 1) {
                fs::remove_all(active_dir / "rom", ec);
                fs::remove_all(active_dir / "game", ec);
                fs::remove_all(active_dir / "opt", ec);
                fs::remove_all(active_dir / "migrate", ec);
                toast_msg = std::string(active_desc.title) + " uninstalled";
            }
            continue;
        }
        if (act == ntr::launcher::Action::Install || act == ntr::launcher::Action::ChangeRom) {
            std::string err;
            std::string picked = view.dropped_rom_path;
            if (picked.empty()) picked = pick_rom_dialog(err);
            if (picked.empty()) {
                if (!err.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ROM selection", err.c_str(), nullptr);
                continue;
            }
            const std::vector<uint8_t> bytes = read_bytes(fs::u8path(picked));
            const auto [matched_game, known] = ntr::game::identify_rom(bytes);
            if (!matched_game || !known || !known->supported) {
                const std::string sha = bytes.empty() ? "(unreadable)" : ntr::to_hex(ntr::sha1(bytes));
                const std::string msg = "That file is not a supported Phantom Hourglass or Spirit Tracks ROM.\nSHA-1: " + sha;
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Unsupported ROM", msg.c_str(), nullptr);
                continue;
            }
            for (size_t i = 0; i < games.size(); i++) {
                if (std::strcmp(games[i].id, matched_game->id) == 0) {
                    selected = int(i);
                    break;
                }
            }
            const fs::path target_dir = data_root / "games" / matched_game->id;
            std::string code = known->game_code ? known->game_code : "";
            for (char& c : code) c = char(std::tolower(static_cast<unsigned char>(c)));
            const fs::path dst_rom = target_dir / "rom" / (code + ".nds");
            fs::remove_all(target_dir / "rom", ec);
            fs::create_directories(dst_rom.parent_path(), ec);
            fs::copy_file(fs::u8path(picked), dst_rom, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Copy failed", ec.message().c_str(), nullptr);
                continue;
            }
            if (build_game_with_progress(win, view, *matched_game, target_dir, dst_rom,
                                         target_dir / "game" / module_filename(*matched_game), exe_id)) {
                toast_msg = std::string(matched_game->title) + " is ready to play";
            }
            continue;
        }
        if (act == ntr::launcher::Action::Rebuild) {
            const fs::path rom = kept_rom(active_dir, active_desc);
            if (!rom.empty()) {
                if (build_game_with_progress(win, view, active_desc, active_dir, rom,
                                             active_dir / "game" / module_filename(active_desc), exe_id)) {
                    toast_msg = "Rebuilt " + std::string(active_desc.title);
                }
            }
            continue;
        }
        if (act == ntr::launcher::Action::Play || act == ntr::launcher::Action::Continue ||
            act == ntr::launcher::Action::LaunchTestState) {
            const fs::path rom = kept_rom(active_dir, active_desc);
            const fs::path mod = active_dir / "game" / module_filename(active_desc);
            const fs::path exe = find_runtime_exe(active_desc);
            if (exe.empty()) {
                const std::string msg = "Missing game runtime executable (" + exe_filename(active_desc.runtime_exe) +
                                        ") next to PhantomTracks.";
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Launch failed", msg.c_str(), nullptr);
                continue;
            }
            if (rom.empty()) continue;
            // "Build & Play": a ROM is kept but the game is not built yet (or its module is gone): build it first, as
            // Rebuild does, instead of starting the game without its module (it stops at once: "cannot load the game
            // module").
            if (!fs::is_regular_file(mod, ec)) {
                if (!build_game_with_progress(win, view, active_desc, active_dir, rom, mod, exe_id)) continue;
                toast_msg = std::string(active_desc.title) + " is ready to play";
            }
            std::string load_state_path;
            if (act == ntr::launcher::Action::LaunchTestState && view.selected_test_state >= 0 &&
                size_t(view.selected_test_state) < view.test_states.size()) {
                load_state_path = u8(active_dir / "teststates" / view.test_states[size_t(view.selected_test_state)]);
            }
            std::vector<std::string> args = {
                u8(rom),
                "--no-launcher",
                "--data-dir", u8(active_dir),
                "--module", u8(mod),
            };
            build_launch_args(args, active_merged, active_desc, unpaced_run,
                              act == ntr::launcher::Action::Continue, load_state_path);

            win.hide();
            spawn_and_wait(exe, args);
            win.show();
        }
    }

    SDL_Quit();
    return 0;
}
