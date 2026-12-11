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
// needed. The Dev category's "Warp to" rows do the same (with --dev). The Dev category's rows and the debug overlay are
// the engine's, shared with Spirit Tracks (dev_menu.hpp); this game's side is ph_dev.cpp.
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
#include "dev_menu.hpp"
#include "save_sink.hpp"
#include "dev_save.hpp"
#include "dev_states.hpp"
#include "game_info.hpp"  // (NTR_GAME_SHORT)
#include "game.hpp"
#include "game_module.hpp"
#include "layout.hpp"
#include "log_file.hpp"
#include "minimap.hpp"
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
#include "ph_warp.hpp"  // (the Android menu's warp rows)
#include "ph_text.hpp"
#include "png.hpp"
#include "gl_present.hpp"
#include "button_map.hpp"
#include "vehicle_binds.hpp"
#include "aim_hud.hpp"
#include "touch_seq.hpp"
#include "touch_zones.hpp"
#include "choice_select.hpp"
#include "shop_select.hpp"
#include "menu_select.hpp"
#include "ph_menus.hpp"
#include "vehicle_input.hpp"
#include "ph_actions.hpp"
#include "item_aim.hpp"
#include "ph_aim.hpp"
#include "ph_boat.hpp"
#include "ph_pad_hooks.hpp"
#ifndef __ANDROID__
#include "bug_report.hpp"
#include "menu.hpp"
#include "minimap_draw.hpp"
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
constexpr int kBothWideExtra = 213;  // stacked dual-screen 16:9: 256 + 2 x 213 = 682 pixels across 384 (16:9)
constexpr int kBothUltraWideExtra = 320;  // stacked dual-screen 21:9: 256 + 2 x 320 = 896 pixels across 384 (21:9)
constexpr int kBothWide1610Extra = 179;  // stacked dual-screen 16:10: 256 + 2 x 179 = 614 pixels across 384 (16:10)
// Phantom Hourglass's Menu button on the touch screen (DS pixels, the HUD's bottom band, at the left): a gamepad's
// Start taps it, since the game opens its menu only by touch (issue #24).
constexpr int kMenuButtonX = 20, kMenuButtonY = 182;
constexpr int kDevSlot = 96;  // (save_slot_ while a dev state is taken: dev_states/, not a file slot)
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

// melonDS (engine/third_party/CMakeLists.txt): two-screen 3D shown joined (a projection offset clamp; Spirit Tracks')
extern "C" int ffcc_join_screens;

// ---- settings.ini: a few key=value lines --------------------------------------------------------------------------
struct Settings {
    Layout layout = Layout::Bottom;
    bool fullscreen = false;
    bool smooth = false;  // linear filtering instead of sharp pixels
    bool fps = true;
    bool gpu = true;      // the GPU renderer
#ifdef __SWITCH__
    bool compute = false; // (Switch: with gpu, the deko3d renderer; the compute renderer cannot run here
                          // and the runtime would force it to the software renderer instead)
#else
    bool compute = true;  // with gpu: melonDS's compute-shader renderer (OpenGL 4.3 / GLES 3.1+)
#endif
#ifdef __SWITCH__
    // (Switch: deko3d's internal resolution, 1-4, saved as deko_scale: a settings.ini written before deko3d
    // could upscale holds the PC's scale=4, which must not turn into 4x on the console.)
    int scale = 2;
#else
    int scale = 4;        // its internal resolution
#endif
    int slot = 1;         // the save state slot chosen (1-12)
    int fps_corner = 1;   // the FPS counter's corner of the picture (0 top left, 1 top right, 2 bottom left, 3 bottom right)
    bool stretch = true; // the picture stretched over the whole window (else the DS's shape, with bars)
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
    int textures = 1;     // the 3D's textures with the GPU renderer: 0 the DS's pixels, 1 smooth, 2 sharp, 3 xBR
    int fixes = 3;        // 3D fixes, bits: 1 fewer seams (GPU renderer's better polygons), 2 stable textures (no warp)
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
    bool spi_instant = true;   // touchscreen/mic SPI bytes complete at once
    bool mic_fast = true;      // the silent mic sampler runs natively (ARM7 timer IRQ masked)
    bool arm7_hot = false;     // log where the interpreted ARM7 spends its time (sampled PCs) every 600 frames
                               // (a flight toggle, not a menu row; arm7_hot_probe.hpp).
    bool gyro = true;          // aim the touch cursor with the controller gyro while it is on (a flight toggle,
                               // not a menu row: 0 forces stick-only; the sensor is read only while cursor_active).
    int pad_mode = 0;      // the Controls: 0 Auto, 1 Controller, 2 Touch (menu.hpp)
    int pointer_speed = 1;  // the controller's pointer (pointer.hpp): 0 Slow, 1 Normal, 2 Fast
    bool choice_select = true;  // a conversation's choices with the D-pad / stick and A (choice_select.hpp)
    int aim_mode = 0;  // an item held ready (L / R): 0 aimed its own way (item_aim.hpp), 1 the Classic pointer
    int aim_speed = 2;  // the item-aware aiming's speed (drawing a path, moving the reticle): 0..4, 2 the middle
    int item_hold = 0;  // L / R and the item: 0 held while they are held, 1 a press holds it ready until the next (ItemHold)
    bool pad_play = true;  // Button actions: Link's sword, roll and talk on the buttons (ph_actions.hpp)
    ntr::ButtonMap buttons = ntr::default_button_map();  // the pad editor's map (button_map.hpp)
    // The ship's own buttons and keys (vehicle_binds.hpp; the launcher's Controller Mapping, Boat): while it sails
    // they are the ship's (ph_boat.hpp), not the DS buttons the On foot map makes them.
    ntr::VehicleBinds boat_binds = ntr::default_vehicle_binds(ntr::VehicleSet::Boat);
    int boat = 1;  // the ship's controls (ph_boat.hpp), bits: 1 on ("ship_controls")
    bool perf_log = false;  // developer option: the frame timing log in log.txt too (perf_log.hpp)
    bool dev = false;       // developer only, by hand (dev=1): the test state library on the menu (--dev for one run)
    bool join_screens = false;  // a test, off by default: two-screen 3D joined as in Spirit Tracks (join_screens=1)
    bool minimap = true;      // PC: the screen not shown, small in a corner (minimap.hpp; the phone has its own)
    ntr::MapPlace map_place;  // ...where, and how big (minimap_place=side,mx,my,scale; absent: the default place)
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
        else if (k == "renderer") s.gpu = v == "gpu" || v == "opengl" || v == "compute", s.compute = v == "compute";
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
#ifndef __ANDROID__
        else if (k == "minimap") s.minimap = v == "1";
        else if (k == "minimap_place") ntr::minimap::parse(v, s.map_place);
#endif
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
        else if (k == "spu_batch") s.spu_batch = std::clamp(std::atoi(v.c_str()), 1, 32);
        else if (k == "mic_fast") s.mic_fast = v == "1";
        else if (k == "sync_cycles") s.sync_cycles = std::clamp(std::atoi(v.c_str()), 16, 4096);
        else if (k == "sync_after_frame") s.sync_after_frame = std::max(0, std::atoi(v.c_str()));
        else if (k == "frame_time") s.frame_time = v == "1";  // (was saved but never loaded)
        else if (k == "gyro") s.gyro = v == "1";
        else if (k == "pad_play") s.pad_play = v == "1";
        else if (k == "ship_controls") s.boat = (s.boat & ~1) | (v == "1" ? 1 : 0);
        else if (k == "pad_mode") s.pad_mode = std::clamp(std::atoi(v.c_str()), 0, 2);
        else if (k == "pointer_speed") s.pointer_speed = std::clamp(std::atoi(v.c_str()), 0, 2);
        else if (k == "choice_select") s.choice_select = v != "0";
        else if (k == "aim_mode") s.aim_mode = std::clamp(std::atoi(v.c_str()), 0, 1);
        else if (k == "aim_speed") s.aim_speed = std::clamp(std::atoi(v.c_str()), 0, 4);
        else if (k == "item_hold") s.item_hold = std::clamp(std::atoi(v.c_str()), 0, 1);
        else if (k == "pad_map") ntr::parse_pad_map(v, s.buttons);
        else if (k == "key_map") ntr::parse_key_map(v, s.buttons);
        else if (k == "boat_map") ntr::parse_vehicle_binds(v, ntr::VehicleSet::Boat, s.boat_binds);
        else if (k == "blow_key") {
            const int sc = std::atoi(v.c_str());
            if (sc >= 0 && sc < 512) s.buttons.blow_key = sc;
        } else if (k == "lid_key") {
            const int sc = std::atoi(v.c_str());
            if (sc >= 0 && sc < 512) s.buttons.lid_key = sc;
        }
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
    f << "mic_fast=" << (s.mic_fast ? 1 : 0) << "\n";
    f << "sync_cycles=" << s.sync_cycles << "\n";
    f << "sync_after_frame=" << s.sync_after_frame << "\n";
    f << "gyro=" << (s.gyro ? 1 : 0) << "\n";
    f << "pad_play=" << (s.pad_play ? 1 : 0) << "\n";
    f << "ship_controls=" << (s.boat & 1) << "\n";
    f << "pad_mode=" << s.pad_mode << "\n";
    f << "pointer_speed=" << s.pointer_speed << "\n";
    f << "choice_select=" << (s.choice_select ? 1 : 0) << "\n";
    f << "aim_mode=" << s.aim_mode << "\n";
    f << "aim_speed=" << s.aim_speed << "\n";
    f << "item_hold=" << s.item_hold << "\n";
    f << "pad_map=" << ntr::pad_map_string(s.buttons) << "\n";
    f << "key_map=" << ntr::key_map_string(s.buttons) << "\n";
    f << "boat_map=" << ntr::vehicle_binds_string(s.boat_binds, ntr::VehicleSet::Boat) << "\n";
    f << "blow_key=" << s.buttons.blow_key << "\n";
    f << "lid_key=" << s.buttons.lid_key << "\n";
#ifndef __ANDROID__
    f << "minimap=" << (s.minimap ? 1 : 0) << "\n";
    if (s.map_place.custom) f << "minimap_place=" << ntr::minimap::format(s.map_place) << "\n";
#endif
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
    const bool dual = s.layout == Layout::Both;
    v.wide_extra = !s.gpu || !s.wide
                       ? 0
                       : dual ? (s.wide_mode == 2 ? kBothUltraWideExtra : s.wide_mode == 3 ? kBothWide1610Extra : kBothWideExtra)
                              : (s.wide_mode == 2 ? kUltraWideExtra : s.wide_mode == 3 ? kWide1610Extra : kWideExtra);
    v.hud_edges = v.wide_extra > 0;  // the HUD at the wide picture's edges (touches on it are mapped back: to_ds)
    v.hud_sides = v.hud_edges;       // (the rupee count with its icon, the menu bar with the Menu button)
    v.hud_profile.hearts_top_left = true;  // (the Menu button at the left)
    v.texture_smoothing = s.textures == 1 ? ntr::TextureSmoothing::Smooth
                          : s.textures == 2 ? ntr::TextureSmoothing::Sharp
                          : s.textures == 3 ? ntr::TextureSmoothing::Xbr : ntr::TextureSmoothing::Off;
    v.better_polygons = (s.fixes & 1) != 0;  // (seams between polygons in upscaled 3D)
    v.deko_diag = s.deko_diag;
    v.present_thread = s.present_thread;  // (opt12: deko3d's fence wait moves to the presenter thread)
    v.stable_textures = (s.fixes & 2) != 0;  // (textures the DS bends with the view, smeared)
    v.interpolate = s.interp;  // (3D at 60 fps: the geometry engine blends scenes; needs no GPU
                               // renderer — apply_video creates gx::Streams for it regardless of renderer.
                               // display_rate stays off on Switch: it needs a GL renderer.)
    return v;
}

// ---- --input-script: scripted input and screenshots for unattended tests --------------------------------------------
//   <frame> press A+Up [frames]   <frame> touch x,y [frames]   <frame> blow [frames]   <frame> shot file.png
//   <frame> shout [frames]
//   <frame> savestate N   <frame> loadstate N   <frame> quit
//   <frame> devstate save|load   (a dev state, dev_states.hpp: a quick save, and the newest one back)
struct ScriptStep {
    uint64_t frame = 0, frames = 4;
    uint32_t buttons = 0;
    int tx = -1, ty = -1;
    std::string shot;
    bool quit = false;
    bool blow = false;  // the microphone hears blowing
    bool shout = false;  // ...or a shout
    int save_slot = 0, load_slot = 0;  // savestate N / loadstate N
    int sandbox = 0;  // sandbox on (1) / off (2): the dev sandbox (save_sink.hpp)
    int dev_state = 0;  // devstate save (1) / load (2): a dev state (dev_states.hpp)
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
        if (cmd == "sandbox") {
            ss >> arg;
            if (arg != "on" && arg != "off")
                return error = p.string() + ":" + std::to_string(n) + ": sandbox needs on or off", false;
            s.sandbox = arg == "on" ? 1 : 2;
        } else if (cmd == "quit") {
            s.quit = true;
        } else if (cmd == "blow" || cmd == "shout") {
            (cmd == "blow" ? s.blow : s.shout) = true;
            uint64_t frames;
            if (ss >> frames) s.frames = frames;
        } else if (cmd == "savestate" || cmd == "loadstate") {
            int slot = 0;
            if (!(ss >> slot) || slot < 1 || slot > kSlots)
                return error = p.string() + ":" + std::to_string(n) + ": " + cmd + " needs a slot 1-12", false;
            (cmd == "savestate" ? s.save_slot : s.load_slot) = slot;
        } else if (cmd == "devstate") {
            ss >> arg;
            if (arg != "save" && arg != "load")
                return error = p.string() + ":" + std::to_string(n) + ": devstate needs save or load", false;
            s.dev_state = arg == "save" ? 1 : 2;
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
    std::atomic<bool> blow{false};         // the player's "blow into the mic" input is held
    std::atomic<bool> blow_sample{false};  // held while playing the recorded blow sample
    std::atomic<bool> shout{false};        // the player's "shout into the mic" input is held (not a blow)
    std::atomic<bool> blow_pressed{false}; // latches a quick press of R3 / M / N for at least one frame
    std::atomic<bool> stick_on{false};       // the analog stick moves Link (ph_stick.hpp)
    std::atomic<bool> pad_play{false};       // the buttons act (ph_actions.hpp): on, and the ROM not patched
    std::atomic<int> stick_x{0}, stick_y{0};  // where it is, -1000..1000 (y down)
    std::atomic<int> pointer_stick_x{0}, pointer_stick_y{0};  // the stick for the pointer (always, -1000..1000)
    // Vehicle controls (vehicle_input.hpp): the pads' other axes and the mouse's motion, read for the vehicle modules.
    std::atomic<int> right_x{0}, right_y{0};      // right stick, -1000..1000 (y down): the farthest pushed of every pad
    std::atomic<int> trigger_l{0}, trigger_r{0};  // 0..1000, the farthest pulled
    std::atomic<int> mouse_dx{0}, mouse_dy{0};    // relative mouse motion not yet taken by the game thread, 1/256 px
    ntr::VehicleTouchLink vtouch;                 // the vehicle's touch zones: the main loop's fingers (touch_zones.hpp)
    std::atomic<bool> mouse_right{false};         // the right mouse button held (the mouse turns the ship's view then)
    std::atomic<int> boat{1};                     // the Ship controls settings (Settings::boat)
    std::atomic<uint32_t> boat_buttons{0};        // the ship's actions held (VehicleButton bits; the main loop, by boat_map)
    // Button actions' pointer is up (ph_actions.hpp): with the top screen alone shown, the touch screen is shown
    // instead meanwhile (the pointer is there), and the top one again after - one screen, a controller, the whole game.
    std::atomic<bool> pointer_shown{false};
    // The item-aware aiming (item_aim.hpp) is on: the mouse aims and its buttons are the item's (not the stylus; a
    // finger still is). Where it is over the touch screen (DS pixels x16, widescreen margins included) and its buttons.
    std::atomic<bool> aim_active{false};
    std::atomic<int> aim_mouse_x{0}, aim_mouse_y{0};
    std::atomic<bool> aim_mouse_valid{false}, aim_mouse_l{false}, aim_mouse_r{false};
    std::atomic<bool> pad_connected{false};
    std::atomic<int> pointer_speed{1};  // the Pointer speed setting (pointer.hpp)
    std::atomic<bool> choice_select{true};  // the Choices with D-pad setting (choice_select.hpp)
    std::atomic<int> pad_mode{0};  // the Controls setting: 0 Auto, 1 Controller (always the pointer), 2 Touch (never)  // a controller is connected (the pointer is drawn only then, or once used)
    std::atomic<int> aim_mode{0};  // the Item aiming setting: 0 Item-aware, 1 Classic pointer
    std::atomic<int> aim_speed{2};  // the Aim speed setting: 0..4 (item_aim.hpp, aim_speed_px)
    std::atomic<int> item_hold{0};  // the Item hold setting: 0 Hold, 1 Toggle (item_aim.hpp, ItemHold)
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
    // Dev states (developer: dev_states.hpp): the folder, a quick save (1) or the newest one back (2) asked for by the
    // menu or a test script, and how many are kept (for the menu).
    fs::path dev_state_dir;
    std::atomic<int> dev_state_req{0};
    std::atomic<int> dev_states{0};
    // A test state to load (developer: the menu's Jump to, or --load-state), by the main thread; empty: none.
    std::mutex test_state_mutex;
    fs::path test_state_load;
    // The menu's developer rows (the test states, debug, warp: dev_menu.hpp) as the main thread last built them: the
    // game thread draws the menu from its own state, which has none of them.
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
    // The dev sandbox (save_sink.hpp): the game on a save that is not the player's. Asked for by the developer menu or
    // a test script (sandbox_req: 1 on, 2 off). The game then stops (restart 1), the game thread says it has (2), the
    // main thread writes the stopped game's last save, changes where saves go and gives the save to start on
    // (restart_save, under save_mutex; 3), and the game thread starts the game again (0).
    std::atomic<int> sandbox_req{0};
    std::atomic<bool> sandboxed{false};
    std::atomic<int> restart{0};
    std::vector<uint8_t> restart_save;
    bool can_restart = false;  // the game thread kept the ROM (set before it starts)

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

    // The game was started again (the dev sandbox turned on or off): nothing of the game before is under way.
    void restarted() {
        save_slot_ = load_slot_ = 0;
        resume_pending_ = false;
        have_last_ = false;
        ph::hd_text_reset();
        menu_sel_.reset(), menu_yield_.reset();
        s_.achievements.on_state_loaded();
    }

    bool on_frame(const ntr::Frame& frame) override {
        const uint64_t f = ++frames_;
        if (rt_ && !s_.sandboxed.load()) s_.achievements.tick(*rt_, SDL_GetTicks());  // (not on the dev save)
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
        const bool blow_tap = live && s_.blow_pressed.exchange(false);
        bool blow_sample = (live && s_.blow_sample.load()) || blow_tap;
        bool shout = live && s_.shout.load();
        bool quit = false;
        for (const ScriptStep& st : script_) {
            if (st.frame == f) {
                if (st.quit) quit = true;
                if (st.sandbox) s_.sandbox_req = st.sandbox;
                if (st.dev_state) s_.dev_state_req = st.dev_state;
                if (!st.shot.empty()) shot(st.shot);
                if (st.save_slot) s_.state_save = st.save_slot;
                if (st.load_slot) s_.state_load = st.load_slot;
            }
            if (f >= st.frame && f < st.frame + st.frames) {
                held |= st.buttons;
                if (f == st.frame) pressed |= st.buttons;
                if (st.tx >= 0) touching = true, tx = st.tx, ty = st.ty;
                if (st.blow) blow = true, blow_sample = true;
                if (st.shout) shout = true;
            }
        }
        // A touch sequence in progress (touch_seq.hpp: the vehicle controls' taps and drags) comes first: nothing else
        // touches the screen until it ends, so a finger or the pointer cannot break a drag half way.
        const bool seq_busy = seq_.busy();
        const ntr::TouchPoint seq_touch = seq_.resolve({});
        if (seq_busy) touching = seq_touch.on, tx = seq_touch.x, ty = seq_touch.y;
        // The vehicle controls' input (vehicle_input.hpp), taken every frame: nothing uses it on foot, but the mouse's
        // motion would pile up.
        vraw_ = {};
        {
            const float mdx = float(s_.mouse_dx.exchange(0)) / 256.0f, mdy = float(s_.mouse_dy.exchange(0)) / 256.0f;
            if (live) {
                vraw_.lx = float(s_.pointer_stick_x.load()) / 1000.0f;
                vraw_.ly = float(s_.pointer_stick_y.load()) / 1000.0f;
                vraw_.rx = float(s_.right_x.load()) / 1000.0f, vraw_.ry = float(s_.right_y.load()) / 1000.0f;
                vraw_.lt = float(s_.trigger_l.load()) / 1000.0f, vraw_.rt = float(s_.trigger_r.load()) / 1000.0f;
                vraw_.mouse_dx = mdx, vraw_.mouse_dy = mdy;
                vraw_.mouse_right = s_.mouse_right.load();
            }
        }
        // The ship (ph_boat.hpp): at sea with its lever on the touch screen, its own buttons and keys (boat_map) go,
        // stop, jump, fire and open the chart, whatever the ROM and without Button actions (the main loop sends them as
        // boat_buttons and keeps them from the DS meanwhile). The sea without the lever (the chart, a scene, the Ghost
        // Ship's wheel) is Map: the touch screen is the stylus's, the pointer's on a controller. The mode is published
        // for the main loop (its keys, the touch zones) and drawn from on the next frame.
        // (dev_tools()->frame below reads the course; last frame's is used here)
        const ph::boat::Readback boat_rb =
            ph::boat::read(ph::boat::release_addresses(), [this](uint32_t a) { return rt_->peek32(a); });
        ntr::VehicleMode boat_mode = (s_.boat.load() & 1) ? ph::boat::mode(ph::warp::current_course(), boat_rb)
                                                          : ntr::VehicleMode::None;
        // (a conversation's answers up: the buttons are the choice selector's, the game's)
        if (boat_mode == ntr::VehicleMode::Boat && boat_answers_) boat_mode = ntr::VehicleMode::Map;
        ntr::pad::vehicle_mode.store(int(boat_mode));
        const bool boat_on = boat_mode == ntr::VehicleMode::Boat;
        ntr::set_hud_edge_controls(boat_on);  // (widescreen: the lever goes to the edge with the HUD)
        // Button actions (ph_actions.hpp): the game's own code reads the player's buttons where it reads the stylus
        // (ph_pad_hooks.cpp); the game itself no longer sees them as buttons, but for Select's screens.
        const bool pad_play = s_.pad_play.load();
        // The controller's pointer (pointer.hpp): a stylus, on any ROM and with or without Button actions. Up by
        // itself where Link cannot move (the game's screens, a conversation), not in a cutscene (nothing to touch);
        // the right stick brings it up anywhere, a cutscene too.
        const uint32_t pc = rt_->peek32(0x027E0FB8);  // gPlayerControl; +0x7C: Link moves this frame
        const bool link_free = pc >= 0x02000000 && pc < 0x02400000 && (rt_->peek32(pc + 0x7C) & 0xFF) != 0;
        // (the Item hold setting's Toggle: a press of L or R keeps it held for the game until pressed again - not in
        // the temple's hall, where they choose the floor)
        hold_.step(live && pad_play && s_.item_hold.load() == 1, link_free && ph::temple::picker_text().empty(),
                   ntr::KeyL | ntr::KeyR, held, pressed);
        const bool cutscene = in_cutscene();
        if (cutscene != last_cutscene_ && ph::padhooks::debug())
            std::fprintf(stderr, "pad: cutscene %s (frame %llu)\n", cutscene ? "on" : "off", (unsigned long long)f);
        last_cutscene_ = cutscene;
        // (L or R held: an item held ready - its pointer starts on Link)
        // (never at sea: L or R there would pin the pointer, the cannon's sight, on the ship)
        const bool item = pad_play && link_free && !boat_on && (held & (ntr::KeyL | ntr::KeyR));
        // (the Controls setting: Touch never uses the pointer; Controller always shows it)
        const int mode = s_.pad_mode.load();
        // (Auto: only while a controller is connected - with none, the on-screen buttons and touch alone, as in Touch;
        // the pointer, hidden, would otherwise still take the on-screen A and D-pad)
        const bool pointer_on = mode == 1 || (mode == 0 && s_.pad_connected.load());
        // Item-aware aiming (item_aim.hpp, ph_aim.hpp): the item held ready used its own way, by the gamepad or the
        // mouse, instead of the pointer - unless the setting is Classic, the Controls are Touch, or the item has no
        // way of its own (then the pointer, as before).
        const ntr::AimCtx actx = ph::aim::context([this](uint32_t a) { return rt_->peek32(a); }, held, pad_play && link_free);
        const bool aiming = item && mode != 2 && s_.aim_mode.load() == 0 && ntr::ItemAim::supports(actx.profile);
        if (ph::padhooks::debug()) {
            const std::string line = ph::aim::debug_text() + " profile " + ntr::aim_profile_name(actx.profile) +
                                     (aiming ? " (aimed)" : "");
            if (line != aim_debug_) std::fprintf(stderr, "aim: %s (frame %llu)\n", line.c_str(), (unsigned long long)f);
            aim_debug_ = line;
        }
        ntr::AimOut aim;
        if (aiming) {
            ntr::AimRaw ar;
            ar.lx = vraw_.lx, ar.ly = vraw_.ly, ar.rx = vraw_.rx, ar.ry = vraw_.ry, ar.lt = vraw_.lt, ar.rt = vraw_.rt;
            ar.a_held = held & ntr::KeyA, ar.b_pressed = pressed & ntr::KeyB;
            if (live) {
                ar.mouse_valid = s_.aim_mouse_valid.load();
                ar.mouse_x = float(s_.aim_mouse_x.load()) / 16.0f, ar.mouse_y = float(s_.aim_mouse_y.load()) / 16.0f;
                ar.mouse_left = s_.aim_mouse_l.load(), ar.mouse_right = s_.aim_mouse_r.load();
            }
            aim = aim_.step(actx, ar, aim_tuning());
        } else if (aim_.profile() != ntr::AimProfile::None) {
            aim_.reset();
        }
        aim_hud_ = aim.hud, aim_active_ = aiming;
        s_.aim_active = aiming;
        if (item && !pointer_.shown())
            if (int lx = 0, ly = 0; ph::padhooks::link_on_screen(lx, ly)) pointer_.place(float(lx), float(ly));
        const int wide_extra = s_.wide_extra.load();
        const int wide_layer = s_.wide_layer.load();
        const int bot_extra = wide_layer != 0 ? wide_extra : 0;
        // A conversation: a message box open (gMessageManager +0x04). The pointer stays away then, as in a cutscene;
        // the choice selector has its messages and choices.
        const bool message = (rt_->peek32(0x027E0C68 + 0x04) & 0xFF) != 0;
        const bool dialogue = message;
        if (dialogue != last_dialogue_ && ph::padhooks::debug())
            std::fprintf(stderr, "pad: dialogue %s (frame %llu)\n", dialogue ? "on" : "off", (unsigned long long)f);
        last_dialogue_ = dialogue;
        // The selector for a conversation's choices (choice_select.hpp): with a controller, Up / Down (the D-pad or
        // the stick) highlight an answer and A chooses it - the game sees a tap on it. While a message box is open,
        // the answers on the touch screen. Its keys are neither the pointer's nor the game's meanwhile; the pointer
        // stays for the rest (B, the right stick). In a cutscene, where the pointer stays away, A also turns a
        // message's page (a tap on it: the same on every ROM). A finger or the mouse on the touch screen still comes
        // first.
        const float stick_x = live ? float(s_.pointer_stick_x.load()) / 1000.0f : 0.0f;
        const float stick_y = live ? float(s_.pointer_stick_y.load()) / 1000.0f : 0.0f;
        {
            std::vector<ntr::ChoiceBox> answers;
            std::vector<ntr::ShopWare> wares;
            ntr::ChoiceBox page;
            bool turn_page = false;
            if (pointer_on && s_.choice_select.load() && message) {
                // (the answers: their own boxes, or lines of one box beside the question's - Yes / No)
                std::vector<ph::TextBox> top, bottom, bottom_lines;
                ph::text_boxes(0, top);
                ph::text_boxes(1, bottom);
                ph::text_lines(1, bottom_lines);
                std::vector<ntr::ChoiceBox> boxes, lines;
                for (const ph::TextBox& b : bottom) boxes.push_back({b.x0, b.y0, b.x1, b.y1});
                for (const ph::TextBox& b : bottom_lines) lines.push_back({b.x0, b.y0, b.x1, b.y1});
                answers = ntr::find_answers(boxes, lines, int(top.size()), true);
                // (A turns the page only with no pointer up: the pointer brought up by the right stick taps where
                // it is - a shop's wares, a map - and its A is its own)
                if ((cutscene || dialogue) && !pointer_.shown()) page = ntr::message_box(boxes), turn_page = true;
                if (ph::padhooks::debug()) log_choices(boxes, lines, answers, f);
            } else {
                last_choice_boxes_ = last_choice_lines_ = last_choice_answers_ = 0;
            }
            boat_answers_ = !answers.empty();
            // (a shop's wares to choose from, no answers up: A picks one up, it does not also turn a page)
            if (pointer_on && s_.choice_select.load() && answers.empty()) wares = shop_wares(f);
            if (!wares.empty()) turn_page = false;
            choice_ = choice_sel_.step(answers, held, pressed, stick_x, stick_y, turn_page ? &page : nullptr);
            held &= ~choice_.keys, pressed &= ~choice_.keys;
            // The shop's selector (shop_select.hpp): in a shop, the D-pad or the stick moves a highlight between the
            // wares and A picks the highlighted one up (a tap on it); the shop's question after it is the choice
            // selector's again.
            shop_ = shop_sel_.step(choice_.active ? std::vector<ntr::ShopWare>{} : wares, held, pressed, stick_x, stick_y);
            held &= ~shop_.keys, pressed &= ~shop_.keys;
            if (shop_.active != last_shop_ && ph::padhooks::debug())
                std::fprintf(stderr, "pad: shop selector %s (%d wares, frame %llu)\n", shop_.active ? "on" : "off",
                             shop_sel_.count(), (unsigned long long)f);
            last_shop_ = shop_.active;
            if (choice_.active || shop_.active) vraw_.lx = vraw_.ly = 0.0f;
        }
        // The selector for the touch screen's menu bars (menu_select.hpp, ph_menus.hpp): with a controller and Choices
        // with D-pad on, while the Menu bar (land or boat) or the Items bar is open - known by its sprites, as measured
        // - the D-pad moves a highlight between its buttons, A taps the button, B taps the bar's close arrow. Link
        // still walks with the stick (he does with a bar open); the D-pad, A and B are the selector's meanwhile, and
        // Select + D-pad still opens the game's screens. The right stick brings the pointer instead; the selector takes
        // the bar back when the pointer is put away (B, or a while unused), when the D-pad is pressed (not Select +
        // D-pad), or when a bar opens - the pointer's own tap on Menu or Items: the highlight comes up at once, or once
        // the right stick is let go (MenuYield). Off in a cutscene or a conversation, in a shop, with an item held
        // ready or a block held, and during a touch sequence; nothing but a measured bar turns it on.
        bool menu_put_away = false;  // (the pointer goes this frame: the selector has the bar)
        {
            const bool look = pointer_on && s_.choice_select.load();
            ph::set_touch_objs(look);
            // (a shop's wares are the shop selector's; a block held: the D-pad pushes and pulls it)
            const bool can = look && link_free && !cutscene && !message && !item && !aiming && !seq_busy &&
                             !shop_.active && !ph::padhooks::holding_block();
            ntr::MenuMatch match;
            uint32_t seq = 0;
            const bool debug = ph::padhooks::debug();
            if (can || (look && debug)) {  // (the debug log: the sprites of every screen, to measure new bars)
                std::vector<ntr::ObjRect> objs;
                ph::touch_objs(1, objs, seq);
                if (can) ntr::find_panel(objs, ph::menus::all(), match);
                if (debug) log_menu(objs, seq, match, f);
            }
            ntr::MenuYield::In yi;
            if (live && !boat_on)  // (at sea the right stick is the view's, and the pointer the cannon's sight)
                yi.right_x = float(s_.right_x.load()) / 1000.0f, yi.right_y = float(s_.right_y.load()) / 1000.0f;
            yi.pointer_up = pointer_.shown() && pointer_.summoned(), yi.looking = can, yi.bar = match.panel != nullptr;
            yi.select = (held & ntr::KeySelect) != 0;
            yi.held = held, yi.pressed = pressed;
            const ntr::MenuYield::Out yo = menu_yield_.step(yi);
            held &= ~yo.keys, pressed &= ~yo.keys;
            menu_put_away = yo.put_away;
            if (yo.put_away && debug)
                std::fprintf(stderr, "pad: menu takes the bar from the pointer (%s) (frame %llu)\n",
                             yo.opened ? "a bar opened" : "D-pad", (unsigned long long)f);
            ntr::MenuSelect::In mi;
            mi.wanted = can && !yo.yield;
            if (mi.wanted && match.panel) mi.match = &match;
            mi.seq = seq;
            if (mi.wanted != last_menu_wanted_ && debug)
                std::fprintf(stderr, "pad: menu look %s (look %d free %d cutscene %d message %d item %d aim %d seq %d "
                             "yield %d) (frame %llu)\n", mi.wanted ? "on" : "off", int(look), int(link_free),
                             int(cutscene), int(message), int(item), int(aiming), int(seq_busy), int(yo.yield),
                             (unsigned long long)f);
            last_menu_wanted_ = mi.wanted;
            mi.held = held, mi.pressed = pressed;
            mi.select = (held & ntr::KeySelect) != 0;
            mi.touching = touching;
            menu_ = menu_sel_.step(mi);
            held &= ~menu_.keys, pressed &= ~menu_.keys;
            // (the debug log: the highlighted button and each tap, so a scripted run can check them)
            const int focus = menu_sel_.panel() ? menu_sel_.focus() : -1;
            const bool tap = menu_.touch && !last_menu_touch_;
            if (debug && (focus != last_menu_focus_ || tap)) {
                const std::string at = tap ? " tap " + std::to_string(menu_.x) + "," + std::to_string(menu_.y) : "";
                std::fprintf(stderr, "pad: menu focus %d%s (frame %llu)\n", focus, at.c_str(), (unsigned long long)f);
            }
            last_menu_focus_ = focus, last_menu_touch_ = menu_.touch;
        }
        ntr::Pointer::Input pin;
        // Scenes are the choice selector's (Choices with D-pad on): no pointer in a cutscene or a conversation, nor in
        // the moments around them where Link still cannot move (between two pages, a conversation's last words, the
        // frames before he is free again). It comes up by itself only once Link has been held a moment with no
        // scene (a game screen: the menu, the map, the Collection), or at once with an item out, or the right stick.
        const bool scene = cutscene || (dialogue && s_.choice_select.load());
        // (a block held with the buttons: Link cannot walk, but the D-pad and the stick push and pull it - no pointer)
        const bool at_block = ph::padhooks::holding_block();
        scene_quiet_ = scene || link_free || at_block ? 0 : std::min(scene_quiet_ + 1, kSceneSettle);
        // After a scene it waits for the player: hidden until the D-pad or the stick is pushed (a scene the checks
        // above do not know - the train pulling out of a station - is played on with no pointer in the way).
        if (scene && s_.choice_select.load()) scene_wait_ = true;
        else if ((pressed & ntr::Pointer::kDpad) || std::hypot(stick_x, stick_y) > 0.5f || link_free || item)
            scene_wait_ = false;
        const bool settled = !s_.choice_select.load() || (scene_quiet_ >= kSceneSettle && !scene_wait_);
        // (at sea it is the cannon's sight: up whenever a controller is in use, the left stick - free there, the ship
        // keeps to its route - moves it and A fires where it points; the right stick is the view's)
        pin.needed = pointer_on && !scene && ((!link_free && !at_block && settled) || (item && !aiming) || boat_on);
        pin.can_summon = pointer_on && live && !aiming && !boat_on;  // (aiming: the right stick is the item's)
        if (menu_put_away) pin.can_summon = false;  // (the menu selector took the bar: the pointer goes)
        pin.held = held, pin.pressed = pressed, pin.item = item, pin.wide_extra = bot_extra;
        // (at sea A is the ship's: a short tap where the sight points - below - not the pointer's touch held with A,
        // which the game takes for the view's drag)
        // (A going down: the phone's controller gives A as held only, no press of its own)
        const bool a_down = (held & ntr::KeyA) != 0;
        const bool sea_fire = boat_on && ((pressed & ntr::KeyA) || (a_down && !sea_a_held_));
        sea_a_held_ = a_down;
        if (boat_on) pin.held &= ~ntr::KeyA, pin.pressed &= ~ntr::KeyA;
        if (live) {
            if (!choice_.active && !shop_.active) pin.stick_x = stick_x, pin.stick_y = stick_y;
            if (!boat_on) pin.right_x = float(s_.right_x.load()) / 1000.0f, pin.right_y = float(s_.right_y.load()) / 1000.0f;
        }
        pointer_.set_speed(s_.pointer_speed.load());
        const bool was_pointing = pointer_.shown();
        const ph::actions::Pointer::Touch pt = pointer_.step(pin);
        const bool pointing = pointer_.shown();
        // (B put the pointer away: that B is not also the sword's)
        if (was_pointing && !pointing && (pressed & ntr::KeyB)) held &= ~ntr::KeyB, pressed &= ~ntr::KeyB;
        if (pointing != was_pointing && ph::padhooks::debug())
            std::fprintf(stderr, "pad: pointer %s%s (frame %llu)\n", pointing ? "on" : "off",
                         pointer_.summoned() ? " (right stick)" : "", (unsigned long long)f);
        ph::padhooks::set_active(pad_play && !pointing);
        // (aiming: Link walks while the pen is up, stands while it is down; A and B are the item's, not his)
        const bool walk = !choice_.active && !shop_.active && !aim.suppress_move;
        ph::padhooks::set_stick(walk ? stick_x : 0.0f, walk ? stick_y : 0.0f);
        constexpr uint32_t kItemKeys = ntr::KeyA | ntr::KeyB;
        ph::padhooks::set_buttons(aiming ? held & ~kItemKeys : held, aiming ? pressed & ~kItemKeys : pressed);
        if (pad_play) play_.step(held, pressed);
        else play_.reset();
        // (the pointer up: the game does not also see its buttons - Button actions' Layout already takes them away)
        if (pointing && !pad_play) held &= ~ntr::Pointer::kKeys, pressed &= ~ntr::Pointer::kKeys;
        s_.pointer_shown = pointer_.visible(pointer_on) || aiming;
        if (choice_.touch && !touching) touching = true, tx = choice_.x, ty = choice_.y;  // (DS pixels already)
        if (shop_.touch && !touching) touching = true, tx = shop_.x, ty = shop_.y;        // (the game's own pixels)
        if (menu_.touch && !touching) touching = true, tx = menu_.x, ty = menu_.y;        // (DS pixels already)
        if (aim.touch.on && !touching) touching = true, tx = aim.touch.x, ty = aim.touch.y;  // (DS pixels)
        if (aim.blow) blow_sample = true;
        if (pt.on && !touching) {
            int px = pt.x;
            if (!pt.is_ds && wide_layer == 1 && wide_extra > 0) {
                std::lock_guard<std::mutex> lock(s_.hud_mutex);
                px = ntr::unmove_hud_x(pt.x, pt.y, s_.hud.data(), s_.hud_count);
            }
            touching = true, tx = px, ty = pt.y;
        }
        if (int x = 0, y = 0; ph::padhooks::tap(x, y) && !touching) touching = true, tx = x, ty = y;  // (A: a tap)
        if (boat_on) {
            vraw_.buttons |= live ? s_.boat_buttons.load() : 0u;
            if (!vraw_.mouse_right) vraw_.mouse_dx = vraw_.mouse_dy = 0;  // (the mouse turns the view only with its right button)
            if (live) s_.vtouch.take(vraw_);  // (the touch zones: Go, Stop, Jump, the view's taps and drags)
            if (sea_fire && !pointing && ph::padhooks::debug())
                std::fprintf(stderr, "pad: A at sea, the sight not up (frame %llu)\n", (unsigned long long)f);
            // (the ship's Fire button - the left face button, F - with the sight up fires at the sight too)
            const bool fire_btn = (vraw_.buttons & ntr::kVbFire) && !vraw_.aim_valid;
            if ((sea_fire || fire_btn) && pointing) {  // (the cannon fires at the sight, or the game's button there acts)
                const int sx = int(std::lround(pointer_.x()));
                const int sy = int(std::lround(pointer_.y()));
                int px = sx, py = sy;
                if (wide_layer == 1 && wide_extra > 0) {
                    std::lock_guard<std::mutex> lock(s_.hud_mutex);
                    px = ntr::unmove_hud_x(sx, py, s_.hud.data(), s_.hud_count);
                }
                // (on a HUD cluster moved out for widescreen: its button, where the game has it; else the sea - the
                // tap on the line from Link to the sight, kept off the screen's edges, ph_boat.hpp)
                if (px == sx) {
                    int lx = 128, ly = 125;  // (Link on the deck, as the aim log shows it at sea, until known)
                    ph::padhooks::link_on_screen(lx, ly);
                    ph::boat::sight_tap(float(lx), float(ly), float(sx), float(sy), px, py);
                }
                vraw_.buttons |= ntr::kVbFire;
                vraw_.aim_valid = true, vraw_.aim_x = float(std::clamp(px, 0, kW - 1)), vraw_.aim_y = float(py);
                if (ph::padhooks::debug())
                    if (!(fire_btn && !sea_fire && (last_vb_ & ntr::kVbFire)))
                        std::fprintf(stderr, "pad: ship fires at the sight %d,%d -> tap %d,%d (%s, frame %llu)\n", sx,
                                     sy, px, py, sea_fire ? "A" : "Fire", (unsigned long long)f);
            }
            last_vb_ = vraw_.buttons;
            const ntr::VehicleIntent in = vehicle_.blend(vraw_, 1.0f / 60.0f);
            ntr::TouchPoint look;
            boat_.step(in, boat_rb, seq_, look);
            if (look.on && !touching) touching = true, tx = look.x, ty = look.y;
            if ((boat_rb.going != boat_going_ || !on_boat_) && ph::padhooks::debug())
                std::fprintf(stderr, "pad: ship %s, lever %s (frame %llu)\n", boat_rb.valid ? "read back" : "not read",
                             !boat_rb.lever ? "not shown" : boat_rb.going ? "go" : "stop", (unsigned long long)f);
            boat_going_ = boat_rb.going;
            on_boat_ = true;
        } else if (on_boat_) {  // (off the ship, or its controls turned off: the next trip starts afresh)
            boat_.reset();
            vehicle_.reset();
            seq_.cancel();
            on_boat_ = boat_going_ = false;
        }
        if (live && s_.stick_on.load() && !pad_play && !pointing) {  // (a finger on the touch screen comes first; with Button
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
        if (const int want = s_.dev_state_req.exchange(0)) {
            if (want == 1) start_save(kDevSlot);
            else start_load_dev();
        }
        {
            fs::path test;
            {
                std::lock_guard<std::mutex> lock(s_.test_state_mutex);
                if (!load_slot_) test.swap(s_.test_state_load);
            }
            if (!test.empty()) start_load_test(test);
        }
        const bool any_blow = blow || blow_sample;
        if (any_blow != last_blow_ && ph::padhooks::debug())
            std::fprintf(stderr, "pad: blow %s\n", any_blow ? "on" : "off");
        last_blow_ = any_blow;
        if (shout != last_shout_ && ph::padhooks::debug()) std::fprintf(stderr, "pad: shout %s\n", shout ? "on" : "off");
        last_shout_ = shout;
        ntr::set_mic_blow(blow);
        ntr::set_mic_sample(blow_sample);
        ntr::set_mic_shout(shout);  // (a shout comes first: the engine plays nothing else with it)
        // (developer: where Link is, for the debug overlay and the warp; dev_menu.hpp)
        ntr::game::dev_tools()->frame([this](uint32_t a) { return rt_->peek32(a); });
        if (const uint32_t picker = ph::temple::frame([this](uint32_t a) { return rt_->peek32(a); }, live ? held | pressed : 0u))
            held &= ~picker, pressed &= ~picker;  // (the temple hall's floor picker takes L and R)
        rt_->set_buttons(held, pressed);
        if (seq_busy) touching = seq_touch.on, tx = seq_touch.x, ty = seq_touch.y;  // (whatever came after)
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
        if (s_.restart.load() == 1) return false;  // (the dev sandbox: the game stops, to start again on another save)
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
        if (frames_ > kResumeStaleFrames && !resume_cleared_ && !s_.sandboxed.load()) {  // (the player's saves only)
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
        if (slot == kDevSlot) return save_dev_state(state);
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
        if (ok) ph::hd_text_reset(), menu_sel_.reset(), menu_yield_.reset();
        if (ok) s_.achievements.on_state_loaded();
        std::string why = error;
#ifdef PH_PC_SETUP
        if (!ok && why.rfind("made with another ROM", 0) == 0)
            why += ". Migrate in the launcher (Settings, Game files) brings its progress over";
#endif
        if (slot == kResumeSlot) return s_.say(ok ? "Continued from where you left off" : "Could not continue: " + why);
        if (slot == kDebugSlot) return s_.say(ok ? "Debug state loaded" : "Debug state not loaded: " + why);
        if (slot == kTestSlot && test_is_dev_)
            return s_.say(ok ? "Dev state " + test_name_ + " loaded" : "Dev state " + test_name_ + " not loaded: " + why);
        if (slot == kTestSlot) return s_.say(ok ? "Test state " + test_name_ : "Test state " + test_name_ + " not loaded: " + why);
        s_.say(ok ? "Loaded slot " + std::to_string(slot) : "Slot " + std::to_string(slot) + " not loaded: " + why);
    }

private:
    // A save state of the frame being shown: its picture now, the state itself when the game gives a moment.
    // The vehicle's touch controls (touch_zones.hpp), as the main loop laid them out for the fingers.
    void draw_vehicle_zones() {
        ntr::VehicleDraw d;
        if (!s_.vtouch.drawn(d)) return;
        ntr::draw_vehicle_layout(
            d, -1, [this](const ntr::Rect& r, uint32_t argb) { gl_->fill(r, argb); },
            [this](float x, float y, float size, const std::string& s, uint32_t argb) { gl_->text(x, y, size, s, argb); });
    }

    void start_save(int slot) {
        if (s_.sandboxed.load() && slot != kDebugSlot && slot != kDevSlot) {  // (a dev state is marked as the sandbox's)
            // The dev sandbox: no resume state and no slot of the player's gets the sandbox's save memory.
            if (slot == kResumeSlot) return (void)(s_.resume_done = true);
            return s_.say("Dev sandbox: the slots are off (the debug state works)");
        }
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
        rt_->set_state_flags(s_.sandboxed.load() ? ntr::kStateSandbox : 0u);
        rt_->request_save_state();
    }

    // A state taken in the dev sandbox holds the sandbox's save memory, and one taken outside it the player's. Each
    // loads only where it was taken, so the game's next save never puts one's progress in the other's file.
    bool state_fits(const std::vector<uint8_t>& data) {
        const int flags = ntr::state_flags(data.data(), data.size());
        if (flags < 0) return true;  // (not a save state: the runtime says so)
        const bool boxed = (uint32_t(flags) & ntr::kStateSandbox) != 0;
        if (boxed == s_.sandboxed.load()) return true;
        s_.say(boxed ? "That state is from the dev sandbox: turn the sandbox on first"
                     : "That state is from your own save: leave the dev sandbox first", 4000);
        return false;
    }

    void start_load(int slot) {
        if (s_.sandboxed.load() && slot != kDebugSlot) return s_.say("Dev sandbox: the slots are off (the debug state works)");
        if (load_slot_) return;
        std::vector<uint8_t> data = read_file(slot_file(s_.state_dir, slot, "state"));
        if (data.empty())
            return s_.say(slot == kResumeSlot ? std::string("Nothing to continue from")
                                              : "Slot " + std::to_string(slot) + " is empty");
        if (!state_fits(data)) return;
        load_slot_ = slot;
        std::fprintf(stderr, "state: loading slot %d (%zu KB)\n", slot, data.size() / 1024);
        rt_->request_load_state(std::move(data));
    }

    // A dev state (dev_states.hpp): the state just taken, with its picture and what it is, in dev_states/.
    void save_dev_state(const std::vector<uint8_t>& state) {
        ntr::dev::DevStateInfo info;
        info.game = NTR_GAME_SHORT;
        info.sandbox = s_.sandboxed.load();
        const ntr::dev::Where at = ntr::game::dev_tools()->where();
        info.scene = at.scene, info.room = at.room;
        const fs::path file = ntr::dev::new_dev_state(s_.dev_state_dir, std::time(nullptr), info);
        if (file.empty() || !write_file_atomic(file, state)) return s_.say("Could not write the dev state");
        if (!thumb_.empty()) ntr::write_png(fs::path(file).replace_extension(".png").string(), thumb_.data(), kW, kH * 2);
        ntr::dev::write_dev_state_info(file, info);
        ntr::dev::prune_quick_states(s_.dev_state_dir);
        s_.dev_states = int(ntr::dev::list_dev_states(s_.dev_state_dir).size());
        std::fprintf(stderr, "state: dev state %s written (%zu KB)\n", info.id.c_str(), state.size() / 1024);
        s_.say("Dev state saved: " + info.id);
    }

    // The newest dev state taken on the save the game is on now (the sandbox's, or the player's).
    void start_load_dev() {
        if (load_slot_) return;
        const bool boxed = s_.sandboxed.load();
        for (const ntr::dev::DevState& d : ntr::dev::list_dev_states(s_.dev_state_dir))
            if (d.info.sandbox == boxed) return start_load_test(d.file);
        s_.say(boxed ? "No dev state taken in the dev sandbox yet" : "No dev state taken on your own save yet", 4000);
    }

    // A developer test state (teststates/, or --load-state): any file, not a slot.
    void start_load_test(const fs::path& file) {
        std::vector<uint8_t> data = read_file(file);
        // (a dev state from the menu's list or a quick load comes this way too: said as a dev state, not a test state)
        const bool dev_file = file.parent_path() == s_.dev_state_dir;
        if (data.empty())
            return s_.say(std::string(dev_file ? "Dev" : "Test") + " state not loaded: cannot read " + file.filename().string());
        if (!state_fits(data)) return;
        load_slot_ = kTestSlot;
        test_name_ = file.stem().string();
        test_is_dev_ = dev_file;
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
        std::vector<std::string> dev_lines;  // (the game's dev overlay lines: course and map, a warp armed)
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
            prep.dev_lines.clear();
            ntr::game::dev_tools()->overlay_lines(prep.dev_lines);  // (snapshotted here, on the game thread)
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
                                                           ntr::second::layer(), false, extra,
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
            v = ntr::compute_views(float(w), float(h), shown, false, extra, dual_3d_ ? 2 : frame.wide_layer);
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
            draw_vehicle_zones();
            ntr::ChoiceBox b;
            const bool lit = (choice_.active && choice_sel_.highlighted(b)) || (menu_.active && menu_sel_.highlighted(b));
            if (lit) {  // the choice selector's highlight, or the menu selector's
                ntr::HighlightRect rects[ntr::kHighlightRects];
                const int n = ntr::choice_highlight(b, v.bottom, bot_extra, rects, wide_bot ? frame_hud.data() : nullptr,
                                                    wide_bot ? frame_hud_count : 0);
                for (int i = 0; i < n; i++) gl_->fill(rects[i].r, rects[i].argb);
            } else if (ntr::ChoiceBox w; shop_.active && shop_sel_.highlighted(w)) {  // the shop selector's highlight
                ntr::HighlightRect rects[ntr::kHighlightRects];
                const bool flat = shop_sel_.highlighted_flat();  // (a 2D button: goes with the wide HUD's moves)
                const int n = ntr::choice_highlight(w, v.bottom, bot_extra, rects,
                                                    flat && wide_bot ? frame_hud.data() : nullptr,
                                                    flat && wide_bot ? frame_hud_count : 0);
                for (int i = 0; i < n; i++) gl_->fill(rects[i].r, rects[i].argb);
            } else if (aim_active_) {  // the item-aware aiming's marks, else Button actions' pointer (aim_hud.hpp)
                ntr::draw_aim_hud(*gl_, v.bottom, bot_extra, aim_hud_);
            } else if (s_.pointer_shown.load()) {
                ntr::draw_reticle(*gl_, v.bottom, bot_extra, pointer_.x(), pointer_.y());
            }
        }
        // The minimap: the screen not shown, small, where the phone's pad put it (ntr::pad::map_*), like a game's
        // corner map. The same picture as that screen would show, kept to its own shape inside the rectangle.
        // (Hidden while the game shows no HUD for half a second: cutscenes. DsPad hides its frame too.)
        // (Two-screen 3D: both screens are shown, joined.)
        // (PC: the edit mode keeps it shown, map_hot 2: it cannot vanish while it is moved. The phone never sets it.)
        const bool map_editing = ntr::pad::map_hot.load() == 2;
        const bool hud_gone = frame.hud_absent >= 30 && !map_editing;
        ntr::pad::map_hidden.store(hud_gone || dual_3d_ || two_displays);  // (two displays: each shows its screen)
        if (v.top_shown != v.bottom_shown && !two_displays && ntr::pad::map_w.load() > 0 && ntr::pad::map_h.load() > 0 && !hud_gone && !dual_3d_) {
            const int layer = v.top_shown ? 1 : 0;
            const int layer_extra = layer_wide(layer) ? extra : 0;
            const float aspect = (256.0f + 2.0f * float(layer_extra)) / 192.0f;
            const float bx = float(ntr::pad::map_x.load()), by = float(ntr::pad::map_y.load());
            const float bw = float(ntr::pad::map_w.load()), bh = float(ntr::pad::map_h.load());
            ntr::Rect r{bx, by, bw, bh};
            if (bw / bh > aspect) r.w = bh * aspect, r.x = bx;  // (anchored to the corner it sits in: left and bottom)
            else r.h = bw / aspect, r.y = by + bh - r.h;
            // A text box under it (dialogue, a choice): the minimap goes up, just above the highest such box.
            // (Not in the PC's edit mode: it stays where it is being put.)
            if (map_editing) ntr::pad::map_dy.store(0);
            else {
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
#ifndef __ANDROID__
            ntr::minimap_frame(*gl_, r, ntr::pad::map_hot.load(), float(w), float(h), ui);  // (the phone's pad draws its own)
#endif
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
        if (s_.sandboxed.load()) {  // Developer: the game is on the sandbox's save, not the player's (always shown)
            const char* const label = "DEV SANDBOX SAVE";
            const float size = 12 * ui, bw = size * float(std::strlen(label)) + 12 * ui, bh = size + 8 * ui;
            const float bx = (float(w) - bw) / 2, by = 6 * ui;  // (top centre: the phone's buttons are in the corners)
            gl_->fill({bx, by, bw, bh}, 0xE0A03000u);
            gl_->text(bx + 6 * ui, by + 4 * ui, size, label, 0xFFFFFFFFu);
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
            lines.insert(lines.end(), prep.dev_lines.begin(), prep.dev_lines.end());  // (snapshotted in prepare)
            lines.push_back(s_.debug_about);
            ntr::dev::draw_overlay(*gl_, lines, float(w), float(h), ui);  // (wrapped to fit the window)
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
            ms.minimap = view.minimap;
            ms.buttons = view.buttons;
            ms.pad_play = view.pad_play;
            ms.boat = view.boat;
            ms.pad_mode = view.pad_mode;
            ms.pointer_speed = view.pointer_speed;
            ms.choice_select = view.choice_select;
            ms.aim_mode = view.aim_mode;
            ms.aim_speed = view.aim_speed;
            ms.item_hold = view.item_hold;
            ms.rom_patched = s_.rom_patched;
            {
                std::lock_guard<std::mutex> lock(s_.dev_menu_mutex);
                ms.dev = s_.dev_menu.dev;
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
    bool test_is_dev_ = false;  // ...is a dev state (from dev_states/: it is announced as one)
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
    ntr::VehicleRaw vraw_;  // the vehicle controls' input this frame (on_frame)
    ntr::TouchSeq seq_;  // the vehicle controls' taps and drags, first in the touch chain (on_frame)
    ntr::VehicleInput vehicle_;     // ...blended into one intent a frame
    ph::boat::Boat boat_;           // the ship's controls (ph_boat.hpp)
    bool on_boat_ = false;          // the ship's controls ran last frame
    bool boat_going_ = false;       // ...the lever as last read (for the debug log)
    uint32_t last_vb_ = 0;     // the ship's buttons last frame (the debug log: one line a Fire press)
    bool sea_a_held_ = false;  // A held last frame (at sea A fires at the sight on going down)
    bool boat_answers_ = false;     // a conversation's answers were up last frame (the ship's buttons give way)
    ph::actions::Pointer pointer_;  // ... and its pointer on the game's screens
    // The item-aware aiming (item_aim.hpp): on while an item is held ready, its marks drawn instead of the pointer.
    ntr::ItemAim aim_;
    ntr::ItemHold hold_;  // (the Item hold setting's Toggle)
    ntr::AimHud aim_hud_;
    bool aim_active_ = false;
    std::string aim_debug_;  // (the PH_PAD_DEBUG line last written)
    ntr::AimTuning aim_tuning() const {
        ntr::AimTuning t;
        t.trace_speed = t.reticle_speed = ntr::aim_speed_px(s_.aim_speed.load());
        return t;
    }
    ntr::ChoiceSelect choice_sel_;   // the selector for a conversation's choices (choice_select.hpp)
    ntr::ChoiceSelect::Out choice_;  // ... this frame
    ntr::ShopSelect shop_sel_;       // the selector for a shop's wares (shop_select.hpp)
    ntr::ShopSelect::Out shop_;      // ... this frame
    bool last_shop_ = false;
    size_t last_choice_boxes_ = 0, last_choice_lines_ = 0, last_choice_answers_ = 0;  // (the debug log's: log_choices)
    ntr::MenuSelect menu_sel_;   // the selector for the touch screen's menu bars (menu_select.hpp, ph_menus.hpp)
    ntr::MenuSelect::Out menu_;  // ... this frame
    ntr::MenuYield menu_yield_;  // the pointer brought by the right stick has the bar meanwhile (menu_select.hpp)
    bool last_menu_wanted_ = false;
    int last_menu_focus_ = -1;
    bool last_menu_touch_ = false;
    const ntr::MenuPanel* last_menu_panel_ = nullptr;
    uint32_t last_menu_hash_ = 0;
    uint64_t last_menu_dump_ = 0;
    // The debug log (pad-debug.txt): the bar found (or none) each time that changes, and the touch screen's sprites
    // (raw attributes, box, palette, priority, mode) each time they change, at most once a second - to measure bars
    // that ph_menus.hpp does not know yet, and to check the ones it does.
    void log_menu(const std::vector<ntr::ObjRect>& objs, uint32_t seq, const ntr::MenuMatch& match, uint64_t f) {
        if (match.panel != last_menu_panel_) {
            std::string t;
            for (const ntr::MenuTarget& m : match.targets)
                t += " " + std::to_string(m.id) + "@(" + std::to_string(int(m.box.cx())) + "," +
                     std::to_string(int(m.box.cy())) + ")";
            std::fprintf(stderr, "pad: menu %s:%s (seq %u, frame %llu)\n", match.panel ? match.panel->name : "none",
                         t.c_str(), seq, (unsigned long long)f);
            last_menu_panel_ = match.panel;
        }
        const uint32_t h = ntr::obj_hash(objs);
        if (h == last_menu_hash_ || (last_menu_dump_ && f - last_menu_dump_ < 60)) return;
        last_menu_hash_ = h, last_menu_dump_ = f;
        std::fprintf(stderr, "pad: menu sprites %08x seq %u, %zu:%s (frame %llu)\n", h, seq, objs.size(),
                     ntr::obj_list_text(objs).c_str(), (unsigned long long)f);
    }
    // A cutscene (the controller's pointer stays away; zeldaret/ph): the event bit, CutsceneHandler::mFlags1 bit 0
    // (gAdventureFlags +0x40; the game's AdventureFlags::func_ov00_02097738). Its messages and choices are the choice
    // selector's (choice_select.hpp: A turns a page, Up / Down and A pick an answer). Data only: the same on a patched
    // ROM.
    bool in_cutscene() const {
        const auto ram = [](uint32_t a) { return a >= 0x02000000 && a < 0x02400000; };
        const uint32_t adv = rt_->peek32(0x027E0F74);  // gAdventureFlags
        if (!ram(adv)) return false;                     // (not in the game yet: the title, the file select)
        const uint32_t handler = rt_->peek32(adv + 0x40);  // mCutsceneHandler
        return ram(handler) && (rt_->peek32(handler) & 1);
    }
    bool last_blow_ = false;        // (the debug log's blow on / off)
    bool last_shout_ = false;
    bool last_cutscene_ = false;  // (the debug log's cutscene on / off: in_cutscene)
    bool last_dialogue_ = false;  // (the debug log's conversation on / off)
    static constexpr int kSceneSettle = 20;  // frames Link is held with no scene before the pointer comes up by itself
    int scene_quiet_ = 0;                    // ... so far
    bool scene_wait_ = false;                // a scene ended: the pointer waits for the D-pad or the stick
    // The shop's wares and buttons to choose from (ph_pad_hooks.hpp's shop_wares), for the shop selector: only while
    // the shopkeeper waits for the player (its state 2), and no pointer up (the right stick brought it: its A is its
    // own, as in a conversation). The wares and the Quit button; once one is held up to look at, its Buy and Quit
    // buttons. Each box is where the game takes a touch on it (its own checks): a ware on the 3D picture, a button on
    // the 2D one, which the wide HUD's moves move.
    std::vector<ntr::ShopWare> shop_wares(uint64_t f) {
        std::vector<ntr::ShopWare> out;
        std::vector<ph::padhooks::ShopWareSpot> spots;
        int seller = -1;
        if (pointer_.shown() || !ph::padhooks::shop_wares(spots, seller)) return out;
        bool raised = false;
        for (const auto& w : spots) raised |= w.raised;
        if (ph::padhooks::debug() && (seller != last_seller_ || raised != last_raised_))
            std::fprintf(stderr, "pad: shop: %u wares, seller state %d%s (frame %llu)\n", unsigned(spots.size()), seller,
                         raised ? ", one held up" : "", (unsigned long long)f);
        last_seller_ = seller, last_raised_ = raised;
        if (seller != 2) return out;
        for (const auto& w : spots) {
            if (w.raised || (raised && !w.button) || w.x1 <= w.x0) continue;
            ntr::ShopWare s;
            s.box = {float(w.x0), float(w.y0), float(w.x1), float(w.y1)};
            s.tap_x = (w.x0 + w.x1 - 1) / 2, s.tap_y = (w.y0 + w.y1 - 1) / 2, s.id = w.actor, s.flat = w.button;
            out.push_back(s);
        }
        return out;
    }
    int last_seller_ = -1;
    bool last_raised_ = false;

    // The debug log (pad-debug.txt): the touch screen's text boxes while a message box is open and the answers found
    // among them, each time either changes - to check find_choices against the game's choices.
    void log_choices(const std::vector<ntr::ChoiceBox>& boxes, const std::vector<ntr::ChoiceBox>& lines,
                     const std::vector<ntr::ChoiceBox>& answers, uint64_t f) {
        if (boxes.size() == last_choice_boxes_ && lines.size() == last_choice_lines_ &&
            answers.size() == last_choice_answers_)
            return;
        last_choice_boxes_ = boxes.size(), last_choice_lines_ = lines.size(), last_choice_answers_ = answers.size();
        const auto list = [](const std::vector<ntr::ChoiceBox>& v) {
            std::string s;
            for (const ntr::ChoiceBox& b : v)
                s += " (" + std::to_string(int(b.x0)) + "," + std::to_string(int(b.y0)) + ")-(" + std::to_string(int(b.x1)) +
                     "," + std::to_string(int(b.y1)) + ")";
            return s;
        };
        std::fprintf(stderr, "pad: choices %zu; %zu text boxes:%s; %zu lines:%s (frame %llu)\n", answers.size(),
                     boxes.size(), list(boxes).c_str(), lines.size(), list(lines).c_str(), (unsigned long long)f);
    }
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
    bool keep_rom = false;  // the dev sandbox may start the game again: the ROM and the options are kept for that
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
    // (More than once only for the dev sandbox, which starts the game again on another save: Shared::restart.)
    for (;;) {
        bool again = false;
        {
            std::vector<uint8_t> rom;
            if (a->keep_rom) rom = a->rom;
            else rom = std::move(a->rom);
            ntr::RuntimeOptions options = a->options;
            std::fprintf(stderr, "[diag] game_thread: Runtime::create...\n");
            std::unique_ptr<ntr::Runtime> rt = ntr::Runtime::create(std::move(rom), a->code, *a->host, std::move(options));
            a->host->attach(rt.get());
            std::fprintf(stderr, "[diag] game_thread: Runtime::create done\n");
            a->shared->started = 1;
            a->shared->exit_code = rt->run();
            a->host->stop_presenter();  // (opt12: drain + join the presenter thread and take the GL context
                                        // back before the runtime is destroyed below; it restarts on the next frame)
            again = a->keep_rom && a->shared->restart.load() == 1 && !a->shared->quit.load();
            if (again) a->options.video = rt->video();  // (the settings may have changed it since the start)
            // (rt is destroyed here, on this thread: the GPU renderer's resources need the context)
        }
        if (!again) break;
        a->shared->restart = 2;  // (stopped: the main thread writes its last save and gives the save to start on)
        while (a->shared->restart.load() == 2 && !a->shared->quit.load()) SDL_Delay(2);
        if (a->shared->restart.load() != 3) break;
        {
            std::lock_guard<std::mutex> lock(a->shared->save_mutex);
            a->options.save_data = std::move(a->shared->restart_save);
            a->shared->restart_save.clear();
        }
        a->host->restarted();
        std::fprintf(stderr, "sandbox: the game starts again (%zu bytes of save)\n", a->options.save_data.size());
        a->shared->restart = 0;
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
              ntr::kPadLeft == SDL_GAMEPAD_BUTTON_DPAD_LEFT && ntr::kPadRight == SDL_GAMEPAD_BUTTON_DPAD_RIGHT &&
              ntr::ButtonMap{}.blow_key == SDL_SCANCODE_M && ntr::ButtonMap{}.lid_key == SDL_SCANCODE_C);
static_assert(SDL_SCANCODE_X == 27 && SDL_SCANCODE_Z == 29 && SDL_SCANCODE_RSHIFT == 229 && SDL_SCANCODE_BACKSPACE == 42);

// `boat`: on the ship, its own keys (vehicle_binds.hpp) are not the DS buttons.
uint32_t keyboard_buttons(const ntr::ButtonMap& m, const ntr::VehicleBinds* boat = nullptr) {
    const bool* k = SDL_GetKeyboardState(nullptr);
    const auto down = [&](int sc) {
        return sc > 0 && sc < SDL_SCANCODE_COUNT && k[sc] && !(boat && ntr::vehicle_key_bits(*boat, ntr::VehicleSet::Boat, sc));
    };
    uint32_t b = 0;
    for (int i = 0; i < ntr::kDsButtons; i++)
        if (down(m.key[size_t(i)])) b |= ntr::ds_bit(i);
    if (down(m.select_key2)) b |= ntr::KeySelect;
    return b;
}

uint32_t key_bit(const ntr::ButtonMap& m, SDL_Scancode sc) { return ntr::key_bits(m, int(sc)); }

// Gamepad: by position by default (the DS's A is the right face button, as on a Nintendo pad), else as remapped.
uint32_t pad_button_bit(const ntr::ButtonMap& m, int button) { return ntr::pad_bits(m, button); }

// `stick`: the left stick is the analog stick (ph_stick.hpp), not the D-pad. `boat`: on the ship, its own buttons
// (vehicle_binds.hpp) are not the DS buttons.
uint32_t gamepad_buttons(SDL_Gamepad* pad, bool stick, const ntr::ButtonMap& m, const ntr::VehicleBinds* boat = nullptr) {
    if (!pad) return 0;
    uint32_t b = 0;
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
        if (SDL_GetGamepadButton(pad, SDL_GamepadButton(i)) &&
            !(boat && ntr::vehicle_pad_bits(*boat, ntr::VehicleSet::Boat, i)))
            b |= pad_button_bit(m, i);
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
            {"Dev menu (developer)", {"Off", "On"}, s.dev ? 1 : 0, {true, true}},
        };
        v.has_controls = true;
        v.buttons = s.buttons;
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
                    case 10: s.dev = c == 1; break;
                    default: break;
                }
                save_settings(settings_path, s);
                break;
            }
            case ntr::launcher::Action::ControlsChanged:
                s.buttons = v.buttons;
                save_settings(settings_path, s);
                break;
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
    ph::boat::set_release(known->game_code, known->revision);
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
    shared.dev_state_dir = ntr::dev::dev_states_dir(data_dir);
    shared.dev_states = int(ntr::dev::list_dev_states(shared.dev_state_dir).size());
    // Developer: the test state library on the menu (--dev, or dev=1 by hand), and a state to start from.
    const bool dev = dev_arg || settings.dev;
    ntr::game::dev_tools()->set_on(dev);
    ntr::dev::Adapter& dev_tools = *ntr::game::dev_tools();
    std::vector<ntr::dev::TestState> test_states = dev ? ntr::dev::list_test_states(data_dir)
                                                       : std::vector<ntr::dev::TestState>{};
    std::vector<ntr::dev::DevState> dev_state_list;  // (the Dev category's list of dev states, newest first)
    [[maybe_unused]] ntr::dev::State dev_pick;  // (the Dev category's choices: test state, dev state, warp destination)
    shared.debug_about = std::string(known->game_code) + " " + known->description + "  build " +
#ifdef PH_BUILD_LABEL
                         PH_BUILD_LABEL;
#else
                         "dev";
#endif  // (the PC menu; Android: --load-state only for now)
    if (!load_state_arg.empty()) {
        const fs::path f = ntr::dev::find_test_state(load_state_arg, data_dir);
        if (f.empty()) return error_box("--load-state: no such state: " + load_state_arg.string()), 2;
        shared.test_state_load = f;  // (taken by the game thread once it runs)
    }
    if (!warp_arg.empty()) {
        const int to = dev_tools.find_warp(warp_arg);
        std::string why;
        if (to < 0) return error_box("--warp: no such course: " + warp_arg + " (0-70 or a name such as isle_main)"), 2;
        if (!dev_tools.warp(to, warp_map_arg, warp_entrance_arg, ntr::dev::WarpMode::Armed, why))
            return error_box("--warp: " + why), 2;
        dev_pick.warp = to, dev_pick.warp_room = warp_map_arg, dev_pick.warp_entrance = warp_entrance_arg;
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
    args.keep_rom = dev || !script_path.empty();  // (developers and test scripts: the dev sandbox)
    shared.can_restart = args.keep_rom;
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
    std::vector<SDL_Gamepad*> pads;
    auto open_pad = [&](SDL_JoystickID id) {
        for (SDL_Gamepad* p : pads)
            if (SDL_GetGamepadID(p) == id) return;
        if (SDL_Gamepad* p = SDL_OpenGamepad(id)) pads.push_back(p);
    };
    int pad_count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&pad_count)) {
        for (int i = 0; i < pad_count; i++) open_pad(ids[i]);
        SDL_free(ids);
    }
    // Every write of the cartridge's save goes through this: the player's file, or the dev sandbox's (never both).
    ntr::SaveSink save_sink(save_path, data_dir / "dev" / "sandbox.sav", read_only_save,
                            [](const fs::path& file, const std::vector<uint8_t>& bytes) { return write_file_atomic(file, bytes); });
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
        // (the player's file, or the dev sandbox's; `backup`: the first save since a state was loaded keeps the
        // file as it was. save_sink.hpp)
        if (!save_sink.write(data, backup)) std::fprintf(stderr, "save: cannot write %s\n", save_sink.path().string().c_str());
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
    // The minimap (minimap.hpp): the mouse on it, and its edit mode (the menu's "Move and resize minimap"), which holds
    // the game's input back as the open menu does.
    ntr::MapMouse map_mouse;
    bool map_edit = false;
    ntr::MapPlace map_before;        // the place when the edit mode began (B puts it back)
    ntr::Rect map_hit;               // where it is shown, window pixels (empty: not shown)
    float map_aspect = 4.0f / 3.0f;  // the hidden screen's shape
    uint32_t map_hold_back = 0;      // DS buttons held when the edit mode ended: the game gets them once let go
    uint64_t map_tick = 0;
#endif
    bool map_capture = false;  // a left press began on the minimap (PC): the game's touch screen does not get it
    bool menu_open = false;
    // Sends the settings (and the menu) to the game thread; `video`: the renderer changed too.
    auto publish = [&](bool video) {
        std::lock_guard<std::mutex> lock(shared.view_mutex);
        shared.view = settings;
#ifndef __ANDROID__
        shared.menu_open = menu.open;
        if (menu.open && shared.debug_hold.load()) shared.debug_hold = false;
        shared.menu_selected = menu.selected;
        shared.menu_page = menu.page;
        shared.menu_category = menu.category;
        shared.menu_capture = menu.capture;
        shared.menu_bind_focus = menu.bind_focus;
        shared.menu_ach_filter = menu.ach_filter;
        shared.menu_ach_scroll = menu.ach_scroll;
        shared.menu_ach_reset_confirm = menu.ach_reset_confirm;
        menu_open = menu.open || map_edit;  // (the game's input held back)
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
        ms.minimap = settings.minimap;
        ms.buttons = settings.buttons;
        ms.pad_play = settings.pad_play;
        ms.boat = settings.boat;
        ms.pad_mode = settings.pad_mode;
        ms.pointer_speed = settings.pointer_speed;
        ms.choice_select = settings.choice_select;
        ms.aim_mode = settings.aim_mode;
        ms.aim_speed = settings.aim_speed;
        ms.item_hold = settings.item_hold;
        ms.rom_patched = rom_patched;
        ms.dev.on = dev;
        if (dev) {
            // (files added while it runs show up)
            if (menu.category == ntr::Menu::dev_category()) test_states = ntr::dev::list_test_states(data_dir);
            for (const ntr::dev::TestState& t : test_states) ms.dev.test_states.push_back(t.label);
            ms.dev.test_state = dev_pick.test_state;
            ms.dev.overlay = shared.debug_overlay.load();
            ms.dev.speed = shared.debug_speed.load();
            ms.dev.sandbox = shared.sandboxed.load();
            ms.dev.sandbox_save = ntr::dev::has_sandbox_save(data_dir);
            ms.dev.dev_states = shared.dev_states.load();
            if (menu.category == ntr::Menu::dev_category()) dev_state_list = ntr::dev::list_dev_states(shared.dev_state_dir);
            for (const ntr::dev::DevState& d : dev_state_list) ms.dev.dev_state_labels.push_back(ntr::dev::dev_state_label(d.info));
            ms.dev.dev_state = dev_pick.dev_state;
            ms.dev.warps = ntr::dev::warp_labels(dev_tools.warps());
            ms.dev.warp = dev_pick.warp, ms.dev.warp_room = dev_pick.warp_room, ms.dev.warp_entrance = dev_pick.warp_entrance;
            ms.dev.warp_armed = dev_tools.warp_armed();
            ms.dev.flag_diff = dev_tools.has_flag_diff();
            ms.dev.flag_changes = dev_pick.flag_changes;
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
                           ((ms.layout == Layout::Both) != (settings.layout == Layout::Both) && (settings.wide || ms.wide)) ||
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
        settings.fps_corner = ms.fps_corner;
        settings.stick = ms.stick;
        settings.buttons = ms.buttons;
        settings.pad_play = ms.pad_play;
        settings.boat = ms.boat;
        settings.pad_mode = ms.pad_mode;
        settings.pointer_speed = ms.pointer_speed;
        settings.choice_select = ms.choice_select;
        settings.aim_mode = ms.aim_mode;
        settings.aim_speed = ms.aim_speed;
        settings.item_hold = ms.item_hold;
        settings.wide = ms.wide;
        if (ms.wide) settings.wide_mode = ms.wide_mode;
        settings.textures = ms.textures;
        settings.fixes = ms.fixes;
        settings.interp = ms.interp;
        settings.compute = ms.compute;
        settings.language = ms.language;
        ntr::pad::unpaced = ms.unpaced;  // (not saved: every start is paced again)
        settings.minimap = ms.minimap;
        if (r == ntr::MenuResult::MinimapEdit && settings.minimap && settings.layout != Layout::Both) {
            menu.open = false;  // (back to the game, held, the minimap lit: minimap_draw.hpp)
            map_before = settings.map_place;
            map_edit = true;
            ntr::pad::map_hot = 2;
        }
        if (ms.hd_text != settings.hd_text || ms.subtitles != settings.subtitles) {
            settings.hd_text = ms.hd_text;
            settings.subtitles = ms.subtitles;
            ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);
        }
        if (ms.fullscreen != settings.fullscreen) set_fullscreen(ms.fullscreen);
        ntr::pad::fps = settings.fps;
        ntr::pad::fps_corner = settings.fps_corner;
        // Write-through: persist the committed menu state at once. Settings otherwise reach settings.ini
        // only at the end of main(), so a process that dies without a clean exit loses every menu change
        // but a language one; on Android the OS killing the app is the ordinary case. menu_done is the
        // menu's single commit point and runs on every menu input, so each applied change is durable here.
        if (!testing) save_settings(settings_path, settings);
        if (lang_changed) {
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
        // Developer (dev_menu.hpp): the choices kept, then what a row asked for.
        const ntr::dev::Action act = r == ntr::MenuResult::Dev && dev ? ms.dev.action : ntr::dev::Action::None;
        // The flag diff (the inspector): a copy of the game's flag words, then the bits changed since, to the log.
        if (act == ntr::dev::Action::FlagSnapshot) {
            ntr::game::dev_tools()->flag_snapshot();
            dev_pick.flag_changes = -1;
            shared.say("Flags copied. Play, then Compare");
        }
        if (act == ntr::dev::Action::FlagCompare) {
            const std::vector<std::string> changes = ntr::game::dev_tools()->flag_compare();
            dev_pick.flag_changes = int(changes.size());
            std::fprintf(stderr, "dev: flag diff: %zu bits changed\n", changes.size());
            for (const std::string& c : changes) std::fprintf(stderr, "dev:   %s\n", c.c_str());
            shared.say(std::to_string(changes.size()) + " flag bits changed (in the log)");
        }
        if (dev) {
            dev_pick.test_state = ms.dev.test_state;
            dev_pick.dev_state = ms.dev.dev_state;
            dev_pick.warp = ms.dev.warp, dev_pick.warp_room = ms.dev.warp_room, dev_pick.warp_entrance = ms.dev.warp_entrance;
            shared.debug_overlay = ms.dev.overlay;
            shared.debug_speed = ms.dev.speed;
        }
        if (act == ntr::dev::Action::WarpArm) {
            std::string why;
            if (dev_tools.warp(dev_pick.warp, dev_pick.warp_room, dev_pick.warp_entrance, ntr::dev::WarpMode::Armed, why))
                menu.open = false;  // (back to the game: take any exit)
            else
                shared.say("Warp: " + why);
        }
        if (act == ntr::dev::Action::WarpCancel) dev_tools.cancel_warp();
        if (dev) menu_state();  // (the rows as changed, for the menu drawn next)
        if (act == ntr::dev::Action::SandboxOn || act == ntr::dev::Action::SandboxOff) {  // (the game starts again)
            shared.sandbox_req = act == ntr::dev::Action::SandboxOn ? 1 : 2;
            menu.open = false;
        }
        if (act == ntr::dev::Action::DevQuickSave) shared.dev_state_req = 1;
        if (act == ntr::dev::Action::DevQuickLoad) {  // (back to the game to see it)
            shared.dev_state_req = 2;
            menu.open = false;
        }
        if (act == ntr::dev::Action::DebugSave) shared.state_save = kDebugSlot;
        if (act == ntr::dev::Action::DebugLoad) {
            shared.state_load = kDebugSlot;
            menu.open = false;
        }
        if (act == ntr::dev::Action::OpenLog) {
            std::error_code ec;
            const auto u8 = fs::absolute(data_dir / "log.txt", ec).generic_u8string();
            const std::string url = "file:///" + std::string(u8.begin(), u8.end());
            if (!SDL_OpenURL(url.c_str())) shared.say("Cannot open " + url);
        }
        if (act == ntr::dev::Action::LoadTestState && !test_states.empty()) {  // (back to the game to see it)
            const size_t at = size_t(std::clamp(ms.dev.test_state, 0, int(test_states.size()) - 1));
            std::lock_guard<std::mutex> lock(shared.test_state_mutex);
            shared.test_state_load = test_states[at].file;
            menu.open = false;
        }
        // A dev state from the list (dev_states.hpp): loaded as a test state is (the state's own mark refuses one taken
        // on the other save), kept (no longer one of the quick saves replaced) or deleted.
        if (act == ntr::dev::Action::LoadDevState && !dev_state_list.empty()) {  // (back to the game to see it)
            const size_t at = size_t(std::clamp(ms.dev.dev_state, 0, int(dev_state_list.size()) - 1));
            std::lock_guard<std::mutex> lock(shared.test_state_mutex);
            shared.test_state_load = dev_state_list[at].file;
            menu.open = false;
        }
        if ((act == ntr::dev::Action::KeepDevState || act == ntr::dev::Action::DeleteDevState) && !dev_state_list.empty()) {
            const size_t at = size_t(std::clamp(ms.dev.dev_state, 0, int(dev_state_list.size()) - 1));
            const ntr::dev::DevState d = dev_state_list[at];
            if (act == ntr::dev::Action::KeepDevState) {
                const bool quick = d.info.name == ntr::dev::kQuickStateName;
                shared.say(!ntr::dev::keep_dev_state(d.file) ? "Dev state " + d.info.id + " not kept: cannot write its .json"
                           : quick ? "Dev state " + d.info.id + " kept (quick saves no longer replace it)"
                                   : "Dev state " + d.info.id + " is kept already");
            } else {
                shared.say(ntr::dev::delete_dev_state(d.file) ? "Dev state " + d.info.id + " deleted"
                                                               : "Dev state " + d.info.id + " not deleted");
            }
            dev_state_list = ntr::dev::list_dev_states(shared.dev_state_dir);
            shared.dev_states = int(dev_state_list.size());
            dev_pick.dev_state = std::clamp(dev_pick.dev_state, 0, std::max(0, int(dev_state_list.size()) - 1));
            menu_state();  // (the list as it is now, for the menu drawn next)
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
    // The minimap's edit mode ends: kept (A: saved) or not (B: back where it was). The buttons then held are held back.
    auto map_edit_end = [&](bool keep) {
        if (!map_edit) return;
        if (map_capture) map_mouse.up(), map_capture = false;
        if (!keep) settings.map_place = map_before;
        map_edit = false;
        map_hold_back = ~0u;
        ntr::pad::map_hot = 0;
        if (keep && !testing) save_settings(settings_path, settings);
        publish(false);
    };
    auto map_swap = [&] {  // a click on the minimap: the screens swap, as L3 and Tab do (it never shows in Both)
        settings.layout = settings.layout == Layout::Top ? Layout::Bottom : Layout::Top;
        publish(false);
    };
#endif
    uint64_t last_flush = SDL_GetTicks();
    uint64_t fps_since = SDL_GetTicks(), fps_frames = 0;
    // The finger on the touch screen (phones, touch PCs): the first one down is the stylus.
    SDL_FingerID finger = 0;
    bool finger_down = false;
    // In a vehicle (ntr::pad::vehicle_mode) the touch zones take every finger instead (touch_zones.hpp): drawn
    // controls and the game's view. On a PC once a finger has touched the window (a mouse alone needs none).
    ntr::TouchZones zones;
    bool zones_on = false;
#ifdef __ANDROID__
    bool touch_seen = true;
#else
    bool touch_seen = false;
#endif
    uint64_t start_closed_menu_at = 0;  // when a gamepad's Start (alone) last closed this menu
    Layout l3_before = Layout::Bottom;  // the screen shown before L3 last swapped it...
    bool l3_swapped = false;            // ...while that swap can still turn out to be half of L3 + R3 (a shout)
    bool hold_back_start = false;        // the menu closed by Start: the game doesn't get it until it is let go
    int menu_tap = 0;  // a gamepad's Start: main-loop turns left of a tap on the game's Menu button
    float finger_x = 0, finger_y = 0;  // window pixels
    bool prev_finger_down = false;  // (tap edge for menu clicks below)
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
        // On the ship (the game thread says, ntr::pad::vehicle_mode): its own buttons and keys are the ship's.
        const bool on_boat = ntr::pad::vehicle_mode.load() == int(ntr::VehicleMode::Boat);
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
                case SDL_EVENT_QUIT: request_quit(); break;
                case SDL_EVENT_TERMINATING: shared.quit = true; break;  // (no time left for anything)
                case SDL_EVENT_FINGER_DOWN:
                case SDL_EVENT_FINGER_MOTION:
                case SDL_EVENT_FINGER_UP:
                case SDL_EVENT_FINGER_CANCELED: {
                    const float fx = e.tfinger.x * float(win_pw), fy = e.tfinger.y * float(win_ph);
                    touch_seen = true;
                    if (zones_on) {  // (a vehicle: every finger, each the zone's it went down on)
                        const uint64_t id = uint64_t(e.tfinger.fingerID), ms = e.tfinger.timestamp / 1000000;
                        if (e.type == SDL_EVENT_FINGER_DOWN) zones.down(id, fx, fy, ms);
                        else if (e.type == SDL_EVENT_FINGER_MOTION) zones.move(id, fx, fy, ms);
                        else if (e.type == SDL_EVENT_FINGER_UP) zones.up(id, fx, fy, ms);
                        else zones.cancel(id);
                    }
                    // (else the first finger down is the stylus; none new while the zones have the fingers)
                    if (e.type == SDL_EVENT_FINGER_DOWN && !finger_down && !zones_on)
                        finger = e.tfinger.fingerID, finger_down = true;
                    if (!finger_down || e.tfinger.fingerID != finger) break;
                    finger_x = fx;
                    finger_y = fy;
                    if (e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED) finger_down = false;
                    break;
                }
                case SDL_EVENT_GAMEPAD_ADDED:
                    open_pad(e.gdevice.which);
                    break;
                case SDL_EVENT_GAMEPAD_REMOVED:
                    for (auto it = pads.begin(); it != pads.end(); ++it) {
                        if (SDL_GetGamepadID(*it) == e.gdevice.which) {
                            SDL_CloseGamepad(*it);
                            pads.erase(it);
                            break;
                        }
                    }
                    break;
                case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
                    const int b = e.gbutton.button;
                    SDL_Gamepad* event_pad = SDL_GetGamepadFromID(e.gbutton.which);
#ifndef __ANDROID__
                    if (map_edit) {  // the minimap's edit mode (its sticks, D-pad and L / R are read below)
                        const int ds = ntr::ds_of_pad(settings.buttons, b);
                        if (ds == ntr::kDsA) map_edit_end(true);
                        else if (ds == ntr::kDsB || ds == ntr::kDsStart) map_edit_end(false);
                        else if (ds == ntr::kDsY) settings.map_place = ntr::MapPlace{};
                        break;
                    }
                    if (menu.open && menu.capture >= 0) {  // the pad editor waits for this button
                        ntr::MenuState ms = menu_state();
                        menu_done(ms, menu.bind_input(b, 0, ms));
                        break;
                    }
                    const int ds = ntr::ds_of_pad(settings.buttons, b);  // (the DS button it is, -1: none)
                    // Select + Start, either one first: opens or closes this menu (issue #24).
                    const auto held_ds = [&](int d) {
                        const int other = settings.buttons.pad[size_t(d)];
                        return other >= 0 && SDL_GetGamepadButton(event_pad, SDL_GamepadButton(other));
                    };
                    const bool combo = event_pad && ((ds == ntr::kDsStart && held_ds(ntr::kDsSelect)) ||
                                                     (ds == ntr::kDsSelect && held_ds(ntr::kDsStart)));
                    if (combo && !testing) {
                        // (Start first, then Select: Start alone already closed the menu - the chord is the same press)
                        if (!menu.open && SDL_GetTicks() - start_closed_menu_at < 500) break;
                        menu.open = !menu.open;
                        if (!menu.open) hold_back_start = true;
                        publish(false);
                        break;
                    }
                    if (menu.open) {  // the gamepad drives the menu as the keyboard does
                        SDL_Scancode k = SDL_SCANCODE_UNKNOWN;
                        switch (ds) {  // (by the map: the DS's A chooses wherever the player put it)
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
                    // R3 with L3 held: L3 came first and swapped the screen, but the two together are a shout, so the
                    // screen is put back.
                    if (b == SDL_GAMEPAD_BUTTON_RIGHT_STICK && !testing && l3_swapped && event_pad &&
                        SDL_GetGamepadButton(event_pad, SDL_GAMEPAD_BUTTON_LEFT_STICK)) {
                        const bool to_both = l3_before == Layout::Both;
                        settings.layout = l3_before, l3_swapped = false;
                        publish(settings.wide && to_both);
                    }
                    if (b == SDL_GAMEPAD_BUTTON_LEFT_STICK && !testing) {  // L3: swap the screen shown (issue #28)
                        // (not with R3 held: L3 + R3 is a shout)
                        if (event_pad && SDL_GetGamepadButton(event_pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK)) break;
                        l3_before = settings.layout, l3_swapped = true;
                        const bool was_both = settings.layout == Layout::Both;
                        settings.layout = settings.layout == Layout::Top ? Layout::Bottom : Layout::Top;
                        publish(settings.wide && was_both);
                        break;
                    }
                    // Start: also a tap on the game's Menu button, which is on the touch screen (issue #24).
                    if (ds == ntr::kDsStart && !testing) menu_tap = 6;
#else
                    // The phone, as on PC: Start also taps the game's Menu button (not with Select held: that is the
                    // app's menu, GameActivity.java).
                    if (ntr::ds_of_pad(settings.buttons, b) == ntr::kDsStart && !testing) {
                        const int select_pad = settings.buttons.pad[size_t(ntr::kDsSelect)];
                        if (!(select_pad >= 0 && event_pad && SDL_GetGamepadButton(event_pad, SDL_GamepadButton(select_pad))))
                            menu_tap = 6;
                    }
#endif
                    if (b == SDL_GAMEPAD_BUTTON_RIGHT_STICK && !menu_open && !testing) {
                        const bool l3 = event_pad && SDL_GetGamepadButton(event_pad, SDL_GAMEPAD_BUTTON_LEFT_STICK);
                        if (!l3) shared.blow_pressed = true;  // (L3 + R3 is a shout, not a blow)
                    }
                    if (!(on_boat && ntr::vehicle_pad_bits(settings.boat_binds, ntr::VehicleSet::Boat, b)))
                        shared.pressed |= pad_button_bit(settings.buttons, b);  // (on the ship: the ship's)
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
                    } else if (!menu.open && e.button.button == SDL_BUTTON_LEFT && !map_capture) {  // on the minimap?
                        map_capture = map_mouse.down(e.button.x * density, e.button.y * density, map_hit,
                                                     settings.map_place, float(win_pw), float(win_ph), map_aspect);
                    }
                    break;
                case SDL_EVENT_MOUSE_WHEEL:
                    if (testing) break;
                    if (menu.open && (menu.page == 0 || menu.page == 2)) {
                        ntr::MenuState ms = menu_state();
                        menu.wheel(e.wheel.y, ms);
                        publish(false);
                    } else if (!menu.open && map_hit.contains(e.wheel.mouse_x * density, e.wheel.mouse_y * density)) {
                        const float y = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
                        settings.map_place = ntr::minimap::scaled(settings.map_place, std::pow(1.08f, y), float(win_pw),
                                                                  float(win_ph), map_aspect);
                        if (!map_edit) save_settings(settings_path, settings);  // (the edit mode saves on A)
                    }
                    break;
#endif
                case SDL_EVENT_KEY_DOWN: {
                    if (e.key.repeat || testing) break;  // (a test run's input is its script's alone)
                    const SDL_Scancode k = e.key.scancode;
#ifndef __ANDROID__
                    if (map_edit) {  // the minimap's edit mode has the keyboard (the arrows, - and = are read below)
                        const uint32_t bit = key_bit(settings.buttons, k);
                        if (k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER) map_edit_end(true);
                        else if (k == SDL_SCANCODE_ESCAPE || k == SDL_SCANCODE_F1) map_edit_end(false);
                        else if (k == SDL_SCANCODE_R) settings.map_place = ntr::MapPlace{};
                        else if (bit & ntr::KeyA) map_edit_end(true);
                        else if (bit & (ntr::KeyB | ntr::KeyStart)) map_edit_end(false);
                        else if (bit & ntr::KeyY) settings.map_place = ntr::MapPlace{};
                        break;
                    }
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
                    if (!(on_boat && ntr::vehicle_key_bits(settings.boat_binds, ntr::VehicleSet::Boat, k)))
                        shared.pressed |= key_bit(settings.buttons, k);  // (on the ship: the ship's)
                    const bool is_blow_key = settings.buttons.blow_key > 0 && int(k) == settings.buttons.blow_key;
                    if (is_blow_key && !menu_open) shared.blow_pressed = true;
                    bool layout_video = false;
                    if (k == SDL_SCANCODE_F11 || (k == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
                        set_fullscreen(!settings.fullscreen);
                        if (!testing) save_settings(settings_path, settings);  // (opt18 write-through)
                    } else if (k == SDL_SCANCODE_TAB) {  // swap the screen shown
                        const bool was_both = settings.layout == Layout::Both;
                        settings.layout = settings.layout == Layout::Bottom ? Layout::Top : Layout::Bottom;
                        layout_video = settings.wide && was_both;
                    } else if (k == SDL_SCANCODE_F2) {  // both screens, stacked
                        settings.layout = settings.layout == Layout::Both ? Layout::Bottom : Layout::Both;
                        layout_video = settings.wide;
                    } else if (k == SDL_SCANCODE_F3) {  // sharp pixels / smooth
                        settings.smooth = !settings.smooth;
                        if (!testing) save_settings(settings_path, settings);  // (opt18 write-through)
                    } else if (k == SDL_SCANCODE_F4) {  // FPS counter
                        settings.fps = !settings.fps;
                        ntr::pad::fps = settings.fps;
#ifndef __ANDROID__
                    } else if (k == SDL_SCANCODE_F6) {  // the minimap on / off
                        settings.minimap = !settings.minimap;
                        shared.say(settings.minimap ? "Minimap on (F6)" : "Minimap off (F6)");
                        save_settings(settings_path, settings);
#endif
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
                    publish(layout_video);
                    break;
                }
                default: break;
            }
        }

        // Buttons held (the keyboard's only while the menu is closed), fast-forward on the ` key.
        const bool* keys = SDL_GetKeyboardState(nullptr);
        shared.pad_connected = !pads.empty();
        uint32_t pad_held = 0;
        const ntr::VehicleBinds* boat_binds = on_boat ? &settings.boat_binds : nullptr;
        for (SDL_Gamepad* p : pads) pad_held |= gamepad_buttons(p, settings.stick, settings.buttons, boat_binds);
        {  // the ship's actions held: its own buttons and keys (vehicle_binds.hpp)
            uint32_t bb = 0;
            if (on_boat && !menu_open) {
                for (int a = 0; a < ntr::vehicle_action_count(ntr::VehicleSet::Boat); a++) {
                    const int sc = settings.boat_binds.key[size_t(a)], pb = settings.boat_binds.pad[size_t(a)];
                    bool on = sc > 0 && sc < SDL_SCANCODE_COUNT && keys[sc];
                    for (SDL_Gamepad* p : pads)
                        if (pb >= 0 && SDL_GetGamepadButton(p, SDL_GamepadButton(pb))) on = true;
                    if (on) bb |= ntr::vehicle_action(ntr::VehicleSet::Boat, a).bit;
                }
            }
            shared.boat_buttons = bb;
        }
        if (hold_back_start && !(pad_held & ntr::KeyStart)) hold_back_start = false;
        shared.pad_mode = settings.pad_mode;
        shared.pointer_speed = settings.pointer_speed;
        shared.choice_select = settings.choice_select;
        shared.aim_mode = settings.aim_mode;
        shared.aim_speed = settings.aim_speed;
        shared.item_hold = settings.item_hold;
        shared.held = (menu_open ? 0u : keyboard_buttons(settings.buttons, boat_binds) | pad_held) | ntr::pad::held.load();
        if (const uint32_t p = ntr::pad::pressed.exchange(0); p && !menu_open) shared.pressed |= p;
        if (hold_back_start) shared.held = shared.held & ~ntr::KeyStart, shared.pressed &= ~ntr::KeyStart;  // (on-screen presses)
#ifndef __ANDROID__
        // (The minimap's edit mode closed by A, B or Start: the game does not see that press until it is let go.)
        map_hold_back &= keyboard_buttons(settings.buttons) | pad_held;
        if (map_hold_back) shared.held = shared.held & ~map_hold_back, shared.pressed &= ~map_hold_back;
#endif
        // The analog stick: the gamepad's left stick or the phone's on-screen one, whichever is pushed farther.
        if (const int want = ntr::pad::stick_mode.exchange(-1); want >= 0) settings.stick = want != 0;
        shared.stick_on = settings.stick && !menu_open;
        shared.pad_play = settings.pad_play && !rom_patched && !menu_open;
        shared.boat = settings.boat;
        {
            float sx = float(ntr::pad::stick_x.load()) / 1000.0f, sy = float(ntr::pad::stick_y.load()) / 1000.0f;
            if (settings.stick) {
                for (SDL_Gamepad* p : pads) {
                    const float gx = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
                    const float gy = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
                    if (std::hypot(gx, gy) > std::hypot(sx, sy)) sx = gx, sy = gy;
                }
            }
            shared.stick_x = int(std::clamp(sx, -1.0f, 1.0f) * 1000.0f);
            shared.stick_y = int(std::clamp(sy, -1.0f, 1.0f) * 1000.0f);
            // (the pointer on the game's screens takes the stick whatever the analog stick setting)
            float px = float(ntr::pad::stick_x.load()) / 1000.0f, py = float(ntr::pad::stick_y.load()) / 1000.0f;
            for (SDL_Gamepad* p : pads) {
                const float gx = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
                const float gy = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
                if (std::hypot(gx, gy) > std::hypot(px, py)) px = gx, py = gy;
            }
            shared.pointer_stick_x = menu_open ? 0 : int(std::clamp(px, -1.0f, 1.0f) * 1000.0f);
            shared.pointer_stick_y = menu_open ? 0 : int(std::clamp(py, -1.0f, 1.0f) * 1000.0f);
        }
        {  // (the vehicle controls': nothing reads them on foot)
            float rx = 0, ry = 0, tl = 0, tr = 0;
            for (SDL_Gamepad* p : pads) {
                const float gx = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
                const float gy = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
                if (std::hypot(gx, gy) > std::hypot(rx, ry)) rx = gx, ry = gy;
                tl = std::max(tl, SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.0f);
                tr = std::max(tr, SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.0f);
            }
            shared.right_x = menu_open ? 0 : int(std::clamp(rx, -1.0f, 1.0f) * 1000.0f);
            shared.right_y = menu_open ? 0 : int(std::clamp(ry, -1.0f, 1.0f) * 1000.0f);
            shared.trigger_l = menu_open ? 0 : int(std::clamp(tl, 0.0f, 1.0f) * 1000.0f);
            shared.trigger_r = menu_open ? 0 : int(std::clamp(tr, 0.0f, 1.0f) * 1000.0f);
            float mdx = 0, mdy = 0;
            SDL_GetRelativeMouseState(&mdx, &mdy);  // (since the last call: taken every loop, kept while playing)
            shared.mouse_right = !menu_open && (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK) != 0;
            if (!menu_open) {
                shared.mouse_dx.fetch_add(int(std::lround(mdx * 256.0f)));
                shared.mouse_dy.fetch_add(int(std::lround(mdy * 256.0f)));
            }
        }
        shared.fast_forward = !menu_open && keys[SDL_SCANCODE_GRAVE];
        // The microphone, two sounds (mic_input.hpp: each fails the other's check). A blow, the clean blow sample from
        // its attack: the Blow key (M by default), the right stick's click (R3), the pad's BLOW. A shout: N, L3 + R3
        // together, the pad's MIC.
        bool pad_blow = false, pad_shout = false;
        if (!menu_open)
            for (SDL_Gamepad* p : pads)
                if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_RIGHT_STICK)) {
                    (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_LEFT_STICK) ? pad_shout : pad_blow) = true;
                    break;
                }
        const bool key_blow = !menu_open && settings.buttons.blow_key > 0 && keys[settings.buttons.blow_key];
        // (N shouts unless the player gave N another job)
        const bool key_shout = !menu_open && settings.buttons.blow_key != SDL_SCANCODE_N &&
                               key_bit(settings.buttons, SDL_SCANCODE_N) == 0 &&
                               settings.buttons.lid_key != SDL_SCANCODE_N && keys[SDL_SCANCODE_N];
        shared.blow = key_blow || pad_blow;
        shared.blow_sample = key_blow || pad_blow || ntr::pad::blow_sample.load();
        shared.shout = key_shout || pad_shout || ntr::pad::blow.load();
        // The lid: closed while the Lid key is held (or the pad's Lid button is on).
        ntr::set_lid_closed((!menu_open && settings.buttons.lid_key > 0 && keys[settings.buttons.lid_key]) ||
                            ntr::pad::lid.load());
        // Choices from the Android app's on-screen pad and menu.
        bool changed = false;
        bool video = false;
        if (const int want = ntr::pad::show.exchange(-1); want >= 0 && want <= 2) {
            const bool was_both = settings.layout == Layout::Both;
            settings.layout = Layout(want);
            changed = true;
            if (settings.wide && was_both != (settings.layout == Layout::Both)) video = true;
        }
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
        if (const int want = ntr::pad::train_opts.exchange(-1); want >= 0) settings.boat = want & 1, changed = true;
        if (ntr::pad::vehicle_map_new[int(ntr::VehicleSet::Boat)].exchange(false)) {
            std::lock_guard<std::mutex> lock(ntr::pad::pad_map_mutex);
            ntr::parse_vehicle_binds(ntr::pad::vehicle_map_text[int(ntr::VehicleSet::Boat)], ntr::VehicleSet::Boat,
                                     settings.boat_binds);
            changed = true;
        }
        if (const int want = ntr::pad::aim_mode.exchange(-1); want >= 0 && want <= 1) settings.aim_mode = want, changed = true;
        if (const int want = ntr::pad::aim_speed.exchange(-1); want >= 0 && want <= 4) settings.aim_speed = want, changed = true;
        if (const int want = ntr::pad::item_hold.exchange(-1); want >= 0 && want <= 1) settings.item_hold = want, changed = true;
        if (ntr::pad::pad_map_new.exchange(false)) {
            std::lock_guard<std::mutex> lock(ntr::pad::pad_map_mutex);
            ntr::parse_pad_map(ntr::pad::pad_map_text, settings.buttons);
            changed = true;
        }
        if (ntr::pad::key_map_new.exchange(false)) {
            std::lock_guard<std::mutex> lock(ntr::pad::key_map_mutex);
            ntr::parse_key_map(ntr::pad::key_map_text, settings.buttons);
            changed = true;
        }
        // The dev sandbox (save_sink.hpp), asked for by the developer menu or a test script: the game stops, its last
        // save is written where it belongs, saves go to the other file from here, and the game starts again on that
        // file's save.
        if (const int want = shared.sandbox_req.load(); want && shared.restart.load() == 0 && shared.started.load() == 1) {
            if (!shared.can_restart) {
                shared.sandbox_req = 0;
            } else if (want != 1 && !save_sink.sandboxed()) {
                shared.sandbox_req = 0;  // (off already)
            } else if (want == 1 && ntr::dev::sandbox_save(data_dir).empty()) {
                shared.sandbox_req = 0;
                shared.say("No dev save: this build has none, and the data folder has no dev/base.sav", 5000);
            } else {
                shared.restart = 1;
            }
        }
        if (shared.restart.load() == 2) {
            const bool on = shared.sandbox_req.exchange(0) == 1;
            flush_save();  // (the stopped game's last save, to the file it belongs to)
            std::vector<uint8_t> image;
            if (on) {
                image = ntr::dev::sandbox_save(data_dir);
                save_sink.enter_sandbox();
                std::fprintf(stderr, "sandbox: on; saves go to %s\n", save_sink.path().string().c_str());
            } else {
                std::string detail;
                const bool same = save_sink.exit_sandbox(&detail);
                std::fprintf(stderr, "sandbox: off; %s%s\n", same ? "" : "WARNING: ", detail.c_str());
                image = read_file(save_path);
            }
            {
                std::lock_guard<std::mutex> lock(shared.save_mutex);
                shared.save_dirty = false;
                shared.save_backup_pending = false;
                shared.restart_save = std::move(image);
            }
            shared.sandboxed = save_sink.sandboxed();
            // (the temple floors reached belong to the save: the sandbox's are kept apart from the player's)
            ph::temple::set_dir(on ? data_dir / "dev" : data_dir);
            shared.say(on ? "Dev sandbox on: the dev save (your own save is not touched)"
                          : "Dev sandbox off: back on your own save", 4000);
            shared.restart = 3;
        }
        if (dev) {
            ntr::pad::dev_enabled.store(true);
            if (const int want = ntr::pad::debug_overlay_req.exchange(-1); want >= 0) shared.debug_overlay = (want != 0);
            if (const int want = ntr::pad::debug_speed_req.exchange(-1); want >= 0 && want <= 3) shared.debug_speed = want;
            if (const int want = ntr::pad::debug_hold_req.exchange(-1); want >= 0) shared.debug_hold = (want != 0);
            if (ntr::pad::debug_step_req.exchange(0) > 0 && shared.debug_hold.load()) shared.debug_step = true;
            if (const int want = ntr::pad::sandbox_req.exchange(0)) shared.sandbox_req = want;  // (the phone's menu)
            ntr::pad::sandbox_state.store(shared.sandboxed.load());
            ntr::pad::sandbox_available.store(ntr::dev::has_sandbox_save(data_dir));
            if (const int want = ntr::pad::dev_state_req.exchange(0)) shared.dev_state_req = want;
            ntr::pad::dev_states_count.store(shared.dev_states.load());
            if (ntr::pad::debug_save_req.exchange(false)) shared.state_save = kDebugSlot;
            if (ntr::pad::debug_load_req.exchange(false)) shared.state_load = kDebugSlot;
            if (ntr::pad::warp_cancel_req.exchange(false)) ph::warp::disarm();
            if (const int wc = ntr::pad::warp_arm_course_req.exchange(-1); wc >= 0) {
                const int we = std::max(0, ntr::pad::warp_arm_exit_req.exchange(-1));
                ph::warp::arm(wc, we >> 8, we & 0xFF);
            }
            {
                std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
                if (!ntr::pad::load_test_state_req.empty()) {
                    const std::string req = std::move(ntr::pad::load_test_state_req);
                    ntr::pad::load_test_state_req.clear();
                    test_states = ntr::dev::list_test_states(data_dir);
                    for (const auto& t : test_states) {
                        if (t.label == req || t.file.filename().string() == req) {
                            std::lock_guard<std::mutex> sl(shared.test_state_mutex);
                            shared.test_state_load = t.file;
                            break;
                        }
                    }
                }
                if (ntr::pad::test_states_list.empty()) {
                    for (const auto& t : test_states) ntr::pad::test_states_list.push_back(t.label);
                }
                if (ntr::pad::warp_courses_list.empty()) {
                    for (int c = 0; c < ph::warp::kCourseCount; c++)
                        ntr::pad::warp_courses_list.push_back(ph::warp::course_label(c));
                }
                ntr::pad::warp_armed_text = ph::warp::armed() ? "Armed" : "";
            }
            ntr::pad::debug_overlay_state.store(shared.debug_overlay.load());
            ntr::pad::debug_speed_state.store(shared.debug_speed.load());
            ntr::pad::debug_hold_state.store(shared.debug_hold.load());
        }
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
        if (changed) {
            publish(video);
            if (!testing) save_settings(settings_path, settings);  // (opt18 write-through: pad choices persist at once)
        }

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

#ifndef __ANDROID__
        // The minimap (minimap.hpp): the screen not shown, small, where the player put it. Its rectangle goes to the
        // game thread, which draws it (ntr::pad::map_*, as the phone's pad does). The mouse moves it (a drag), sizes it
        // (a corner, the wheel) and swaps the screens (a click); the edit mode moves it with a controller or the keys.
        {
            const Layout shown = settings.layout == Layout::Top && shared.pointer_shown ? Layout::Bottom : settings.layout;
            const bool map_on = settings.minimap && shown != Layout::Both && !ntr::second::active();
            const int hidden = shown == Layout::Top ? 1 : 0;
            const int extra = settings.wide ? shared.wide_extra.load() : 0, layer = shared.wide_layer.load();
            map_aspect = (256.0f + 2.0f * float(extra > 0 && (layer == 2 || layer == hidden) ? extra : 0)) / 192.0f;
            const float W = float(win_pw), H = float(win_ph);
            if (!map_on && map_capture) map_mouse.cancel(settings.map_place), map_capture = false;
            if (!map_on) map_edit_end(true);
            float px = 0, py = 0;
            const bool left = (SDL_GetMouseState(&px, &py) & SDL_BUTTON_LMASK) != 0;
            px *= density, py *= density;
            if (map_capture && left) {
                map_mouse.move(px, py, settings.map_place, W, H, map_aspect);
            } else if (map_capture) {
                map_capture = false;
                const ntr::MapAction a = map_mouse.up();
                if (a == ntr::MapAction::Swap) map_swap();
                else if (a == ntr::MapAction::Commit && !map_edit) save_settings(settings_path, settings);
            }
            const uint64_t now = SDL_GetTicks();
            const float dt = std::min(0.1f, float(now - map_tick) / 1000.0f);
            map_tick = now;
            if (map_edit) {  // the sticks, the D-pad (as mapped), L / R, the triggers, the arrows, - and =
                const uint32_t b = keyboard_buttons(settings.buttons) | pad_held;
                float ax = float((b & ntr::KeyRight) || keys[SDL_SCANCODE_RIGHT]) - float((b & ntr::KeyLeft) || keys[SDL_SCANCODE_LEFT]);
                float ay = float((b & ntr::KeyDown) || keys[SDL_SCANCODE_DOWN]) - float((b & ntr::KeyUp) || keys[SDL_SCANCODE_UP]);
                float grow = float((b & ntr::KeyR) || keys[SDL_SCANCODE_EQUALS] || keys[SDL_SCANCODE_KP_PLUS]) -
                             float((b & ntr::KeyL) || keys[SDL_SCANCODE_MINUS] || keys[SDL_SCANCODE_KP_MINUS]);
                for (SDL_Gamepad* p : pads) {
                    const auto axis = [&](SDL_GamepadAxis a) {
                        const float v = float(SDL_GetGamepadAxis(p, a)) / 32767.0f;
                        return std::fabs(v) > 0.2f ? v : 0.0f;
                    };
                    ax += axis(SDL_GAMEPAD_AXIS_LEFTX), ay += axis(SDL_GAMEPAD_AXIS_LEFTY);
                    grow += axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) - axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) - axis(SDL_GAMEPAD_AXIS_RIGHTY);
                }
                settings.map_place = ntr::minimap::nudged(settings.map_place, std::clamp(ax, -1.0f, 1.0f),
                                                          std::clamp(ay, -1.0f, 1.0f), std::clamp(grow, -1.0f, 1.0f), dt,
                                                          W, H, map_aspect);
            }
            ntr::Rect r;
            if (map_on) r = ntr::minimap::rect(settings.map_place, W, H, map_aspect);
            ntr::pad::map_x = int(std::lround(r.x)), ntr::pad::map_y = int(std::lround(r.y));
            ntr::pad::map_w = int(std::lround(r.w)), ntr::pad::map_h = int(std::lround(r.h));
            map_hit = r;
            map_hit.y += float(ntr::pad::map_dy.load());  // (drawn higher: a text box under it)
            if (!map_on || ntr::pad::map_hidden.load()) map_hit = ntr::Rect{};  // (a cutscene: not drawn, not there)
            const bool over = !menu.open && SDL_GetMouseFocus() == window && map_hit.contains(px, py);
            ntr::pad::map_hot = map_edit ? 2 : (map_capture || over) ? 1 : 0;
        }
#endif
        // The stylus: the mouse's left button or the finger, where the touch screen is shown. (Not a press that began
        // on the minimap: that one is the minimap's. With the item-aware aiming on, the mouse is the item's aim and its
        // buttons the item's - published below - and a finger is still the stylus.)
        float mx = 0, my = 0;
        const SDL_MouseButtonFlags mouse_buttons = SDL_GetMouseState(&mx, &my);
        const bool mouse_here = !menu_open && !map_capture && SDL_GetMouseFocus() == window;
        bool down = mouse_here && (mouse_buttons & SDL_BUTTON_LMASK) && !shared.aim_active.load();
        mx *= density, my *= density;  // (window coordinates to pixels)
        const float hover_x = mx, hover_y = my;
        if (finger_down && !menu_open && !map_capture && !zones_on) down = true, mx = finger_x, my = finger_y;
        const int wide_extra = settings.wide ? shared.wide_extra.load() : 0, wide_layer = shared.wide_layer.load();
        ntr::Views views;
        ntr::Rect touch_rect;  // the touch screen where the stylus is on it
        bool on_touch = false;
        if (ntr::second::active()) {  // (two displays: as the game thread laid them out)
            int sw = 0, sh = 0;
            ntr::second::size(sw, sh);
            const ntr::DualViews d = ntr::compute_views_dual(float(win_pw), float(win_ph), float(sw), float(sh),
                                                           ntr::second::layer(), false, wide_extra, wide_layer);
            views = d.views;
            float sx = 0, sy = 0;  // a finger on the second display, when it shows the touch screen (the AYN Thor)
            if (d.second_layer == 1 && !menu_open && ntr::second::finger(sx, sy) && d.second.w > 0 && d.second.contains(sx, sy))
                on_touch = true, touch_rect = d.second, mx = sx, my = sy;
        } else {
            const Layout shown = settings.layout == Layout::Top && shared.pointer_shown ? Layout::Bottom : settings.layout;
            views = ntr::compute_views(float(win_pw), float(win_ph), shown, false, wide_extra, wide_layer);
        }
        std::array<ntr::HudMove, 32> hud{};
        int hud_count = 0;
        if (wide_layer == 1 && wide_extra) {  // (the HUD moves are engine A's: not in two-screen 3D, 2)
            std::lock_guard<std::mutex> lock(shared.hud_mutex);
            hud = shared.hud;
            hud_count = shared.hud_count;
        }
        // The vehicle's touch zones (touch_zones.hpp): while the game is in a vehicle, with the touch screen shown in
        // the window, and touch in use (Controls not set to Controller). Their stylus ("Classic stylus") is the stylus.
        {
            const int vmode = ntr::pad::vehicle_mode.load(), vflags = ntr::pad::vehicle_flags.load();
            const bool want = ntr::vehicle_touch_controls(ntr::VehicleMode(vmode)) && (vflags & 1) && touch_seen && settings.pad_mode != 1 && !menu_open &&
                              !ntr::second::active() && views.bottom_shown && views.bottom.w > 0;
            if (want != zones_on) zones.clear();
            zones_on = want;
            ntr::TouchOutput out;
            int tap_x = 0, tap_y = 0;
            if (zones_on) {
                ntr::VehicleOverlay o;
                o.scale = float(ntr::pad::vehicle_scale.load()) / 100.0f;
                o.opacity = float(ntr::pad::vehicle_opacity.load()) / 100.0f;
                // (the overlay's STYLUS button flips the setting while the vehicle lasts: the rail map is drawn on)
                o.classic_stylus = ((vflags & 2) != 0) != ((zones.latched() & ntr::kVbMap) != 0);
                o.throttle_left = (vflags & 4) != 0;
                zones.set_layout(ntr::vehicle_layout(ntr::VehicleMode(vmode), float(win_pw), float(win_ph), views.bottom, o));
                out = zones.take();
                if (out.taps)
                    ntr::to_ds(views.bottom, wide_layer != 0 ? wide_extra : 0, out.tap_x, out.tap_y, tap_x, tap_y,
                               hud.data(), hud_count);
                if (out.stylus && !menu_open) down = true, mx = out.stylus_x, my = out.stylus_y;
                finger_down = false;  // (the old stylus finger: the zones' now)
            }
            shared.vtouch.publish(zones_on, zones, out, tap_x, tap_y);
        }
        {  // (the mouse for the item-aware aiming: where it is over the touch screen, a button down or not; any window
            // shape, layout or widescreen width - the margins included, for the direction)
            float ax = 0, ay = 0;
            const bool over = mouse_here && views.bottom_shown && views.bottom.w > 0 &&
                              views.bottom.contains(hover_x, hover_y);
            if (over) ntr::to_ds_aim(views.bottom, wide_layer != 0 ? wide_extra : 0, hover_x, hover_y, ax, ay);
            shared.aim_mouse_x = int(std::lround(ax * 16.0f)), shared.aim_mouse_y = int(std::lround(ay * 16.0f));
            shared.aim_mouse_valid = over;
            shared.aim_mouse_l = mouse_here && (mouse_buttons & SDL_BUTTON_LMASK);
            shared.aim_mouse_r = mouse_here && (mouse_buttons & SDL_BUTTON_RMASK);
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
    for (SDL_Gamepad* p : pads) SDL_CloseGamepad(p);
    if (audio) SDL_DestroyAudioStream(audio);
#ifdef __ANDROID__
    if (texture) SDL_DestroyTexture(texture);
    if (renderer) SDL_DestroyRenderer(renderer);
#endif
    SDL_DestroyWindow(window);
    SDL_Quit();
    return rc;
}
