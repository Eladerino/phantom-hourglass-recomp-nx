// The Legend of Zelda: Phantom Hourglass -- native recomp, the program (PC and Android).
//
// One window showing one DS screen at a time (the touch screen by default), scaled to fit at the DS's aspect ratio
// (black bars, never cropped). The mouse or a finger is the stylus. Microphone: hold M (or click the right stick) for
// generated noise, or N / BLOW for the bundled blow sample. Lid: hold C to close the DS. F1 or Esc opens the menu (PC);
// the Android app has its own (PhMenu).
// Save states: 12 slots in <data>/states (slot-NN.state, .png both screens when taken, .txt when); F5 saves to the slot
// chosen in the menu, F8 loads it. The cartridge save (the game's own saving) is never touched by them.
// Continue: quitting (and on the phone, going to the background) first writes a "resume" state (resume.state, .png,
// .txt in the same folder); --continue, the PC menu's Continue or F9 loads it. When the game saves itself later in a
// session the resume state is older than the save, so it is deleted (and written again at the next quit).
//
// The game runs on a thread of its own, which also draws, with OpenGL (gl_present.cpp; OpenGL ES on the phone): the
// runtime's GPU renderer (2x-8x) needs the context current on the thread that runs the game. The main thread handles
// the window, input, the menu's input and the save file. A phone without OpenGL ES 3.0 falls back to SDL's renderer
// on the main thread (software renderer only).
//
//   PhantomHourglass.exe <rom.nds> [--save-file F] [--data-dir D] [--input-script S] [--exit-after-frames N]
//                        [--fullscreen] [--unpaced] [--module M] [--read-only-save] [--renderer software|gpu|compute]
//                        [--scale 2|4|6|8] [--continue] [--wide] [--wide21] [--wide1610] [--textures pixels|smooth|sharp|xbr]
//                        [--fixes 0-3] [--language auto|en|fr|de|it|es] [--hd-text] [--setup] [--no-launcher]
//                        [--pad-mode auto|controller|touch] [--interpolate] [--fps-probe] [--gx-probe] [--gx-check] [--gx-dump-at-frame N]
//                        [--dev] [--load-state FILE] [--warp COURSE [MAP [ENTRANCE]]] [--join-screens]
// --dev (or dev=1 in settings.ini): the developer-only test state library on the menu's Dev category ("Jump to": the
// *.state files in the data folder's teststates/, each labelled by a .txt beside it or its file name). Never shown
// otherwise. --load-state FILE: loads that state as the game starts (a path, or a name in teststates/), for scripted
// tests; it needs no --dev. --warp COURSE [MAP [ENTRANCE]]: arms the developer warp (course id or internal name from
// zeldaret/ph docs/courses.md, e.g. 28 or dngn_flame): the first exit Link takes leads there (ph_warp.hpp); no --dev
// needed. The Dev category's "Warp to" rows do the same (with --dev).
// --join-screens (a test, off by default; join_screens=1 in settings.ini): two-screen 3D shown joined (ffcc_join_screens).
// --pad-mode: the Controls setting for this run (a scripted test starts from the defaults, Auto, which uses Button
// actions' pointer only while a controller is connected; controller: the script's D-pad and A drive the pointer).
// --interpolate: the 3D at 60 fps, blended between the game's 30 Hz scenes (runtime/src/gx_stream.cpp). The probes
// (testing, docs/TESTING.md) log how often a new 3D scene comes, how well consecutive scenes match and how many were
// interpolated or cut (--gx-probe), whether replaying a scene gives the real polygon list (--gx-check, which turns
// interpolation off), and write one scene's commands to gx_scene.txt (game data: keep it local).
// PC release builds (PH_PC_SETUP) open the launcher first (pc_launcher.cpp), unless a test, --continue or --no-launcher.
#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include <SDL3/SDL_main.h>  // (SDL's Android activity calls SDL_main in libmain.so)
#endif
#ifdef __SWITCH__
#include <switch.h>  // (hidGetTouchScreenStates: the touch ground truth, see the per-frame poll below)
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "cpu_info.hpp"
#include "cpu_threads.hpp"
#include "achievements.hpp"
#include "game_module.hpp"
#include "layout.hpp"
#include "log_file.hpp"
#include "ntr/rom.hpp"
#include "ntr/runtime.hpp"
#include "pad_input.hpp"
#include "perf_log.hpp"
#include "ph_stick.hpp"
#include "perf_hint.hpp"
#include "second_display.hpp"
#ifdef PH_PC_CLANG
#include "pc_optimizer.hpp"
#endif
// The PC data folder's name (%APPDATA%\PH-Recomp\<name>): test builds get their own (-DPH_DATA_NAME=...).
#ifndef PH_DATA_NAME
#define PH_DATA_NAME "PhantomHourglass"
#endif
#include "ph_hooks.hpp"
#include "ph_temple.hpp"
#include "ph_warp.hpp"
#include "ph_text.hpp"
#include "png.hpp"
#include "gl_present.hpp"
#include "button_map.hpp"
#include "ph_actions.hpp"
#include "ph_pad_hooks.hpp"
#ifndef __ANDROID__
#include "bug_report.hpp"
#include "menu.hpp"
#ifdef PH_PC_SETUP
#include <thread>

#include "embedded_toolchain.hpp"
#include "game_builder.hpp"
#include "pc_launcher.hpp"
#ifdef _WIN32
namespace ntr { std::string win_pick_rom(std::string& error); std::string win_exe_path(); }  // win_pick.cpp
#else
#include <unistd.h>
namespace ntr {
// The running program's path (Linux: /proc/self/exe; inside an AppImage, the program in its mounted image).
std::string win_exe_path() {
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    return n > 0 ? std::string(buf, size_t(n)) : std::string();
}
}  // namespace ntr
#endif
#endif
#endif

namespace fs = std::filesystem;
// Boot trace (Switch, Dec 5 2026 black-screen hang after the upstream merge): one stderr line per startup step
// between the title line and the "save:" line, so the last line names the step that never returned.
#ifdef __SWITCH__
// Written to its own file (opened, appended, closed per step), not stderr: stderr goes through the log pipe
// after ntr::log::start, which is itself a suspect.
#define PH_BOOT_STEP(what)                                                              \
    do {                                                                                \
        if (FILE* ph_boot_f = std::fopen("sdmc:/switch/ph-recomp/boot.txt", "a")) {     \
            std::fprintf(ph_boot_f, "[boot] %llu ms %s\n", (unsigned long long)SDL_GetTicks(), what); \
            std::fclose(ph_boot_f);                                                     \
        }                                                                               \
    } while (0)
#else
#define PH_BOOT_STEP(what) ((void)0)
#endif
using ntr::Layout;

namespace {

#ifdef PH_BUILD_LABEL
constexpr char kTitle[] = "The Legend of Zelda: Phantom Hourglass - " PH_BUILD_LABEL;
#else
constexpr char kTitle[] = "The Legend of Zelda: Phantom Hourglass";
#endif
constexpr int kW = 256, kH = 192;
constexpr double kFrameSeconds = 560190.0 / 33513982.0;  // one DS frame (59.8261 Hz)
constexpr int kScales[] = {2, 4, 6, 8};
constexpr int kSlots = 12;  // save state slots
constexpr int kWideExtra = 43;  // widescreen (a test): 256 + 2 x 43 = 342 pixels across 192, about 16:9
constexpr int kUltraWideExtra = 96;  // 256 + 2 x 96 = 448 pixels across 192, 21:9
constexpr int kWide1610Extra = 26;  // 256 + 2 x 26 = 308 pixels across 192, 16:10 (Steam Deck, tablets)
// Phantom Hourglass's Menu button on the touch screen (DS pixels, the HUD's bottom band, at the left): a gamepad's
// Start taps it, since the game opens its menu only by touch (issue #24).
constexpr int kMenuButtonX = 20, kMenuButtonY = 182;
constexpr int kDebugSlot = 97;  // the developer debug state (debug.state: the menu's Debug save / load)
constexpr int kTestSlot = 98;  // (load_slot_ while a developer test state loads: not a file slot)
constexpr int kResumeSlot = 99;  // the state written at quit, for Continue (resume.*)
// Migrate (PC launcher): a save state made with another ROM of this game, opened with that ROM (migrate\).
struct Migration {
    int slot = 0;  // 0: none
    fs::path rom, module;
};
constexpr uint64_t kResumeStaleFrames = 1800;  // a cartridge save after this much play makes the resume state old

// ---- save state slots: <dir>/slot-NN.state, .png (both screens, 256 x 384) and .txt (when, "MM-DD HH:MM") ----------
fs::path slot_file(const fs::path& dir, int slot, const char* ext) {
    char name[32];
    if (slot == kResumeSlot) std::snprintf(name, sizeof name, "resume.%s", ext);
    else if (slot == kDebugSlot) std::snprintf(name, sizeof name, "debug.%s", ext);
    else std::snprintf(name, sizeof name, "slot-%02d.%s", slot, ext);
    return dir / name;
}

// When the resume state was written ("" = there is none).
std::string resume_time(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(slot_file(dir, kResumeSlot, "state"), ec)) return {};
    std::ifstream f(slot_file(dir, kResumeSlot, "txt"));
    std::string t;
    if (!std::getline(f, t) || t.empty()) t = "saved";
    return t;
}

// When each slot was saved ("" = empty).
[[maybe_unused]] std::array<std::string, kSlots> slot_times(const fs::path& dir) {  // (the PC menu)
    std::array<std::string, kSlots> t;
    for (int i = 0; i < kSlots; i++) {
        std::error_code ec;
        if (!fs::exists(slot_file(dir, i + 1, "state"), ec)) continue;
        std::ifstream f(slot_file(dir, i + 1, "txt"));
        if (!std::getline(f, t[size_t(i)]) || t[size_t(i)].empty()) t[size_t(i)] = "saved";
    }
    return t;
}

std::vector<uint8_t> read_file(const fs::path& p) {
    // One sized read in large chunks. (The old istreambuf_iterator copy went byte by byte through the
    // stream's small buffer and grew the vector as it went: on Switch that made the ~64 MB ROM read
    // from SD take ~11 s at boot.)
#ifdef _WIN32
    std::FILE* f = _wfopen(p.c_str(), L"rb");  // (wide path: non-ASCII folders on Windows)
#else
    std::FILE* f = std::fopen(p.c_str(), "rb");
#endif
    if (!f) return {};
    std::vector<uint8_t> out;
    if (std::fseek(f, 0, SEEK_END) == 0) {
        const long size = std::ftell(f);
        if (size > 0 && std::fseek(f, 0, SEEK_SET) == 0) {
            out.resize(size_t(size));
            constexpr size_t kChunk = size_t(4) << 20;
            size_t done = 0;
            while (done < out.size()) {
                const size_t want = std::min(kChunk, out.size() - done);
                const size_t got = std::fread(out.data() + done, 1, want, f);
                if (got == 0) break;
                done += got;
            }
            out.resize(done);
        }
    }
    std::fclose(f);
    return out;
}

// Writes through a temporary file, so a crash mid-write never leaves a half-written save.
bool write_file_atomic(const fs::path& p, const std::vector<uint8_t>& data) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = p.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        if (!f) return false;
    }
    // Horizon refuses to rename over an existing file, so the first save (no destination yet) worked and every
    // later save failed. Remove the old file only after the new one is fully written and closed, so a crash
    // before this point still leaves the old save intact. (The destination may not exist yet: ignore that.)
    std::error_code rec;
    fs::remove(p, rec);
    fs::rename(tmp, p, ec);
    return !ec;
}

// ---- firmware language (DS UserData.Settings bits 0..2): -1 auto (system locale, else English) ---------------------
constexpr int kLangAuto = -1;
constexpr int kLangJa = 0, kLangEn = 1, kLangFr = 2, kLangDe = 3, kLangIt = 4, kLangEs = 5;

// Parses "auto", ISO-639 codes ("en", "fr", "es", "ja", "de", "it"), full names or DS codes 0-5; returns -2 if unknown.
int parse_language(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) start++;
    s.erase(0, start);
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (s == "auto") return kLangAuto;
    if (s == "ja" || s == "jp" || s == "japanese" || s == "0") return kLangJa;
    if (s == "en" || s == "english" || s == "1") return kLangEn;
    if (s == "fr" || s == "french" || s == "2") return kLangFr;
    if (s == "de" || s == "german" || s == "3") return kLangDe;
    if (s == "it" || s == "italian" || s == "4") return kLangIt;
    if (s == "es" || s == "spanish" || s == "5") return kLangEs;
    return -2;
}

const char* language_name(int lang) {
    switch (lang) {
        case kLangAuto: return "auto";
        case kLangJa: return "ja";
        case kLangEn: return "en";
        case kLangFr: return "fr";
        case kLangDe: return "de";
        case kLangIt: return "it";
        case kLangEs: return "es";
        default: return "en";
    }
}

uint8_t resolve_language(int lang, bool europe) {
    if (lang >= 0 && lang <= 5) return uint8_t(lang);
    int count = 0;
    if (SDL_Locale** locales = SDL_GetPreferredLocales(&count)) {
        int picked = -1;
        for (int i = 0; i < count && locales[i] && picked < 0; i++) {
            if (!locales[i]->language) continue;
            const int code = parse_language(locales[i]->language);
            // Pick the first preferred locale carried by this release: AZEE (USA) has EN/FR/ES; AZEP (Europe) adds DE/IT.
            if (code == kLangEn || code == kLangFr || code == kLangEs || (europe && (code == kLangDe || code == kLangIt)))
                picked = code;
        }
        SDL_free(locales);
        if (picked >= 0) return uint8_t(picked);
    }
    return uint8_t(kLangEn);
}

// ---- the developer test state library: teststates/*.state in the data folder -------------------------------------
// Each state's label: the first line of a .txt of the same name beside it, else the file name. Sorted by file name.
struct TestState {
    fs::path file;
    std::string label;
};

std::vector<TestState> list_test_states(const fs::path& data_dir) {
    std::vector<TestState> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(data_dir / "teststates", ec)) {
        if (!e.is_regular_file(ec) || e.path().extension() != ".state") continue;
        TestState t{e.path(), e.path().stem().string()};
        fs::path txt = e.path();
        txt.replace_extension(".txt");
        if (std::ifstream f(txt); f) {
            std::string line;
            if (std::getline(f, line) && !line.empty()) {
                if (line.back() == '\r') line.pop_back();
                if (!line.empty()) t.label = line;
            }
        }
        out.push_back(std::move(t));
    }
    std::sort(out.begin(), out.end(), [](const TestState& a, const TestState& b) { return a.file < b.file; });
    return out;
}
// melonDS (engine/third_party/CMakeLists.txt): two-screen 3D shown joined (a projection offset clamp; Spirit Tracks')
extern "C" int ffcc_join_screens;

// ---- settings.ini: a few key=value lines --------------------------------------------------------------------------
struct Settings {
    Layout layout = Layout::Bottom;
    bool fullscreen = false;
    bool smooth = false;  // linear filtering instead of sharp pixels
    bool fps = false;
    bool gpu = true;      // the GPU renderer
    bool compute = true;  // with gpu: melonDS's compute-shader renderer (OpenGL 4.3 / GLES 3.1+)
#ifdef __SWITCH__
    // (Switch: deko3d's internal resolution, 1-4, saved as deko_scale: a settings.ini written before deko3d
    // could upscale holds the PC's scale=4, which must not turn into 4x on the console.)
    int scale = 1;
#else
    int scale = 4;        // its internal resolution
#endif
    int slot = 1;         // the save state slot chosen (1-12)
    int fps_corner = 1;   // the FPS counter's corner of the picture (0 top left, 1 top right, 2 bottom left, 3 bottom right)
    bool stretch = false; // the picture stretched over the whole window (else the DS's shape, with bars)
    // The analog stick moves Link (a gamepad's left stick, the phone's on-screen stick). On Switch it is on by
    // default: there is no keyboard to open the menu with, so a fresh install would otherwise have no way to move
    // Link with the left stick at all. The menu row still lets the player pick D-pad mode; a saved settings.ini
    // (stick=0 or stick=1) always wins over this default.
#ifdef __SWITCH__
    bool stick = true;
#else
    bool stick = false;
#endif
    bool wide = false;    // widescreen, 16:9 (a test; GPU and Compute renderers)
    int wide_mode = 1;    // 1: 16:9, 2: 21:9, 3: 16:10
    int textures = 0;     // the 3D's textures with the GPU renderer: 0 the DS's pixels, 1 smooth, 2 sharp, 3 xBR
    int fixes = 0;        // 3D fixes, bits: 1 fewer seams (GPU renderer's better polygons), 2 stable textures (no warp)
    int language = kLangAuto;  // DS firmware language: -1 auto (system locale), 0-5 explicit DS code
    bool hd_text = false; // render OBJ dialogue text with an embedded vector TrueType font
    bool interp = false;  // 3D at 60 fps: the game's 30 fps 3D blended (a test; one frame more latency)
    bool subtitles = false; // mirror top screen dialogue text as a styled balloon on touch screen
    bool frame_time = false;  // log a per-frame time split every 60 frames (a flight toggle, not a menu row)
    bool deko_diag = false;   // deko3d's bring-up [diag] lines and frame dumps (a flight toggle, not a menu row; Switch)
    bool gx_probe = false;     // log the gx-probe scene-match stats and the gx-interp counts every 60 frames
                               // (a flight toggle, not a menu row; the gx-interp line needs interpolate on too).
    bool trace_files = false;  // log "frame N: cart read <offset> <file>" each time the cart read moves to another
                               // ROM file (a flight toggle, not a menu row: names the file behind an event burst).
    bool arm7_pc = false;      // log where the ARM7 executes and ARM9 stores into ARM7 code every 60 frames
                               // (a flight toggle, not a menu row; the JIT-safety measurement, interpreter builds).
    int sync_after_frame = 1200;  // keep melonDS's 64 until this frame (the boot handshakes need it), then sync_cycles
    int sync_cycles = 256;     // the CPU sync interval in system cycles (64 = melonDS; 256 soaked clean on Switch,
                               // 1024 crashed at the title, Opt 3b/K/L flights)
    bool arm7_idle = true;     // skip proven ARM7 polling loops to the end of their slice (arm7_idle.hpp; logs
                               // "arm7-idle:" every 600 frames; pays off with sync_cycles 256, not at 64)
    int rtc_batch = 32;        // RTC ticks per melonDS event (1 = melonDS; fewer ARM7 slices)
    int spu_batch = 8;         // SPU samples per melonDS event (1 = melonDS; 8 = 0.24 ms)
    bool present_thread = true;   // present on the presenter thread (opt12, default on since opt13; Switch, a flight toggle, not a menu
                                  // row): draw() splits into prepare (game thread) + render (presenter thread),
                                  // one frame in flight, and the deko fence wait moves to the presenter.
    bool present_zerocopy = false;  // the opt15 spike's zero-copy present (Switch, a flight toggle, not a menu row): the deko
                                    // swapchain presents the screens directly (needs present_thread); menu, HD text,
                                    // subtitles, thumbnails and toasts are NOT drawn in this mode.
    bool spi_instant = true;   // touchscreen/mic SPI bytes complete at once
    bool mic_fast = true;      // the silent mic sampler runs natively (ARM7 timer IRQ masked)
    bool arm7_hot = false;     // log where the interpreted ARM7 spends its time (sampled PCs) every 600 frames
                               // (a flight toggle, not a menu row; arm7_hot_probe.hpp).
    bool gyro = true;          // aim the touch cursor with the controller gyro while it is on (a flight toggle,
                               // not a menu row: 0 forces stick-only; the sensor is read only while cursor_active).
    int pad_mode = 0;      // the Controls: 0 Auto, 1 Controller, 2 Touch (menu.hpp)
    bool pad_play = true;  // Button actions: Link's sword, roll and talk on the buttons (ph_actions.hpp)
    ntr::ButtonMap buttons = ntr::default_button_map();  // the pad editor's map (button_map.hpp)
    bool perf_log = false;  // developer option: the frame timing log in log.txt too (perf_log.hpp)
    bool dev = false;       // developer only, by hand (dev=1): the test state library on the menu (--dev for one run)
    bool join_screens = false;  // a test, off by default: two-screen 3D joined as in Spirit Tracks (join_screens=1)
};

Settings load_settings(const fs::path& p) {
    Settings s;
    std::ifstream f(p);
    std::string line;
    while (std::getline(f, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "layout") s.layout = v == "top" ? Layout::Top : v == "both" ? Layout::Both : Layout::Bottom;
        else if (k == "fullscreen") s.fullscreen = v == "1";
        else if (k == "smooth") s.smooth = v == "1";
        else if (k == "fps") s.fps = v == "1";
        else if (k == "renderer") s.gpu = v == "gpu" || v == "compute", s.compute = v == "compute";
#ifdef __SWITCH__
        // (Switch has no compute renderer: "compute" (the PC default, or a file a PC build wrote) means
        // the GPU one, deko3d. Left as compute, apply_video fell back to Software and the menu then
        // greyed GPU out for the whole run as a failed GPU renderer.)
        if (k == "renderer") s.compute = false;
#endif
#ifdef __SWITCH__
        else if (k == "deko_scale") s.scale = std::atoi(v.c_str());
#else
        else if (k == "scale") s.scale = std::atoi(v.c_str());
#endif
        else if (k == "slot") s.slot = std::clamp(std::atoi(v.c_str()), 1, kSlots);
        else if (k == "fps_corner") s.fps_corner = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "stretch") s.stretch = v == "1";
        else if (k == "stick") s.stick = v == "1";
        else if (k == "wide") s.wide = v == "1";
        else if (k == "wide_mode") s.wide_mode = std::clamp(std::atoi(v.c_str()), 1, 3);
        else if (k == "textures") s.textures = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "fixes") s.fixes = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "language") {
            const int parsed = parse_language(v);
            if (parsed >= kLangAuto) s.language = parsed;
        }
        else if (k == "hd_text") s.hd_text = v == "1";
        else if (k == "interpolate") s.interp = v == "1";
        else if (k == "perf_log") s.perf_log = v == "1";
        else if (k == "dev") s.dev = v == "1";
        else if (k == "join_screens") s.join_screens = v == "1";
        else if (k == "subtitles") s.subtitles = v == "1";
        else if (k == "gx_probe") s.gx_probe = v == "1";
        else if (k == "deko_diag") s.deko_diag = v == "1";
        else if (k == "trace_files") s.trace_files = v == "1";
        else if (k == "arm7_pc") s.arm7_pc = v == "1";
        else if (k == "arm7_hot") s.arm7_hot = v == "1";
        else if (k == "arm7_idle") s.arm7_idle = v == "1";
        else if (k == "spi_instant") s.spi_instant = v == "1";
        else if (k == "rtc_batch") s.rtc_batch = std::clamp(std::atoi(v.c_str()), 1, 64);
        else if (k == "present_thread") s.present_thread = v == "1";
        else if (k == "present_zerocopy") s.present_zerocopy = v == "1";
        else if (k == "spu_batch") s.spu_batch = std::clamp(std::atoi(v.c_str()), 1, 32);
        else if (k == "mic_fast") s.mic_fast = v == "1";
        else if (k == "sync_cycles") s.sync_cycles = std::clamp(std::atoi(v.c_str()), 16, 4096);
        else if (k == "sync_after_frame") s.sync_after_frame = std::max(0, std::atoi(v.c_str()));
        else if (k == "frame_time") s.frame_time = v == "1";  // (was saved but never loaded)
        else if (k == "gyro") s.gyro = v == "1";
        else if (k == "pad_play") s.pad_play = v == "1";
        else if (k == "pad_mode") s.pad_mode = std::clamp(std::atoi(v.c_str()), 0, 2);
        else if (k == "pad_map") ntr::parse_pad_map(v, s.buttons);
        else if (k == "key_map") ntr::parse_key_map(v, s.buttons);
    }
#ifdef __SWITCH__
    if (s.scale < 1 || s.scale > 4) s.scale = 1;
#else
    if (std::find(std::begin(kScales), std::end(kScales), s.scale) == std::end(kScales)) s.scale = 4;
#endif
    return s;
}

void save_settings(const fs::path& p, const Settings& s) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::trunc);
    f << "# Phantom Hourglass recomp settings\n";
    f << "layout=" << (s.layout == Layout::Top ? "top" : s.layout == Layout::Both ? "both" : "bottom") << "\n";
    f << "fullscreen=" << (s.fullscreen ? 1 : 0) << "\n";
    f << "smooth=" << (s.smooth ? 1 : 0) << "\n";
    f << "fps=" << (s.fps ? 1 : 0) << "\n";
    f << "renderer=" << (s.gpu ? (s.compute ? "compute" : "gpu") : "software") << "\n";
#ifdef __SWITCH__
    f << "deko_scale=" << s.scale << "\n";
#else
    f << "scale=" << s.scale << "\n";
#endif
    f << "slot=" << s.slot << "\n";
    f << "fps_corner=" << s.fps_corner << "\n";
    f << "stretch=" << (s.stretch ? 1 : 0) << "\n";
    f << "stick=" << (s.stick ? 1 : 0) << "\n";
    f << "wide=" << (s.wide ? 1 : 0) << "\n";
    f << "wide_mode=" << s.wide_mode << "\n";
    f << "textures=" << s.textures << "\n";
    f << "fixes=" << s.fixes << "\n";
    f << "language=" << language_name(s.language) << "\n";
    f << "hd_text=" << (s.hd_text ? 1 : 0) << "\n";
    f << "interpolate=" << (s.interp ? 1 : 0) << "\n";
    f << "perf_log=" << (s.perf_log ? 1 : 0) << "\n";
    f << "subtitles=" << (s.subtitles ? 1 : 0) << "\n";
    f << "frame_time=" << (s.frame_time ? 1 : 0) << "\n";
    f << "deko_diag=" << (s.deko_diag ? 1 : 0) << "\n";
    f << "gx_probe=" << (s.gx_probe ? 1 : 0) << "\n";
    f << "trace_files=" << (s.trace_files ? 1 : 0) << "\n";
    f << "arm7_pc=" << (s.arm7_pc ? 1 : 0) << "\n";
    f << "arm7_hot=" << (s.arm7_hot ? 1 : 0) << "\n";
    f << "arm7_idle=" << (s.arm7_idle ? 1 : 0) << "\n";
    f << "spi_instant=" << (s.spi_instant ? 1 : 0) << "\n";
    f << "rtc_batch=" << s.rtc_batch << "\n";
    f << "spu_batch=" << s.spu_batch << "\n";
    f << "present_thread=" << (s.present_thread ? 1 : 0) << "\n";
    f << "present_zerocopy=" << (s.present_zerocopy ? 1 : 0) << "\n";
    f << "mic_fast=" << (s.mic_fast ? 1 : 0) << "\n";
    f << "sync_cycles=" << s.sync_cycles << "\n";
    f << "sync_after_frame=" << s.sync_after_frame << "\n";
    f << "gyro=" << (s.gyro ? 1 : 0) << "\n";
    f << "pad_play=" << (s.pad_play ? 1 : 0) << "\n";
    f << "pad_mode=" << s.pad_mode << "\n";
    f << "pad_map=" << ntr::pad_map_string(s.buttons) << "\n";
    f << "key_map=" << ntr::key_map_string(s.buttons) << "\n";
    if (s.dev) f << "dev=1\n";  // (developer only: written back only when set by hand)
    if (s.join_screens) f << "join_screens=1\n";  // (a test: written back only when set)
}

ntr::VideoSettings video_for(const Settings& s) {
    ntr::VideoSettings v;
#ifdef __SWITCH__
    // (Switch: the GPU slot is the deko3d backend, not OpenGL — the GL renderers are not built here.
    // Compute stays mapped to Compute, which apply_video then forces to Software exactly as today.)
    v.renderer = !s.gpu ? ntr::Renderer::Software : s.compute ? ntr::Renderer::Compute : ntr::Renderer::Deko;
#else
    v.renderer = !s.gpu ? ntr::Renderer::Software : s.compute ? ntr::Renderer::Compute : ntr::Renderer::OpenGL;
#endif
    v.scale = s.gpu ? s.scale : 1;
#ifdef __ANDROID__
    if (s.compute) v.scale = std::min(v.scale, 4);  // (its tile memory at 6x: some 300 MB of a phone's graphics memory)
#endif
    v.wide_extra = !s.gpu || !s.wide ? 0 : s.wide_mode == 2 ? kUltraWideExtra : s.wide_mode == 3 ? kWide1610Extra : kWideExtra;
    v.hud_edges = v.wide_extra > 0;  // the HUD at the wide picture's edges (touches on it are mapped back: to_ds)
    v.hud_sides = v.hud_edges;       // (the rupee count with its icon, the menu bar with the Menu button)
    v.hud_profile.hearts_top_left = true;  // (the Menu button at the left)
    v.texture_smoothing = s.textures == 1 ? ntr::TextureSmoothing::Smooth
                          : s.textures == 2 ? ntr::TextureSmoothing::Sharp
                          : s.textures == 3 ? ntr::TextureSmoothing::Xbr : ntr::TextureSmoothing::Off;
    v.better_polygons = (s.fixes & 1) != 0;  // (seams between polygons in upscaled 3D)
    v.deko_diag = s.deko_diag;
    v.present_thread = s.present_thread;  // (opt12: deko3d's fence wait moves to the presenter thread)
    v.present_zerocopy = s.present_zerocopy;  // (opt15 spike: the zero-copy swapchain present)
    v.stable_textures = (s.fixes & 2) != 0;  // (textures the DS bends with the view, smeared)
    v.interpolate = s.interp;  // (3D at 60 fps: the geometry engine blends scenes; needs no GPU
                               // renderer — apply_video creates gx::Streams for it regardless of renderer.
                               // display_rate stays off on Switch: it needs a GL renderer.)
    return v;
}

// ---- --input-script: scripted input and screenshots for unattended tests --------------------------------------------
//   <frame> press A+Up [frames]   <frame> touch x,y [frames]   <frame> blow [frames]   <frame> shot file.png
//   <frame> savestate N   <frame> loadstate N   <frame> quit
struct ScriptStep {
    uint64_t frame = 0, frames = 4;
    uint32_t buttons = 0;
    int tx = -1, ty = -1;
    std::string shot;
    bool quit = false;
    bool blow = false;  // the microphone hears blowing
    int save_slot = 0, load_slot = 0;  // savestate N / loadstate N
};

uint32_t button_bit(std::string name) {
    for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
    static const std::map<std::string, uint32_t> kBits = {
        {"a", ntr::KeyA}, {"b", ntr::KeyB}, {"x", ntr::KeyX}, {"y", ntr::KeyY}, {"l", ntr::KeyL}, {"r", ntr::KeyR},
        {"start", ntr::KeyStart}, {"select", ntr::KeySelect}, {"up", ntr::KeyUp}, {"down", ntr::KeyDown},
        {"left", ntr::KeyLeft}, {"right", ntr::KeyRight}};
    const auto it = kBits.find(name);
    return it == kBits.end() ? 0 : it->second;
}

bool load_script(const fs::path& p, std::vector<ScriptStep>& out, std::string& error) {
    std::ifstream f(p);
    if (!f) return error = "cannot read " + p.string(), false;
    std::string line;
    int n = 0;
    while (std::getline(f, line)) {
        n++;
        if (const auto h = line.find('#'); h != std::string::npos) line.erase(h);
        std::istringstream ss(line);
        ScriptStep s;
        std::string cmd, arg;
        if (!(ss >> s.frame)) continue;
        ss >> cmd;
        if (cmd == "quit") {
            s.quit = true;
        } else if (cmd == "blow") {
            s.blow = true;
            uint64_t frames;
            if (ss >> frames) s.frames = frames;
        } else if (cmd == "savestate" || cmd == "loadstate") {
            int slot = 0;
            if (!(ss >> slot) || slot < 1 || slot > kSlots)
                return error = p.string() + ":" + std::to_string(n) + ": " + cmd + " needs a slot 1-12", false;
            (cmd == "savestate" ? s.save_slot : s.load_slot) = slot;
        } else if (cmd == "shot") {
            std::getline(ss >> std::ws, s.shot);
        } else if (cmd == "press" || cmd == "touch") {
            ss >> arg;
            if (cmd == "press") {
                std::stringstream parts(arg);
                std::string b;
                while (std::getline(parts, b, '+')) {
                    const uint32_t bit = button_bit(b);
                    if (!bit) return error = p.string() + ":" + std::to_string(n) + ": unknown button " + b, false;
                    s.buttons |= bit;
                }
            } else if (std::sscanf(arg.c_str(), "%d,%d", &s.tx, &s.ty) != 2) {
                return error = p.string() + ":" + std::to_string(n) + ": touch needs x,y", false;
            }
            uint64_t frames;
            if (ss >> frames) s.frames = frames;
        } else {
            return error = p.string() + ":" + std::to_string(n) + ": unknown step " + cmd, false;
        }
        out.push_back(s);
    }
    return true;
}

// ---- what the main thread and the game thread share ---------------------------------------------------------------
struct Shared {
    // Input, written by the main thread.
    std::atomic<uint32_t> held{0};
    std::atomic<uint32_t> pressed{0};  // went down since the game thread last took them (taps shorter than a frame)
    std::atomic<bool> touching{false};
    std::atomic<int> touch_x{0}, touch_y{0};
    std::atomic<bool> cursor_on{false};  // the gamepad touch cursor is on and the menu is closed (L3 toggles it)
    std::atomic<int> cursor_x{128}, cursor_y{96};  // where it is, DS pixels (0-255, 0-191)
    std::atomic<bool> fast_forward{false};
    std::atomic<bool> join_screens{false};  // two-screen 3D joined (ffcc_join_screens): a test, off by default
    std::atomic<bool> blow{false};  // the player's "blow into the mic" input is held
    std::atomic<bool> blow_sample{false};
    std::atomic<bool> stick_on{false};       // the analog stick moves Link (ph_stick.hpp)
    std::atomic<bool> pad_play{false};       // the buttons act (ph_actions.hpp): on, and the ROM not patched
    std::atomic<int> stick_x{0}, stick_y{0};  // where it is, -1000..1000 (y down)
    std::atomic<int> pointer_stick_x{0}, pointer_stick_y{0};  // the stick for the pointer (always, -1000..1000)
    // Button actions' pointer is up (ph_actions.hpp): with the top screen alone shown, the touch screen is shown
    // instead meanwhile (the pointer is there), and the top one again after - one screen, a controller, the whole game.
    std::atomic<bool> pointer_shown{false};
    std::atomic<bool> pad_connected{false};
    std::atomic<int> pad_mode{0};  // the Controls setting: 0 Auto, 1 Controller (always the pointer), 2 Touch (never)  // a controller is connected (the pointer is drawn only then, or once used)
    // Widescreen as drawn: the extra pixels each side of the wide screen (0: none), and its layer (0 top, 1 bottom).
    std::atomic<int> wide_extra{0}, wide_layer{1};
    std::mutex hud_mutex;  // the HUD clusters moved to the edges in the frame shown (ntr::to_ds)
    std::array<ntr::HudMove, 32> hud{};
    int hud_count = 0;
    std::atomic<bool> quit{false};
    std::atomic<bool> paused{false};  // the app is in the background (Android): the game waits
    std::atomic<bool> resume_done{false};  // the resume state asked for at quit / going to the background is written (or failed)
    std::atomic<bool> background_event{false}, foreground_event{false};

    // The last finished frame from the software renderer, both screens stacked (top, then bottom).
    std::mutex frame_mutex;
    std::vector<uint32_t> frame = std::vector<uint32_t>(size_t(kW) * kH * 2, 0xFF000000u);
    bool frame_new = false;

    // What the game thread draws (PC): the screens shown, the filter, the menu; and the renderer asked for.
    std::mutex view_mutex;
    Settings view;
    bool menu_open = false;
    bool europe = false;
    bool rom_patched = false;  // (the menu says why Button actions are off)
    int menu_selected = 0;
    int menu_page = 0;
    int menu_category = 0;
    int menu_capture = -1;     // (the pad editor)
    int menu_bind_focus = 0;
    int menu_ach_filter = 0;
    int menu_ach_scroll = 0;
    bool menu_ach_reset_confirm = false;
    bool video_dirty = false;
    ph::Achievements achievements;
    std::atomic<bool> gpu_failed{false};  // the GPU renderer could not start
    std::atomic<bool> compute_failed{false};  // the compute renderer was asked for and cannot run (the OpenGL one does)
    std::atomic<int> gl_display{0};       // 1: the game thread draws with OpenGL; -1: it cannot (phone fallback)
    std::atomic<bool> shot_request{false};
    fs::path shot_dir;

    // Save states: a slot to save to or load (1-12, 0 none), asked for by the main thread or the phone's menu; a line
    // of text shown over the game for a moment ("Saved to slot 3"); a count of changes to the slots' files.
    std::atomic<int> state_save{0}, state_load{0};
    fs::path state_dir;
    // A test state to load (developer: the menu's Jump to, or --load-state), by the main thread; empty: none.
    std::mutex test_state_mutex;
    fs::path test_state_load;
    // The menu's developer rows (dev, the test states, debug, warp) as the main thread last built them: the game
    // thread draws the menu from its own state, which has none of them.
#ifndef __ANDROID__
    std::mutex dev_menu_mutex;
    ntr::MenuState dev_menu{};
#endif
    // Developer debug (menu.hpp): the overlay and its fixed lines (ROM, build), the speed, the pause and frame advance.
    std::atomic<bool> debug_overlay{false}, debug_hold{false}, debug_step{false};
    std::atomic<int> debug_speed{0};
    std::string debug_about;  // (set before the game thread starts)
    std::mutex note_mutex;
    std::string note;
    uint64_t note_until = 0;
    std::atomic<int> states_version{0};
    void say(const std::string& text, uint64_t ms = 2500) {
        std::fprintf(stderr, "state: %s\n", text.c_str());
        std::lock_guard<std::mutex> lock(note_mutex);
        note = text;
        note_until = SDL_GetTicks() + ms;
    }
    std::string current_note() {
        std::lock_guard<std::mutex> lock(note_mutex);
        return SDL_GetTicks() < note_until ? note : std::string();
    }

    // The cartridge save memory as the game last wrote it.
    std::mutex save_mutex;
    std::vector<uint8_t> save;
    bool save_dirty = false;
    bool save_backup_pending = false;  // a state was loaded: the file is kept once before the game's next save

    std::atomic<int> started{0};  // 1: the game is running; -1: it could not start (start_error)
    std::string start_error;
    std::atomic<bool> game_done{false};
    int exit_code = 0;
};

#ifdef __ANDROID__
// SDL's Android application lifecycle events are delivered to event watches, not the SDL_PollEvent queue.
bool SDLCALL watch_android_lifecycle(void* userdata, SDL_Event* event) {
    auto& shared = *static_cast<Shared*>(userdata);
    switch (event->type) {
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
        case SDL_EVENT_DID_ENTER_BACKGROUND:
            if (!shared.paused.exchange(true)) shared.resume_done = false;
            shared.background_event = true;
            std::fprintf(stderr, "android: lifecycle background event %u\n", unsigned(event->type));
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            shared.foreground_event = true;
            shared.paused = false;
            std::fprintf(stderr, "android: lifecycle foreground event\n");
            break;
        default:
            break;
    }
    return true;
}
#endif

class Host final : public ntr::Host {
public:
    Host(Shared& s, SDL_Window* window, SDL_AudioStream* audio, std::vector<ScriptStep> script, uint64_t exit_after,
         bool unpaced)
        : s_(s), window_(window), audio_(audio), script_(std::move(script)), exit_after_(exit_after), unpaced_(unpaced) {}

    void attach(ntr::Runtime* rt) { rt_ = rt; }
    // Continue: load the resume state as soon as the game runs. `resume`: write one when the app quits or goes to the
    // background (not in scripted test runs).
    void set_resume(bool continue_at_start, bool resume) { continue_ = continue_at_start, resume_ = resume; }
    void set_start_slot(int slot) { start_slot_ = slot; }  // (Migrate: that slot as soon as the game runs)
    void set_gl(ntr::GlPresenter* gl) { gl_ = gl; }
    // opt12: drain and join the presenter thread, if it ever started, and take the GL context back
    // on the calling (game) thread. Defined after the class; a no-op when the presenter never ran.
    void stop_presenter();
    double last_present_ms() const override { return last_present_ms_; }

    bool on_frame(const ntr::Frame& frame) override {
        const uint64_t f = ++frames_;
        if (rt_) s_.achievements.tick(*rt_, SDL_GetTicks());
        last_ = frame;
        have_last_ = true;
        // --frame-time: the present time for this frame (the copy plus draw/swap); the runtime reads it after
        // on_frame returns. Timed whether the probe is on or not: one steady_clock pair a frame, ~100 ns
        // against a 16.71 ms budget, and the value is only used when the probe is on.
        const auto present_t0 = std::chrono::steady_clock::now();
#ifndef __SWITCH__
        // (On Switch the presenter draws from the frame's own pointers via read_screens, and the only
        // other reader of Shared::frame is the Android fallback, not compiled on Switch: this per-frame
        // 384 KiB copy + mutex is dead work there. FPS analysis, Nov 26 2026.)
        if (frame.top && frame.bottom) {
            std::lock_guard<std::mutex> lock(s_.frame_mutex);
            std::memcpy(s_.frame.data(), frame.top, sizeof(uint32_t) * kW * kH);
            std::memcpy(s_.frame.data() + kW * kH, frame.bottom, sizeof(uint32_t) * kW * kH);
            s_.frame_new = true;
        }
#endif
        // The frame timing log (perf_log.hpp): the game's part and melonDS's rendering, then the picture and its swap.
        perf_.game = std::max(0.0, frame.emu_ms - frame.render_ms), perf_.render = frame.render_ms;
        perf_.draw = perf_.swap = 0;
        perf_cutscene_ = frame.gl_texture && frame.hud_absent > 20;  // (the HUD gone: a cutscene)
        if (gl_ && !s_.paused.load()) {
            const uint64_t draw_start = SDL_GetTicksNS();
            draw(frame);  // (in the background the window may be gone)
            perf_.swap = gl_->last_swap_ms();
            perf_.draw = std::max(0.0, double(SDL_GetTicksNS() - draw_start) / 1e6 - perf_.swap);
        }
        last_present_ms_ =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - present_t0).count();

        // Input for the next frame: the player's, plus any script steps active then.
        // (A scripted run takes only the script's input, so it does the same thing whatever happens in the window.)
        const bool live = script_.empty();
        uint32_t held = live ? s_.held.load() : 0;
        uint32_t pressed = s_.pressed.exchange(0);
        if (!live) pressed = 0;
        bool touching = live && s_.touching.load();
        int tx = s_.touch_x.load(), ty = s_.touch_y.load();
        bool blow = live && s_.blow.load();
        bool blow_sample = live && s_.blow_sample.load();
        bool quit = false;
        for (const ScriptStep& st : script_) {
            if (st.frame == f) {
                if (st.quit) quit = true;
                if (!st.shot.empty()) shot(st.shot);
                if (st.save_slot) s_.state_save = st.save_slot;
                if (st.load_slot) s_.state_load = st.load_slot;
            }
            if (f >= st.frame && f < st.frame + st.frames) {
                held |= st.buttons;
                if (f == st.frame) pressed |= st.buttons;
                if (st.tx >= 0) touching = true, tx = st.tx, ty = st.ty;
                if (st.blow) blow = true;
            }
        }
        // Button actions (ph_actions.hpp): the game's own code reads the player's buttons where it reads the stylus
        // (ph_pad_hooks.cpp); the game itself no longer sees the face buttons as buttons, but the D-pad reaches it
        // (its binds are the DS's), and Select's screens.
        const bool pad_play = s_.pad_play.load();
        // Where Link cannot move (the game's screens, a conversation): the pointer on the touch screen instead.
        const uint32_t pc = rt_->peek32(0x027E0FB8);  // gPlayerControl; +0x7C: Link moves this frame
        const bool link_free = pc >= 0x02000000 && pc < 0x02400000 && (rt_->peek32(pc + 0x7C) & 0xFF) != 0;
        // (L or R held: an item held ready - its pointer starts on Link)
        const bool item = pad_play && link_free && (held & (ntr::KeyL | ntr::KeyR));
        // (the Controls setting: Touch never uses the pointer; Controller always shows it)
        const int mode = s_.pad_mode.load();
        // (Auto: only while a controller is connected - with none, the on-screen buttons and touch alone, as in Touch;
        // the pointer, hidden, would otherwise still take the on-screen A and D-pad)
        const bool pointer_on = mode == 1 || (mode == 0 && s_.pad_connected.load());
        const bool pointing = pad_play && pointer_on && (!link_free || item);
        if (item && !pointer_.shown())
            if (int lx = 0, ly = 0; ph::padhooks::link_on_screen(lx, ly)) pointer_.place(float(lx), float(ly));
        if (pointing != pointer_.shown() && ph::padhooks::debug())
            std::fprintf(stderr, "pad: pointer %s (frame %llu)\n", pointing ? "on" : "off", (unsigned long long)f);
        const ph::actions::Pointer::Touch pt = pointer_.step(
            pointing, held, pressed, live ? float(s_.pointer_stick_x.load()) / 1000.0f : 0.0f,
            live ? float(s_.pointer_stick_y.load()) / 1000.0f : 0.0f, item);
        ph::padhooks::set_active(pad_play && !pointing);
        ph::padhooks::set_stick(live ? float(s_.pointer_stick_x.load()) / 1000.0f : 0.0f,
                                live ? float(s_.pointer_stick_y.load()) / 1000.0f : 0.0f);
        ph::padhooks::set_buttons(held, pressed);
        // (D-pad Left is the map only where Link is free and no item is held: elsewhere Left aims the pointer.
        // The stick pushed while Select is held uses Select, as a D-pad direction does: letting go then is not
        // a tap. The stick's dead zone is the move hook's, 0.25.)
        const bool stick_moved =
            live && std::hypot(float(s_.pointer_stick_x.load()), float(s_.pointer_stick_y.load())) > 250.0f;
        if (pad_play) play_.step(held, pressed, link_free && !item, stick_moved);
        else play_.reset();
        s_.pointer_shown = pointer_.visible(pointer_on);
        if (pt.on && !touching) touching = true, tx = pt.x, ty = pt.y;
        if (int x = 0, y = 0; ph::padhooks::tap(x, y) && !touching) touching = true, tx = x, ty = y;  // (A: a tap)
        if (live && s_.stick_on.load() && !pad_play) {  // (a finger on the touch screen comes first; with Button
                                                          // actions the stick is theirs, ph_pad_hooks.cpp)
            const float sx = touching ? 0.0f : float(s_.stick_x.load()) / 1000.0f;
            const float sy = touching ? 0.0f : float(s_.stick_y.load()) / 1000.0f;
            int x = 0, y = 0;
            if (stick_.touch_for(*rt_, sx, sy, x, y)) touching = true, tx = x, ty = y;
        }
        if (s_.shot_request.exchange(false)) {
            std::error_code ec;
            fs::create_directories(s_.shot_dir, ec);
            shot((s_.shot_dir / ("shot-" + std::to_string(SDL_GetTicks()) + ".png")).string());
        }
        if (continue_ && f == 2) continue_ = false, start_load(kResumeSlot);
        if (start_slot_ && f == 2) {
            const int slot = start_slot_;
            start_slot_ = 0;
            start_load(slot);
        }
        if (const int slot = s_.state_save.exchange(0)) start_save(slot);
        if (const int slot = s_.state_load.exchange(0)) start_load(slot);
        {
            fs::path test;
            {
                std::lock_guard<std::mutex> lock(s_.test_state_mutex);
                if (!load_slot_) test.swap(s_.test_state_load);
            }
            if (!test.empty()) start_load_test(test);
        }
        if (blow != last_blow_ && ph::padhooks::debug()) std::fprintf(stderr, "pad: blow %s\n", blow ? "on" : "off");
        last_blow_ = blow;
        ntr::set_mic_blow(blow);
        ntr::set_mic_sample(blow_sample);
        ph::warp::frame([this](uint32_t a) { return rt_->peek32(a); });  // (where Link is: the debug overlay)
        if (const uint32_t picker = ph::temple::frame([this](uint32_t a) { return rt_->peek32(a); }, live ? held | pressed : 0u))
            held &= ~picker, pressed &= ~picker;  // (the temple hall's floor picker takes L and R)
        rt_->set_buttons(held, pressed);
        if (touching)
            rt_->touch(std::clamp(tx, 0, kW - 1), std::clamp(ty, 0, kH - 1));
        else
            rt_->release_touch();

        // Benchmark (--unpaced --exit-after-frames N, e.g. with --continue): the time from frame 120 (the resume
        // state has loaded) to the last frame, in the log.
        if (exit_after_ && f == 120) bench_start_ns_ = SDL_GetTicksNS();
        if (exit_after_ && f >= exit_after_ && bench_start_ns_ && f > 120) {
            const double s = double(SDL_GetTicksNS() - bench_start_ns_) / 1e9;
            SDL_Log("bench: %llu frames in %.3f s = %.1f fps", (unsigned long long)(f - 120), s, double(f - 120) / s);
        }
        if (quit || (exit_after_ && f >= exit_after_)) return false;
        if (s_.paused.load() && resume_ && !s_.resume_done.load()) {
            // Android, going to the background (where the app may be killed): first the resume state, a frame or
            // two more of the game (not drawn, without input), then the wait below.
            if (!save_slot_) start_save(kResumeSlot);
            if (save_slot_ == kResumeSlot) {
                pace();
                return !s_.quit.load();
            }
        }
        if (s_.paused.load()) {  // (Android: the window's surface goes in the background)
#ifdef __SWITCH__
            stop_presenter();  // (opt12: the presenter thread owns the GL context; drain it and take the
                               // context back before the release below. It restarts on the next frame.)
#endif
            if (gl_) {
                ntr::second::release();  // (Java may take its window away while the game waits: it does not wait for us)
                gl_->release();
            }
            while (s_.paused.load() && !s_.quit.load()) SDL_Delay(50);
            if (gl_ && !gl_->acquire()) {
                std::string error;
                if (gl_->recover(error)) {
                    std::fprintf(stderr, "video: Android GL context recovered; using software renderer for this run\n");
                    rt_->set_video(ntr::VideoSettings{});
                    s_.gpu_failed = true;
                } else {
                    std::fprintf(stderr, "video: could not recover Android GL context: %s\n", error.c_str());
                    s_.quit = true;
                }
            }
        }
        pace();
        return !s_.quit.load();
    }

    void on_audio(const int16_t* samples, size_t frames) override {
        if (!audio_ || unpaced_ || ntr::pad::unpaced.load() || s_.fast_forward.load() || s_.debug_speed.load() != 0) return;
        // Keep at most ~100 ms queued: if the output falls behind (a hitch), drop rather than lag.
        const int queued = SDL_GetAudioStreamQueued(audio_);
        ntr::perf::audio(double(queued) * 1000.0 / (48000.0 * 4), queued > 48000 * 4 / 10);
        if (queued > 48000 * 4 / 10) return;
        SDL_PutAudioStreamData(audio_, samples, int(frames * 2 * sizeof(int16_t)));
    }

    void on_save(const uint8_t* data, size_t size) override {
        {
            std::lock_guard<std::mutex> lock(s_.save_mutex);
            s_.save.assign(data, data + size);
            s_.save_dirty = true;
        }
        // The game saved itself after a while of play: a resume state from before is older than the save now, and
        // continuing from it would go back before that save. (A save right at the start is not that.)
        if (frames_ > kResumeStaleFrames && !resume_cleared_) {
            resume_cleared_ = true;
            std::error_code ec;
            for (const char* ext : {"state", "png", "txt"}) fs::remove(slot_file(s_.state_dir, kResumeSlot, ext), ec);
            s_.states_version++;
        }
    }

    void on_state_saved(std::vector<uint8_t> state) override {
        const int slot = save_slot_;
        save_slot_ = 0;
        if (!slot) return;
        if (slot == kResumeSlot) {
            // Quitting goes on, written or not. (The main thread ends the game only after this returns.)
            s_.resume_done = true;
            if (state.empty()) return (void)std::fprintf(stderr, "state: no moment for the resume state\n");
        }
        if (resume_pending_) resume_pending_ = false, s_.state_save = kResumeSlot;  // (asked for during this one)
        if (state.empty()) return s_.say("Could not save now: try again in a moment");
        if (!write_file_atomic(slot_file(s_.state_dir, slot, "state"), state))
            return s_.say("Could not write slot " + std::to_string(slot));
        if (!thumb_.empty()) ntr::write_png(slot_file(s_.state_dir, slot, "png").string(), thumb_.data(), kW, kH * 2);
        const std::time_t now = std::time(nullptr);
        char when[32] = "saved";
        if (const std::tm* t = std::localtime(&now)) std::strftime(when, sizeof when, "%m-%d %H:%M", t);
        std::ofstream(slot_file(s_.state_dir, slot, "txt"), std::ios::trunc) << when << "\n";
        s_.states_version++;
        if (slot == kResumeSlot) {
            resume_cleared_ = false;  // (a new one: the next cartridge save makes it old again)
            return (void)std::fprintf(stderr, "state: resume state written (for Continue)\n");
        }
        s_.say("Saved to slot " + std::to_string(slot));
    }

    void on_state_loaded(bool ok, const std::string& error) override {
        const int slot = load_slot_;
        load_slot_ = 0;
        if (ok) {  // (the state brought its own save memory: the next save the game makes replaces the file)
            std::lock_guard<std::mutex> lock(s_.save_mutex);
            s_.save_backup_pending = true;
        }
        if (ok) ph::hd_text_reset();
        if (ok) s_.achievements.on_state_loaded();
        std::string why = error;
#ifdef PH_PC_SETUP
        if (!ok && why.rfind("made with another ROM", 0) == 0)
            why += ". Migrate in the launcher (Settings, Game files) brings its progress over";
#endif
        if (slot == kResumeSlot) return s_.say(ok ? "Continued from where you left off" : "Could not continue: " + why);
        if (slot == kDebugSlot) return s_.say(ok ? "Debug state loaded" : "Debug state not loaded: " + why);
        if (slot == kTestSlot) return s_.say(ok ? "Test state " + test_name_ : "Test state " + test_name_ + " not loaded: " + why);
        s_.say(ok ? "Loaded slot " + std::to_string(slot) : "Slot " + std::to_string(slot) + " not loaded: " + why);
    }

private:
    // A save state of the frame being shown: its picture now, the state itself when the game gives a moment.
    void start_save(int slot) {
        if (save_slot_) {  // (one at a time; the resume state right after)
            if (slot == kResumeSlot) resume_pending_ = true;
            return;
        }
        std::vector<uint32_t> pixels;
        int w = kW, h = kH * 2;
        screens(pixels, w, h);
        thumb_.assign(size_t(kW) * kH * 2, 0xFF000000u);  // at the DS's resolution whatever the renderer's
        if (w > 0 && h > 0 && pixels.size() >= size_t(w) * size_t(h))
            for (int y = 0; y < kH * 2; y++)
                for (int x = 0; x < kW; x++)
                    thumb_[size_t(y) * kW + size_t(x)] = pixels[size_t(y * h / (kH * 2)) * size_t(w) + size_t(x * w / kW)];
        save_slot_ = slot;
        std::fprintf(stderr, "state: saving to slot %d (at the game's next moment)\n", slot);
        rt_->request_save_state();
    }

    void start_load(int slot) {
        if (load_slot_) return;
        std::vector<uint8_t> data = read_file(slot_file(s_.state_dir, slot, "state"));
        if (data.empty())
            return s_.say(slot == kResumeSlot ? std::string("Nothing to continue from")
                                              : "Slot " + std::to_string(slot) + " is empty");
        load_slot_ = slot;
        std::fprintf(stderr, "state: loading slot %d (%zu KB)\n", slot, data.size() / 1024);
        rt_->request_load_state(std::move(data));
    }

    // A developer test state (teststates/, or --load-state): any file, not a slot.
    void start_load_test(const fs::path& file) {
        std::vector<uint8_t> data = read_file(file);
        if (data.empty()) return s_.say("Test state not loaded: cannot read " + file.filename().string());
        load_slot_ = kTestSlot;
        test_name_ = file.stem().string();
        std::fprintf(stderr, "state: loading test state %s (%zu KB)\n", file.string().c_str(), data.size() / 1024);
        rt_->request_load_state(std::move(data));
    }

    // Both screens of the frame being shown, stacked (at the renderer's resolution).
    void screens(std::vector<uint32_t>& pixels, int& w, int& h) {
        if (gl_ && have_last_) {
            // opt14: with present_thread on, GetFramebuffers did not wait this frame's fence (the
            // presenter waits it for its own read, unordered against this one). Screenshots and
            // save-state thumbnails memcpy the staging pixels here, on the game thread, so wait
            // the frame's own slot fence first or the read can catch a half-written frame. The
            // wait charges to the runtime's wait_s_ witness, same as the presenter's fence waits;
            // it runs only on screenshot/save moments, never per frame.
            if (last_.fb_slot >= 0 && rt_) rt_->wait_frame_fence(last_.fb_slot);
            if (gl_->read_screens(last_, pixels, w, h)) return;
        }
        std::lock_guard<std::mutex> lock(s_.frame_mutex);
        pixels = s_.frame;
        w = kW, h = kH * 2;
    }

    // Both screens of the frame being shown, stacked, as a PNG (at the renderer's resolution).
    void shot(const std::string& path) {
        std::vector<uint32_t> pixels;
        int w = kW, h = kH * 2;
        screens(pixels, w, h);
        if (!ntr::write_png(path, pixels.data(), w, h)) std::fprintf(stderr, "screenshot: cannot write %s\n", path.c_str());
    }


    // ---- opt12: the presenter thread (present_thread=1, Switch) --------------------------------
    // What prepare_draw (game thread) hands draw_render (the GL half): everything the render half
    // reads that is not in the Frame itself, snapshotted while the game thread still owns the
    // frame's moment. With the setting off, render runs inline right after prepare, as before.
    struct PreparedDraw {
        Settings view;
        bool menu_open = false;
        bool ach_reset_confirm = false;
        int selected = 0, page = 0, category = 0, ach_filter = 0, ach_scroll = 0, capture = -1, bind_focus = 0;
        int extra = 0;
        bool moved = false;
        int w = 0, h = 0;
        float ui = 1.0f;
        std::array<ntr::HudMove, 32> frame_hud{};
        int frame_hud_count = 0;
        ntr::Views views{};
        bool has_views = false;
        std::vector<ph::TextBox> minimap_boxes;
        bool minimap_boxes_ready = false;
        std::string picker_text;
        std::string warp_where;
        std::string warp_armed;
    };

#ifdef __SWITCH__
    struct PresentJob {
        ntr::Frame frame;
        PreparedDraw prep;
        bool count = true;
    };

    bool view_present_thread() {
        std::lock_guard<std::mutex> lock(s_.view_mutex);
        return s_.view.present_thread;
    }

    static int SDLCALL presenter_entry(void* p) {
        static_cast<Host*>(p)->presenter_main();
        return 0;
    }

    // The presenter thread: takes the GL context once, for its whole life (release()/acquire() is
    // the existing context handoff; no per-frame validity checks — can_display keeps its own
    // change-only check, on this thread, where the context is current), then renders one handed
    // frame at a time until stopped with the mailbox drained.
    void presenter_main() {
        const bool ok = gl_ && gl_->acquire();
        {
            std::lock_guard<std::mutex> lock(present_mutex_);
            presenter_acquire_ok_ = ok;
            presenter_acquire_done_ = true;
        }
        present_cv_.notify_all();
        if (!ok) return;
        while (true) {
            PresentJob job;
            {
                std::unique_lock<std::mutex> lock(present_mutex_);
                present_cv_.wait(lock, [&] { return presenter_stop_ || present_job_.has_value(); });
                if (!present_job_.has_value()) break;  // (stopped, with the mailbox drained)
                job = std::move(*present_job_);
                present_job_.reset();
                present_busy_ = true;
            }
            const auto t0 = std::chrono::steady_clock::now();
            // (The deko fence wait, moved off the game thread: this frame's staging is complete
            // and cache-flushed before screen() uploads it. fb_slot < 0: nothing to wait.)
            if (job.frame.fb_slot >= 0 && rt_) rt_->wait_frame_fence(job.frame.fb_slot);
            const auto t1 = std::chrono::steady_clock::now();
            if (!draw_render(job.frame, job.prep, job.count)) presenter_display_lost_ = true;
            const auto t2 = std::chrono::steady_clock::now();
            {
                std::lock_guard<std::mutex> lock(present_mutex_);
                present_result_render_ms_ = std::chrono::duration<double, std::milli>(t2 - t1).count();
                present_result_fence_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
                present_result_menu_ = job.prep.menu_open;
                present_result_ready_ = true;
                present_busy_ = false;
            }
            present_cv_.notify_all();
        }
        gl_->release();
    }

    bool start_presenter() {
        if (!gl_) return false;
        gl_->release();  // (the game thread hands the context over for the presenter's lifetime)
        presenter_stop_ = false;
        presenter_acquire_done_ = false;
        presenter_acquire_ok_ = false;
        SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER,
                               reinterpret_cast<void*>(&presenter_entry));
        SDL_SetStringProperty(props, SDL_PROP_THREAD_CREATE_NAME_STRING, "presenter");
        SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, 4 * 1024 * 1024);
        SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, this);
        presenter_thread_ = SDL_CreateThreadWithProperties(props);
        SDL_DestroyProperties(props);
        if (!presenter_thread_) {
            std::fprintf(stderr, "present-thread: could not create the presenter thread (%s); presenting on the game thread\n",
                         SDL_GetError());
            gl_->acquire();
            return false;
        }
        {
            std::unique_lock<std::mutex> lock(present_mutex_);
            present_cv_.wait(lock, [&] { return presenter_acquire_done_; });
        }
        if (!presenter_acquire_ok_) {
            {
                std::lock_guard<std::mutex> lock(present_mutex_);
                presenter_stop_ = true;
            }
            present_cv_.notify_all();
            SDL_WaitThread(presenter_thread_, nullptr);
            presenter_thread_ = nullptr;
            std::fprintf(stderr, "present-thread: the presenter could not take the GL context; presenting on the game thread\n");
            gl_->acquire();
            return false;
        }
        presenter_started_ = true;
        std::fprintf(stderr, "present-thread: on (one frame in flight; the deko fence wait is on the presenter thread)\n");
        return true;
    }

    // Wait until the presenter has finished everything handed to it (the drain point: renderer
    // changes, the setting flipping off, pausing, shutdown).
    void drain_presenter() {
        if (!presenter_started_) return;
        std::unique_lock<std::mutex> lock(present_mutex_);
        present_cv_.wait(lock, [&] { return !present_job_.has_value() && !present_busy_; });
        collect_result_locked();
    }

    // (present_mutex_ held) Fold the last finished job's times into the witnesses. Every witness
    // counter is written on the game thread only; the presenter reports through the job slot.
    void collect_result_locked() {
        if (!present_result_ready_) return;
        present_result_ready_ = false;
        present_presented_++;
        present_render_ms_ += present_result_render_ms_;
        present_fence_ms_ += present_result_fence_ms_;
        if (present_result_menu_) {
            present_render_menu_ms_ += present_result_render_ms_;
            present_render_menu_n_++;
        }
    }

    // Hand one prepared frame to the presenter thread. One frame in flight: this waits for the
    // previous frame's render to finish first — the deko staging slot the new frame will point
    // into two frames from now, and the software renderer's front buffer, are only reused once
    // the presenter is done with them. It blocks when the presenter is slower; it never drops a
    // frame and never queues, so there is no drop counter: gate waits are counted instead.
    bool present_frame(const ntr::Frame& frame, const PreparedDraw& prep, bool count_game_frame) {
        if (!presenter_started_ && !start_presenter()) {
            presenter_failed_ = true;
            return false;
        }
        {
            std::unique_lock<std::mutex> lock(present_mutex_);
            if (present_job_.has_value() || present_busy_) {
                const auto w0 = std::chrono::steady_clock::now();
                present_cv_.wait(lock, [&] { return !present_job_.has_value() && !present_busy_; });
                present_gate_ms_ +=
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count();
                present_gate_waits_++;
            }
            collect_result_locked();
            present_job_ = PresentJob{frame, prep, count_game_frame};
            present_entered_++;
        }
        present_cv_.notify_all();
        if (present_entered_ % 600 == 0) {
            const double n = present_presented_ ? double(present_presented_) : 1.0;
            std::fprintf(stderr,
                         "present-thread: entered %llu presented %llu gate waits %llu (%.1f ms) render avg %.2f ms fence avg %.2f ms, menu-open render avg %.2f ms (%llu frames)\n",
                         (unsigned long long)present_entered_, (unsigned long long)present_presented_,
                         (unsigned long long)present_gate_waits_, present_gate_ms_, present_render_ms_ / n,
                         present_fence_ms_ / n,
                         present_render_menu_n_ ? present_render_menu_ms_ / double(present_render_menu_n_) : 0.0,
                         (unsigned long long)present_render_menu_n_);
        }
        return true;
    }

    SDL_Thread* presenter_thread_ = nullptr;
    bool presenter_started_ = false;
    bool presenter_failed_ = false;  // (could not start, or lost the display: inline for the rest of the run)
    bool presenter_stop_ = false;
    bool presenter_acquire_done_ = false;
    bool presenter_acquire_ok_ = false;
    std::mutex present_mutex_;
    std::condition_variable present_cv_;
    std::optional<PresentJob> present_job_;
    bool present_busy_ = false;
    bool present_result_ready_ = false;
    bool present_result_menu_ = false;
    double present_result_render_ms_ = 0, present_result_fence_ms_ = 0;
    std::atomic<bool> presenter_display_lost_{false};
    uint64_t present_entered_ = 0, present_presented_ = 0, present_gate_waits_ = 0, present_render_menu_n_ = 0;
    double present_gate_ms_ = 0, present_render_ms_ = 0, present_fence_ms_ = 0, present_render_menu_ms_ = 0;
    // (opt15 spike: the zero-copy present's frontend state. While armed, draw() presents on the
    // game thread through the runtime's swapchain and draw_render never runs.)
    bool zc_active_ = false;
    bool zc_failed_ = false;  // (arm or present failed: the GL path runs the rest of the session)

    // The opt15 spike's screens-only present: while present_zerocopy is on (with present_thread
    // and the deko renderer), the GL presenter is stopped and each frame is waited (the same
    // fence wait the presenter thread does) and blitted through the deko swapchain from here, on
    // the game thread. One frame in flight by construction: this frame's present completes
    // before the next frame is emulated. Returns true when the frame was presented this way.
    bool zerocopy_draw(const ntr::Frame& frame, const PreparedDraw& prep, bool count_game_frame) {
        const bool want = prep.view.present_zerocopy && prep.view.present_thread && rt_ &&
                          rt_->video().renderer == ntr::Renderer::Deko && !s_.paused.load();
        if (!want) {
            if (zc_active_) {
                rt_->present_zerocopy_end();
                zc_active_ = false;
            }
            return false;
        }
        if (zc_failed_) return false;
        if (!zc_active_) {
            stop_presenter();  // (the window has one owner: the GL presenter drains and joins first)
            if (gl_) gl_->shutdown();  // (spike fix 3: Mesa's swapchain holds the default nwindow
                                        //  while a GL context lives; destroy the context before
                                        //  asking deko for the window. One-way in spike mode:
                                        //  if the arm still fails, this session has no GL path.)
            if (!rt_->present_zerocopy_begin()) {
                zc_failed_ = true;
                std::fprintf(stderr, "present-zerocopy: the swapchain could not arm; the GL presenter runs this session\n");
                return false;
            }
            zc_active_ = true;
            std::fprintf(stderr, "present-zerocopy: on (opt15 spike: screens only, menu/text suppressed)\n");
        }
        const auto t0 = std::chrono::steady_clock::now();
        if (frame.fb_slot >= 0) rt_->wait_frame_fence(frame.fb_slot);
        const auto t1 = std::chrono::steady_clock::now();
        const ntr::Views& v = prep.views;
        const bool ok = rt_->present_zerocopy_frame(frame.fb_slot, v.top.x, v.top.y, v.top.w, v.top.h,
                                                    v.bottom.x, v.bottom.y, v.bottom.w, v.bottom.h,
                                                    v.top_shown, v.bottom_shown);
        const auto t2 = std::chrono::steady_clock::now();
        if (!ok) {
            rt_->present_zerocopy_end();
            zc_active_ = false;
            zc_failed_ = true;
            std::fprintf(stderr, "present-zerocopy: a present failed; the GL presenter runs this session\n");
            return false;
        }
        if (count_game_frame) fps_frames_++;
        present_fence_ms_ += std::chrono::duration<double, std::milli>(t1 - t0).count();
        present_render_ms_ += std::chrono::duration<double, std::milli>(t2 - t1).count();
        present_presented_++;
        present_entered_++;
        if (present_entered_ % 600 == 0) {
            const double n = present_presented_ ? double(present_presented_) : 1.0;
            std::fprintf(stderr,
                         "present-thread: entered %llu presented %llu gate waits %llu (%.1f ms) render avg %.2f ms fence avg %.2f ms, menu-open render avg %.2f ms (%llu frames)\n",
                         (unsigned long long)present_entered_, (unsigned long long)present_presented_,
                         (unsigned long long)present_gate_waits_, present_gate_ms_, present_render_ms_ / n,
                         present_fence_ms_ / n,
                         present_render_menu_n_ ? present_render_menu_ms_ / double(present_render_menu_n_) : 0.0,
                         (unsigned long long)present_render_menu_n_);
        }
        return true;
    }
#endif  // __SWITCH__

    // Shows the frame: prepare on the game thread, then the GL render — inline here (the setting
    // off, the behaviour before opt12), or on the presenter thread (opt12), which renders this
    // frame while the game thread goes on emulating the next one.
    void draw(const ntr::Frame& frame, bool count_game_frame = true) {
#ifdef __SWITCH__
        if (presenter_started_) {
            if (presenter_display_lost_.load()) {
                stop_presenter();
                presenter_failed_ = true;
                presenter_display_lost_ = false;
            } else if (!view_present_thread()) {
                stop_presenter();  // (the setting flipped off: the in-flight frame finished on the
                                   // presenter; the change takes effect at this frame boundary)
            }
        }
#endif
        PreparedDraw prep;
        if (!prepare_draw(frame, &prep)) return;
#ifdef __SWITCH__
        if (zerocopy_draw(frame, prep, count_game_frame)) return;
        if (prep.view.present_thread && gl_ && !presenter_failed_ && !s_.paused.load() &&
            present_frame(frame, prep, count_game_frame))
            return;
#endif
        draw_render(frame, prep, count_game_frame);
    }

    // The game thread's half of draw(): the settings snapshot, the renderer change the menu asked
    // for, the two-screen 3D state (its ph:: side effects belong to the game's next frame), and
    // every game-state read the render half needs, snapshotted into `prep`. (can_display moved to
    // the render half: it asks which thread holds the GL context, and with the presenter thread
    // that is no longer this one. Its software-renderer fallback therefore lands a frame later
    // than before, on a path that does not fire in normal Switch runs.)
    bool prepare_draw(const ntr::Frame& frame, PreparedDraw* prep_out) {
        PreparedDraw& prep = *prep_out;
        Settings& view = prep.view;
        bool video_dirty = false;
        bool& menu_open = prep.menu_open;
        bool& ach_reset_confirm = prep.ach_reset_confirm;
        int& selected = prep.selected;
        int& page = prep.page;
        int& category = prep.category;
        int& ach_filter = prep.ach_filter;
        int& ach_scroll = prep.ach_scroll;
        int& capture = prep.capture;
        int& bind_focus = prep.bind_focus;
        {
            std::lock_guard<std::mutex> lock(s_.view_mutex);
            view = s_.view;
            menu_open = s_.menu_open;
            selected = s_.menu_selected;
            page = s_.menu_page;
            category = s_.menu_category;
            capture = s_.menu_capture;
            bind_focus = s_.menu_bind_focus;
            ach_filter = s_.menu_ach_filter;
            ach_scroll = s_.menu_ach_scroll;
            ach_reset_confirm = s_.menu_ach_reset_confirm;
            (void)selected, (void)page, (void)ach_filter, (void)ach_scroll, (void)ach_reset_confirm, (void)capture,
                (void)bind_focus;
            video_dirty = s_.video_dirty;
            s_.video_dirty = false;
        }
        {  // The frame timing log's context: what draws, and whether a cutscene plays (perf_log.hpp).
            std::string r = !frame.gl_texture ? std::string("Software") : std::string(view.compute ? "Compute " : "OpenGL ") +
                            std::to_string(frame.scale) + "x" + (frame.wide_extra ? " wide" : "") + (view.interp ? " 60fps-3D" : "");
            if (r != perf_renderer_ || perf_cutscene_ != perf_context_cutscene_) {
                perf_renderer_ = r, perf_context_cutscene_ = perf_cutscene_;
                ntr::perf::set_context(r, perf_cutscene_);
            }
        }
        if (video_dirty) {
#ifdef __SWITCH__
            // (A new choice is a new try: GPU picked again in the menu retries deko3d, and the check
            // below latches gpu_failed again only if that try falls back too.)
            s_.gpu_failed = false;
#endif
#ifdef __SWITCH__
            if (presenter_started_) drain_presenter();  // (opt12: the presenter may be rendering
                                                        // with the old renderer; it must be idle first)
#endif
            const ntr::VideoSettings vs = video_for(view);
            ph::set_wide_extra(vs.wide_extra);
            rt_->set_video(vs);
            video_asked_ = frames_;
        }
        // A GPU renderer that could not start falls back to software: say so in the menu. (The runtime switches
        // between frames, so until a couple of frames after a change it still reports the renderer it had.)
        if (view.gpu && rt_->video().renderer == ntr::Renderer::Software && frames_ > video_asked_ + 2)
            s_.gpu_failed = true;
        // (gpu_ok() reports the outcome of the apply_video fallback check: true exactly when the
        // deko3d renderer is selected and stayed selected. The game-thread force above is its only
        // reader at startup; this keeps the value honest for the menu (Slice 4) and any later reader.)
        if (gl_) gl_->set_gpu_ok(rt_->video().renderer == ntr::Renderer::Deko);
        if (frames_ > video_asked_ + 2)
            s_.compute_failed = view.gpu && view.compute && rt_->video().renderer == ntr::Renderer::OpenGL;

        // Two-screen 3D (as Spirit Tracks): the title screen (the seagulls) draws its 3D on both screens, the top one
        // frame and the bottom the next, engine A moving between them (POWCNT1); each screen meanwhile shows engine B's
        // copy of its last picture, 256 pixels wide. In widescreen with a GPU renderer each screen went from the wide
        // picture to a 4:3 one every frame, the layout with it: 3D on alternate screens and the framing jumping.
        // While engine A changes screens every frame, each screen shows engine A's own (wide) picture from the frame it
        // was last there, kept by the presenter, and both screens are wide (wide_layer 2).
        // (Spirit Tracks also sets ffcc_join_screens, a projection fix for the gap its tall split view leaves between
        // the screens; left off here until a recording shows Phantom Hourglass needs it.)
        const int extra = view.wide ? frame.wide_extra : 0;  // (0 until the renderer has made the change)
        const bool moved = last_wide_layer_ >= 0 && frame.wide_layer != last_wide_layer_;
        last_wide_layer_ = frame.wide_layer;
        dual_run_ = moved ? std::min(dual_run_ + 1, 1000) : 0;
        dual_still_ = moved ? 0 : std::min(dual_still_ + 1, 1000);
        dual_3d_ = extra > 0 && frame.gl_texture && (dual_run_ >= 4 || (dual_3d_ && dual_still_ < 3));
        ph::set_dual_screen_3d(dual_3d_);
        // (Off by default: Spirit Tracks' fix for the gap its tall split view leaves between the screens. On with
        // --join-screens / join_screens=1 to see whether Phantom Hourglass's opening needs it.)
        ffcc_join_screens = dual_3d_ && s_.join_screens.load() ? 1 : 0;
        prep.extra = extra;
        prep.moved = moved;

        int& w = prep.w;
        int& h = prep.h;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        prep.ui = std::max(1.0f, SDL_GetWindowDisplayScale(window_));
        s_.wide_extra = extra;
        s_.wide_layer = dual_3d_ ? 2 : frame.wide_layer;
        std::array<ntr::HudMove, 32>& frame_hud = prep.frame_hud;
        int& frame_hud_count = prep.frame_hud_count;
        {
            std::lock_guard<std::mutex> lock(s_.hud_mutex);
            s_.hud_count = extra ? frame.hud_moves : 0;
            frame_hud_count = s_.hud_count;
            for (int i = 0; i < s_.hud_count; i++) {
                const auto& m = frame.hud_move[i];
                s_.hud[size_t(i)] = {m.x0, m.y0, m.x1, m.y1, m.dx};
                frame_hud[size_t(i)] = s_.hud[size_t(i)];
            }
        }
        // (The window's views, computed here: pure math, and the render half may run on the
        // presenter thread while the next frame emulates. A second display computes its own views
        // in the render half, as before.)
        {
            const Layout shown = view.layout == Layout::Top && s_.pointer_shown.load() ? Layout::Bottom : view.layout;
            prep.views = ntr::compute_views(float(w), float(h), shown, view.stretch, extra, dual_3d_ ? 2 : frame.wide_layer);
            prep.has_views = true;
        }
        // (The minimap's text boxes, snapshotted here, so the render half reads no game state.
        // Same conditions as the minimap block below; a second display skips that block anyway.)
        if (prep.views.top_shown != prep.views.bottom_shown && ntr::pad::map_w.load() > 0 &&
            ntr::pad::map_h.load() > 0 && frame.hud_absent < 30 && !dual_3d_) {
            ph::text_boxes(prep.views.top_shown ? 1 : 0, prep.minimap_boxes);
            prep.minimap_boxes_ready = true;
        }
        prep.picker_text = ph::temple::picker_text();
        if (s_.debug_overlay.load()) {
            prep.warp_where = ph::warp::where_text();
            prep.warp_armed = ph::warp::armed_text();
        }
        return true;
    }

    // The GL half of draw(): can_display to end(). Runs on the game thread (the setting off), or on
    // the presenter thread (opt12), which owns the GL context then. It reads only the Frame, the
    // PreparedDraw snapshot, Shared's atomics, and its own members — no game state.
    bool draw_render(const ntr::Frame& frame, const PreparedDraw& prep, bool count_game_frame) {
        const Settings& view = prep.view;
        const bool menu_open = prep.menu_open;
        const int selected = prep.selected, page = prep.page, category = prep.category;
        const int capture = prep.capture, bind_focus = prep.bind_focus;
        const int ach_filter = prep.ach_filter, ach_scroll = prep.ach_scroll;
        const bool ach_reset_confirm = prep.ach_reset_confirm;
        (void)selected, (void)category, (void)capture, (void)bind_focus, (void)ach_filter, (void)ach_scroll,
            (void)ach_reset_confirm;
        const int extra = prep.extra;
        const int w = prep.w, h = prep.h;
        const float ui = prep.ui;
        const std::array<ntr::HudMove, 32>& frame_hud = prep.frame_hud;
        const int frame_hud_count = prep.frame_hud_count;
        if (!gl_->can_display(frame)) {
            if (!s_.gpu_failed.exchange(true)) {
                std::fprintf(stderr, "video: Android renderer resources were lost; using software renderer for this run\n");
                rt_->set_video(ntr::VideoSettings{});
            }
            return false;
        }
        if (extra > 0 && frame.gl_texture && (prep.moved || dual_3d_)) gl_->hold_wide(frame);
        const auto layer_wide = [&](int layer) { return extra > 0 && (dual_3d_ || layer == frame.wide_layer); };
        const auto layer_held = [&](int layer) { return dual_3d_ && layer != frame.wide_layer; };

        // A second display (dual-screen handhelds, second_display.hpp): one screen there, the other in the window,
        // whatever the layout asked for. Drawn first, into its own EGL surface; then SDL's window is current again.
        ntr::Views v;
        int second_w = 0, second_h = 0;
        const bool two_displays = ntr::second::begin(second_w, second_h);
        if (two_displays) {
            const ntr::DualViews d = ntr::compute_views_dual(float(w), float(h), float(second_w), float(second_h),
                                                           ntr::second::layer(), view.stretch, extra,
                                                           dual_3d_ ? 2 : frame.wide_layer);
            v = d.views;
            const int sl = d.second_layer;
            gl_->begin(second_w, second_h);
            gl_->screen(frame, sl, d.second, view.smooth, extra > 0, layer_held(sl));
            const bool hud_here = extra > 0 && frame.wide_layer == sl;
            gl_->draw_hd_text(sl, d.second, layer_wide(sl) ? extra : 0, hud_here ? frame_hud.data() : nullptr,
                              hud_here ? frame_hud_count : 0);
            ntr::second::end();
        } else if (prep.has_views) {
            v = prep.views;  // (computed in prepare_draw, on the game thread)
        } else {
            const Layout shown = view.layout == Layout::Top && s_.pointer_shown.load() ? Layout::Bottom : view.layout;
            v = ntr::compute_views(float(w), float(h), shown, view.stretch, extra, dual_3d_ ? 2 : frame.wide_layer);
        }
        gl_->begin(w, h);
        if (v.top_shown) {
            gl_->screen(frame, 0, v.top, view.smooth, extra > 0, layer_held(0));
            const bool wide_top = extra > 0 && frame.wide_layer == 0;
            gl_->draw_hd_text(0, v.top, layer_wide(0) ? extra : 0, wide_top ? frame_hud.data() : nullptr,
                              wide_top ? frame_hud_count : 0);
        }
        if (v.bottom_shown) {
            gl_->screen(frame, 1, v.bottom, view.smooth, extra > 0, layer_held(1));
            const bool wide_bot = extra > 0 && frame.wide_layer == 1;
            const int bot_extra = layer_wide(1) ? extra : 0;
            gl_->draw_hd_text(1, v.bottom, bot_extra, wide_bot ? frame_hud.data() : nullptr,
                              wide_bot ? frame_hud_count : 0);
            if (!v.top_shown && view.subtitles) {
                gl_->draw_top_subtitles_on_bottom(v.bottom, bot_extra, ui);
            }
            if (s_.pointer_shown.load()) {  // Button actions' pointer: a ring with a dot, dark edged
                const float sx = v.bottom.w / (256.0f + 2.0f * float(bot_extra)), sy = v.bottom.h / 192.0f;
                const float cx = v.bottom.x + (pointer_.x() + float(bot_extra)) * sx;
                const float cy = v.bottom.y + pointer_.y() * sy;
                const float u = std::max(1.0f, sy);  // one DS pixel
                auto ring = [&](float r, float t, uint32_t argb) {
                    gl_->fill({cx - r, cy - r, 2 * r, t}, argb);
                    gl_->fill({cx - r, cy + r - t, 2 * r, t}, argb);
                    gl_->fill({cx - r, cy - r, t, 2 * r}, argb);
                    gl_->fill({cx + r - t, cy - r, t, 2 * r}, argb);
                };
                ring(6.0f * u, 3.0f * u, 0xC0000000u);
                ring(5.0f * u, 1.0f * u, 0xFFFFFFFFu);
                gl_->fill({cx - 1.5f * u, cy - 1.5f * u, 3.0f * u, 3.0f * u}, 0xC0000000u);
                gl_->fill({cx - 0.5f * u, cy - 0.5f * u, 1.0f * u, 1.0f * u}, 0xFFFFFFFFu);
            }
        }
        // The minimap: the screen not shown, small, where the phone's pad put it (ntr::pad::map_*), like a game's
        // corner map. The same picture as that screen would show, kept to its own shape inside the rectangle.
        // (Hidden while the game shows no HUD for half a second: cutscenes. DsPad hides its frame too.)
        // (Two-screen 3D: both screens are shown, joined.)
        ntr::pad::map_hidden.store(frame.hud_absent >= 30 || dual_3d_ || two_displays);  // (two displays: each shows its screen)
        if (v.top_shown != v.bottom_shown && !two_displays && ntr::pad::map_w.load() > 0 && ntr::pad::map_h.load() > 0 && frame.hud_absent < 30 && !dual_3d_) {
            const int layer = v.top_shown ? 1 : 0;
            const int layer_extra = layer_wide(layer) ? extra : 0;
            const float aspect = (256.0f + 2.0f * float(layer_extra)) / 192.0f;
            const float bx = float(ntr::pad::map_x.load()), by = float(ntr::pad::map_y.load());
            const float bw = float(ntr::pad::map_w.load()), bh = float(ntr::pad::map_h.load());
            ntr::Rect r{bx, by, bw, bh};
            if (bw / bh > aspect) r.w = bh * aspect, r.x = bx;  // (anchored to the corner it sits in: left and bottom)
            else r.h = bw / aspect, r.y = by + bh - r.h;
            // A text box under it (dialogue, a choice): the minimap goes up, just above the highest such box.
            {
                const ntr::Rect& main_r = v.top_shown ? v.top : v.bottom;
                const int main_layer = v.top_shown ? 0 : 1;
                const int main_extra = layer_wide(main_layer) ? extra : 0;
                const float mx = main_r.w / (256.0f + 2.0f * float(main_extra)), my = main_r.h / 192.0f;
                std::vector<ph::TextBox> boxes;
                if (prep.minimap_boxes_ready) boxes = prep.minimap_boxes;
                else ph::text_boxes(main_layer, boxes);
                float bottom = r.y + r.h;
                for (const ph::TextBox& b : boxes) {
                    const float x0 = main_r.x + (b.x0 + float(main_extra)) * mx, x1 = main_r.x + (b.x1 + float(main_extra)) * mx;
                    const float y0 = main_r.y + b.y0 * my, y1 = main_r.y + b.y1 * my;
                    if (x0 < r.x + r.w && x1 > r.x && y0 < bottom && y1 > r.y) bottom = std::min(bottom, y0 - 6.0f);
                }
                const float dy = std::min(0.0f, std::max(bottom - r.h, 0.0f) - r.y);
                r.y += dy;
                ntr::pad::map_dy.store(int(std::lround(dy)));
            }
            gl_->screen(frame, layer, r, view.smooth, extra > 0, layer_held(layer));
            const bool hud = layer_extra && layer == frame.wide_layer;
            // (Not the top screen's text when it is already shown as subtitles: drawn twice, at two sizes, the HD
            // font's atlas would be rebuilt every frame.)
            if (!(view.subtitles && layer == 0))
                gl_->draw_hd_text(layer, r, layer_extra, hud ? frame_hud.data() : nullptr, hud ? frame_hud_count : 0);
        }
        // Frames per second: the game's frames shown, counted over a second.
        if (count_game_frame) fps_frames_++;
        if (count_game_frame) if (const uint64_t now = SDL_GetTicks(); now - fps_since_ >= 1000) {
            ntr::pad::game_fps10 = int(fps_frames_ * 10000 / (now - fps_since_));
            fps_frames_ = 0;
            fps_since_ = now;
        }
        if (ntr::pad::fps.load()) {  // (the PC menu, F4 and the phone menu all set it)
            char text[16];
            std::snprintf(text, sizeof text, "%d.%d", ntr::pad::game_fps10.load() / 10, ntr::pad::game_fps10.load() % 10);
            // In a corner of the picture (not of the window: on the phone its bars hold the controls).
            ntr::Rect pic = v.top_shown ? v.top : v.bottom;
            if (v.top_shown && v.bottom_shown) {
                const float x1 = std::max(v.top.x + v.top.w, v.bottom.x + v.bottom.w);
                const float y1 = std::max(v.top.y + v.top.h, v.bottom.y + v.bottom.h);
                pic.x = std::min(v.top.x, v.bottom.x), pic.y = std::min(v.top.y, v.bottom.y);
                pic.w = x1 - pic.x, pic.h = y1 - pic.y;
            }
            const float size = 12 * ui, bw = size * float(std::strlen(text)) + 8 * ui, bh = size + 8 * ui;
            const int corner = ntr::pad::fps_corner.load();
            const float bx = (corner & 1) ? pic.x + pic.w - bw - 4 * ui : pic.x + 4 * ui;
            const float by = (corner & 2) ? pic.y + pic.h - bh - 4 * ui : pic.y + 4 * ui;
            gl_->fill({bx, by, bw, bh}, 0xA0000000);
            gl_->text(bx + 4 * ui, by + 4 * ui, size, text, 0xFFFFFFFF);
        }
        if (const std::string pick = prep.picker_text; !pick.empty()) {  // the lobby's floor picker (snapshotted in prepare)
            const ntr::Rect pic = v.top_shown ? v.top : v.bottom;
            const float size = 14 * ui, tw = size * float(pick.size());
            const float x = pic.x + std::max(4 * ui, (pic.w - tw) / 2), y = pic.y + 28 * ui;
            gl_->fill({x - 8 * ui, y - 8 * ui, tw + 16 * ui, size + 16 * ui}, 0xC0000000);
            gl_->text(x, y, size, pick, 0xFFFFFFFF);
        }
        if (s_.debug_overlay.load()) {  // Developer: live info, top left of the window, and the wide screen outlined
            const char* const renderers[] = {"Software", "GPU", "Compute"};
            const char* const wides[] = {"", "16:9", "21:9", "16:10"};
            const char* const speeds[] = {"1x", "2x", "4x", "max"};
            char line[160];
            std::vector<std::string> lines;
            std::snprintf(line, sizeof line, "%s %dx  wide %s  layer %s", renderers[!view.gpu ? 0 : view.compute ? 2 : 1],
                          view.gpu ? view.scale : 1, extra > 0 ? wides[std::clamp(view.wide_mode, 1, 3)] : "off",
                          !extra ? "-" : frame.wide_layer == 0 ? "top" : "bottom");
            lines.push_back(line);
            std::snprintf(line, sizeof line, "%d.%d fps  frame %.1f ms  game %.1f ms  speed %s%s", ntr::pad::game_fps10.load() / 10,
                          ntr::pad::game_fps10.load() % 10, debug_total_ms_, debug_game_ms_, speeds[std::clamp(s_.debug_speed.load(), 0, 3)],
                          s_.debug_hold.load() ? "  PAUSED" : "");
            lines.push_back(line);
            lines.push_back(prep.warp_where);  // (the game's course and map; snapshotted in prepare)
            if (!prep.warp_armed.empty()) lines.push_back(prep.warp_armed);
            lines.push_back(s_.debug_about);
            const float size = 10 * ui;
            size_t longest = 1;
            for (const std::string& l : lines) longest = std::max(longest, l.size());
            gl_->fill({4 * ui, 4 * ui, size * float(longest) + 8 * ui, (size + 4 * ui) * float(lines.size()) + 6 * ui}, 0xB0000000);
            for (size_t i = 0; i < lines.size(); i++)
                gl_->text(8 * ui, 8 * ui + float(i) * (size + 4 * ui), size, lines[i], 0xFFFFFF80);
            const auto outline = [&](const ntr::Rect& r, uint32_t argb) {
                const float t = 2 * ui;
                gl_->fill({r.x, r.y, r.w, t}, argb);
                gl_->fill({r.x, r.y + r.h - t, r.w, t}, argb);
                gl_->fill({r.x, r.y, t, r.h}, argb);
                gl_->fill({r.x + r.w - t, r.y, t, r.h}, argb);
            };
            // (Outline: the wide screen. With ph-title-flicker merged, both while it holds two-screen 3D, orange when held.)
            if (v.top_shown && extra > 0 && frame.wide_layer == 0) outline(v.top, 0xC000C0FFu);
            if (v.bottom_shown && extra > 0 && frame.wide_layer == 1) outline(v.bottom, 0xC000C0FFu);
        }
        if (const std::string note = s_.current_note(); !note.empty()) {  // "Saved to slot 3"
            const float size = 12 * ui, tw = size * float(note.size());
            const float x = std::max(4 * ui, (float(w) - tw) / 2);
            gl_->fill({x - 8 * ui, float(h) - size - 28 * ui, tw + 16 * ui, size + 16 * ui}, 0xC0000000);
            gl_->text(x, float(h) - size - 20 * ui, size, note, 0xFFFFFFFF);
        }
        s_.achievements.draw_toast(*gl_, w, h, ui, SDL_GetTicks());
#ifdef __SWITCH__
        // The gamepad touch cursor: a crosshair on the bottom screen, drawn by the frontend with the same
        // gl_->fill quads as the FPS counter's box — no framebuffer surgery (the presenter draws from the
        // frame's own pointers via read_screens, so editing the frame is not an option) and no presenter
        // change. Black halo + white core, visible on light and dark screens (MPH-nx's draw_cursor, same
        // shape). Four quads a frame, the same order as the FPS box; unmeasurable against the ~1.8 ms
        // present time. Only while the cursor is on and the menu is closed (it suspends while the menu is
        // open) and only where the bottom screen is shown (layout Top shows no bottom screen to aim at).
        if (s_.cursor_on.load() && !menu_open && v.bottom_shown) {
            const float cx = v.bottom.x + float(s_.cursor_x.load()) / 256.0f * v.bottom.w;
            const float cy = v.bottom.y + float(s_.cursor_y.load()) / 192.0f * v.bottom.h;
            const float r = std::max(8.0f, v.bottom.w / 40.0f), t = std::max(2.0f, v.bottom.w / 240.0f);
            gl_->fill({cx - r - 1, cy - t, 2 * r + 3, 2 * t + 1}, 0xFF000000);
            gl_->fill({cx - t, cy - r - 1, 2 * t + 1, 2 * r + 3}, 0xFF000000);
            gl_->fill({cx - r, cy - t / 2, 2 * r + 1, t}, 0xFFFFFFFF);
            gl_->fill({cx - t / 2, cy - r, t, 2 * r + 1}, 0xFFFFFFFF);
        }
#endif
#ifndef __ANDROID__
        if (menu_open) {
            // The slots' pictures, read again when a slot changed.
            if (const int version = s_.states_version.load(); version != thumbs_version_) {
                thumbs_version_ = version;
                times_ = slot_times(s_.state_dir);
                resume_time_ = resume_time(s_.state_dir);
                for (int i = 0; i < kSlots; i++) {
                    std::vector<uint32_t> px;
                    int tw = 0, th = 0;
                    if (!times_[size_t(i)].empty() && ntr::read_png(slot_file(s_.state_dir, i + 1, "png").string(), px, tw, th) &&
                        tw == kW && th == kH * 2)
                        gl_->set_thumbnail(i, px.data());
                }
            }
            ntr::Menu menu;
            menu.open = true;
            menu.page = page;
            menu.category = category;
            menu.capture = capture;
            menu.bind_focus = bind_focus;
            menu.selected = selected;
            menu.ach_filter = ach_filter;
            menu.ach_scroll = ach_scroll;
            menu.ach_reset_confirm = ach_reset_confirm;
            ntr::MenuState ms{view.layout, view.gpu, view.scale, view.smooth, view.fps, view.fullscreen, s_.gpu_failed.load(),
                             view.slot, times_};
            ms.fps_corner = view.fps_corner;
            ms.stretch = view.stretch;
            ms.resume_time = resume_time_;
            ms.stick = view.stick;
            ms.wide = view.wide;
            ms.wide_mode = view.wide_mode;
            ms.textures = view.textures;
            ms.fixes = view.fixes;
            ms.interp = view.interp;
            ms.compute = view.compute;
            ms.language = view.language;
            ms.europe = s_.europe;
            ms.hd_text = view.hd_text;
            ms.unpaced = ntr::pad::unpaced.load();
            ms.subtitles = view.subtitles;
            ms.buttons = view.buttons;
            ms.pad_play = view.pad_play;
            ms.pad_mode = view.pad_mode;
            ms.rom_patched = s_.rom_patched;
            {
                std::lock_guard<std::mutex> lock(s_.dev_menu_mutex);
                const ntr::MenuState& d = s_.dev_menu;
                ms.dev = d.dev, ms.test_states = d.test_states, ms.test_state = d.test_state;
                ms.debug_overlay = d.debug_overlay, ms.debug_speed = d.debug_speed, ms.debug_hold = d.debug_hold;
                ms.warp_courses = d.warp_courses, ms.warp_course = d.warp_course, ms.warp_map = d.warp_map;
                ms.warp_entrance = d.warp_entrance, ms.warp_armed = d.warp_armed;
            }
            if (page == 2) ms.achievements = s_.achievements.snapshot();
            const int layer = view.layout == Layout::Top ? 0 : 1;  // the screen the player looks at
            menu.draw(*gl_, ms, float(w), float(h), ui, float(ntr::pad::game_fps10.load()) / 10.0f,
                      [&](int slot, const ntr::Rect& r) { gl_->thumbnail(slot, layer, r); });
        }
#else
        (void)menu_open;
#endif
        gl_->end();
        return true;
    }

    // Runs at the DS's 59.83 frames a second (unless unpaced, by --unpaced or the menu's developer option, or
    // fast-forwarding).
    void pace() {
        using clock = std::chrono::steady_clock;
        const auto now = clock::now();
        // This frame's work (emulating and drawing) ran from the end of the last wait until now: tell Android, so it
        // keeps the cores fast enough for the deadline (perf_hint.hpp). Not during fast-forward or a pause.
        perf_hint_.start(int64_t(kFrameSeconds * 1e9));
        if (work_start_.time_since_epoch().count() != 0 && !s_.paused.load() && !s_.fast_forward.load())
            perf_hint_.report(std::chrono::duration_cast<std::chrono::nanoseconds>(now - work_start_).count());
        if (unpaced_ || ntr::pad::unpaced.load() || s_.fast_forward.load() || s_.debug_speed.load() == 3) {
            next_ = now;
            work_start_ = clock::now();
            perf_end_ = {};
            return;
        }
        const int speed = s_.debug_speed.load() == 2 ? 4 : s_.debug_speed.load() == 1 ? 2 : 1;  // (developer: 2x, 4x)
        const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(kFrameSeconds / speed));
        if (next_.time_since_epoch().count() == 0 || now - next_ > std::chrono::milliseconds(100)) next_ = now;
        next_ += period;
        const bool late = next_ <= now;
        if (next_ > now) SDL_DelayPrecise(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(next_ - now).count()));
        work_start_ = clock::now();
        // The frame timing log: this frame from the end of the last one's wait to the end of its own.
        if (perf_end_.time_since_epoch().count() != 0 && !s_.paused.load()) {
            perf_.wait = late ? 0.0 : std::chrono::duration<double, std::milli>(work_start_ - now).count();
            perf_.total = std::chrono::duration<double, std::milli>(work_start_ - perf_end_).count();
            perf_.late = late;
            ntr::perf::frame(perf_);
            debug_total_ms_ = perf_.total, debug_game_ms_ = perf_.game;
        }
        perf_end_ = work_start_;
        // Developer pause (F10) and frame advance (F7): the game thread waits here, between frames.
        if (s_.debug_hold.load()) {
            while (s_.debug_hold.load() && !s_.debug_step.exchange(false) && !s_.quit.load()) SDL_Delay(5);
            next_ = {}, perf_end_ = {};  // (the time paused is not a slow frame)
        }
    }

    ntr::perf::Frame perf_;  // this frame's times so far (the frame timing log)
    double debug_total_ms_ = 0, debug_game_ms_ = 0;  // the last paced frame's times (the debug overlay)
    bool perf_cutscene_ = false;
    std::string perf_renderer_;  // (the context last given to the log)
    bool perf_context_cutscene_ = false;
    std::chrono::steady_clock::time_point perf_end_{};  // when the last frame's wait ended

    int last_wide_layer_ = -1;    // two-screen 3D: the screen engine A was on last frame,
    int dual_run_ = 0;            // frames in a row it changed screens,
    int dual_still_ = 0;          // frames since it last did,
    bool dual_3d_ = false;        // and whether the game is drawing its 3D on both screens
    ntr::PerfHint perf_hint_;
    std::chrono::steady_clock::time_point work_start_{};  // when this frame's work began (the end of the last wait)

    Shared& s_;
    SDL_Window* window_;  // (the window the game thread draws to)
    SDL_AudioStream* audio_;
    std::vector<ScriptStep> script_;
    uint64_t exit_after_;
    uint64_t bench_start_ns_ = 0;
    std::string test_name_;  // the developer test state loading (kTestSlot)
    bool unpaced_;
    ntr::Runtime* rt_ = nullptr;
    ntr::Frame last_{};  // (a copy: the runtime's goes when on_frame returns)
    bool have_last_ = false;
    int save_slot_ = 0, load_slot_ = 0;  // a save or load under way
    bool continue_ = false, resume_ = false;  // (set_resume)
    int start_slot_ = 0;                     // (set_start_slot)
    bool resume_cleared_ = false;  // the resume state was deleted as older than a cartridge save
    bool resume_pending_ = false;  // the resume state was asked for while another state was being saved
    std::vector<uint32_t> thumb_;        // the picture of the state being saved
    uint64_t frames_ = 0;
    double last_present_ms_ = 0;  // (present time of the last frame, for the frame-time probe)
    uint64_t video_asked_ = 0;  // the frame of the last renderer change asked for
    uint64_t fps_since_ = 0, fps_frames_ = 0;  // (the FPS counter)
    std::chrono::steady_clock::time_point next_{};
    ntr::GlPresenter* gl_ = nullptr;  // (null: the phone's fallback, the main thread draws)
    ph::Stick stick_;
    ph::actions::Layout play_;    // Button actions (ph_actions.hpp)
    ph::actions::Pointer pointer_;  // ... and its pointer on the game's screens
    bool last_blow_ = false;        // (the debug log's blow on / off)
#ifndef __ANDROID__
    int thumbs_version_ = -1;  // the slot pictures in gl_ (states_version)
    std::array<std::string, kSlots> times_{};
    std::string resume_time_;  // when the resume state was written ("" none)
#endif
};

// opt12: see the presenter machinery in the class. Drains the in-flight frame (it finishes on the
// presenter), joins the thread — it releases the GL context on its way out — and takes the context
// back on the calling (game) thread, so later drawing and gl.shutdown() work as before.
void Host::stop_presenter() {
#ifdef __SWITCH__
    // (opt15 spike: disarm the zero-copy present too — it shares the drain points, and its
    // swapchain must die before the runtime does.)
    if (zc_active_) {
        if (rt_) rt_->present_zerocopy_end();
        zc_active_ = false;
    }
    if (!presenter_started_) return;
    drain_presenter();
    {
        std::lock_guard<std::mutex> lock(present_mutex_);
        presenter_stop_ = true;
    }
    present_cv_.notify_all();
    SDL_WaitThread(presenter_thread_, nullptr);
    presenter_thread_ = nullptr;
    presenter_started_ = false;
    if (gl_) gl_->acquire();
#endif
}

// Everything the game thread needs to create and run the game.
struct GameThreadArgs {
    Shared* shared;
    SDL_Window* window;
    Host* host;
    std::vector<uint8_t> rom;
    ntr::GameCode code;
    ntr::RuntimeOptions options;
};

int SDLCALL game_thread(void* p) {
    auto* a = static_cast<GameThreadArgs*>(p);
    // The display's OpenGL context lives on this thread: the runtime's GPU renderer draws with it here.
    ntr::GlPresenter gl;
    std::string error;
    const bool have_gl = gl.init(a->window, error);
    std::fprintf(stderr, "[diag] game_thread: gl.init done, have_gl=%d\n", have_gl ? 1 : 0);
    if (have_gl) {
        std::fprintf(stderr, "video: OpenGL %s%s\n", gl.version().c_str(), gl.gpu_ok() ? "" : " (no GPU renderer)");
        ntr::log::set_gpu("OpenGL " + gl.version() + (gl.gpu_ok() ? "" : " (no GPU renderer)"));
        a->host->set_gl(&gl);
        // (Deko is exempt from this force: it runs on its own deko3d device, not on this GL context,
        // so the presenter's gpu_ok() — "the runtime's GPU renderer can run on this context" — says
        // nothing about it. The runtime's apply_video fallback check is the authority for Deko, and
        // gpu_ok() reports its outcome after the fact (the per-frame draw(), above). Without this
        // exemption the settings.ini GPU selection could never reach apply_video: gpu_ok() is always
        // false on Switch at boot, so every boot would force Software before the runtime ever saw Deko.)
        if (!gl.gpu_ok() && a->options.video.renderer != ntr::Renderer::Deko) {
            // (No GL renderer: fall back to software — but only the renderer. Resetting the whole
            // struct here wiped every boot-time video setting video_for() computed: on Switch
            // gpu_ok() is always false (switch_present.cpp: gpu_ok_ stays false), so interpolate
            // — and Warp, via stable_textures — never reached the runtime even with interpolate=1
            // in settings.ini. Phase M proved it: banner on, video: line with no ", 3D interpolated
            // to 60 fps" suffix, zero gx-interp lines. apply_video already forces scale=1 and
            // wide_extra=0 for software and ignores texture smoothing unless the renderer is OpenGL,
            // so keeping the rest is safe.)
            a->options.video.renderer = ntr::Renderer::Software;
            a->shared->gpu_failed = true;
        }
        a->shared->gl_display = 1;
    } else {
#ifdef __ANDROID__
        // The main thread draws the software renderer's frames with SDL's renderer instead.
        std::fprintf(stderr, "video: %s: the phone's fallback display, software renderer\n", error.c_str());
        ntr::log::set_gpu("no OpenGL ES 3: " + error);
        a->options.video = ntr::VideoSettings{};
        a->shared->gpu_failed = true;
        a->shared->gl_display = -1;
#else
        a->shared->start_error = "Cannot start OpenGL 3.3: " + error;
        a->shared->started = -1;
        a->shared->game_done = true;
        return 0;
#endif
    }
    {
        std::fprintf(stderr, "[diag] game_thread: Runtime::create...\n");
        std::unique_ptr<ntr::Runtime> rt = ntr::Runtime::create(std::move(a->rom), a->code, *a->host, std::move(a->options));
        a->host->attach(rt.get());
        std::fprintf(stderr, "[diag] game_thread: Runtime::create done\n");
        a->shared->started = 1;
        a->shared->exit_code = rt->run();
        a->host->stop_presenter();  // (opt12: drain + join the presenter thread and take the GL context
                                    // back before the runtime and the presenter are destroyed below)
        // (rt is destroyed here, on this thread: the GPU renderer's resources need the context)
    }
    if (have_gl) {
        ntr::second::release();
        gl.shutdown();
    }
    a->shared->game_done = true;
    return 0;
}

// The keyboard and gamepad through the player's button map (the menu's Buttons category; button_map.hpp). The
// numbers it keeps are SDL's own:
static_assert(ntr::kPadSouth == SDL_GAMEPAD_BUTTON_SOUTH && ntr::kPadEast == SDL_GAMEPAD_BUTTON_EAST &&
              ntr::kPadWest == SDL_GAMEPAD_BUTTON_WEST && ntr::kPadNorth == SDL_GAMEPAD_BUTTON_NORTH &&
              ntr::kPadBack == SDL_GAMEPAD_BUTTON_BACK && ntr::kPadGuide == SDL_GAMEPAD_BUTTON_GUIDE &&
              ntr::kPadStart == SDL_GAMEPAD_BUTTON_START && ntr::kPadLeftStick == SDL_GAMEPAD_BUTTON_LEFT_STICK &&
              ntr::kPadRightStick == SDL_GAMEPAD_BUTTON_RIGHT_STICK &&
              ntr::kPadLeftShoulder == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER &&
              ntr::kPadRightShoulder == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER &&
              ntr::kPadUp == SDL_GAMEPAD_BUTTON_DPAD_UP && ntr::kPadDown == SDL_GAMEPAD_BUTTON_DPAD_DOWN &&
              ntr::kPadLeft == SDL_GAMEPAD_BUTTON_DPAD_LEFT && ntr::kPadRight == SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
static_assert(SDL_SCANCODE_X == 27 && SDL_SCANCODE_Z == 29 && SDL_SCANCODE_RSHIFT == 229 && SDL_SCANCODE_BACKSPACE == 42);

uint32_t keyboard_buttons(const ntr::ButtonMap& m) {
    const bool* k = SDL_GetKeyboardState(nullptr);
    uint32_t b = 0;
    for (int i = 0; i < ntr::kDsButtons; i++)
        if (const int sc = m.key[size_t(i)]; sc > 0 && sc < SDL_SCANCODE_COUNT && k[sc]) b |= ntr::ds_bit(i);
    if (m.select_key2 > 0 && m.select_key2 < SDL_SCANCODE_COUNT && k[m.select_key2]) b |= ntr::KeySelect;
    return b;
}

uint32_t key_bit(const ntr::ButtonMap& m, SDL_Scancode sc) { return ntr::key_bits(m, int(sc)); }

// Gamepad: by position by default (the DS's A is the right face button, as on a Nintendo pad), else as remapped.
uint32_t pad_button_bit(const ntr::ButtonMap& m, int button) { return ntr::pad_bits(m, button); }

// `stick`: the left stick is the analog stick (ph_stick.hpp), not the D-pad.
uint32_t gamepad_buttons(SDL_Gamepad* pad, bool stick, const ntr::ButtonMap& m) {
    if (!pad) return 0;
    uint32_t b = 0;
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
        if (SDL_GetGamepadButton(pad, SDL_GamepadButton(i))) b |= pad_button_bit(m, i);
    if (stick) return b;
    const float x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
    // (No Y flip here: SDL_GetGamepadAxis LEFTY is standard polarity on the Switch — the
    // driver negates libnx's positive-up sticks.y (SDL_sysjoystick.c:594, pinned c329016c),
    // so stick-up reads negative and y < -d below gives KeyUp, like PC SDL. The d6af4a9
    // "y = -y" rested on the false premise that stick-up reads +1; it mapped up to KeyDown
    // in D-pad mode. Removed.)
    const float y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
    if (std::hypot(x, y) > 0.35f) {  // the nearest of eight directions
        const float d = 0.38268343f * std::hypot(x, y);  // sin(22.5 degrees)
        if (x < -d) b |= ntr::KeyLeft;
        if (x > d) b |= ntr::KeyRight;
        if (y < -d) b |= ntr::KeyUp;
        if (y > d) b |= ntr::KeyDown;
    }
    return b;
}

#ifdef __SWITCH__
// Phase J input instrumentation. Every line goes to stderr (on Switch, the
// sdmc:/switch/ph-recomp/stderr.log redirect from Phase I). One line per
// human-speed input event or per boot; nothing is logged per frame, so this
// cannot spam the log. It only diagnoses the input path; it changes no
// behavior. (Driver-level fact, Nov 26: SDL3-nx DOES supply a complete
// Joy-Con gamepad mapping — SWITCH_JoystickGetGamepadMapping in
// src/joystick/switch/SDL_sysjoystick.c — so "no mapping exists" is already
// ruled out; these lines show whether the buttons actually arrive.)
const char* phasej_layout_name(Layout layout) {
    switch (layout) {
        case Layout::Top: return "top";
        case Layout::Both: return "both";
        default: return "bottom";
    }
}

void phasej_log_views(const char* when, int win_w, int win_h, Layout layout, bool stretch, int wide_extra,
                      int wide_layer) {
    const ntr::Views v = ntr::compute_views(float(win_w), float(win_h), layout, stretch, wide_extra, wide_layer);
    std::fprintf(stderr,
                 "[phasej] %s: window %dx%d layout=%s stretch=%d top_shown=%d top=(%.0f,%.0f,%.0f,%.0f) "
                 "bottom_shown=%d bottom=(%.0f,%.0f,%.0f,%.0f)\n",
                 when, win_w, win_h, phasej_layout_name(layout), stretch ? 1 : 0, v.top_shown ? 1 : 0, v.top.x,
                 v.top.y, v.top.w, v.top.h, v.bottom_shown ? 1 : 0, v.bottom.x, v.bottom.y, v.bottom.w,
                 v.bottom.h);
}

void phasej_log_gamepad(SDL_Gamepad* pad, const char* when) {
    if (!pad) {
        std::fprintf(stderr, "[phasej] %s: no gamepad open (SDL_OpenGamepad failed or none added)\n", when);
        return;
    }
    const char* name = SDL_GetGamepadName(pad);
    char* mapping = SDL_GetGamepadMapping(pad);
    SDL_Joystick* joy = SDL_GetGamepadJoystick(pad);
    const int nbuttons = joy ? SDL_GetNumJoystickButtons(joy) : -1;
    const int naxes = joy ? SDL_GetNumJoystickAxes(joy) : -1;
    std::fprintf(stderr, "[phasej] %s: id=%u name=%s buttons=%d axes=%d mapping=%s\n", when,
                 (unsigned)SDL_GetGamepadID(pad), name ? name : "(null)", nbuttons, naxes,
                 mapping ? mapping : "(null)");
    if (mapping) SDL_free(mapping);
}
#endif

void error_box(const std::string& text, SDL_Window* window = nullptr) {
    std::fprintf(stderr, "%s\n", text.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, text.c_str(), window);
}

#ifndef __ANDROID__
// The renderer chosen, in short, for a bug report ("GPU 4x").
std::string renderer_text(const Settings& s) {
    const char* const renderers[] = {"Software", "GPU", "Compute"};
    return std::string(renderers[!s.gpu ? 0 : s.compute ? 2 : 1]) + " " + std::to_string(s.gpu ? s.scale : 1) + "x";
}
#endif

#ifdef PH_PC_SETUP
// ---- first-run setup (PC): the player's ROM → ph_game.dll in the data folder, built here (game_builder.cpp) ----

// The system's open-file dialog; "" when cancelled.
fs::path pick_rom_file() {
#ifdef _WIN32
    std::string error;
    const std::string picked = ntr::win_pick_rom(error);
    if (!error.empty()) error_box(error);
    return picked.empty() ? fs::path() : fs::u8path(picked);
#else
    struct Pick {
        std::atomic<int> done{0};
        std::string path;
    } pick;
    static const SDL_DialogFileFilter filters[] = {{"Nintendo DS ROM", "nds"}, {"All files", "*"}};
    SDL_ShowOpenFileDialog(
        [](void* user, const char* const* files, int) {
            auto* p = static_cast<Pick*>(user);
            if (files && files[0]) p->path = files[0];
            p->done = 1;
        },
        &pick, nullptr, filters, 2, nullptr, false);
    while (!pick.done) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {}
        SDL_Delay(15);
    }
    return pick.path.empty() ? fs::path() : fs::u8path(pick.path);
#endif
}

// The ROM kept in the data folder after setup: rom/azee.nds (USA) or rom/azep.nds (Europe); "" when none.
fs::path kept_rom(const fs::path& data_dir) {
    std::error_code ec;
    for (const char* name : {"azee.nds", "azep.nds"})
        if (fs::exists(data_dir / "rom" / name, ec)) return data_dir / "rom" / name;
    return {};
}

bool build_module(const fs::path& data_dir, const fs::path& rom_path, const fs::path& module);

// ---- Migrate: save states made with another ROM of this game (a patched or clean dump) ----
// A state loads only with the ROM it was made with (its cart id: the header's game code, its CRC above;
// savestate.cpp). The ROM replaced by Change ROM is kept in rom\previous\ (named by SHA-1) for that.

// The cart id the save states of this ROM carry; 0 when it cannot be read.
uint32_t rom_state_id(const fs::path& rom) {
    std::ifstream f(rom, std::ios::binary);
    uint8_t h[0x160] = {};
    if (!f.read(reinterpret_cast<char*>(h), sizeof h)) return 0;
    uint32_t code = 0;
    std::memcpy(&code, h + 0x0C, 4);
    return code ^ (uint32_t(h[0x15E] | (h[0x15F] << 8)) << 16);
}

// The ROM's game code ("AZEE"), "" when it cannot be read.
std::string rom_game_code(const fs::path& rom) {
    std::ifstream f(rom, std::ios::binary);
    char h[16] = {};
    if (!f.read(h, sizeof h)) return {};
    return std::string(h + 12, 4);
}

// The cart id in a save state file's header (magic "NTRS", version, id), 0 when it is not a state.
uint32_t state_file_id(const fs::path& state) {
    std::ifstream f(state, std::ios::binary);
    uint8_t h[12] = {};
    if (!f.read(reinterpret_cast<char*>(h), sizeof h)) return 0;
    uint32_t magic = 0, id = 0;
    std::memcpy(&magic, h, 4);
    std::memcpy(&id, h + 8, 4);
    return magic == 0x5354524Eu ? id : 0;
}

struct ForeignState {
    int slot = 0;
    uint32_t id = 0;
    std::string when;
};

// The save state slots made with another ROM of this game than `current` (the low half of the id: the same game
// code start), newest first.
std::vector<ForeignState> foreign_states(const fs::path& data_dir, uint32_t current) {
    std::vector<std::pair<fs::file_time_type, ForeignState>> found;
    std::error_code ec;
    const fs::path dir = data_dir / "states";
    for (int slot = 1; current && slot <= kSlots; slot++) {
        const fs::path state = slot_file(dir, slot, "state");
        const uint32_t id = state_file_id(state);
        if (!id || id == current || ((id ^ current) & 0xFFFFu) != 0) continue;
        std::string when;
        if (std::ifstream t(slot_file(dir, slot, "txt")); t) std::getline(t, when);
        found.push_back({fs::last_write_time(state, ec), {slot, id, when.empty() ? "saved" : when}});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<ForeignState> out;
    for (const auto& f : found) out.push_back(f.second);
    return out;
}

// Keeps a copy of `rom` in rom\previous\ (unless its SHA-1 is `skip_sha1`: the ROM replacing it).
void keep_previous_rom(const fs::path& data_dir, const fs::path& rom, const std::string& skip_sha1) {
    std::error_code ec;
    const std::vector<uint8_t> bytes = read_file(rom);
    if (bytes.empty()) return;
    const std::string sha = ntr::to_hex(ntr::sha1(bytes));
    if (sha == skip_sha1) return;
    const fs::path dir = data_dir / "rom" / "previous";
    fs::create_directories(dir, ec);
    if (!fs::exists(dir / (sha + ".nds"), ec)) fs::copy_file(rom, dir / (sha + ".nds"), ec);
}

// The kept previous ROM whose save states carry `id`, or none.
fs::path previous_rom_for(const fs::path& data_dir, uint32_t id) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(data_dir / "rom" / "previous", ec))
        if (e.path().extension() == ".nds" && rom_state_id(e.path()) == id) return e.path();
    return {};
}

// Asks for the ROM (until a supported one or Quit), keeps a copy in the data folder, builds the game with a progress
// window. Returns false when the player quits or the build fails (after saying why).
bool first_run_setup(const fs::path& data_dir, fs::path& rom_path, const fs::path& module) {
    std::error_code ec;
    for (;;) {
        if (!rom_path.empty() && fs::exists(rom_path, ec)) {
            const std::vector<uint8_t> rom = read_file(rom_path);
            const ntr::KnownRom* known = ntr::find_known_rom(ntr::sha1(rom));
            if (known && known->supported && ph::select_release(known->game_code)) {
                std::string lower_code = known->game_code;
                for (char& ch : lower_code)
                    if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
                const fs::path kept = data_dir / "rom" / (lower_code + ".nds");
                if (rom_path != kept) {
                    fs::create_directories(kept.parent_path(), ec);
                    // (the ROM it replaces: kept in rom\previous\, so states made with it can be migrated)
                    const std::string new_sha1 = ntr::to_hex(ntr::sha1(rom));
                    if (const fs::path old = kept_rom(data_dir); !old.empty()) keep_previous_rom(data_dir, old, new_sha1);
                    for (const char* name : {"azee.nds", "azep.nds"})  // (one kept ROM: a new region replaces the old)
                        fs::remove(data_dir / "rom" / name, ec);
                    std::ofstream(kept, std::ios::binary).write(reinterpret_cast<const char*>(rom.data()),
                                                                std::streamsize(rom.size()));
                    rom_path = kept;
                }
                break;
            }
            error_box(rom_path.string() + " is not a supported Phantom Hourglass dump (USA or Europe, clean or "
                      "patched).\nSHA-1 " + ntr::to_hex(ntr::sha1(rom)));
        }
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Select ROM..."},
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit"}};
        const SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, nullptr, kTitle,
            "Welcome! Select your own Phantom Hourglass dump: USA or Europe, the clean ROM or the D-pad / button "
            "controls patch.\n\nThe game is then built on this PC from it, once (about a minute). Nothing is downloaded.",
            2, buttons, nullptr};
        int choice = 0;
        if (!SDL_ShowMessageBox(&box, &choice) || choice != 1) return false;
        rom_path = pick_rom_file();
        if (rom_path.empty()) continue;
    }

    return build_module(data_dir, rom_path, module);
}

// Builds the game from `rom_path` into `module`, with a small progress window; the work files go under `data_dir`
// (build-tools\, build-work\, opt\: removed afterwards). False after saying why when it fails.
bool build_module(const fs::path& data_dir, const fs::path& rom_path, const fs::path& module) {
    // ---- build, with a small progress window ----
    SDL_Window* window = SDL_CreateWindow(kTitle, 520, 120, 0);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    std::atomic<int> progress{0};
    std::atomic<bool> finished{false}, clang_phase{false};
    std::string error;
    std::thread worker([&] {
        const auto u8 = [](const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); };
        // The compiler's files travel inside the exe: unpack them next to the work folder, remove them afterwards.
        const fs::path tools = data_dir / "build-tools";
        error = ntr::unpack_toolchain(u8(tools));
#ifdef PH_PC_CLANG
        // clang first (pc_optimizer.cpp): recompile to C, then clang -O2 compiles it; TinyCC only when that fails.
        if (error.empty()) {
            const fs::path opt = ntr::pc_opt_dir(data_dir);
            std::error_code opt_ec;
            std::atomic<int> step{0};
            std::string clang_error = ntr::build_game(u8(rom_path), u8(tools), u8(module), u8(data_dir / "build-work"),
                                                     step, u8(opt / "gen"), false);
            if (clang_error.empty()) {
                fs::rename(tools / "tcc" / "include", opt / "inc", opt_ec);
                if (!opt_ec) fs::rename(tools / "rt", opt / "rt", opt_ec);
                if (opt_ec) clang_error = "cannot keep the compiler's headers: " + opt_ec.message();
            }
            if (clang_error.empty()) {
                clang_phase = true;
                clang_error = ntr::pc_clang_build(data_dir, module, progress);
            }
            fs::remove_all(opt, opt_ec);
            if (!clang_error.empty()) {  // (TinyCC: a working, slower game)
                std::fprintf(stderr, "setup: clang failed, TinyCC instead: %s\n", clang_error.c_str());
                clang_phase = false;
                error = ntr::build_game(u8(rom_path), u8(tools), u8(module), u8(data_dir / "build-work"), progress);
            }
        }
#else
        if (error.empty())
            error = ntr::build_game(u8(rom_path), u8(tools), u8(module), u8(data_dir / "build-work"), progress);
#endif
        std::error_code rm_ec;
        fs::remove_all(tools, rm_ec);
        finished = true;
    });
    const uint64_t start = SDL_GetTicks();
    while (!finished) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {}  // (closing the window waits for the build: TinyCC can't be stopped midway)
        const int p = progress;
        if (window) {
            const uint64_t s = (SDL_GetTicks() - start) / 1000;
            char clock[16];
            std::snprintf(clock, sizeof clock, " (%u:%02u)", unsigned(s / 60), unsigned(s % 60));
            const std::string title = std::string(clang_phase ? "Compiling the game with clang (best speed, once)... "
                                                  : p < 20 ? "Recompiling your ROM... " : "Building the game... ") +
                                      std::to_string(p) + "%" + clock;
            SDL_SetWindowTitle(window, title.c_str());
        }
        if (renderer) {
            SDL_SetRenderDrawColor(renderer, 24, 26, 30, 255);
            SDL_RenderClear(renderer);
            const SDL_FRect back = {20, 50, 480, 20}, bar = {20, 50, 480.0f * float(p) / 100.0f, 20};
            SDL_SetRenderDrawColor(renderer, 60, 64, 72, 255);
            SDL_RenderFillRect(renderer, &back);
            SDL_SetRenderDrawColor(renderer, 47, 158, 110, 255);
            SDL_RenderFillRect(renderer, &bar);
            SDL_RenderPresent(renderer);
        }
        SDL_Delay(30);
    }
    worker.join();
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    if (!error.empty()) {
        error_box("The game could not be built:\n" + error);
        return false;
    }
    std::fprintf(stderr, "setup: game built in %.1f s\n", double(SDL_GetTicks() - start) / 1000.0);
    return true;
}

// ---- the launcher (PC): Continue / Start game, Change ROM, Rebuild game, Open data folder and the main settings ----

// Whether `path` is a Phantom Hourglass dump this program can build; else `why` says what it is.
bool supported_rom(const fs::path& path, std::string& why) {
    const std::vector<uint8_t> rom = read_file(path);
    if (rom.empty()) return why = "Cannot read " + path.string(), false;
    const ntr::KnownRom* known = ntr::find_known_rom(ntr::sha1(rom));
    if (known && known->supported && ph::select_release(known->game_code)) return true;
    why = path.string() + " is not a supported Phantom Hourglass dump (USA or Europe, clean or patched).\nSHA-1 " +
          ntr::to_hex(ntr::sha1(rom));
    return false;
}

// "Report a bug" in the launcher (before the game starts): the ROM kept, if there is one, and the settings.
void launcher_bug_report(const fs::path& data_dir, const fs::path& rom, const Settings& s) {
    ntr::BugReportInfo info{data_dir, "none", "(no ROM yet)", "-", renderer_text(s)};
    if (!rom.empty()) {
        const std::vector<uint8_t> bytes = read_file(rom);
        const ntr::Sha1Digest digest = ntr::sha1(bytes);
        const ntr::KnownRom* k = ntr::find_known_rom(digest);
        info.rom_sha1 = ntr::to_hex(digest);
        info.rom_code = k ? k->game_code
                          : bytes.size() >= 16 ? std::string(reinterpret_cast<const char*>(&bytes[12]), 4) : "?";
        info.rom_release = k ? k->description : "(not a known dump)";
    }
    std::string error;
    const fs::path report = ntr::write_bug_report(info, error);
    if (!report.empty()) ntr::open_bug_report(report, info, error);
    if (!error.empty()) error_box(error);
}

void info_box(const std::string& text) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, kTitle, text.c_str(), nullptr);
}

// Migrate: a save state made with another ROM of this game opens with that ROM (kept in rom\previous\, else the player
// selects it), built beside the game in migrate\. The player saves in the game, and the in-game save (the same for
// every dump of a release) then plays with the current ROM. `slot` 0: the player picks one (`ask`: the launcher; else
// --migrate, which only uses a kept ROM). True when `m` is ready to run.
bool prepare_migration(const fs::path& data_dir, const fs::path& current_rom, int slot, bool ask, Migration& m) {
    const uint32_t current = rom_state_id(current_rom);
    const std::string code = rom_game_code(current_rom);
    const std::vector<ForeignState> states = foreign_states(data_dir, current);
    if (states.empty()) {
        const std::string none = "There are no save states here made with another ROM of Phantom Hourglass.";
        if (ask) info_box(none);
        else error_box(none);
        return false;
    }
    const ForeignState* pick = nullptr;
    if (slot) {
        for (const ForeignState& f : states)
            if (f.slot == slot) pick = &f;
        if (!pick) return error_box("Slot " + std::to_string(slot) + " was not made with another ROM of this game."), false;
    } else {
        const size_t n = std::min<size_t>(states.size(), 6);
        std::vector<std::string> labels;
        for (size_t i = 0; i < n; i++) labels.push_back("Slot " + std::to_string(states[i].slot) + " (" + states[i].when + ")");
        std::vector<SDL_MessageBoxButtonData> buttons;
        for (size_t i = 0; i < n; i++)
            buttons.push_back({i == 0 ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0u, int(i) + 1, labels[i].c_str()});
        buttons.push_back({SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"});
        const std::string text = std::to_string(states.size()) +
            " save state(s) here were made with another ROM of Phantom Hourglass (a patched or clean dump), so they "
            "don't load with yours.\n\nPick one: the game opens there with that ROM. Save in the game (Menu, Save), "
            "then close the game. Your progress is then in your save file, and it plays with your current ROM.";
        const SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, nullptr, kTitle, text.c_str(), int(buttons.size()),
                                        buttons.data(), nullptr};
        int choice = 0;
        if (!SDL_ShowMessageBox(&box, &choice) || choice <= 0) return false;
        pick = &states[size_t(choice - 1)];
    }
    const std::string slot_name = "slot " + std::to_string(pick->slot);
    fs::path rom = previous_rom_for(data_dir, pick->id);
    if (rom.empty()) {
        if (!ask) return error_box("No kept ROM (rom\\previous\\) matches " + slot_name + "."), false;
        info_box("Select the ROM " + slot_name + " was made with (for example your D-pad patched dump). A copy is kept for next time.");
        const fs::path picked = pick_rom_file();
        if (picked.empty()) return false;
        std::string why;
        if (!supported_rom(picked, why)) return error_box(why), false;
        if (rom_state_id(picked) != pick->id)
            return error_box(picked.string() + " is not the ROM " + slot_name + " was made with."), false;
        keep_previous_rom(data_dir, picked, "");
        rom = previous_rom_for(data_dir, pick->id);
        if (rom.empty()) rom = picked;
    }
    if (rom_game_code(rom) != code)
        return error_box(slot_name + " is from another region (" + rom_game_code(rom) + ", your ROM is " + code +
                         "): its save would not be yours."), false;
    const fs::path dir = data_dir / "migrate", module = dir / "game" / ntr::default_module_path().filename();
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(module.parent_path(), ec);
    if (!build_module(dir, rom, module)) return false;
    m.slot = pick->slot, m.rom = rom, m.module = module;
    if (ask)
        info_box("The game now opens at " + slot_name + " with that ROM. Save in the game (Menu, Save), then close "
                 "the game: your save file then has that progress, for your current ROM.");
    return true;
}

std::string mib(uintmax_t bytes) { return std::to_string((bytes + (1u << 19)) >> 20) + " MB"; }

std::string u8_string(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

// 0: quit, 1: start the game, 2: continue from the resume state, 3: Migrate (`migration`). `rom_path` becomes the ROM the game was built from
// when the player builds again here; game/ph_game.id is written after each build (removed when one fails, so the
// next start builds again). Saves, save states and settings stay.
int run_launcher(const fs::path& data_dir, fs::path& rom_path, const fs::path& module, const fs::path& id_path,
                 const std::string& exe_id, Migration& migration) {
    const fs::path settings_path = data_dir / "settings.ini";
    Settings s = load_settings(settings_path);
    ntr::launcher::Window win(kTitle, ph::kHdFontData, ph::kHdFontSize);
    if (!win.ok()) return 1;  // (no window for it: straight into the game, as before)
    const auto build = [&](fs::path rom) {
        std::error_code ec;
        win.hide();
        if (first_run_setup(data_dir, rom, module)) {
            rom_path = rom;
            if (!exe_id.empty()) std::ofstream(id_path) << exe_id << '\n';
        } else {
            fs::remove(id_path, ec);
        }
        win.show();
    };
    for (;;) {
        std::error_code ec;
        ntr::launcher::View v;
        v.app_name = "Phantom Hourglass Recomp";
        v.short_name = "PH";
        v.series = "THE LEGEND OF ZELDA";
        v.title = "Phantom Hourglass";
#ifdef PH_BUILD_LABEL
        v.version = PH_BUILD_LABEL;
#endif
        v.art = 0;  // (the sea)
        v.accent = 0xF5A524;
        const fs::path rom = rom_path.empty() ? kept_rom(data_dir) : rom_path;
        const std::string name = u8_string(rom.filename());
        if (!rom.empty())
            v.rom_line = name + (name == "azep.nds" ? " (Europe), " : name == "azee.nds" ? " (USA), " : ", ") +
                         mib(fs::file_size(rom, ec));
        std::string built_id;
        if (std::ifstream f(id_path); f) std::getline(f, built_id);
        v.can_play = fs::exists(module, ec) && (exe_id.empty() || built_id == exe_id);
        v.game_line = v.can_play ? "Built for this version, " + mib(fs::file_size(module, ec))
                                 : "Not built for this version yet: Rebuild game";
        v.data_dir = u8_string(data_dir);
        v.resume_time = resume_time(data_dir / "states");
        if (const size_t n = rom.empty() ? 0 : foreign_states(data_dir, rom_state_id(rom)).size(); n) {
            v.can_migrate = true;
            v.migrate_line = std::to_string(n) + (n == 1 ? " state" : " states") +
                             " made with another ROM (for example a patched one): open one with it, save in the game";
        }
        const bool gl = s.gpu && !s.compute;  // (texture filtering: the OpenGL renderer only)
        constexpr int kWideModes[] = {0, 3, 1, 2};  // the Widescreen row: 4:3 (off), 16:10, 16:9, 21:9
        int wide = 0;
        for (int i = 1; i < 4; i++)
            if (s.wide && s.gpu && kWideModes[i] == s.wide_mode) wide = i;
        int res = 1;
        for (int i = 0; i < 4; i++)
            if (kScales[i] == s.scale) res = i;
        v.options = {
            {"Screen", {"Touch", "Top", "Both"}, int(s.layout), {true, true, true}},
            {"Renderer", {"Software", "GPU", "Compute"}, !s.gpu ? 0 : s.compute ? 2 : 1, {true, true, true}},
            {"Resolution", {"2x", "4x", "6x", "8x"}, res, {s.gpu, s.gpu, s.gpu, s.gpu}},
            {"3D textures", {"Pixels", "Smooth", "Sharp", "xBR"}, gl ? s.textures : 0, {true, gl, gl, gl}},
            {"Widescreen", {"4:3", "16:10", "16:9", "21:9"}, wide, {true, s.gpu, s.gpu, s.gpu}},
            // 3D at 60 fps by blending the game's 30 fps 3D (a test: off until tried; one frame more latency).
            {"3D frame rate (test)", {"30 fps", "60 fps"}, s.interp ? 1 : 0, {true, true}},
            {"Fullscreen", {"Off", "On"}, s.fullscreen ? 1 : 0, {true, true}},
            {"HD text", {"Off", "On"}, s.hd_text ? 1 : 0, {true, true}},
            // Developer option, for testing only (gameplay bugs may happen; not saved): no 60 fps limit, no sound.
            {"Developer (testing only)", {"60 fps", "Unpaced"}, ntr::pad::unpaced.load() ? 1 : 0, {true, true}},
            // Developer option: the frame timing log in log.txt, with each slow frame (for slowdown reports).
            {"Performance log (developer)", {"Off", "On"}, s.perf_log ? 1 : 0, {true, true}},
        };
        switch (win.run(v)) {
            case ntr::launcher::Action::Quit: return 0;
            case ntr::launcher::Action::Play: return 1;
            case ntr::launcher::Action::Continue: return 2;
            case ntr::launcher::Action::Rebuild: {
                const fs::path from = kept_rom(data_dir);
                build(from.empty() ? rom_path : from);  // (none at all: the setup asks for one)
                break;
            }
            case ntr::launcher::Action::ChangeRom: {
                const fs::path picked = pick_rom_file();
                std::string why;
                if (picked.empty()) break;
                if (!supported_rom(picked, why)) {
                    error_box(why);
                    break;
                }
                build(picked);
                break;
            }
            case ntr::launcher::Action::OpenFolder: {
                fs::create_directories(data_dir, ec);
                const auto u8 = fs::absolute(data_dir, ec).generic_u8string();
                const std::string url = "file:///" + std::string(u8.begin(), u8.end());
                if (!SDL_OpenURL(url.c_str())) error_box("Cannot open " + url + ": " + SDL_GetError());
                break;
            }
            case ntr::launcher::Action::ReportBug: launcher_bug_report(data_dir, rom, s); break;
            case ntr::launcher::Action::Migrate:
                win.hide();
                if (prepare_migration(data_dir, rom, 0, true, migration)) return 3;
                win.show();
                break;
            case ntr::launcher::Action::Changed: {
                const int c = v.options[size_t(win.changed_option)].chosen;
                switch (win.changed_option) {
                    case 0: s.layout = Layout(c); break;
                    case 1: s.gpu = c >= 1, s.compute = c == 2; break;
                    case 2: s.scale = kScales[c]; break;
                    case 3: s.textures = c; break;
                    case 4:
                        s.wide = c != 0;
                        if (c) s.wide_mode = kWideModes[c];
                        break;
                    case 5: s.interp = c == 1; break;
                    case 6: s.fullscreen = c == 1; break;
                    case 7: s.hd_text = c == 1; break;
                    case 8: ntr::pad::unpaced = c == 1; break;  // (not saved: the next start is paced)
                    case 9: s.perf_log = c == 1; break;
                    default: break;
                }
                save_settings(settings_path, s);
                break;
            }
            default: break;
        }
    }
}
#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef __SWITCH__
    // Startup errors print to stderr, which goes nowhere on Switch: mirror
    // it to a file on the card so a silent return to HOME is diagnosable
    // instead of invisible (Phase I: the first boot exited 1 before any
    // window existed and left no trace). Best-effort only: the directory
    // is created first, and the redirect only happens if the file opens,
    // so a failed redirect leaves stderr as-is and the boot continues.
    std::error_code log_ec;
    std::filesystem::create_directories("sdmc:/switch/ph-recomp", log_ec);
    if (FILE* probe = std::fopen("sdmc:/switch/ph-recomp/stderr.log", "w")) {
        std::fclose(probe);
        std::freopen("sdmc:/switch/ph-recomp/stderr.log", "w", stderr);
    }
#endif
    // Diagnostic (boot-crash build): stderr is buffered by default, so a
    // crash loses the unflushed tail — the first ee5de639 crash log was 6
    // lines / 1024 B with no fault line. Make stderr unbuffered so every
    // print lands in the log the moment it is written.
    std::setvbuf(stderr, NULL, _IONBF, 0);
#if defined(__SWITCH__) && defined(PH_BUILD_LABEL)
    std::fprintf(stderr, "build: %s\n", PH_BUILD_LABEL);  // (which NRO wrote this log)
#endif
    // ---- arguments ----
    fs::path rom_path, save_path, data_dir, script_path, module_path = ntr::default_module_path();
    uint64_t exit_after = 0;
    int pad_mode_arg = -1;  // --pad-mode
    bool dev_arg = false;
    fs::path load_state_arg;
    std::string warp_arg;          // --warp COURSE
    int warp_map_arg = 0, warp_entrance_arg = 0;
    bool join_screens_arg = false;
    bool fullscreen_arg = false, unpaced = false, read_only_save = false, continue_arg = false, wide_arg = false, wide21_arg = false, wide1610_arg = false;
    bool fps_probe_arg = false, hd_text_arg = false, frame_time_arg = false, setup_arg = false, no_launcher_arg = false;
    int migrate_arg = 0;
    Migration migration;
    bool perf_log_arg = false;
    bool interpolate_arg = false, gx_probe_arg = false, gx_check_arg = false, arm7_pc_arg = false, arm7_hot_arg = false;
    uint64_t gx_dump_arg = 0;
    std::string renderer_arg, textures_arg;
    int scale_arg = 0, fixes_arg = -1, language_arg = -2;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        const bool has = i + 1 < argc;
        if (a == "--save-file" && has) save_path = argv[++i];
        else if (a == "--data-dir" && has) data_dir = argv[++i];
        else if (a == "--input-script" && has) script_path = argv[++i];
        else if (a == "--exit-after-frames" && has) exit_after = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--module" && has) module_path = argv[++i];
        else if (a == "--renderer" && has) renderer_arg = argv[++i];
        else if (a == "--scale" && has) scale_arg = std::atoi(argv[++i]);
        else if (a == "--fullscreen") fullscreen_arg = true;
        else if (a == "--unpaced") unpaced = true;
        else if (a == "--dev") dev_arg = true;
        else if (a == "--load-state" && has) load_state_arg = argv[++i];
        else if (a == "--warp" && has) {
            warp_arg = argv[++i];
            const auto number = [&](int& out) {  // (the optional map, then entrance: plain numbers)
                if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') out = std::atoi(argv[++i]);
            };
            number(warp_map_arg);
            number(warp_entrance_arg);
        }
        else if (a == "--read-only-save") read_only_save = true;
        else if (a == "--continue") continue_arg = true;
        else if (a == "--start-slot" && has) migration.slot = std::atoi(argv[++i]);  // (Android Migrate: ROM, --module given)
        else if (a == "--migrate" && has) migrate_arg = std::atoi(argv[++i]);  // (PC: Migrate that slot, no launcher)
        else if (a == "--wide") wide_arg = true;
        else if (a == "--wide21") wide_arg = wide21_arg = true;
        else if (a == "--wide1610") wide_arg = wide1610_arg = true;
        else if (a == "--fps-probe") fps_probe_arg = true;
        else if (a == "--interpolate") interpolate_arg = true;
        else if (a == "--perf-log") perf_log_arg = true;
        else if (a == "--gx-probe") gx_probe_arg = true;
        else if (a == "--gx-check") gx_check_arg = true;
        else if (a == "--gx-dump-at-frame" && has) gx_dump_arg = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--frame-time") frame_time_arg = true;
        else if (a == "--arm7-pc") arm7_pc_arg = true;
        else if (a == "--arm7-hot") arm7_hot_arg = true;
        else if (a == "--textures" && has) textures_arg = argv[++i];
        else if (a == "--pad-mode" && has) {
            const std::string m = argv[++i];
            pad_mode_arg = m == "auto" ? 0 : m == "controller" ? 1 : m == "touch" ? 2 : -2;
            if (pad_mode_arg == -2) {
                std::fprintf(stderr, "--pad-mode takes auto, controller or touch, not %s\n", m.c_str());
                return 2;
            }
        }
        else if (a == "--fixes" && has) fixes_arg = std::atoi(argv[++i]);
        else if (a == "--language" && has) {
            language_arg = parse_language(argv[++i]);
            if (language_arg < kLangAuto) {
                std::fprintf(stderr, "unknown language %s (expected auto, en, fr, es, ja, de or it)\n", argv[i]);
                return 2;
            }
        }
        else if (a == "--hd-text") hd_text_arg = true;
        else if (a == "--join-screens") join_screens_arg = true;
        else if (a == "--setup") setup_arg = true;
        else if (a == "--no-launcher") no_launcher_arg = true;  // (PC: build the game again from the kept ROM, or a new one)
        else if (a == "--no-settings") {}  // (accepted: tests never write settings anyway, see below)
        else if (!a.empty() && a[0] != '-' && rom_path.empty()) rom_path = a;
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    const bool testing = !script_path.empty() || exit_after != 0;

    // Fingers are handled as fingers (the touch screen), not as a pretend mouse.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    const fs::path base = SDL_GetBasePath() ? fs::path(SDL_GetBasePath()) : fs::path(".");
#ifdef __SWITCH__
    (void)base;  // (unused on Switch: the data dir and ROM path are hardcoded sdmc: paths below)
#endif

    // ---- where settings and saves live: --data-dir, else data\ next to the program (portable.txt), else per user ----
    std::error_code ec;
    if (data_dir.empty()) {
#ifdef __SWITCH__
        data_dir = "sdmc:/switch/ph-recomp/data";
#else
        if (fs::exists(base / "portable.txt", ec)) {
            data_dir = base / "data";
        } else if (char* pref = SDL_GetPrefPath("PH-Recomp", PH_DATA_NAME)) {
            data_dir = pref;
            SDL_free(pref);
        }
#endif
    }
#ifdef __SWITCH__
    if (FILE* ph_boot_f = std::fopen("sdmc:/switch/ph-recomp/boot.txt", "w")) std::fclose(ph_boot_f);
#endif
    PH_BOOT_STEP("log start");
    // Everything printed from here on also goes to <data>/log.txt (log_file.hpp), for bug reports.
    if (!testing) {
        ntr::log::start(data_dir);
        PH_BOOT_STEP("log started");
        std::fprintf(stderr, "%s, %s\n", kTitle, SDL_GetPlatform());
        PH_BOOT_STEP("cpu_model");
        if (const std::string cpu = ntr::cpu_model(); !cpu.empty())
            std::fprintf(stderr, "cpu: %s, %d threads\n", cpu.c_str(), ntr::cpu_threads());
    }
#ifdef __ANDROID__
    // A shell APK (built with -PphShell) carries no game: the game is built on the phone from the player's ROM into
    // game/libph_game.so in the app's files (LauncherActivity + GameBuilder), so a change to the program needs only the
    // small APK reinstalled. A module there is used in either APK.
    // (SDL_GetBasePath is not the files dir on Android: use the internal storage path.)
    if (const char* files = SDL_GetAndroidInternalStoragePath();
        files && module_path == ntr::default_module_path() && fs::exists(fs::path(files) / "game" / "libph_game.so", ec))
        module_path = fs::path(files) / "game" / "libph_game.so";
#endif
#ifdef PH_PC_SETUP
    // No ph_game next to the program (a release download): the game lives in the data folder, built here from the
    // player's ROM on the first start (or with --setup); the ROM is kept there too.
    if (module_path == ntr::default_module_path() && !fs::exists(module_path, ec)) {
        module_path = data_dir / "game" / ntr::default_module_path().filename();  // (ph_game.dll, libph_game.so)
        // (a migration's build of another ROM, left by the last run: Windows keeps the module it loaded until the
        // program ends, so it is removed here, the next time)
        if (!migrate_arg) fs::remove_all(data_dir / "migrate", ec);
        const bool rom_beside = fs::exists(base / "rom" / "azee.nds", ec) || fs::exists(base / "rom" / "azep.nds", ec);
        if (rom_path.empty() && !rom_beside) rom_path = kept_rom(data_dir);
        // The built game belongs to the exe that built it (its runtime, recompiler and hook lists): a new exe (an
        // update) rebuilds it from the kept ROM, without asking. game/ph_game.id holds the builder exe's SHA-1.
        const fs::path id_path = data_dir / "game" / "ph_game.id";
        std::string exe_id;
        if (const std::string exe = ntr::win_exe_path(); !exe.empty())
            if (const std::vector<uint8_t> bytes = read_file(fs::u8path(exe)); !bytes.empty())
                exe_id = ntr::to_hex(ntr::sha1(bytes));
        std::string built_id;
        if (std::ifstream f(id_path); f) std::getline(f, built_id);
        const bool stale = !exe_id.empty() && built_id != exe_id;
        if (setup_arg || stale || !fs::exists(module_path, ec)) {
            if (rom_path.empty() && rom_beside)
                rom_path = fs::exists(base / "rom" / "azee.nds", ec) ? base / "rom" / "azee.nds" : base / "rom" / "azep.nds";
            if (!first_run_setup(data_dir, rom_path, module_path)) return 0;
            if (!exe_id.empty()) std::ofstream(id_path) << exe_id << '\n';
        }
        // The launcher (Change ROM, Rebuild game, settings) before the game; scripted tests and --continue skip it.
        if (!testing && !continue_arg && !no_launcher_arg) {
            const int chosen = run_launcher(data_dir, rom_path, module_path, id_path, exe_id, migration);
            if (chosen == 0) return 0;
            continue_arg = chosen == 2;
        }
        if (migrate_arg > 0 && !prepare_migration(data_dir, rom_path.empty() ? kept_rom(data_dir) : rom_path,
                                                  migrate_arg, false, migration))
            return 1;
        // Migrate: the game runs with the state's ROM, built in migrate\ (the save file stays the same one).
        if (migration.slot && !migration.rom.empty())
            rom_path = migration.rom, module_path = migration.module, continue_arg = false;
    }
#endif
    if (rom_path.empty()) {
#ifdef __SWITCH__
        // SDL3-nx's SDL_GetBasePath() returns "romfs:/" (hardcoded) and the
        // NRO is built with no romfs, so base-derived paths never resolve:
        // the first boot exited 1 on "romfs:/rom/azee.nds" before any window
        // existed. The ROM is staged at sdmc:/switch/ph-recomp/rom/ (same
        // layout as the data dir hardcoded just above). The azep fallback
        // mirrors the PC logic exactly: prefer azep only when it exists and
        // azee does not.
        const fs::path switch_rom_dir = "sdmc:/switch/ph-recomp/rom";
        if (fs::exists(switch_rom_dir / "azep.nds", ec) && !fs::exists(switch_rom_dir / "azee.nds", ec))
            rom_path = switch_rom_dir / "azep.nds";
        else
            rom_path = switch_rom_dir / "azee.nds";
#else
        if (fs::exists(base / "rom" / "azep.nds", ec) && !fs::exists(base / "rom" / "azee.nds", ec))
            rom_path = base / "rom" / "azep.nds";
        else
            rom_path = base / "rom" / "azee.nds";
#endif
    }
    PH_BOOT_STEP("rom path / temple dir");
    const fs::path settings_path = data_dir / "settings.ini";
    ph::temple::set_dir(data_dir);

    // ---- the ROM and the recompiled game ----
    PH_BOOT_STEP("read ROM");
    std::vector<uint8_t> rom = read_file(rom_path);
    if (rom.empty()) return error_box("Cannot read the game ROM: " + rom_path.string()), 1;
    PH_BOOT_STEP("ROM SHA-1");
    const ntr::Sha1Digest rom_digest = ntr::sha1(rom);
    PH_BOOT_STEP("known ROM lookup");
    const ntr::KnownRom* known = ntr::find_known_rom(rom_digest);
    if (!known || !known->supported || !ph::select_release(known->game_code))
        return error_box(rom_path.string() + " is not a supported Phantom Hourglass dump (USA or Europe, clean or patched)."), 1;
    ph::set_ptbr_glyph_remap(known->region && std::strstr(known->region, "PT-BR") != nullptr);
    if (save_path.empty()) {
        std::string lower_code = known->game_code;
        for (char& ch : lower_code)
            if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
        save_path = data_dir / "saves" / (lower_code + ".sav");
    }
    PH_BOOT_STEP("load game module");
    ntr::GameCode code;
    std::string error, module_rom;  // (module_rom: the module's ROM SHA-1; PH checks the game code, below)
    if (!ntr::load_game_module(module_path, code, module_rom, error)) return error_box(error), 1;
    if (!code.game_code.empty() && code.game_code != known->game_code)
        return error_box("The recompiled game module (" + module_path.string() + ") was built for " + code.game_code +
                         ", not " + known->game_code + ": rebuild it (python scripts/build.py build) with the matching ROM."),
               1;
    std::vector<ScriptStep> script;
    if (!script_path.empty() && !load_script(script_path, script, error)) return error_box(error), 1;

    PH_BOOT_STEP("load settings");
    Settings settings = testing ? Settings{} : load_settings(settings_path);
    if (testing) settings.language = kLangEn;  // scripted tests stay deterministic unless --language overrides it
    if (fullscreen_arg) settings.fullscreen = true;
    if (wide_arg) settings.wide = true;
    if (pad_mode_arg >= 0) settings.pad_mode = pad_mode_arg;
    if (wide21_arg) settings.wide_mode = 2;
    if (wide1610_arg) settings.wide_mode = 3;
    if (textures_arg == "pixels") settings.textures = 0;
    else if (textures_arg == "smooth") settings.textures = 1;
    else if (textures_arg == "sharp") settings.textures = 2;
    else if (textures_arg == "xbr") settings.textures = 3;
    if (fixes_arg >= 0 && fixes_arg <= 3) settings.fixes = fixes_arg;
    if (language_arg >= kLangAuto) settings.language = language_arg;
    if (hd_text_arg) settings.hd_text = true;
    if (join_screens_arg) settings.join_screens = true;
    if (interpolate_arg) settings.interp = true;
    // The frame timing log (perf_log.hpp): always the summaries in perf.txt; the developer option (or --perf-log)
    // also writes them to the log, with every slow frame and melonDS's render time.
    // (--perf-log is for this run only, not saved. On Android the launcher's switch passes it: settings.ini's is not used.)
#ifdef __ANDROID__
    const bool perf_on = perf_log_arg;
#else
    const bool perf_on = perf_log_arg || settings.perf_log;
#endif
    PH_BOOT_STEP("perf log");
    ntr::perf::set_enabled(perf_on);
    PH_BOOT_STEP(perf_on ? "perf: set_render_timing (perf on)" : "perf: set_render_timing (perf off)");
    ntr::set_render_timing(perf_on);
    if (!testing) {
        PH_BOOT_STEP("perf: cpu_threads");
        const int cpu_threads = ntr::cpu_threads();
        PH_BOOT_STEP("perf: about string");
        const std::string perf_about = std::string(kTitle) + " on " + SDL_GetPlatform() + ", " +
                                       std::to_string(cpu_threads) + " CPU threads";
        PH_BOOT_STEP("perf: start");
        ntr::perf::start(data_dir, perf_about);
    }
    PH_BOOT_STEP("renderer args");
    // "opengl" = "gpu" (melonDS's OpenGL renderer), the name ST and phoneperf use.
    if (renderer_arg == "gpu" || renderer_arg == "opengl") settings.gpu = true, settings.compute = false;
    else if (renderer_arg == "compute") settings.gpu = settings.compute = true;
    else if (renderer_arg == "software") settings.gpu = false;
    if (std::find(std::begin(kScales), std::end(kScales), scale_arg) != std::end(kScales)) settings.scale = scale_arg;
#ifdef __ANDROID__
    settings.layout = Layout::Bottom;  // (on the phone the on-screen pad chooses the screens: it starts on the touch screen)
#endif
    PH_BOOT_STEP("pad fps");
    ntr::pad::fps = settings.fps;
    ntr::pad::fps_corner = settings.fps_corner;
    PH_BOOT_STEP("hd text");
    ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);

    // ---- window: the largest whole multiple of the DS screen that fits the desktop with room to spare ----
    PH_BOOT_STEP("display bounds");
    SDL_Rect usable{0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
#ifdef __SWITCH__
    // (Switch: the window is the display — 1280x720 handheld, 1920x1080 docked. SDL's Switch driver sizes
    // the EGL surface from the window, and resizes it to exactly these dimensions on dock/undock, so a
    // DS-sized window would leave the game letterboxed in the middle of the screen.)
    const int win_w = usable.w > 0 ? usable.w : 1280, win_h = usable.h > 0 ? usable.h : 720;
#else
    const int scale = std::max(1, std::min(int(usable.w * 0.9) / kW, int(usable.h * 0.85) / kH));
    const int win_w = kW * scale, win_h = kH * scale;
#endif
    ntr::set_gl_attributes();
#ifdef __ANDROID__
    const SDL_WindowFlags window_flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_OPENGL;
#else
    const SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_OPENGL;
#endif
    PH_BOOT_STEP("create window");
    SDL_Window* window = SDL_CreateWindow(kTitle, win_w, win_h, window_flags);
    if (!window) return error_box(std::string("Cannot open a window: ") + SDL_GetError()), 1;
    SDL_SetWindowMinimumSize(window, kW, kH);
    if (settings.fullscreen) SDL_SetWindowFullscreen(window, true);


    // ---- sound: 48 kHz stereo, as the runtime makes it ----
    PH_BOOT_STEP("open audio");
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
    SDL_AudioStream* audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (audio) SDL_ResumeAudioStreamDevice(audio);
    else std::fprintf(stderr, "audio: %s (playing without sound)\n", SDL_GetError());

    // ---- the game, on its own thread with a large stack (the recompiled code nests deeply) ----
    PH_BOOT_STEP("shared state");
    const bool is_europe = std::strcmp(known->game_code, "AZEP") == 0;
    // A D-pad or button-controls patched ROM plays Link with its own code: then no Button actions here.
    // (PH_PAD_HOOKS_ON_PATCHED=1, for testing: our own code at the patch's places, which it then replaces - each of
    // them as on a clean ROM.)
    const bool rom_patched = std::strstr(known->region, "patch") != nullptr && !std::getenv("PH_PAD_HOOKS_ON_PATCHED");
    if (std::error_code ec; fs::exists(data_dir / "pad-debug.txt", ec)) ph::padhooks::set_debug(true);  // (testing)
    Shared shared;
    shared.view = settings;
    shared.europe = is_europe;
    shared.rom_patched = rom_patched;
    shared.shot_dir = data_dir / "screenshots";
    shared.state_dir = data_dir / "states";
    // Developer: the test state library on the menu (--dev, or dev=1 by hand), and a state to start from.
    const bool dev = dev_arg || settings.dev;
    std::vector<TestState> test_states = dev ? list_test_states(data_dir) : std::vector<TestState>{};
    [[maybe_unused]] int test_state_pick = 0;
    shared.debug_about = std::string(known->game_code) + " " + known->description + "  build " +
#ifdef PH_BUILD_LABEL
                         PH_BUILD_LABEL;
#else
                         "dev";
#endif  // (the PC menu; Android: --load-state only for now)
    if (!load_state_arg.empty()) {
        std::error_code ec;
        fs::path f = load_state_arg;
        if (!fs::exists(f, ec)) f = data_dir / "teststates" / load_state_arg;
        if (!fs::exists(f, ec) && f.extension() != ".state") f += ".state";
        if (!fs::exists(f, ec)) return error_box("--load-state: no such state: " + load_state_arg.string()), 2;
        shared.test_state_load = f;  // (taken by the game thread once it runs)
    }
    [[maybe_unused]] int warp_pick = 0, warp_map_pick = 0, warp_entrance_pick = 0;  // (the Dev category's Warp to rows)
    if (!warp_arg.empty()) {
        const int course = ph::warp::parse_course(warp_arg);
        if (course < 0) return error_box("--warp: no such course: " + warp_arg + " (0-70 or a name such as isle_main)"), 2;
        ph::warp::arm(course, warp_map_arg, warp_entrance_arg);
        warp_pick = course, warp_map_pick = warp_map_arg, warp_entrance_pick = warp_entrance_arg;
    }
    shared.join_screens = settings.join_screens;
    PH_BOOT_STEP("achievements");
    shared.achievements.load(data_dir / "saves" / "achievements.txt", read_only_save || testing);
    ph::live_achievements.store(&shared.achievements);
    Host host(shared, window, audio, std::move(script), exit_after, unpaced);
    host.set_start_slot(migration.slot);
    // (a benchmark, --exit-after-frames without a script, may start from the resume state: --continue)
    // (Migrate writes no resume state: it would be one of the other ROM)
    host.set_resume(continue_arg && script_path.empty(), !testing && !migration.slot);
#ifdef __ANDROID__
    const bool lifecycle_watch_registered = SDL_AddEventWatch(watch_android_lifecycle, &shared);
    if (!lifecycle_watch_registered) std::fprintf(stderr, "android: could not register SDL lifecycle event watch: %s\n", SDL_GetError());
#endif
    PH_BOOT_STEP("read save");
    GameThreadArgs args{&shared, window, &host, std::move(rom), code, {}};
    args.options.save_data = read_file(save_path);
    args.options.console_name = "Link";
    args.options.language = resolve_language(settings.language, is_europe);
    args.options.fps_probe = fps_probe_arg;
    args.options.gx_check = gx_check_arg;
    args.options.gx_dump_at_frame = gx_dump_arg;
    args.options.frame_time = frame_time_arg || settings.frame_time;
    args.options.gx_probe = gx_probe_arg || settings.gx_probe;  // (with interpolate: the gx-interp counts in stderr.log)
    args.options.trace_files = settings.trace_files;  // (cart file trace: settings.ini only)
    args.options.arm7_pc = arm7_pc_arg || settings.arm7_pc;
    args.options.arm7_hot = arm7_hot_arg || settings.arm7_hot;
    args.options.arm7_idle = settings.arm7_idle;
    args.options.spi_instant = settings.spi_instant;
    args.options.rtc_batch = settings.rtc_batch;
    args.options.spu_batch = settings.spu_batch;
    args.options.mic_fast = settings.mic_fast;
    args.options.sync_cycles = settings.sync_cycles;
    args.options.sync_after_frame = uint64_t(settings.sync_after_frame);
    args.options.video = video_for(settings);
    ph::set_wide_extra(args.options.video.wide_extra);
    std::fprintf(stderr, "save: %s (%zu bytes), language: %s\n", save_path.string().c_str(), args.options.save_data.size(),
                 language_name(args.options.language));
    if (args.options.frame_time)
        std::fprintf(stderr, "frame-time: probe on (settings frame_time=1 or --frame-time); one line every 60 frames\n");
    if (settings.interp)
        std::fprintf(stderr, "interpolate: 3D scenes blended to 60 fps (one frame of latency; smooths motion, does not fix speed)\n");
    PH_BOOT_STEP("start game thread");
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER, reinterpret_cast<void*>(&game_thread));
    SDL_SetStringProperty(props, SDL_PROP_THREAD_CREATE_NAME_STRING, "game");
    SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, 64 * 1024 * 1024);
    SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, &args);
    SDL_Thread* thread = SDL_CreateThreadWithProperties(props);
    SDL_DestroyProperties(props);
    if (!thread) return error_box(std::string("Cannot start the game: ") + SDL_GetError(), window), 1;

#ifdef __ANDROID__
    // The phone's fallback when the game thread has no OpenGL ES: this thread draws with SDL's renderer.
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    while (shared.gl_display.load() == 0 && !shared.game_done) SDL_Delay(5);
    if (shared.gl_display.load() < 0) {
        renderer = SDL_CreateRenderer(window, nullptr);
        if (!renderer) return error_box(std::string("Cannot draw to the window: ") + SDL_GetError(), window), 1;
        SDL_SetRenderVSync(renderer, 1);
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, kW, kH * 2);
        if (!texture) return error_box(std::string("Cannot create the screen texture: ") + SDL_GetError(), window), 1;
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);  // (the DS pictures' alpha byte is not opacity)
    }
#endif

    // ---- main loop: events, input, the menu, saving (and on Android, drawing) ----
    SDL_Gamepad* pad = nullptr;
#ifdef __SWITCH__
    // Gyro cursor state lives up here, before open_first_pad: the pad opened at startup never sent a
    // GAMEPAD_ADDED event, so its sixaxis handles must be taken from open_first_pad() too (rebased-build
    // flight, Part 9: 0 [gyro] rates lines — the handler-only code never ran for the startup pad).
    // Gyro cursor (design record spikes/gyro-cursor/GYRO-CURSOR-DESIGN-20261129.md): direct libnx sixaxis
    // read — SDL's Switch driver cannot do this (its SetSensorsEnabled is a stub returning
    // SDL_Unsupported() at the pinned SDL). Same shared-memory LIFO pattern as the touch poll below: no
    // hidScanInput, no SDL involvement. Relative integration, Galaxy-style, additive to the stick cursor,
    // cursor-on only. Axis mapping is TBD ON HARDWARE (record §2.1): which angular_velocity component is
    // yaw (screen X) and which is pitch (screen Y), and the sign of each — the per-frame code below uses
    // the first guess (.y yaw, .x pitch) and logs the raw rates so the flight can settle it.
    HidSixAxisSensorHandle gyro_handle{};
    bool gyro_available = false;  // handles taken for this pad (startup pad or gamepad-add); false = stick-only
    bool gyro_started = false;    // sensor started (first cursor-on); left running across toggle-off
    float gyro_bias_x = 0.0f, gyro_bias_y = 0.0f;  // rad/s, rest-learned (§2.2)
    float gyro_rest_sum_x = 0.0f, gyro_rest_sum_y = 0.0f;  // raw-rate sums while resting, for the bias mean
    int gyro_rest_n = 0;                                  // samples in the current rest run
    uint32_t gyro_rest_since = 0;  // ms the rates have spent inside the dead zone
    int gyro_skip = 0;             // samples to ignore after sensor start / recenter (first-sample jump)
    uint32_t gyro_last_log = 0;    // ms of the last [gyro] rates line
    constexpr float kGyroSens = 400.0f;  // px per radian of rotation (starting value, flight-tuned)
    constexpr float kGyroDead = 0.03f;   // rad/s dead zone (MEMS noise floor is order 0.01-0.02)
    // Takes the sixaxis handles for the currently open pad. Called from open_first_pad() (the startup
    // pad, which never sends GAMEPAD_ADDED) and from the GAMEPAD_ADDED handler (a pad added later);
    // idempotent — a second call with handles already taken is a no-op. The sensor itself still starts
    // on first cursor-on, not here.
    auto take_gyro_handles = [&] {
        if (gyro_available) return;
        // The fork drives one pad (the first added); its Npad id is No1 for a docked/wireless pad,
        // Handheld in handheld mode. The style comes from hidGetNpadStyleSet (a shared-memory read,
        // the same call SDL's driver makes). JoyDual takes two handles; the right one (index 1) is the
        // aiming hand, Galaxy-style. On failure gyro_available stays false and the stick cursor works
        // exactly as today.
        HidNpadIdType gyro_id = HidNpadIdType_No1;
        u32 gyro_styles = hidGetNpadStyleSet(HidNpadIdType_No1);
        if (gyro_styles == 0) {
            gyro_styles = hidGetNpadStyleSet(HidNpadIdType_Handheld);
            if (gyro_styles != 0) gyro_id = HidNpadIdType_Handheld;
        }
        HidNpadStyleTag gyro_style = HidNpadStyleTag_NpadFullKey;
        s32 gyro_want = 1;
        bool gyro_have_style = false;
        if (gyro_styles & HidNpadStyleTag_NpadFullKey) {
            gyro_style = HidNpadStyleTag_NpadFullKey; gyro_have_style = true;
        } else if (gyro_styles & HidNpadStyleTag_NpadJoyDual) {
            gyro_style = HidNpadStyleTag_NpadJoyDual; gyro_want = 2; gyro_have_style = true;
        } else if (gyro_styles & HidNpadStyleTag_NpadJoyLeft) {
            gyro_style = HidNpadStyleTag_NpadJoyLeft; gyro_have_style = true;
        } else if (gyro_styles & HidNpadStyleTag_NpadJoyRight) {
            gyro_style = HidNpadStyleTag_NpadJoyRight; gyro_have_style = true;
        } else if (gyro_styles & HidNpadStyleTag_NpadHandheld) {
            gyro_style = HidNpadStyleTag_NpadHandheld; gyro_have_style = true;
        }
        HidSixAxisSensorHandle gyro_handles[2]{};
        if (gyro_have_style &&
            R_SUCCEEDED(hidGetSixAxisSensorHandles(gyro_handles, gyro_want, gyro_id, gyro_style))) {
            gyro_handle = gyro_handles[gyro_want == 2 ? 1 : 0];
            gyro_available = true;
            std::fprintf(stderr, "[gyro] handles ok: id=%d style=0x%x handles=%d\n",
                         (int)gyro_id, (unsigned)gyro_style, (int)gyro_want);
        } else {
            std::fprintf(stderr, "[gyro] no sixaxis handles (styles=0x%x): stick-only\n",
                         (unsigned)gyro_styles);
        }
    };
#endif
    // Opens the first connected pad. Called at the start too: a pad that was already plugged in sent its "added"
    // event before this loop ran (on PC the launcher, which runs first, took it and closed its pads), so waiting
    // for that event left the pad dead until it was reconnected.
    auto open_first_pad = [&] {
        int count = 0;
        if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
            if (count > 0) pad = SDL_OpenGamepad(ids[0]);
            SDL_free(ids);
        }
#ifdef __SWITCH__
        if (pad) take_gyro_handles();  // the startup pad never sends GAMEPAD_ADDED (see above)
#endif
    };
    PH_BOOT_STEP("open pad");
    open_first_pad();
    PH_BOOT_STEP("main loop");
    auto flush_save = [&] {
        std::vector<uint8_t> data;
        bool backup = false;
        {
            std::lock_guard<std::mutex> lock(shared.save_mutex);
            if (!shared.save_dirty) return;
            shared.save_dirty = false;
            data = shared.save;
            backup = shared.save_backup_pending;
            shared.save_backup_pending = false;
        }
        if (read_only_save) return;
        if (backup) {  // the first save since a state was loaded: the file as it was, kept
            std::error_code ec;
            fs::copy_file(save_path, fs::path(save_path.string() + ".bak-before-state"),
                          fs::copy_options::overwrite_existing, ec);
        }
        if (!write_file_atomic(save_path, data)) std::fprintf(stderr, "save: cannot write %s\n", save_path.string().c_str());
    };
    // Quitting: first the resume state (for Continue), at the game's next moment; quit without it after a while.
    uint64_t quit_deadline = 0;
    auto request_quit = [&] {
        if (testing || migration.slot || shared.started.load() != 1 || quit_deadline || shared.resume_done.load()) {
            shared.quit = true;
            return;
        }
        quit_deadline = SDL_GetTicks() + 7000;  // (the runtime gives up after about five seconds)
        shared.state_save = kResumeSlot;
    };
#ifndef __ANDROID__
    // (On the phone the start screen has a Continue button.)
    if (migration.slot)
        shared.say("Migrating slot " + std::to_string(migration.slot) +
                       ": save in the game (Menu, Save), then close the game", 24 * 3600 * 1000);
    else if (!testing && !continue_arg && !resume_time(shared.state_dir).empty())
        shared.say("F9: continue from where you quit", 8000);
#endif
#ifndef __ANDROID__
    ntr::Menu menu;
#endif
    bool menu_open = false;
    // Sends the settings (and the menu) to the game thread; `video`: the renderer changed too.
    auto publish = [&](bool video) {
        std::lock_guard<std::mutex> lock(shared.view_mutex);
        shared.view = settings;
#ifndef __ANDROID__
        shared.menu_open = menu.open;
        shared.menu_selected = menu.selected;
        shared.menu_page = menu.page;
        shared.menu_category = menu.category;
        shared.menu_capture = menu.capture;
        shared.menu_bind_focus = menu.bind_focus;
        shared.menu_ach_filter = menu.ach_filter;
        shared.menu_ach_scroll = menu.ach_scroll;
        shared.menu_ach_reset_confirm = menu.ach_reset_confirm;
        menu_open = menu.open;
#endif
        if (video) shared.video_dirty = true;
    };
    auto set_fullscreen = [&](bool on) {
        settings.fullscreen = on;
        SDL_SetWindowFullscreen(window, on);
    };
#ifndef __ANDROID__
    // The menu: what it shows, and what a key or click in it did.
    auto menu_state = [&] {
        ntr::MenuState ms{settings.layout, settings.gpu, settings.scale, settings.smooth, settings.fps,
                         settings.fullscreen, shared.gpu_failed.load(), settings.slot, slot_times(shared.state_dir)};
        ms.fps_corner = settings.fps_corner;
        ms.stretch = settings.stretch;
        ms.resume_time = resume_time(shared.state_dir);
        ms.stick = settings.stick;
        ms.wide = settings.wide;
        ms.wide_mode = settings.wide_mode;
        ms.textures = settings.textures;
        ms.fixes = settings.fixes;
        ms.interp = settings.interp;
        ms.compute = settings.compute;
        ms.language = settings.language;
        ms.europe = is_europe;
        ms.hd_text = settings.hd_text;
        ms.unpaced = ntr::pad::unpaced.load();
        ms.subtitles = settings.subtitles;
        ms.buttons = settings.buttons;
        ms.pad_play = settings.pad_play;
        ms.pad_mode = settings.pad_mode;
        ms.rom_patched = rom_patched;
        ms.dev = dev;
        if (dev) {
            if (menu.category == 4) test_states = list_test_states(data_dir);  // (files added while it runs show up)
            for (const TestState& t : test_states) ms.test_states.push_back(t.label);
            ms.test_state = test_state_pick;
            ms.debug_overlay = shared.debug_overlay.load();
            ms.debug_speed = shared.debug_speed.load();
            ms.debug_hold = shared.debug_hold.load();
            for (int c = 0; c < ph::warp::kCourseCount; c++) ms.warp_courses.push_back(ph::warp::course_label(c));
            ms.warp_course = warp_pick, ms.warp_map = warp_map_pick, ms.warp_entrance = warp_entrance_pick;
            ms.warp_armed = ph::warp::armed();
        }
        if (menu.page == 2) ms.achievements = shared.achievements.snapshot();
        if (dev) {  // (for the game thread, which draws the menu)
            std::lock_guard<std::mutex> lock(shared.dev_menu_mutex);
            shared.dev_menu = ms;
        }
        return ms;
    };
    auto menu_done = [&](const ntr::MenuState& ms, ntr::MenuResult r) {
        const bool video = ms.gpu != settings.gpu || ms.compute != settings.compute || ms.scale != settings.scale ||
                           ms.wide != settings.wide || (ms.wide && ms.wide_mode != settings.wide_mode) ||
                           ms.textures != settings.textures || ms.fixes != settings.fixes ||
                           ms.textures != settings.textures || ms.fixes != settings.fixes ||
                           ms.interp != settings.interp
#ifdef __SWITCH__
                           // (GPU picked while fallen back to Software: the setting did not change, but it is a retry)
                           || (ms.gpu && !ms.compute && ms.gpu_failed)
#endif
                           ;
        const bool lang_changed = ms.language != settings.language;
        if (r == ntr::MenuResult::Quit) request_quit();
        settings.layout = ms.layout, settings.gpu = ms.gpu, settings.scale = ms.scale;
        settings.smooth = ms.smooth, settings.fps = ms.fps, settings.slot = ms.slot;
        settings.fps_corner = ms.fps_corner, settings.stretch = ms.stretch;
        settings.stick = ms.stick;
        settings.buttons = ms.buttons;
        settings.pad_play = ms.pad_play;
        settings.pad_mode = ms.pad_mode;
        settings.wide = ms.wide;
        if (ms.wide) settings.wide_mode = ms.wide_mode;
        settings.textures = ms.textures;
        settings.fixes = ms.fixes;
        settings.interp = ms.interp;
        settings.compute = ms.compute;
        settings.language = ms.language;
        ntr::pad::unpaced = ms.unpaced;  // (not saved: every start is paced again)
        if (ms.hd_text != settings.hd_text || ms.subtitles != settings.subtitles) {
            settings.hd_text = ms.hd_text;
            settings.subtitles = ms.subtitles;
            ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);
        }
        if (ms.fullscreen != settings.fullscreen) set_fullscreen(ms.fullscreen);
        ntr::pad::fps = settings.fps;
        ntr::pad::fps_corner = settings.fps_corner;
        if (lang_changed) {
            if (!testing) save_settings(settings_path, settings);
            shared.say("Language applies on next launch (not Continue)", 5000);
        }
        if (r == ntr::MenuResult::SaveState) shared.state_save = settings.slot;
        if (r == ntr::MenuResult::LoadState) {  // (back to the game to see it)
            shared.state_load = settings.slot;
            menu.open = false;
        }
        if (r == ntr::MenuResult::Continue) {
            shared.state_load = kResumeSlot;
            menu.open = false;
        }
        test_state_pick = ms.test_state;
        if (dev) warp_pick = ms.warp_course, warp_map_pick = ms.warp_map, warp_entrance_pick = ms.warp_entrance;
        if (r == ntr::MenuResult::WarpArm && dev) {
            ph::warp::arm(warp_pick, warp_map_pick, warp_entrance_pick);
            menu.open = false;  // (back to the game: take any exit)
        }
        if (r == ntr::MenuResult::WarpCancel && dev) ph::warp::disarm();
        if (dev) menu_state();  // (the rows as changed, for the menu drawn next)
        if (dev) {
            shared.debug_overlay = ms.debug_overlay;
            shared.debug_speed = ms.debug_speed;
            if (ms.debug_hold && !shared.debug_hold.load()) menu.open = false;  // (the paused game thread draws the menu)
            shared.debug_hold = ms.debug_hold;
        }
        if (r == ntr::MenuResult::DebugSave && dev) shared.state_save = kDebugSlot;
        if (r == ntr::MenuResult::DebugLoad && dev) {
            shared.state_load = kDebugSlot;
            menu.open = false;
        }
        if (r == ntr::MenuResult::OpenLog && dev) {
            std::error_code ec;
            const auto u8 = fs::absolute(data_dir / "log.txt", ec).generic_u8string();
            const std::string url = "file:///" + std::string(u8.begin(), u8.end());
            if (!SDL_OpenURL(url.c_str())) shared.say("Cannot open " + url);
        }
        if (r == ntr::MenuResult::LoadTestState && !test_states.empty()) {  // (developer: back to the game to see it)
            const size_t at = size_t(std::clamp(ms.test_state, 0, int(test_states.size()) - 1));
            std::lock_guard<std::mutex> lock(shared.test_state_mutex);
            shared.test_state_load = test_states[at].file;
            menu.open = false;
        }
        if (r == ntr::MenuResult::ResetAchievements) {
            shared.achievements.reset_all();
            shared.say("Achievements reset");
        }
        if (r == ntr::MenuResult::ReportBug) {
            // The report file in the data folder, then the folder and GitHub's new-issue page (the browser over a
            // windowed game).
            if (!testing) save_settings(settings_path, settings);
            ntr::perf::flush();  // (the report has the frame timing too)
            ntr::BugReportInfo info{data_dir, known->game_code, known->description, ntr::to_hex(rom_digest),
                                   renderer_text(settings)};
            std::string report_error;
            const fs::path report = ntr::write_bug_report(info, report_error);
            if (!report.empty()) {
                if (settings.fullscreen) set_fullscreen(false);
                menu.open = false;
                ntr::open_bug_report(report, info, report_error);
            }
            if (!report_error.empty()) error_box(report_error, window);
            else shared.say("Bug report saved: attach " + report.filename().string() + " to the GitHub page", 8000);
        }
        publish(video);
    };
#endif
    uint64_t last_flush = SDL_GetTicks();
    uint64_t fps_since = SDL_GetTicks(), fps_frames = 0;
    // The finger on the touch screen (phones, touch PCs): the first one down is the stylus.
    SDL_FingerID finger = 0;
    bool finger_down = false;
    uint64_t start_closed_menu_at = 0;  // when a gamepad's Start (alone) last closed this menu
    bool hold_back_start = false;        // the menu closed by Start: the game doesn't get it until it is let go
    int menu_tap = 0;  // a gamepad's Start: main-loop turns left of a tap on the game's Menu button
    // Select+Start chord, either half first: a half waits this long for the other before it counts as a lone
    // press (the game reads whichever button lands first before the chord registers both — Start-first pauses,
    // Select-first opens the Collection). While a half waits, neither its press nor its held state reaches the
    // game; when the other half lands inside the window the chord opens the menu and both halves are swallowed
    // until let go, so nothing leaks on the close either. A lone press is delivered when the wait runs out (a
    // tap delayed, not lost); any other DS button pressed meanwhile ends the wait at once, so Select + D-pad
    // still reads as one gesture.
    constexpr uint32_t kChordGraceMs = 150;
    bool chord_pending_back = false, chord_pending_start = false;  // a half-chord waits for the other half
    uint32_t chord_pending_since_back = 0, chord_pending_since_start = 0;  // ms it has waited
    bool chord_swallowed_back = false, chord_swallowed_start = false;  // a chord's half, held till let go
    float finger_x = 0, finger_y = 0;  // window pixels
    bool zl_down = false, zr_down = false;  // (ZL/ZR edge state for the screen binds below)
    bool prev_finger_down = false;  // (tap edge for menu clicks below)
#ifdef __SWITCH__
    // The gamepad touch cursor: L3 toggles it (the event handler below); the left stick moves it and A taps
    // at it. Position in DS pixels, centre by default; L3 toggle-ON and R3 recentre it (the gyro cursor
    // drifts by integration, so the position is NOT kept across toggles any more). cursor_tap_until is the ms
    // timestamp a tap stays asserted until — a TIME hold, not a frame count (the frontend loop spins at
    // ~400 Hz, so the old 3-frame minimum was ~7 ms, not ~50 ms, and the game reads touch once per
    // emulated frame). cursor_last_ticks is the previous frontend iteration, for the time-based rate.
    bool cursor_on = false;
    float cursor_x = 128.0f, cursor_y = 96.0f;
    uint32_t cursor_tap_until = 0;
    uint32_t cursor_last_ticks = 0;
#endif
    int rstick_dir = 0;  // (right-stick function direction: 0 none, 1 up, 2 down, 3 left, 4 right)
    bool rstick_was_closed = true;  // (the menu was closed last frame: the screenshot edge below must not fire
                                    // on the frame the menu closes while the stick is already held down)
#ifdef __SWITCH__
    // Phase J: one pending finger event, logged once views are computed below (the event handler runs before
    // compute_views, so the in-bottom check has to wait for the rect).
    bool phasej_finger_pending = false;
    int phasej_finger_type = 0;  // 0 = down, 1 = up
    float phasej_finger_x = 0, phasej_finger_y = 0;
    {  // Phase J: what screen(s) the player actually sees, once per boot.
        int boot_w = 1, boot_h = 1;
        SDL_GetWindowSizeInPixels(window, &boot_w, &boot_h);
        const int boot_wide_extra = settings.wide ? shared.wide_extra.load() : 0;
        phasej_log_views("boot", boot_w, boot_h, settings.layout, settings.stretch, boot_wide_extra,
                         shared.wide_layer.load());
    }
#endif
    std::vector<uint32_t> pixels(size_t(kW) * kH * 2);
    while (!shared.game_done) {
#ifdef __ANDROID__
        if (shared.background_event.exchange(false)) {
            if (audio) SDL_PauseAudioStreamDevice(audio);
            flush_save();
        }
        if (shared.foreground_event.exchange(false)) {
            if (audio) SDL_ResumeAudioStreamDevice(audio);
        }
#endif
        SDL_Event e;
        int win_pw = 1, win_ph = 1;
        SDL_GetWindowSizeInPixels(window, &win_pw, &win_ph);
        const float density = std::max(0.1f, SDL_GetWindowPixelDensity(window));
#ifndef __ANDROID__
        const float ui = std::max(1.0f, SDL_GetWindowDisplayScale(window));
#endif
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
                case SDL_EVENT_QUIT: request_quit(); break;
                case SDL_EVENT_TERMINATING: shared.quit = true; break;  // (no time left for anything)
                case SDL_EVENT_FINGER_DOWN:
                case SDL_EVENT_FINGER_MOTION:
                case SDL_EVENT_FINGER_UP:
                case SDL_EVENT_FINGER_CANCELED: {
                    if (e.type == SDL_EVENT_FINGER_DOWN && !finger_down) finger = e.tfinger.fingerID, finger_down = true;
                    if (!finger_down || e.tfinger.fingerID != finger) break;
                    finger_x = e.tfinger.x * float(win_pw);
                    finger_y = e.tfinger.y * float(win_ph);
#ifdef __SWITCH__
                    if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_UP) {
                        phasej_finger_pending = true;
                        phasej_finger_type = e.type == SDL_EVENT_FINGER_DOWN ? 0 : 1;
                        phasej_finger_x = finger_x;
                        phasej_finger_y = finger_y;
                    }
#endif
                    if (e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED) finger_down = false;
                    break;
                }
                case SDL_EVENT_GAMEPAD_ADDED:
                    if (!pad) {
                        pad = SDL_OpenGamepad(e.gdevice.which);
#ifdef __SWITCH__
                        take_gyro_handles();  // (helper above; the sensor still starts on first cursor-on)
#endif
                    }
#ifdef __SWITCH__
                    phasej_log_gamepad(pad, "gamepad added");
#endif
                    break;
                case SDL_EVENT_GAMEPAD_REMOVED:
#ifdef __SWITCH__
                    std::fprintf(stderr, "[phasej] gamepad removed: instance=%u was_open=%d\n",
                                 (unsigned)e.gdevice.which, pad ? 1 : 0);
#endif
                    if (pad && SDL_GetGamepadID(pad) == e.gdevice.which) {
                        SDL_CloseGamepad(pad), pad = nullptr;
#ifdef __SWITCH__
                        // Gyro cursor: stop the sensor and forget the handles, next to the existing
                        // cursor-off on pad loss. This runs BEFORE open_first_pad below: it takes fresh
                        // handles for the replacement pad, so the old ones must be forgotten first (or
                        // the new handles would be discarded by this reset and the new pad left gyro-less).
                        if (gyro_started) hidStopSixAxisSensor(gyro_handle);
                        gyro_available = gyro_started = false;
                        gyro_handle = {};
                        // The pad the cursor belonged to is gone: turn the cursor off, or it would sit
                        // visible with no input left to move it or toggle it off.
                        cursor_on = false;
                        cursor_tap_until = 0;
#endif
                        open_first_pad();  // another pad still connected takes over (gyro handles too)
                    }
                    break;
                case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
                    const int b = e.gbutton.button;
#ifdef __SWITCH__
                    std::fprintf(stderr, "[phasej] button down: raw=%d (%s) mapped=0x%08x\n",
                                 (int)e.gbutton.button,
                                 SDL_GetGamepadStringForButton((SDL_GamepadButton)e.gbutton.button)
                                     ? SDL_GetGamepadStringForButton((SDL_GamepadButton)e.gbutton.button)
                                     : "?",
                                 pad_button_bit(settings.buttons, e.gbutton.button));
#endif
#ifndef __ANDROID__
                    // Select + Start, either one first: opens or closes this menu (issue #24).
                    // (fork: the chord is the physical START+BACK — the menu key is not remappable,
                    // so a Start/Select remap can never strand the user without a menu key. It is
                    // checked before the pad editor's capture below, so it still closes the menu
                    // while a bind waits; a lone button still reaches capture.)
                    // The other half counts as landed if it is held now OR if it went down inside the
                    // chord's grace window — a roll (one half let go before the other lands) is a chord
                    // too, not a lone press of each. The first half is held back below, so the game
                    // never sees one button of the chord before the chord registers both.
                    if ((b == SDL_GAMEPAD_BUTTON_BACK || b == SDL_GAMEPAD_BUTTON_START) && !testing) {
                        const bool other_back = b == SDL_GAMEPAD_BUTTON_START;
                        const bool other_held =
                            pad && SDL_GetGamepadButton(pad, other_back ? SDL_GAMEPAD_BUTTON_BACK : SDL_GAMEPAD_BUTTON_START);
                        const bool other_pending = other_back ? chord_pending_back : chord_pending_start;
                        const uint32_t other_since =
                            other_back ? chord_pending_since_back : chord_pending_since_start;
                        if (other_held || (other_pending && SDL_GetTicks() - other_since < kChordGraceMs)) {
                            menu.open = !menu.open;
                            publish(false);
                            // (the chord swallows both: neither reaches the game — no pause from
                            // Start-first, no Collection from Select-first — and a half still held
                            // stays swallowed until let go, so the close leaks nothing either; a
                            // Start half never taps the game's Menu button)
                            chord_pending_back = chord_pending_start = false;
                            chord_swallowed_back = pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK);
                            chord_swallowed_start = pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START);
                            menu_tap = 0;
                            break;
                        }
                    }
                    if (menu.open && menu.capture >= 0) {  // the pad editor waits for this button
                        ntr::MenuState ms = menu_state();
                        menu_done(ms, menu.bind_input(b, 0, ms));
                        break;
                    }
                    const int ds = ntr::ds_of_pad(settings.buttons, b);  // (the DS button it is, -1: none)
#ifdef __SWITCH__
                    // L3 toggles the touch cursor (menu closed only: while the menu is open L3 is Tab, the
                    // menu-nav translation below). L3 is free in-game — pad_button_bit returns 0 for it and
                    // nothing else reads it — and Phase K proved the press is delivered (raw=7, mapped 0).
                    // Clicking it does not conflict with the stick's axes, which keep moving the cursor.
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_STICK && !menu.open) {
                        cursor_on = !cursor_on;
                        cursor_tap_until = 0;
                        // Gyro cursor: toggle-ON recentres (the cursor drifts by integration, so it
                        // must start at centre) and starts the sensor on first use. Toggle-OFF leaves
                        // the sensor running — the stop cost is measured in the spike before deciding
                        // stop-on-off. The bias tracker restarts from zero either way.
                        if (cursor_on) {
                            cursor_x = 128.0f; cursor_y = 96.0f;
                            gyro_bias_x = gyro_bias_y = 0.0f;
                            gyro_rest_sum_x = gyro_rest_sum_y = 0.0f; gyro_rest_n = 0;
                            gyro_rest_since = SDL_GetTicks();
                            gyro_skip = 5;  // ignore the first samples after start (stale/jumpy)
                            if (settings.gyro && gyro_available && !gyro_started) {
                                gyro_started = R_SUCCEEDED(hidStartSixAxisSensor(gyro_handle));
                                std::fprintf(stderr, "[gyro] sensor %s\n", gyro_started ? "started" : "start FAILED");
                            }
                        }
                        std::fprintf(stderr, "[phasej] touch cursor %s at %d,%d\n", cursor_on ? "on" : "off",
                                     (int)cursor_x, (int)cursor_y);
                        break;
                    }
                    // Gyro recenter (design record §3): R3 down-edge recentres while the cursor is on,
                    // BEFORE the cursor-on swallow below (which is where R3 would otherwise die
                    // silently). R3 is dead in this state today — the mic blow is gated on
                    // !cursor_active — so this takes nothing away: cursor off still blows the mic, menu
                    // open still saves a state. Down edge, not hold, so it cannot double-fire with the
                    // hold-based blow.
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK && cursor_on && !menu.open) {
                        cursor_x = 128.0f; cursor_y = 96.0f;
                        gyro_bias_x = gyro_bias_y = 0.0f;
                        gyro_rest_sum_x = gyro_rest_sum_y = 0.0f; gyro_rest_n = 0;
                        gyro_rest_since = SDL_GetTicks();
                        gyro_skip = 5;
                        std::fprintf(stderr, "[gyro] recenter at %d,%d\n", (int)cursor_x, (int)cursor_y);
                        break;
                    }
                    // While the cursor is on, the pad is a mouse, not a controller: no button down reaches
                    // the game as a DS key (A is the tap button, not KeyA). The chord above still opens the
                    // menu, and L3 above still toggles the cursor off.
                    if (cursor_on && !menu.open) break;
#endif
                    // A half-chord, maybe: hold it back until the other half lands or the grace runs out
                    // (the game must not see one button of the chord before the chord registers both).
                    // The menu owns the pad while it is open, so a half then is a menu key, not a wait.
                    if ((b == SDL_GAMEPAD_BUTTON_BACK || b == SDL_GAMEPAD_BUTTON_START) && !testing && !menu.open) {
                        if (b == SDL_GAMEPAD_BUTTON_BACK) chord_pending_back = true, chord_pending_since_back = SDL_GetTicks();
                        else chord_pending_start = true, chord_pending_since_start = SDL_GetTicks();
                        break;
                    }
                    if (menu.open) {  // the gamepad drives the menu as the keyboard does
                        SDL_Scancode k = SDL_SCANCODE_UNKNOWN;
                        // (fork: L3/R3 are not in the map — ds is -1 for them — so they keep their own
                        // menu keys here: L3 is Tab. R3 no longer saves a state: X does, as the save page says.)
                        if (b == SDL_GAMEPAD_BUTTON_LEFT_STICK) k = SDL_SCANCODE_TAB;
                        else if (b == SDL_GAMEPAD_BUTTON_RIGHT_STICK) k = SDL_SCANCODE_UNKNOWN;
                        else switch (ds) {  // (by the map: the DS's A chooses wherever the player put it)
                            case ntr::kDsUp: k = SDL_SCANCODE_UP; break;
                            case ntr::kDsDown: k = SDL_SCANCODE_DOWN; break;
                            case ntr::kDsLeft: k = SDL_SCANCODE_LEFT; break;
                            case ntr::kDsRight: k = SDL_SCANCODE_RIGHT; break;
                            case ntr::kDsA: k = SDL_SCANCODE_RETURN; break;
                            case ntr::kDsB:
                            case ntr::kDsStart: k = SDL_SCANCODE_ESCAPE; break;
                            case ntr::kDsL: k = SDL_SCANCODE_PAGEUP; break;    // category
                            case ntr::kDsR: k = SDL_SCANCODE_PAGEDOWN; break;
                            case ntr::kDsSelect: k = SDL_SCANCODE_TAB; break;  // next page
                            case ntr::kDsX: k = SDL_SCANCODE_S; break;         // save states: save
                            case ntr::kDsY: k = SDL_SCANCODE_L; break;         // ...load
                            default: break;
                        }
                        if (k != SDL_SCANCODE_UNKNOWN) {
                            ntr::MenuState ms = menu_state();
                            menu_done(ms, menu.key(k, ms));
                            if (ds == ntr::kDsStart && !menu.open) start_closed_menu_at = SDL_GetTicks(), hold_back_start = true;
                        }
                        break;
                    }
                    // (No L3 screen swap here: the fork's L3 toggles the touch cursor, and ZL already swaps screens.)
                    // Start: also a tap on the game's Menu button, which is on the touch screen (issue #24).
                    // (fork: the physical START button, like the chord above — not the mapped DS Start.)
                    if (b == SDL_GAMEPAD_BUTTON_START && !testing) menu_tap = 6;
#else
                    // The phone, as on PC: Start also taps the game's Menu button (not with Select held: that is the
                    // app's menu, GameActivity.java).
                    if (ntr::ds_of_pad(settings.buttons, b) == ntr::kDsStart && !testing) {
                        const int select_pad = settings.buttons.pad[size_t(ntr::kDsSelect)];
                        if (!(select_pad >= 0 && SDL_GetGamepadButton(pad, SDL_GamepadButton(select_pad)))) menu_tap = 6;
                    }
#endif
                    // (any other DS button ends a half-chord's wait at once: the half is a lone press,
                    // delivered now, so Select + D-pad still reads as one gesture)
                    if (chord_pending_back) {
                        chord_pending_back = false;
                        shared.pressed |= pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_BACK);
                    }
                    if (chord_pending_start) {
                        chord_pending_start = false;
                        shared.pressed |= pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_START);
                        menu_tap = 6;  // (a lone Start taps the game's Menu button, as its down did)
                    }
                    shared.pressed |= pad_button_bit(settings.buttons, b);
                    break;
                }
                case SDL_EVENT_GAMEPAD_BUTTON_UP:
#ifdef __SWITCH__
                    std::fprintf(stderr, "[phasej] button up: raw=%d (%s) mapped=0x%08x\n",
                                 (int)e.gbutton.button,
                                 SDL_GetGamepadStringForButton((SDL_GamepadButton)e.gbutton.button)
                                     ? SDL_GetGamepadStringForButton((SDL_GamepadButton)e.gbutton.button)
                                     : "?",
                                 pad_button_bit(settings.buttons, e.gbutton.button));
#endif
                    break;
#ifndef __ANDROID__
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (testing) break;  // (a test run's input is its script's alone)
                    if (menu.open && e.button.button == SDL_BUTTON_LEFT) {
                        ntr::MenuState ms = menu_state();
                        menu_done(ms, menu.click(e.button.x * density, e.button.y * density, float(win_pw), float(win_ph),
                                                 ui, ms));
                    }
                    break;
                case SDL_EVENT_MOUSE_WHEEL:
                    if (testing) break;
                    if (menu.open && menu.page == 2) {
                        ntr::MenuState ms = menu_state();
                        menu.wheel(e.wheel.y, ms);
                        publish(false);
                    }
                    break;
#endif
                case SDL_EVENT_KEY_DOWN: {
                    if (e.key.repeat || testing) break;  // (a test run's input is its script's alone)
                    const SDL_Scancode k = e.key.scancode;
#ifndef __ANDROID__
                    if (menu.open && menu.capture >= 0) {  // the pad editor waits for this key
                        ntr::MenuState ms = menu_state();
                        menu_done(ms, menu.bind_input(-1, int(k), ms));
                        break;
                    }
                    if (menu.open) {  // the menu has the keyboard
                        ntr::MenuState ms = menu_state();
                        menu_done(ms, menu.key(k, ms));
                        break;
                    }
                    if (k == SDL_SCANCODE_F1 || k == SDL_SCANCODE_ESCAPE) {
                        menu.open = true;
                        publish(false);
                        break;
                    }
#endif
                    // (a keyboard DS key ends a half-chord's wait at once, as a pad button does)
                    if (key_bit(settings.buttons, k) != 0) {
                        if (chord_pending_back) {
                            chord_pending_back = false;
                            shared.pressed |= pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_BACK);
                        }
                        if (chord_pending_start) {
                            chord_pending_start = false;
                            shared.pressed |= pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_START);
                            menu_tap = 6;
                        }
                    }
                    shared.pressed |= key_bit(settings.buttons, k);
                    if (k == SDL_SCANCODE_F11 || (k == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
                        set_fullscreen(!settings.fullscreen);
                    } else if (k == SDL_SCANCODE_TAB) {  // swap the screen shown
                        settings.layout = settings.layout == Layout::Bottom ? Layout::Top : Layout::Bottom;
                    } else if (k == SDL_SCANCODE_F2) {  // both screens, stacked
                        settings.layout = settings.layout == Layout::Both ? Layout::Bottom : Layout::Both;
                    } else if (k == SDL_SCANCODE_F3) {  // sharp pixels / smooth
                        settings.smooth = !settings.smooth;
                    } else if (k == SDL_SCANCODE_F4) {  // FPS counter
                        settings.fps = !settings.fps;
                        ntr::pad::fps = settings.fps;
                    } else if (k == SDL_SCANCODE_F12) {  // screenshot of both screens
                        shared.shot_request = true;
                    } else if (k == SDL_SCANCODE_F5) {  // save state, to the slot chosen in the menu
                        shared.state_save = settings.slot;
                    } else if (k == SDL_SCANCODE_F8) {  // load it
                        shared.state_load = settings.slot;
                    } else if (k == SDL_SCANCODE_F9) {  // continue from where the game was quit
                        shared.state_load = kResumeSlot;
                    } else if (k == SDL_SCANCODE_F10 && dev) {  // developer: pause / run
                        shared.debug_hold = !shared.debug_hold.load();
                        shared.say(shared.debug_hold.load() ? "Paused (F7: one frame, F10: run)" : "Running");
                    } else if (k == SDL_SCANCODE_F7 && dev && shared.debug_hold.load()) {  // developer: one frame
                        shared.debug_step = true;
                    }
                    publish(false);
                    break;
                }
                default: break;
            }
        }

#ifdef __SWITCH__
        // The touch cursor, per frame: the left stick moves it, A taps at it. It suspends while the menu
        // is open — the menu owns the pad then — and resumes where it was when the menu closes. While it is
        // on, the pad is a mouse: the held poll below contributes no gamepad buttons (the left stick moves
        // the cursor, not Link, and A is the tap, not KeyA), the right-stick functions and the analog-stick
        // stylus are gated off below, and the button-down events are swallowed above.
        const bool cursor_active = cursor_on && !menu_open;
        // Time since the previous frontend iteration, in seconds (0 on the first one). The frontend loop
        // spins at ~400 Hz (a 2 ms delay plus input work), so the cursor rate is measured in px/s from the
        // real elapsed time, not in px/iteration. Clamped at 50 ms so a hitch cannot teleport the cursor.
        // Updated unconditionally, so re-enabling the cursor after it was off does not see a stale gap.
        const uint32_t cursor_now = SDL_GetTicks();
        const float cursor_dt = cursor_last_ticks == 0
            ? 0.0f : std::min((cursor_now - cursor_last_ticks) / 1000.0f, 0.05f);
        cursor_last_ticks = cursor_now;
        if (cursor_active && pad) {
            // MPH-nx's cursor curve, verbatim in SHAPE (same 256x192 screen, same stick, same job): dead
            // zone 0.15, then an accelerating rate — 60 px/s just past the dead zone for fine aiming,
            // 480 px/s at full deflection, so the cursor crosses the screen in about half a second. The
            // old code applied the same (1 + 7v^2) as px per frontend ITERATION, which at the loop's
            // ~400 Hz was ~7x the 60 Hz the desk estimate assumed (measured ~1,270 px/s at magnitude
            // 0.61; 3.05 px/iter x 416 iters/s = 1,269). At 60 Hz this reduces to the old step exactly;
            // at any other loop rate the px/s is the same.
            const float cx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
            const float cy = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
            const float mag = std::hypot(cx, cy);
            constexpr float kDead = 0.15f;
            if (mag > kDead) {
                const float v = (mag - kDead) / (1.0f - kDead);
                const float step = 60.0f * (1.0f + 7.0f * v * v) * cursor_dt / mag;
                cursor_x = std::clamp(cursor_x + cx * step, 0.0f, 255.0f);
                // Y is STANDARD polarity on the Switch: the driver negates the left stick's Y
                // (devkitPro SDL, pinned c329016c, src/joystick/switch/SDL_sysjoystick.c:594 sends
                // (Sint16)-state[index].pad.sticks[0].y, so stick-up reads negative, like PC SDL),
                // and DS y grows downward, so cursor_y + cy * step moves the cursor up on stick-up.
                // The 074cef6 flip to "- cy" rested on the false premise that SDL3-nx reports
                // stick-up as positive Y; a live hands-on session proved it backwards on 2026-11-27 (stick-up
                // moved the cursor down, title and in-game). Reverted here; the time-based step and
                // the 100 ms tap hold from 074cef6 are kept.
                cursor_y = std::clamp(cursor_y + cy * step, 0.0f, 191.0f);
            }
            // Gyro cursor: relative integration, additive after the stick delta (design record §2.4).
            // Same cursor_dt, same clamp, same publish below. Reads the newest sample only (count 1);
            // the state carries delta_time so the flight can log the observed sample rate. TBD ON
            // HARDWARE (record §2.1): which angular_velocity component is yaw (screen X) and which is
            // pitch (screen Y), and the sign of each. First guess to test: yaw = .y, pitch = .x.
            if (settings.gyro && gyro_available && gyro_started) {
                HidSixAxisSensorState st{};
                if (hidGetSixAxisSensorStates(gyro_handle, &st, 1) == 1 &&
                    (st.attributes & HidSixAxisSensorAttribute_IsConnected)) {
                    if (gyro_skip > 0) {
                        gyro_skip--;  // first samples after start/recenter: stale or jumpy, ignore
                    } else {
                        const float gx = st.angular_velocity.y;  // yaw   -> screen X (TBD)
                        const float gy = st.angular_velocity.x;  // pitch -> screen Y (TBD)
                        // Bias tracker: while the raw rates sit inside the dead zone, average them;
                        // after 1 s of continuous rest the mean becomes the bias. This eats the slow
                        // bias wander a fixed dead zone cannot (bias can exceed 0.03 rad/s as the
                        // sensor warms up). Any rate outside the zone restarts the rest run.
                        if (std::fabs(gx) < kGyroDead && std::fabs(gy) < kGyroDead) {
                            gyro_rest_sum_x += gx; gyro_rest_sum_y += gy; gyro_rest_n++;
                            if (cursor_now - gyro_rest_since >= 1000 && gyro_rest_n > 0) {
                                gyro_bias_x = gyro_rest_sum_x / gyro_rest_n;
                                gyro_bias_y = gyro_rest_sum_y / gyro_rest_n;
                                gyro_rest_sum_x = gyro_rest_sum_y = 0.0f; gyro_rest_n = 0;
                                gyro_rest_since = cursor_now;
                            }
                        } else {
                            gyro_rest_sum_x = gyro_rest_sum_y = 0.0f; gyro_rest_n = 0;
                            gyro_rest_since = cursor_now;
                        }
                        auto gyro_dead = [](float r) {
                            if (std::fabs(r) < kGyroDead) return 0.0f;
                            return r - std::copysign(kGyroDead, r);
                        };
                        const float rx = gyro_dead(gx - gyro_bias_x);
                        const float ry = gyro_dead(gy - gyro_bias_y);
                        cursor_x = std::clamp(cursor_x + rx * kGyroSens * cursor_dt, 0.0f, 255.0f);
                        cursor_y = std::clamp(cursor_y + ry * kGyroSens * cursor_dt, 0.0f, 191.0f);
                    }
                    // Raw rates ~1/s while active, so the flight can verify axes, signs, sample rate
                    // (delta_time) and drift from the log before trusting any viewed capture.
                    if (cursor_now - gyro_last_log >= 1000) {
                        gyro_last_log = cursor_now;
                        std::fprintf(stderr, "[gyro] rates raw x=%.3f y=%.3f z=%.3f dt=%llu cur=%d,%d\n",
                                     st.angular_velocity.x, st.angular_velocity.y, st.angular_velocity.z,
                                     (unsigned long long)st.delta_time, (int)cursor_x, (int)cursor_y);
                    }
                }
            }
            // A tap is a TIME hold, not a frame count. The old code held a tap for 3 frontend frames,
            // MPH-nx's minimum — but the frontend loop spins at ~400 Hz, so 3 frames was ~7 ms, not the
            // ~50 ms the design assumed, and the game reads touch once per emulated frame (~30 ms on
            // title, up to ~50 ms in heavy 3D, spikes to ~90 ms). A tap asserted for ~7 ms can fall
            // entirely between two on_frame reads and never be seen (Phase M's 50 ms click). While A is
            // held the deadline keeps extending, so a held A is a held stylus; on release the tap stays
            // asserted for 100 ms — 3 emulated frames at ~30 fps, MPH-nx's rule counted in the clock
            // that matters — which exceeds the worst observed inter-read gap (~92 ms) and stays inside
            // a normal human tap (80-150 ms). Latching on the first iteration that sees A down also
            // closes a short injection pulse: the touch duration no longer depends on the observed
            // press duration.
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST)) cursor_tap_until = cursor_now + 100;
        } else {
            cursor_tap_until = 0;
        }
        shared.cursor_on = cursor_active;
        shared.cursor_x = int(std::lround(cursor_x));
        shared.cursor_y = int(std::lround(cursor_y));
#else
        const bool cursor_active = false;
#endif
        // A half-chord's wait runs out: a lone press after all (delivered now, a tap delayed, not lost) —
        // unless the menu opened or the cursor took the pad meanwhile, and then it is dropped, not delivered
        // late. A chord's half stays swallowed while it is still held, so nothing leaks on the close either.
        {
            const uint32_t now = SDL_GetTicks();
            if (chord_pending_back && now - chord_pending_since_back >= kChordGraceMs) {
                chord_pending_back = false;
                if (!menu_open && !cursor_active)
                    shared.pressed |= pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_BACK);
            }
            if (chord_pending_start && now - chord_pending_since_start >= kChordGraceMs) {
                chord_pending_start = false;
                if (!menu_open && !cursor_active) {
                    shared.pressed |= pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_START);
                    menu_tap = 6;  // (a lone Start taps the game's Menu button, as its down did)
                }
            }
            if (pad) {
                if (!SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK)) chord_swallowed_back = false;
                if (!SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START)) chord_swallowed_start = false;
            } else {
                chord_pending_back = chord_pending_start = false;
                chord_swallowed_back = chord_swallowed_start = false;
            }
        }
        // Buttons held (the keyboard's only while the menu is closed), fast-forward on the ` key.
        const bool* keys = SDL_GetKeyboardState(nullptr);
        shared.pad_connected = pad != nullptr;
        shared.pad_mode = settings.pad_mode;
        uint32_t gamepad_held =
            (menu_open || cursor_active ? 0u : gamepad_buttons(pad, settings.stick, settings.buttons));
        // (a half-chord waiting, or a chord's half still held, is not a held button for the game)
        if (chord_pending_back || chord_swallowed_back)
            gamepad_held &= ~pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_BACK);
        if (chord_pending_start || chord_swallowed_start)
            gamepad_held &= ~pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_START);
        shared.held = (menu_open ? 0u : keyboard_buttons(settings.buttons)) | gamepad_held | ntr::pad::held.load();
        if (const uint32_t p = ntr::pad::pressed.exchange(0); p && !menu_open) shared.pressed |= p;  // (on-screen presses)
        // (upstream's hold-back after the menu closes on Start; the fork's chord above never sets it, kept for parity)
        if (hold_back_start && !(gamepad_buttons(pad, settings.stick, settings.buttons) & ntr::KeyStart)) hold_back_start = false;
        if (hold_back_start) shared.held = shared.held & ~ntr::KeyStart, shared.pressed &= ~ntr::KeyStart;
        // ZL/ZR are not DS keys (pad_button_bit returns 0 for them) and SDL3 has no gamepad-button enum
        // for triggers — they arrive as trigger axes (0 released, 32767 pressed; the Switch mapping binds
        // them to the digital ZL/ZR buttons). Edge-detect the axes once per frame: ZL swaps the shown
        // screen (the Tab key's path), ZR toggles Both/stacked (the F2 key's path). Gated on the menu
        // being closed, like the keys; the edge state keeps tracking the physical triggers while
        // the menu is open, so a press held through it cannot fire on close. A layout action, not
        // a DS key: nothing goes through pad_button_bit/shared.pressed. Views recompute from
        // settings.layout every frame below, so the stylus conversion follows the new bottom rect at once.
        if (pad && !menu_open) {
            const bool zl = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16383;
            const bool zr = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16383;
            if (zl && !zl_down) {
                settings.layout = settings.layout == Layout::Bottom ? Layout::Top : Layout::Bottom;
                publish(false);
#ifdef __SWITCH__
                std::fprintf(stderr, "[phasej] ZL: layout=%d\n", (int)settings.layout);
#endif
            }
            if (zr && !zr_down) {
                settings.layout = settings.layout == Layout::Both ? Layout::Bottom : Layout::Both;
                publish(false);
#ifdef __SWITCH__
                std::fprintf(stderr, "[phasej] ZR: layout=%d\n", (int)settings.layout);
#endif
            }
            zl_down = zl;
            zr_down = zr;
        } else {
            // Keep the edge state tracking the physical triggers while gated (menu open,
            // or no pad), so a trigger held across the menu closing does NOT fire on the
            // first frame after close. Clearing the state here would do the opposite: a
            // still-held trigger would read as a fresh press the moment the gate lifts.
            zl_down = pad && SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16383;
            zr_down = pad && SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16383;
        }
        // The right stick's directions are the only gamepad input nothing else reads, so they carry
        // the remaining keyboard-only binds: up (held) fast-forwards (the ` key), left (held) closes
        // the lid (C), right (held) plays the blow sample (N), down (edge) takes a screenshot (F12).
        // Dominant-axis only, past 0.6, so a diagonal picks one function and a light bump picks none.
        // All gated on the menu being closed and the cursor being off, like the keys. F3/F4/F5/F8/F9 need no binds: smooth, FPS,
        // save/load state and Continue are all rows of the menu itself once it opens.
        int rstick_now = 0;
        if (pad && !menu_open && !cursor_active) {
            const float rx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
            const float ry = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
            if (std::hypot(rx, ry) > 0.6f) {
                if (std::fabs(ry) >= std::fabs(rx)) rstick_now = ry < 0 ? 1 : 2;
                else rstick_now = rx < 0 ? 3 : 4;
            }
        }
        if (rstick_now == 2 && rstick_dir != 2 && rstick_was_closed) shared.shot_request = true;  // (F12 edge)
        rstick_dir = rstick_now;
        rstick_was_closed = !menu_open;
        // The analog stick: the gamepad's left stick or the phone's on-screen one, whichever is pushed farther.
        if (const int want = ntr::pad::stick_mode.exchange(-1); want >= 0) settings.stick = want != 0;
        shared.stick_on = settings.stick && !menu_open && !cursor_active;
        // (fork: Button actions are off while the touch cursor is on too — the cursor owns the pad then,
        // so the pointer and the hooks must not also read it.)
        shared.pad_play = settings.pad_play && !rom_patched && !menu_open && !cursor_active;
        {
            float sx = float(ntr::pad::stick_x.load()) / 1000.0f, sy = float(ntr::pad::stick_y.load()) / 1000.0f;
            if (pad && settings.stick) {
                const float gx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
                // (No Y flip here: SDL_GetGamepadAxis LEFTY is standard polarity on the Switch —
                // the driver negates libnx's positive-up sticks.y (SDL_sysjoystick.c:594, pinned
                // c329016c), so stick-up reads negative, like PC SDL. The d6af4a9 "gy = -gy" rested
                // on the false premise that stick-up reads +1; it flipped the Stick south on up
                // and latched the A-tap backwards, proven live on 2026-11-27. The
                // Stick, the shared stick state, and the A-tap latch below all read these same
                // sx/sy, so removing the one negation corrects all three.)
                const float gy = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
                if (std::hypot(gx, gy) > std::hypot(sx, sy)) sx = gx, sy = gy;
            }
            shared.stick_x = int(std::clamp(sx, -1.0f, 1.0f) * 1000.0f);
            shared.stick_y = int(std::clamp(sy, -1.0f, 1.0f) * 1000.0f);
            // (the pointer on the game's screens takes the stick whatever the analog stick setting)
            float px = float(ntr::pad::stick_x.load()) / 1000.0f, py = float(ntr::pad::stick_y.load()) / 1000.0f;
            if (pad) {
                const float gx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
                const float gy = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
                if (std::hypot(gx, gy) > std::hypot(px, py)) px = gx, py = gy;
            }
            shared.pointer_stick_x = menu_open ? 0 : int(std::clamp(px, -1.0f, 1.0f) * 1000.0f);
            shared.pointer_stick_y = menu_open ? 0 : int(std::clamp(py, -1.0f, 1.0f) * 1000.0f);
        }
        shared.fast_forward = (!menu_open && keys[SDL_SCANCODE_GRAVE]) || rstick_dir == 1;
        // The microphone: M / stick click provides generated noise for shouting; N plays the blow sample.
        shared.blow = (!menu_open && keys[SDL_SCANCODE_M]) ||
                      (!menu_open && !cursor_active && pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK)) ||
                      ntr::pad::blow.load();
        shared.blow_sample = (!menu_open && keys[SDL_SCANCODE_N]) || rstick_dir == 4 || ntr::pad::blow_sample.load();
        // The lid: closed while C is held (or the pad's Lid button is on).
        ntr::set_lid_closed((!menu_open && keys[SDL_SCANCODE_C]) || rstick_dir == 3 || ntr::pad::lid.load());
        // Choices from the Android app's on-screen pad and menu.
        bool changed = false;
        if (const int want = ntr::pad::show.exchange(-1); want >= 0 && want <= 2) settings.layout = Layout(want), changed = true;
        if (const int want = ntr::pad::smooth.exchange(-1); want >= 0) settings.smooth = want != 0, changed = true;
        if (const int want = ntr::pad::hd_text.exchange(-1); want >= 0) {
            settings.hd_text = want != 0;
            ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);
            changed = true;
        }
        if (const int want = ntr::pad::subtitles.exchange(-1); want >= 0) {
            settings.subtitles = want != 0;
            ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);
            changed = true;
        }
        if (const int want = ntr::pad::pad_play.exchange(-1); want >= 0) settings.pad_play = want != 0, changed = true;
        if (const int want = ntr::pad::pad_mode.exchange(-1); want >= 0) settings.pad_mode = want, changed = true;
        if (ntr::pad::pad_map_new.exchange(false)) {
            std::lock_guard<std::mutex> lock(ntr::pad::pad_map_mutex);
            ntr::parse_pad_map(ntr::pad::pad_map_text, settings.buttons);
            changed = true;
        }
        if (const int want = ntr::pad::stretch.exchange(-1); want >= 0) settings.stretch = want != 0, changed = true;
        bool video = false;
        if (const int want = ntr::pad::wide_mode.exchange(-1); want >= 0 && want <= 3) {
            const bool on = want != 0;
            const int mode = on ? want : settings.wide_mode;
            if (settings.wide != on || (on && settings.wide_mode != mode))
                settings.wide = on, settings.wide_mode = mode, changed = video = true;
        }
        if (const int want = ntr::pad::textures.exchange(-1); want >= 0 && want <= 3 && want != settings.textures)
            settings.textures = want, changed = video = true;
        if (const int want = ntr::pad::fixes.exchange(-1); want >= 0 && want <= 3 && want != settings.fixes)
            settings.fixes = want, changed = video = true;
        if (const int want = ntr::pad::interpolate.exchange(-1); want >= 0 && (want != 0) != settings.interp)
            settings.interp = want != 0, changed = video = true;
        if (const int want = ntr::pad::compute.exchange(-1); want >= 0 && (want != 0) != settings.compute)
            settings.compute = want != 0, changed = video = true;
        ntr::pad::compute_failed = shared.compute_failed.load();
        if (const int want = ntr::pad::video.exchange(-1); want >= 0) {  // (gpu << 8) | scale
            settings.gpu = (want >> 8) != 0;
            if (std::find(std::begin(kScales), std::end(kScales), want & 0xFF) != std::end(kScales)) settings.scale = want & 0xFF;
            changed = video = true;
        }
        ntr::pad::gpu_failed = shared.gpu_failed.load();
        if (ntr::pad::resume_request.exchange(false)) {  // (the phone's Quit, before it ends the app)
            shared.resume_done = false;
            if (testing || migration.slot || shared.started.load() != 1) shared.resume_done = true;
            else shared.state_save = kResumeSlot;
        }
        ntr::pad::resume_done = shared.resume_done.load();
        if (const int slot = ntr::pad::state_save.exchange(0); slot >= 1 && slot <= kSlots) shared.state_save = slot;
        if (const int slot = ntr::pad::state_load.exchange(0); slot >= 1 && slot <= kSlots) shared.state_load = slot;
        if (changed) publish(video);

#ifdef __SWITCH__
        // Touch safety net: SDL3-nx never delivers SDL_EVENT_FINGER_UP (a hands-on session logged 246 finger
        // downs and zero ups), so finger_down latches TRUE on the first touch and the game sees one endless
        // held stylus — the title screen, which needs a fresh tap edge, then ignores every later touch.
        // SDL_GetTouchFingers is no help: SDL's internal finger list is maintained from the same broken
        // event synthesis (the Switch driver's SDL_SendTouch calls pass `false` as the event-type argument
        // at the pinned devkitPro SDL 3.4 commit, and its found-flags are set false on match), so it would
        // lie the same way. Read the real touch state from libnx instead: hidGetTouchScreenStates reads
        // the HID shared-memory LIFO directly (no hidScanInput needed, no SDL involvement — the same
        // pattern hbmenu's handleTouch uses, one sample per frame). SDL already activated the touchscreen
        // (SWITCH_InitTouch calls hidInitializeTouchScreen at window creation), so no init here.
        // Coordinates are display pixels (0-1279 x 0-719 handheld; docked has no touchscreen, so the
        // handheld range always applies); scale them to window pixels exactly as the SDL event path does
        // (the driver normalizes by 1280x720, main.cpp multiplies back by the window size).
        // The event handlers above stay as-is for the platforms that deliver them; this poll only corrects
        // the latched state, so a lifted finger clears within one frame and the next tap is a fresh edge.
        {
            HidTouchScreenState ts{};
            if (hidGetTouchScreenStates(&ts, 1) >= 1) {
                if (finger_down) {
                    bool still_down = false;
                    for (int i = 0; i < ts.count; i++) {
                        if ((SDL_FingerID)(ts.touches[i].finger_id + 1) == finger) {
                            finger_x = float(ts.touches[i].x) * float(win_pw) / 1280.0f;
                            finger_y = float(ts.touches[i].y) * float(win_ph) / 720.0f;
                            still_down = true;
                            break;
                        }
                    }
                    if (!still_down) {
                        finger_down = false;
                        // The lift is real (HID says the finger is gone) but SDL never delivers
                        // the FINGER_UP event, so log it through the Phase J deferred log (the
                        // same line a delivered up would print) instead of clearing silently.
                        phasej_finger_pending = true;
                        phasej_finger_type = 1;
                        phasej_finger_x = finger_x;
                        phasej_finger_y = finger_y;
                    }
                } else if (ts.count > 0) {
                    // SDL never delivered the DOWN (or delivered it before we looked): acquire the first
                    // touch as the stylus, the same rule as the event path.
                    finger = (SDL_FingerID)(ts.touches[0].finger_id + 1);
                    finger_x = float(ts.touches[0].x) * float(win_pw) / 1280.0f;
                    finger_y = float(ts.touches[0].y) * float(win_ph) / 720.0f;
                    finger_down = true;
                }
            }
        }
#endif
#ifndef __ANDROID__
        // A tap while the menu is open clicks it (the same entry as a mouse click): the stylus is
        // the Switch's only pointer, and the menu's click-only rows (Reset achievements, chips,
        // cards, tabs) have no keyboard path. Edge-triggered on the tap, so one tap is one click —
        // a second click path would double-fire Reset's two-tap confirm.
        if (!testing && menu.open && finger_down && !prev_finger_down) {
            ntr::MenuState ms = menu_state();
            menu_done(ms, menu.click(finger_x, finger_y, float(win_pw), float(win_ph), ui, ms));
        }
#endif
        prev_finger_down = finger_down;

        // The stylus: the mouse's left button or the finger, where the touch screen is shown.
        float mx = 0, my = 0;
        bool down = !menu_open && (SDL_GetMouseState(&mx, &my) & SDL_BUTTON_LMASK) && SDL_GetMouseFocus() == window;
        mx *= density, my *= density;  // (window coordinates to pixels)
        if (finger_down && !menu_open) down = true, mx = finger_x, my = finger_y;
        const int wide_extra = settings.wide ? shared.wide_extra.load() : 0, wide_layer = shared.wide_layer.load();
        ntr::Views views;
        ntr::Rect touch_rect;  // the touch screen where the stylus is on it
        bool on_touch = false;
        if (ntr::second::active()) {  // (two displays: as the game thread laid them out)
            int sw = 0, sh = 0;
            ntr::second::size(sw, sh);
            const ntr::DualViews d = ntr::compute_views_dual(float(win_pw), float(win_ph), float(sw), float(sh),
                                                           ntr::second::layer(), settings.stretch, wide_extra, wide_layer);
            views = d.views;
            float sx = 0, sy = 0;  // a finger on the second display, when it shows the touch screen (the AYN Thor)
            if (d.second_layer == 1 && !menu_open && ntr::second::finger(sx, sy) && d.second.w > 0 && d.second.contains(sx, sy))
                on_touch = true, touch_rect = d.second, mx = sx, my = sy;
        } else {
            const Layout shown = settings.layout == Layout::Top && shared.pointer_shown ? Layout::Bottom : settings.layout;
            views = ntr::compute_views(float(win_pw), float(win_ph), shown, settings.stretch, wide_extra, wide_layer);
        }
#ifdef __SWITCH__
        if (phasej_finger_pending) {  // Phase J: the deferred finger log (see the event handler above).
            phasej_finger_pending = false;
            std::fprintf(stderr,
                         "[phasej] finger %s: x=%.0f y=%.0f in_bottom=%d bottom_shown=%d "
                         "bottom=(%.0f,%.0f,%.0f,%.0f)\n",
                         phasej_finger_type == 0 ? "down" : "up", phasej_finger_x, phasej_finger_y,
                         views.bottom_shown && views.bottom.contains(phasej_finger_x, phasej_finger_y) ? 1 : 0,
                         views.bottom_shown ? 1 : 0, views.bottom.x, views.bottom.y, views.bottom.w,
                         views.bottom.h);
        }
#endif
#ifdef __SWITCH__
        // The touch cursor is the stylus while its tap is asserted: its position lives in DS pixels, so
        // map it to window pixels through the bottom rect — the inverse of ntr::to_ds below (which then
        // maps it straight back, HUD moves included). A real finger still wins: the finger branch above
        // already set down/mx/my, and this only fills in when there is no finger. The bottom rect is the
        // gate too: with layout Top the bottom screen is not shown, so the cursor cannot tap — it is not
        // drawn either (Host::draw checks the same condition).
        if (!finger_down && SDL_GetTicks() < cursor_tap_until && views.bottom_shown) {
            down = true;
            mx = views.bottom.x + cursor_x / 256.0f * views.bottom.w;
            my = views.bottom.y + cursor_y / 192.0f * views.bottom.h;
        }
#endif
        // The gate MUST run after the cursor block above: it is a stylus source too, and
        // sets down/mx/my. Upstream's dual-display refactor (8dedb53) put this gate before it,
        // so on Switch -- no mouse, no finger -- on_touch was decided false before the tap existed and
        // the game never saw a cursor tap (rebased-build flight, Part 9). Restores the
        // pre-rebase order, where the touching test ran after all down/mx/my sources.
        if (!on_touch && down && views.bottom_shown && views.bottom.contains(mx, my) && views.bottom.w > 0)
            on_touch = true, touch_rect = views.bottom;
        bool touching = false;
        if (on_touch) {
            touching = true;
            int tx = 0, ty = 0;
            std::array<ntr::HudMove, 32> hud{};
            int hud_count = 0;
            if (wide_layer == 1 && wide_extra) {  // (the HUD moves are engine A's: not in two-screen 3D, 2)
                std::lock_guard<std::mutex> lock(shared.hud_mutex);
                hud = shared.hud;
                hud_count = shared.hud_count;
            }
            ntr::to_ds(touch_rect, wide_layer != 0 ? wide_extra : 0, mx, my, tx, ty, hud.data(), hud_count);
            shared.touch_x = tx;
            shared.touch_y = ty;
        }
        if (menu_tap > 0 && !menu_open) {  // a gamepad's Start: the stylus on the game's Menu button for a moment
            menu_tap--;
            touching = true;
            shared.touch_x = kMenuButtonX;
            shared.touch_y = kMenuButtonY;
        }
        shared.touching = touching;

#ifdef __ANDROID__
        if (!renderer) {  // (the game thread draws)
            SDL_Delay(2);
        } else {
        // The fallback: draw the newest frame (vsync paces this loop to the display).
        bool fresh = false;
        {
            std::lock_guard<std::mutex> lock(shared.frame_mutex);
            if (shared.frame_new) {
                pixels = shared.frame;
                shared.frame_new = false;
                fresh = true;
            }
        }
        if (fresh) SDL_UpdateTexture(texture, nullptr, pixels.data(), kW * int(sizeof(uint32_t)));
        SDL_SetTextureScaleMode(texture, settings.smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        const SDL_FRect top{0, 0, float(kW), float(kH)}, bottom{0, float(kH), float(kW), float(kH)};
        const SDL_FRect top_at{views.top.x, views.top.y, views.top.w, views.top.h};
        const SDL_FRect bottom_at{views.bottom.x, views.bottom.y, views.bottom.w, views.bottom.h};
        if (views.top_shown) SDL_RenderTexture(renderer, texture, &top, &top_at);
        if (views.bottom_shown) SDL_RenderTexture(renderer, texture, &bottom, &bottom_at);
        // Frames per second: the game's frames that reached the screen, counted over a second.
        if (fresh) fps_frames++;
        if (const uint64_t now = SDL_GetTicks(); now - fps_since >= 1000) {
            ntr::pad::game_fps10 = int(fps_frames * 10000 / (now - fps_since));
            fps_frames = 0;
            fps_since = now;
        }
        if (ntr::pad::fps.load()) {
            char text[16];
            std::snprintf(text, sizeof text, "%d.%d", ntr::pad::game_fps10.load() / 10, ntr::pad::game_fps10.load() % 10);
            const float k = std::max(1.0f, float(win_ph) / 360.0f);  // (8x8 text, scaled to the screen)
            SDL_SetRenderScale(renderer, k, k);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 160);
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            const SDL_FRect box{2, 2, 8.0f * float(std::strlen(text)) + 4, 12};
            SDL_RenderFillRect(renderer, &box);
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_RenderDebugText(renderer, 4, 4, text);
            SDL_SetRenderScale(renderer, 1, 1);
        }
        if (const std::string note = shared.current_note(); !note.empty()) {  // "Saved to slot 3"
            const float k = std::max(1.0f, float(win_ph) / 360.0f);
            const float tw = 8.0f * float(note.size()), lw = float(win_pw) / k, lh = float(win_ph) / k;
            SDL_SetRenderScale(renderer, k, k);
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 192);
            const SDL_FRect box{(lw - tw) / 2 - 6, lh - 26, tw + 12, 16};
            SDL_RenderFillRect(renderer, &box);
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_RenderDebugText(renderer, (lw - tw) / 2, lh - 22, note.c_str());
            SDL_SetRenderScale(renderer, 1, 1);
        }
        {
            ph::AchievementToast toast;
            if (shared.achievements.active_toast(SDL_GetTicks(), toast)) {
                const float k = std::max(1.0f, float(win_ph) / 360.0f);
                const std::string line = "TROPHY: " + toast.title + " (+" + std::to_string(toast.points) + " pts)";
                const float tw = 8.0f * float(line.size()), lw = float(win_pw) / k;
                SDL_SetRenderScale(renderer, k, k);
                SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(renderer, 22, 24, 34, 232);
                const SDL_FRect box{(lw - tw) / 2 - 8, 8, tw + 16, 18};
                SDL_RenderFillRect(renderer, &box);
                SDL_SetRenderDrawColor(renderer, 245, 197, 66, 255);
                SDL_RenderDebugText(renderer, (lw - tw) / 2, 13, line.c_str());
                SDL_SetRenderScale(renderer, 1, 1);
            }
        }
        SDL_RenderPresent(renderer);
        if (!fresh) SDL_Delay(1);
        }
#else
        (void)fps_since, (void)fps_frames;
        SDL_Delay(2);  // (the game thread draws; this loop only reads input)
#endif

        if (SDL_GetTicks() - last_flush > 2000) {
            flush_save();
            last_flush = SDL_GetTicks();
        }
        if (quit_deadline && (shared.resume_done.load() || SDL_GetTicks() > quit_deadline)) shared.quit = true;
    }

    shared.quit = true;
    SDL_WaitThread(thread, nullptr);
    ph::live_achievements.store(nullptr);
#ifdef __ANDROID__
    if (lifecycle_watch_registered) SDL_RemoveEventWatch(watch_android_lifecycle, &shared);
#endif
    flush_save();
    if (migration.slot) {  // (the other ROM's game, built for this; the ROM itself stays in rom\previous\)
        std::error_code mec;
        fs::remove_all(data_dir / "migrate", mec);
#ifndef __ANDROID__
        if (!testing)
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, kTitle,
                                     "Migration finished. If you saved in the game, start it again and load your "
                                     "file from the title screen (Start game, not Continue).", window);
#endif
    }
    if (shared.started == -1) error_box(shared.start_error, window);
    if (!testing) save_settings(settings_path, settings);
    ntr::perf::flush();
    const int rc = shared.started == -1 ? 1 : shared.exit_code;
    if (rc != 0 && ntr::last_fatal()[0]) error_box(std::string("The game stopped: ") + ntr::last_fatal(), window);
    if (pad) SDL_CloseGamepad(pad);
    if (audio) SDL_DestroyAudioStream(audio);
#ifdef __ANDROID__
    if (texture) SDL_DestroyTexture(texture);
    if (renderer) SDL_DestroyRenderer(renderer);
#endif
    SDL_DestroyWindow(window);
    SDL_Quit();
    return rc;
}
