// The Legend of Zelda: Spirit Tracks -- native recomp, the program (PC and Android).
//
// One window showing one DS screen at a time (the touch screen by default), scaled to fit at the DS's aspect ratio
// (black bars, never cropped). The mouse or a finger is the stylus. Microphone: hold M (or click the right stick) for
// generated noise, or N / BLOW for the bundled blow sample. Lid: tap C to close and open the DS (hold it to keep it shut). F1 or Esc opens the menu (PC);
// the Android app has its own (StMenu).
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
//   SpiritTracks.exe <rom.nds> [--save-file F] [--data-dir D] [--input-script S] [--exit-after-frames N]
//                        [--fullscreen] [--unpaced] [--module M] [--read-only-save] [--renderer software|compute|opengl]
//                        [--scale 2|4|6|8] [--continue] [--wide] [--wide21] [--wide1610] [--textures pixels|smooth|sharp|xbr]
//                        [--fixes 0-3] [--hd-text] [--language auto|en|fr|de|it|es] [--setup] [--no-launcher]
//                        [--pad-mode auto|controller|touch] [--interpolate] [--fps-probe] [--gx-probe] [--gx-check] [--gx-dump-at-frame N]
//                        [--dev] [--load-state FILE]
// --dev (or dev=1 in settings.ini, or the launcher's Dev menu option): the developer-only rows on the menu's Dev
// category, shared with Phantom Hourglass (dev_menu.hpp; this game's side is st_dev.cpp): the test state library
// ("Jump to": the *.state files in the data folder's teststates/, each labelled by a .txt beside it or its file name),
// the debug overlay, the game's speed, F10 pause / F7 one frame, a debug save state, a bug report and the log. Never
// shown otherwise. --load-state FILE: loads that state as the game starts (a path, or a name in teststates/), for
// scripted tests; it needs no --dev.
// --pad-mode: the Controls setting for this run (a scripted test starts from the defaults, Auto, which uses Button
// actions' pointer only while a controller is connected; controller: the script's D-pad and A drive the pointer).
// --interpolate: the 3D at 60 fps, blended between the game's 30 Hz scenes (runtime/src/gx_stream.cpp). The probes
// (testing, docs/TESTING.md) log how often a new 3D scene comes, how well consecutive scenes match and how many were
// interpolated or cut (--gx-probe), whether replaying a scene gives the real polygon list (--gx-check, which turns
// interpolation off), and write one scene's commands to gx_scene.txt (game data: keep it local).
// PC release builds (ST_PC_SETUP) open the launcher first (pc_launcher.cpp), unless a test, --continue or --no-launcher.
#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include <SDL3/SDL_main.h>  // (SDL's Android activity calls SDL_main in libmain.so)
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
#include <sstream>
#include <string>
#include <vector>

#include "cpu_info.hpp"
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
#include "perf_hint.hpp"
#include "second_display.hpp"
#ifdef ST_PC_CLANG
#include "pc_optimizer.hpp"
#endif
// The PC data folder's name (%APPDATA%\ST-Recomp\<name>): test builds get their own (-DST_DATA_NAME=...).
#ifndef ST_DATA_NAME
#define ST_DATA_NAME "SpiritTracks"
#endif
#include "st_stick.hpp"
#include "st_hooks.hpp"
#include "st_text.hpp"
#include "st_train.hpp"
#include "st_warp.hpp"
#include "png.hpp"
#include "gl_present.hpp"
#include "button_map.hpp"
#include "vehicle_binds.hpp"
#include "aim_hud.hpp"
#include "touch_seq.hpp"
#include "touch_zones.hpp"
#include "choice_select.hpp"
#include "vehicle_input.hpp"
#include "st_actions.hpp"
#include "item_aim.hpp"
#include "st_aim.hpp"
#include "menu.hpp"
#include "rom_art.hpp"
#ifndef __ANDROID__
#include "bug_report.hpp"
#include "minimap_draw.hpp"
#ifdef ST_PC_SETUP
#include <thread>

#include "game_builder.hpp"
#include "pc_launcher.hpp"
#include "embedded_toolchain.hpp"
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
using ntr::Layout;

extern "C" int ffcc_join_screens;  // (melonDS, third_party/CMakeLists.txt: two-screen 3D shown joined)

namespace {

#ifdef ST_BUILD_LABEL
constexpr char kTitle[] = "The Legend of Zelda: Spirit Tracks - " ST_BUILD_LABEL;
#else
constexpr char kTitle[] = "The Legend of Zelda: Spirit Tracks";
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
// Spirit Tracks's Menu button on the touch screen (DS pixels, the HUD's bottom band, at the right): a gamepad's
// Start taps it, since the game opens its menu only by touch (issue #24).
constexpr int kMenuButtonX = 236, kMenuButtonY = 182;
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

// The slot saved last, by its file's time (1-12; 0: none).
[[maybe_unused]] int latest_slot(const fs::path& dir) {  // (the PC menu)
    int latest = 0;
    fs::file_time_type best{};
    for (int i = 1; i <= kSlots; i++) {
        std::error_code ec;
        const fs::file_time_type at = fs::last_write_time(slot_file(dir, i, "state"), ec);
        if (!ec && (!latest || at > best)) latest = i, best = at;
    }
    return latest;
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
    fs::rename(tmp, p, ec);
    return !ec;
}

// ---- firmware language (DS UserData.Settings bits 0..2): -1 auto (system locale, else English) ---------------------
// (Ported from Phantom Hourglass Recomp's language selector by Chouette, PR #6.)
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
            // Pick the first preferred locale this release carries: BKIE (USA, Australia) has English, French and
            // Spanish; BKIP (Europe) adds German and Italian.
            if (code == kLangEn || code == kLangFr || code == kLangEs || (europe && (code == kLangDe || code == kLangIt)))
                picked = code;
        }
        SDL_free(locales);
        if (picked >= 0) return uint8_t(picked);
    }
    return uint8_t(kLangEn);
}

// ---- settings.ini: a few key=value lines --------------------------------------------------------------------------
struct Settings {
    Layout layout = Layout::Bottom;
    bool fullscreen = false;
    bool smooth = false;  // linear filtering instead of sharp pixels
    bool fps = false;
    bool gpu = true;      // a GPU renderer (Compute), else the software one
    bool compute = true;  // with gpu: melonDS's compute-shader renderer (OpenGL 4.3 / ES 3.1); false (--renderer opengl,
                          // for testing only): its OpenGL one, which also draws when Compute cannot run
    int scale = 4;        // its internal resolution
    int slot = 1;         // the save state slot chosen (1-12)
    int fps_corner = 1;   // the FPS counter's corner of the picture (0 top left, 1 top right, 2 bottom left, 3 bottom right)
    bool stick = false;   // the analog stick moves Link (a gamepad's left stick, the phone's on-screen stick)
    bool wide = false;    // widescreen, 16:9 (a test; GPU and Compute renderers)
    int wide_mode = 1;    // 1: 16:9, 2: 21:9, 3: 16:10
    int textures = 0;     // the 3D's textures with the GPU renderer: 0 the DS's pixels, 1 smooth, 2 sharp, 3 xBR
    int fixes = 0;        // 3D fixes, bits: 1 fewer seams (GPU renderer's better polygons), 2 stable textures (no warp)
    bool hd_text = false; // render OBJ dialogue text with an embedded vector TrueType font
    bool subtitles = false; // replicate top-screen dialogue as subtitles on touch screen
    int pad_mode = 0;      // the Controls: 0 Auto, 1 Controller, 2 Touch (menu.hpp)
    int pointer_speed = 1;  // the controller's pointer (pointer.hpp): 0 Slow, 1 Normal, 2 Fast
    bool choice_select = true;  // a conversation's choices with the D-pad / stick and A (choice_select.hpp)
    int aim_mode = 0;  // an item held ready (L / R): 0 aimed its own way (item_aim.hpp), 1 the Classic pointer
    int aim_speed = 2;  // the item-aware aiming's speed (drawing a path, moving the reticle): 0..4, 2 the middle
    int item_hold = 0;  // L / R and the item: 0 held while they are held, 1 a press holds it ready until the next (ItemHold)
    bool pad_play = true;  // Button actions: the D-pad controls on the field, the pointer elsewhere (st_actions.hpp)
    int train = 7;         // the train's controls (st_train.hpp), bits: 1 on, 2 the reverse detent, 4 queued switches
    bool auto_duet = false;  // the Spirit Flute plays the player's part of a Lokomo duet (st_hooks.hpp)
    ntr::ButtonMap buttons = ntr::default_button_map();  // the pad editor's map (button_map.hpp)
    // The train's own buttons and keys (vehicle_binds.hpp; the launcher's Controller Mapping, Train): while it runs they
    // are the train's, not the DS buttons the On foot map makes them.
    ntr::VehicleBinds train_binds = ntr::default_vehicle_binds(ntr::VehicleSet::Train);
    int language = kLangAuto;  // DS firmware language: -1 auto (system locale), 0-5 explicit DS code
    bool menu_pause = true;    // the game waits while the menu is open (Pause in this menu)
    bool interp = false;  // 3D at 60 fps: the game's 30 fps 3D blended (a test; one frame more latency)
    bool perf_log = false;  // developer option: the frame timing log in log.txt too (perf_log.hpp)
    bool minimap = true;      // PC: the screen not shown, small in a corner (minimap.hpp; the phone has its own)
    ntr::MapPlace map_place;  // ...where, and how big (minimap_place=side,mx,my,scale; absent: the default place)
    bool dev = false;       // developer only, by hand (dev=1) or the launcher: the Dev rows on the menu (--dev for one run)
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
        else if (k == "renderer") s.gpu = v != "software", s.compute = v != "opengl";  // ("gpu": Compute now)
        else if (k == "scale") s.scale = std::atoi(v.c_str());
        else if (k == "slot") s.slot = std::clamp(std::atoi(v.c_str()), 1, kSlots);
        else if (k == "fps_corner") s.fps_corner = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "stick") s.stick = v == "1";
        else if (k == "wide") s.wide = v == "1";
        else if (k == "wide_mode") s.wide_mode = std::clamp(std::atoi(v.c_str()), 1, 3);
        else if (k == "textures") s.textures = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "fixes") s.fixes = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "hd_text") s.hd_text = v == "1";
        else if (k == "interpolate") s.interp = v == "1";
        else if (k == "perf_log") s.perf_log = v == "1";
        else if (k == "dev") s.dev = v == "1";
        else if (k == "subtitles") s.subtitles = v == "1";
        else if (k == "pad_play") s.pad_play = v == "1";
        else if (k == "train_controls") s.train = (s.train & ~1) | (v == "1" ? 1 : 0);
        else if (k == "auto_duet") s.auto_duet = v == "1";
        else if (k == "reverse_detent") s.train = (s.train & ~2) | (v == "1" ? 2 : 0);
        else if (k == "queued_switches") s.train = (s.train & ~4) | (v == "1" ? 4 : 0);
        else if (k == "pad_mode") s.pad_mode = std::clamp(std::atoi(v.c_str()), 0, 2);
        else if (k == "pointer_speed") s.pointer_speed = std::clamp(std::atoi(v.c_str()), 0, 2);
        else if (k == "choice_select") s.choice_select = v != "0";
        else if (k == "aim_mode") s.aim_mode = std::clamp(std::atoi(v.c_str()), 0, 1);
        else if (k == "aim_speed") s.aim_speed = std::clamp(std::atoi(v.c_str()), 0, 4);
        else if (k == "item_hold") s.item_hold = std::clamp(std::atoi(v.c_str()), 0, 1);
        else if (k == "pad_map") ntr::parse_pad_map(v, s.buttons);
        else if (k == "key_map") ntr::parse_key_map(v, s.buttons);
        else if (k == "train_map") ntr::parse_vehicle_binds(v, ntr::VehicleSet::Train, s.train_binds);
#ifndef __ANDROID__
        else if (k == "minimap") s.minimap = v == "1";
        else if (k == "minimap_place") ntr::minimap::parse(v, s.map_place);
#endif
        else if (k == "blow_key") {
            const int sc = std::atoi(v.c_str());
            if (sc >= 0 && sc < 512) s.buttons.blow_key = sc;
        } else if (k == "lid_key") {
            const int sc = std::atoi(v.c_str());
            if (sc >= 0 && sc < 512) s.buttons.lid_key = sc;
        } else if (k == "menu_pause") {
            s.menu_pause = v != "0";
        } else if (k == "language") {
            const int parsed = parse_language(v);
            if (parsed >= kLangAuto) s.language = parsed;
        }
    }
    if (std::find(std::begin(kScales), std::end(kScales), s.scale) == std::end(kScales)) s.scale = 4;
    return s;
}

void save_settings(const fs::path& p, const Settings& s) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::trunc);
    f << "# Spirit Tracks recomp settings\n";
    f << "layout=" << (s.layout == Layout::Top ? "top" : s.layout == Layout::Both ? "both" : "bottom") << "\n";
    f << "fullscreen=" << (s.fullscreen ? 1 : 0) << "\n";
    f << "smooth=" << (s.smooth ? 1 : 0) << "\n";
    f << "fps=" << (s.fps ? 1 : 0) << "\n";
    f << "renderer=" << (s.gpu ? (s.compute ? "compute" : "opengl") : "software") << "\n";
    f << "scale=" << s.scale << "\n";
    f << "slot=" << s.slot << "\n";
    f << "fps_corner=" << s.fps_corner << "\n";
    f << "stick=" << (s.stick ? 1 : 0) << "\n";
    f << "wide=" << (s.wide ? 1 : 0) << "\n";
    f << "wide_mode=" << s.wide_mode << "\n";
    f << "textures=" << s.textures << "\n";
    f << "fixes=" << s.fixes << "\n";
    f << "hd_text=" << (s.hd_text ? 1 : 0) << "\n";
    f << "interpolate=" << (s.interp ? 1 : 0) << "\n";
    f << "perf_log=" << (s.perf_log ? 1 : 0) << "\n";
    f << "subtitles=" << (s.subtitles ? 1 : 0) << "\n";
    f << "pad_play=" << (s.pad_play ? 1 : 0) << "\n";
    f << "train_controls=" << (s.train & 1) << "\n";
    f << "auto_duet=" << (s.auto_duet ? 1 : 0) << "\n";
    f << "reverse_detent=" << ((s.train >> 1) & 1) << "\n";
    f << "queued_switches=" << ((s.train >> 2) & 1) << "\n";
    f << "pad_mode=" << s.pad_mode << "\n";
    f << "pointer_speed=" << s.pointer_speed << "\n";
    f << "choice_select=" << (s.choice_select ? 1 : 0) << "\n";
    f << "aim_mode=" << s.aim_mode << "\n";
    f << "aim_speed=" << s.aim_speed << "\n";
    f << "item_hold=" << s.item_hold << "\n";
    f << "pad_map=" << ntr::pad_map_string(s.buttons) << "\n";
    f << "key_map=" << ntr::key_map_string(s.buttons) << "\n";
    f << "train_map=" << ntr::vehicle_binds_string(s.train_binds, ntr::VehicleSet::Train) << "\n";
    f << "blow_key=" << s.buttons.blow_key << "\n";
    f << "lid_key=" << s.buttons.lid_key << "\n";
    f << "language=" << language_name(s.language) << "\n";
    f << "menu_pause=" << (s.menu_pause ? 1 : 0) << "\n";
#ifndef __ANDROID__
    f << "minimap=" << (s.minimap ? 1 : 0) << "\n";
    if (s.map_place.custom) f << "minimap_place=" << ntr::minimap::format(s.map_place) << "\n";
#endif
    if (s.dev) f << "dev=1\n";  // (developer only: written back only when set)
}

ntr::VideoSettings video_for(const Settings& s) {
    ntr::VideoSettings v;
    v.renderer = !s.gpu ? ntr::Renderer::Software : s.compute ? ntr::Renderer::Compute : ntr::Renderer::OpenGL;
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
    v.hud_sides = v.hud_edges;       // (as Phantom Hourglass: a HUD piece moved out keeps its place under a dialogue box,
                                     // the bands' clusters go to their side, a bar sliding out stays with the Menu button)
    v.hud_profile.menu_bar_right = true;    // (the Menu button at the right)
    v.hud_profile.hanging_from_top = true;  // (the train's horn cord)
    v.wide_follow_scene = true;  // (the game sets its full-screen viewport once per scene)
    v.texture_smoothing = s.textures == 1 ? ntr::TextureSmoothing::Smooth
                          : s.textures == 2 ? ntr::TextureSmoothing::Sharp
                          : s.textures == 3 ? ntr::TextureSmoothing::Xbr : ntr::TextureSmoothing::Off;
    v.better_polygons = (s.fixes & 1) != 0;  // (seams between polygons in upscaled 3D)
    v.stable_textures = (s.fixes & 2) != 0;  // (textures the DS bends with the view, smeared)
    v.interpolate = s.interp;  // (all renderers: the 3D's matrices are blended before it is drawn)
    return v;
}

// ---- --input-script: scripted input and screenshots for unattended tests --------------------------------------------
//   <frame> press A+Up [frames]   <frame> touch x,y [frames]   <frame> blow [frames]   <frame> shot file.png
//   <frame> shout [frames]   <frame> lid [frames]   (the lid closed for that many frames, default 30, then open)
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
    bool lid = false;  // the lid closed for `frames` frames (ntr::pulse_lid_close)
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
        } else if (cmd == "lid") {
            s.lid = true;
            s.frames = ntr::kLidPulseFrames;
            uint64_t frames;
            if (ss >> frames) s.frames = frames;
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
    bool europe = false;  // a BKIP (Europe) ROM: the menu also offers German and Italian
    bool rom_patched = false;  // a game built from a D-pad patched ROM: its own code plays Link (no Button actions)
    // Input, written by the main thread.
    std::atomic<uint32_t> held{0};
    std::atomic<uint32_t> pressed{0};  // went down since the game thread last took them (taps shorter than a frame)
    std::atomic<bool> touching{false};
    std::atomic<int> touch_x{0}, touch_y{0};
    std::atomic<bool> fast_forward{false};
    std::atomic<bool> blow{false};  // the player's "blow into the mic" input is held
    std::atomic<bool> blow_sample{false};
    std::atomic<bool> shout{false};  // the player's "shout into the mic" input is held (not a blow)
    std::atomic<bool> stick_on{false};       // the analog stick moves Link (st_stick.hpp)
    std::atomic<int> stick_x{0}, stick_y{0};  // where it is, -1000..1000 (y down)
    std::atomic<bool> pad_play{false};       // Button actions (st_actions.hpp): on, and the ROM not patched
    std::atomic<int> pointer_stick_x{0}, pointer_stick_y{0};  // the stick for the pointer (always, -1000..1000)
    // Vehicle controls (vehicle_input.hpp): the pads' other axes and the mouse's motion, read for the vehicle modules.
    std::atomic<int> right_x{0}, right_y{0};      // right stick, -1000..1000 (y down): the farthest pushed of every pad
    std::atomic<int> trigger_l{0}, trigger_r{0};  // 0..1000, the farthest pulled
    std::atomic<int> mouse_dx{0}, mouse_dy{0};    // relative mouse motion not yet taken by the game thread, 1/256 px
    std::atomic<bool> mouse_right{false};         // the right mouse button held (the mouse turns the train's view then)
    std::atomic<int> train{7};                    // the Train controls settings (Settings::train)
    std::atomic<uint32_t> train_buttons{0};       // the train's actions held (VehicleButton bits; the main loop, by train_map)
    ntr::VehicleTouchLink vtouch;                 // the vehicle's touch zones: the main loop's fingers (touch_zones.hpp)
    // Button actions' pointer is up (st_actions.hpp): with the top screen alone shown, the touch screen is shown
    // instead meanwhile (the pointer is there), and the top one again after - one screen, a controller, the whole game.
    std::atomic<bool> pointer_shown{false};
    // The item-aware aiming (item_aim.hpp) is on: the mouse aims and its buttons are the item's (not the stylus; a
    // finger still is). Where it is over the touch screen (DS pixels x16, widescreen margins included) and its buttons.
    std::atomic<bool> aim_active{false};
    std::atomic<int> aim_mouse_x{0}, aim_mouse_y{0};
    std::atomic<bool> aim_mouse_valid{false}, aim_mouse_l{false}, aim_mouse_r{false};
    std::atomic<bool> flute_active{false};
    std::atomic<int> flute_pipe{-1};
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
#ifndef __ANDROID__
    ntr::Menu menu;            // (a copy of the main thread's, for the game thread to draw)
    int menu_flute_song = 0;   // (its "Play a song" row: the song chosen)
    // The menu's pictures from the ROM (rom_art.hpp), read once at start; the game thread uploads them.
    ntr::MenuPictures menu_pictures;
    std::string rom_name;      // ("USA (BKIE)": the menu's Info tab)
#endif
    bool video_dirty = false;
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
    // The menu's developer rows (the test states, debug: dev_menu.hpp) as the main thread last built them: the game
    // thread draws the menu from its own state, which has none of them.
#ifndef __ANDROID__
    std::mutex dev_menu_mutex;
    ntr::MenuState dev_menu{};
#endif
    // Developer debug: the overlay and its fixed lines (ROM, build), the speed, the pause and frame advance.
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

    // The game was started again (the dev sandbox turned on or off): nothing of the game before is under way.
    void restarted() {
        save_slot_ = load_slot_ = 0;
        resume_pending_ = false;
        have_last_ = false;
        st::hd_text_reset();
    }

    bool on_frame(const ntr::Frame& frame) override {
        const uint64_t f = ++frames_;
        last_ = frame;
        have_last_ = true;
        if (frame.top && frame.bottom) {
            std::lock_guard<std::mutex> lock(s_.frame_mutex);
            std::memcpy(s_.frame.data(), frame.top, sizeof(uint32_t) * kW * kH);
            std::memcpy(s_.frame.data() + kW * kH, frame.bottom, sizeof(uint32_t) * kW * kH);
            s_.frame_new = true;
        }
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
        bool shout = live && s_.shout.load();
        // (a script's steps first, as in Phantom Hourglass: its buttons drive Button actions as a player's would)
        bool quit = false;
        for (const ScriptStep& st : script_) {
            if (st.frame == f) {
                if (st.quit) quit = true;
                if (st.sandbox) s_.sandbox_req = st.sandbox;
                if (st.dev_state) s_.dev_state_req = st.dev_state;
                if (!st.shot.empty()) shot(st.shot);
                if (st.save_slot) s_.state_save = st.save_slot;
                if (st.lid) ntr::pulse_lid_close(int(std::min<uint64_t>(st.frames, 36000)));
                if (st.load_slot) s_.state_load = st.load_slot;
            }
            if (f >= st.frame && f < st.frame + st.frames) {
                held |= st.buttons;
                if (f == st.frame) pressed |= st.buttons;
                if (st.tx >= 0) touching = true, tx = st.tx, ty = st.ty;
                if (st.blow) blow = true;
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
        // Button actions (st_actions.hpp): the game's own code reads the player's buttons where it reads the stylus
        // (st_pad.cpp, st::set_buttons below); the game itself no longer sees them as buttons, but for Select's
        // screens (Layout). Where Link cannot move (the game's screens, a conversation, the train), the pointer on the
        // touch screen. (In scripted runs too, as in Phantom Hourglass: a script's buttons drive it; the stick only
        // when live.)
        const bool link_free = st::link_free_frame();
        const bool pad_play = s_.pad_play.load();
        // (the Item hold setting's Toggle: a press of L or R keeps it held for the game until pressed again)
        hold_.step(live && pad_play && s_.item_hold.load() == 1, link_free, ntr::KeyL | ntr::KeyR, held, pressed);
        // The controller's pointer (pointer.hpp): a stylus, on any ROM and with or without Button actions. Up by
        // itself where Link cannot move (the game's screens, a conversation, the train), not in a cutscene (nothing
        // to touch); the right stick brings it up anywhere, a cutscene too (not on the train: there it is the
        // camera's).
        const bool cutscene = in_cutscene(link_free);
        if (st::pad_debug()) {  // (checking the cutscene signals in game: pad-debug.txt)
            uint32_t vptr = 0;
            const int state = link_state(vptr);
            static const char* const kNames[] = {"other", "demo 1", "demo 2", "demo 3 (talk)", "demo 4 (talk)",
                                                 "scene change"};
            if (cutscene != last_cutscene_ || vptr != last_link_vptr_)
                std::fprintf(stderr, "pad: cutscene %s, Link's state %s (vtable %08x), free %d (frame %llu)\n",
                             cutscene ? "on" : "off", kNames[state], vptr, int(link_free), (unsigned long long)f);
            last_link_vptr_ = vptr;
        }
        last_cutscene_ = cutscene;
        // (L or R held: an item held ready - its pointer starts on Link; B is the item's then, not the back arrow)
        const bool item = pad_play && link_free && (held & (ntr::KeyL | ntr::KeyR));
        // (the Controls setting: Touch never uses the pointer; Controller always shows it)
        const int mode = s_.pad_mode.load();
        // (Auto: only while a controller is connected - with none, the on-screen buttons and touch alone, as in Touch;
        // the pointer, hidden, would otherwise still take the on-screen A and D-pad)
        const bool pointer_on = mode == 1 || (mode == 0 && s_.pad_connected.load());
        // Item-aware aiming (item_aim.hpp, st_aim.hpp): the item held ready used its own way, by the gamepad or the
        // mouse, instead of the pointer - unless the setting is Classic, the Controls are Touch, or the item has no
        // way of its own (then the pointer, as before).
        uint32_t loaded[st::actions::kOverlaySlots];
        for (int i = 0; i < st::actions::kOverlaySlots; i++)
            loaded[i] = rt_->peek32(st::addresses().overlay_manager + 4u * uint32_t(i));
        const ntr::AimCtx actx = st::aim::context([this](uint32_t a) { return rt_->peek32(a); }, held,
                                                  pad_play && link_free, loaded, st::actions::kOverlaySlots);
        const bool aiming = item && mode != 2 && s_.aim_mode.load() == 0 && ntr::ItemAim::supports(actx.profile);
        if (st::pad_debug()) {
            const std::string line = st::aim::debug_text() + " profile " + ntr::aim_profile_name(actx.profile) +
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
            if (int lx = 0, ly = 0; st::link_on_screen(lx, ly)) pointer_.place(float(lx), float(ly));
        // The screen (st_actions.hpp, screen_of): on the train B touches nothing (the corner is "Route" there); on
        // the Spirit Flute Left / Right (or the stick) slide the flute, and L, R or X blows (X: else the spin attack).
        // (the flute's overlay stays loaded after the flute is put away: its screen only while the flute's update runs)
        const bool flute_out = st::flute_frame();
        st::actions::Screen screen = st::actions::screen_of(loaded, st::actions::kOverlaySlots);
        if (screen == st::actions::Screen::Flute && !flute_out) screen = st::actions::Screen::Other;
        if (screen != last_screen_ && st::pad_debug())
            std::fprintf(stderr, "pad: screen %d (frame %llu)\n", int(screen), (unsigned long long)f);
        last_screen_ = screen;
        const bool flute_active = screen == st::actions::Screen::Flute;
        s_.flute_active.store(flute_active);
        ntr::pad::flute_active.store(flute_active);
        const bool train = screen == st::actions::Screen::Train;
        // The train's controls (st_train.hpp): on the train the train's own buttons and keys (train_map: by default the
        // D-pad and X) are the lever, the switch and the whistle, not the pointer's (the stick still moves it: A taps
        // there, the cannon), nor the game's (a D-pad patched ROM's own code opens the rail map on Left). With or
        // without Button actions, a patched ROM too. (the main loop sends them as train_buttons, vehicle_binds.hpp)
        const bool train_on = (s_.train.load() & 1) && screen == st::actions::Screen::Train;
        ntr::pad::vehicle_mode.store(int(train_on ? ntr::VehicleMode::Train : ntr::VehicleMode::None));
        uint32_t train_buttons = train_on ? s_.train_buttons.load() : 0;
        // A conversation: Link talking (PlayerDemo 3 or 4), or text on the train, with a text box shown - and no map
        // open (the map drawing or the world map: the touch screen is played there). The pointer stays away then, as
        // in a cutscene; the choice selector has its messages and choices.
        // (on the train only a message's box counts, as wide as the screen nearly: not the train's own labels)
        bool dialogue = false, talking = false;  // (talking: Link in his talk states, words shown or not)
        if (!link_free) {
            bool text = false, message = false;
            for (int layer = 0; layer < 2; layer++) {
                std::vector<st::TextBox> shown;
                st::text_boxes(layer, shown);
                for (const st::TextBox& b : shown) text = true, message |= b.x1 - b.x0 >= 160.0f;
            }
            uint32_t vptr = 0;
            const int state = link_state(vptr);
            talking = (state == kDemo3 || state == kDemo4) && !map_open();
            dialogue = text && (talking || (train && message)) && !map_open();
        }
        if (dialogue != last_dialogue_ && st::pad_debug())
            std::fprintf(stderr, "pad: dialogue %s (frame %llu)\n", dialogue ? "on" : "off", (unsigned long long)f);
        last_dialogue_ = dialogue;
        const int wide_extra = s_.wide_extra.load();
        const int wide_layer = s_.wide_layer.load();
        const int bot_extra = wide_layer != 0 ? wide_extra : 0;
        const bool flute = pointer_.shown() && flute_active;
        float stick_x = live ? float(s_.pointer_stick_x.load()) / 1000.0f : 0.0f;
        float stick_y = live ? float(s_.pointer_stick_y.load()) / 1000.0f : 0.0f;
        // The selector for a conversation's choices (choice_select.hpp): with a controller, Up / Down (the D-pad or
        // the stick) highlight an answer and A chooses it - the game sees a tap on it. In a conversation or a
        // cutscene, the answers on the touch screen and the question shown too (another text box). Its keys are neither the
        // pointer's nor the game's meanwhile; the pointer stays for the rest (B, the right stick). In a cutscene or an
        // event, where the pointer stays away, A also turns a message's page (a tap on it: Button actions keep A from
        // the game). A finger or the mouse on the touch screen still comes first.
        {
            std::vector<ntr::ChoiceBox> answers;
            ntr::ChoiceBox page;
            bool turn_page = false;
            if (pointer_on && s_.choice_select.load() && (dialogue || cutscene) && !flute_active) {
                // (the answers: their own boxes - bubbles - or lines of one box beside the question's)
                std::vector<st::TextBox> top, bottom, bottom_lines;
                st::text_boxes(0, top);
                st::text_boxes(1, bottom);
                st::text_lines(1, bottom_lines);
                std::vector<ntr::ChoiceBox> boxes, lines;
                for (const st::TextBox& b : bottom) boxes.push_back({b.x0, b.y0, b.x1, b.y1});
                for (const st::TextBox& b : bottom_lines) lines.push_back({b.x0, b.y0, b.x1, b.y1});
                answers = ntr::find_answers(boxes, lines, int(top.size()), true);
                // (answers up on the train: the lever's buttons are the selector's Up / Down, not the lever's)
                if (train_on && !answers.empty()) {
                    uint32_t keys = 0;
                    if (train_buttons & ntr::kVbGearUp) keys |= ntr::KeyUp;
                    if (train_buttons & ntr::kVbGearDown) keys |= ntr::KeyDown;
                    held |= keys, pressed |= keys & ~train_choice_keys_;
                    train_choice_keys_ = keys;
                    train_buttons &= ~(ntr::kVbGearUp | ntr::kVbGearDown);
                } else {
                    train_choice_keys_ = 0;
                }
                // (A turns the page only with no pointer up: the pointer brought up by the right stick taps where
                // it is - a shop's wares, a map - and its A is its own)
                if ((cutscene || dialogue) && (!bottom.empty() || !top.empty()) && !pointer_.shown())
                    page = ntr::message_box(boxes), turn_page = true;
                if (st::pad_debug()) log_choices(boxes, lines, answers, f);
            } else {
                last_choice_boxes_ = last_choice_lines_ = last_choice_answers_ = 0;
                train_choice_keys_ = 0;
            }
            choice_ = choice_sel_.step(answers, held, pressed, stick_x, stick_y, turn_page ? &page : nullptr);
            held &= ~choice_.keys, pressed &= ~choice_.keys;
            if (choice_.active) stick_x = stick_y = 0.0f, vraw_.lx = vraw_.ly = 0.0f;
        }
        constexpr uint32_t kLeftRight = ntr::KeyLeft | ntr::KeyRight;
        ntr::Pointer::Input pin;
        // Scenes are the choice selector's (Choices with D-pad on): no pointer in a cutscene or a conversation, nor in
        // the moments around them where Link still cannot move (between two pages, a conversation's last words, the
        // frames before he is free again). It comes up by itself only once Link has been held a moment with no
        // scene (a game screen: the menu, the map, the Collection), or at once with an item out, or the right stick.
        const bool scene = (cutscene || dialogue || talking) && (cutscene || s_.choice_select.load());
        scene_quiet_ = scene || link_free ? 0 : std::min(scene_quiet_ + 1, kSceneSettle);
        // After a scene it waits for the player: hidden until the D-pad or the stick is pushed (a scene the checks
        // above do not know - the train pulling out of a station - is played on with no pointer in the way).
        if (scene && s_.choice_select.load()) scene_wait_ = true;
        else if ((pressed & ntr::Pointer::kDpad) || std::hypot(stick_x, stick_y) > 0.5f || link_free || item)
            scene_wait_ = false;
        const bool settled = !s_.choice_select.load() || (scene_quiet_ >= kSceneSettle && !scene_wait_);
        pin.needed = pointer_on && !scene && ((!link_free && settled) || (item && !aiming));
        pin.can_summon = pointer_on && live && !train && !aiming;  // (aiming: the right stick is the item's)
        pin.held = flute ? held & ~kLeftRight : held, pin.pressed = pressed;
        pin.item = item || (pad_play && train), pin.wide_extra = bot_extra;
        if (!flute) pin.stick_x = stick_x, pin.stick_y = stick_y;
        if (live && !train) pin.right_x = float(s_.right_x.load()) / 1000.0f, pin.right_y = float(s_.right_y.load()) / 1000.0f;
        pointer_.set_speed(s_.pointer_speed.load());
        const bool was_pointing = pointer_.shown();
        const st::actions::Pointer::Touch pt = pointer_.step(pin);
        const bool pointing = pointer_.shown();
        // (B put the pointer away: that B is not also the sword's)
        if (was_pointing && !pointing && (pressed & ntr::KeyB)) held &= ~ntr::KeyB, pressed &= ~ntr::KeyB;
        if (pointing != was_pointing && st::pad_debug())
            std::fprintf(stderr, "pad: pointer %s%s (frame %llu)\n", pointing ? "on" : "off",
                         pointer_.summoned() ? " (right stick)" : "", (unsigned long long)f);
        const st::actions::Pointer::Touch ft = flute ? flute_.step(held, stick_x) : st::actions::Pointer::Touch{};
        if (flute && (held & (ntr::KeyL | ntr::KeyR | ntr::KeyX))) blow = true;  // (R3 blows anywhere: the main loop)
        st::set_pad_active(pad_play && !pointing);
        st::set_pad_play(pad_play);
        s_.pointer_shown = pointer_.visible(pointer_on) || aiming;
        if (ft.on && !touching) touching = true, tx = ft.x, ty = ft.y;
        if (choice_.touch && !touching) touching = true, tx = choice_.x, ty = choice_.y;  // (DS pixels already)
        bool aim_touch = false;  // (the touch is the aiming's: Link may still walk, if the item lets him)
        if (aim.touch.on && !touching) touching = aim_touch = true, tx = aim.touch.x, ty = aim.touch.y;
        if (aim.blow) blow_sample = true;
        if (pt.on && !touching) {
            int px = pt.x;
            if (!pt.is_ds && wide_layer == 1 && wide_extra > 0) {  // (a moved HUD button: where the game has it)
                std::lock_guard<std::mutex> lock(s_.hud_mutex);
                px = ntr::unmove_hud_x(pt.x, pt.y, s_.hud.data(), s_.hud_count);
            }
            int py = pt.y;
            // (on the train, the cannon's reticle on the view: kept off the edges where a held touch turns the view,
            // along the line from Link toward it - vehicle_input.hpp; a HUD button moved out for widescreen is still
            // touched where the game has it)
            if (train_on && !pt.is_ds && px == pt.x) {
                int lx = 128, ly = 120;
                st::link_on_screen(lx, ly);
                const int sx = px, sy = py;
                ntr::edge_safe_touch(float(lx), float(ly), float(sx), float(sy), px, py);
                if ((px != sx || py != sy) && st::pad_debug() && (pressed & ntr::KeyA))
                    std::fprintf(stderr, "pad: train reticle %d,%d -> touch %d,%d (frame %llu)\n", sx, sy, px, py,
                                 (unsigned long long)f);
            }
            touching = true, tx = std::clamp(px, 0, 255), ty = py;
        }
        if (train_on) {
            vraw_.buttons |= train_buttons;
            if (!vraw_.mouse_right) vraw_.mouse_dx = vraw_.mouse_dy = 0;  // (the mouse turns the view only with its right button)
            if (live) s_.vtouch.take(vraw_);  // (the touch zones: the rail, the buttons, the view's taps and drags)
            const ntr::VehicleIntent in = vehicle_.blend(vraw_, 1.0f / 60.0f);
            const st::train::Readback rb =
                st::train::read(st::train::release_addresses(), [this](uint32_t a) { return rt_->peek32(a); });
            const int opts = s_.train.load();
            train_.options().reverse_detent = (opts & 2) != 0;
            train_.options().queued_switches = (opts & 4) != 0;
            ntr::TouchPoint look;
            train_.step(in, rb, seq_, look);
            if (look.on && !touching) touching = true, tx = look.x, ty = look.y;
            if ((rb.valid != train_readback_ || !on_train_ || f % 60 == 0) && st::pad_debug()) {
                const st::train::Addresses& ta = st::train::release_addresses();
                const uint32_t tobj = ta.train_ptr ? rt_->peek32(ta.train_ptr) : 0, ctrl = tobj + ta.ctrl_offset;
                std::fprintf(stderr, "pad: train read back %s (frame %llu; train %08x, +0C %08x, gear %d, target %d)\n",
                             rb.valid ? "on" : "off", (unsigned long long)f, tobj,
                             ta.train_ptr ? rt_->peek32(ctrl + 0x0C) : 0u, rb.gear, train_.target());
            }
            train_readback_ = rb.valid;
            train_hud_ = train_.hud();
            on_train_ = true;
        } else if (on_train_) {  // (off the train, or its controls turned off: the next trip starts afresh)
            train_.reset();
            vehicle_.reset();
            seq_.cancel();
            on_train_ = train_readback_ = false;
        }
        st::set_flute_auto_duet(ntr::pad::flute_auto_duet.load());
        st::duet_frame();
        const int req_song = ntr::pad::flute_song.exchange(-1);
        if (flute_active) {
            if (req_song >= 0) flute_.start_song(req_song);
            if (touching) {
                flute_.stop_song();
                st::set_flute_override(-1, false);
            } else {
                const auto pr = flute_.step_pipe(live ? s_.flute_pipe.load() : -1);
                st::set_flute_override(pr.pipe, pr.blow);
                if (pr.blow) blow_sample = true;
            }
        } else {
            st::set_flute_override(-1, false);
            st::clear_duet_override();
            flute_.reset();
        }
        // The analog stick (st_stick.hpp: the game's code reads it this frame); a finger on the touch screen comes first.
        // The hooks get it with the buttons, its direction among them (st::set_buttons, as Phantom Hourglass's
        // padhooks): the D-pad's moves decide from a direction held whether Link moves at all, the stick then the
        // exact way and speed. Without Button actions (a patched ROM: the patch's own code reads the game's D-pad)
        // the game gets that direction itself.
        if (live && s_.stick_on.load() && (!touching || aim_touch) && !pointing && !aim.suppress_move) {
            const float sx = float(s_.stick_x.load()) / 1000.0f, sy = float(s_.stick_y.load()) / 1000.0f;
            st::set_stick(sx, sy);
            if (!pad_play) held |= st::stick_dpad(sx, sy);
        } else {
            st::set_stick(0.0f, 0.0f);
        }
        // The hooks get the player's buttons, then the game what Layout leaves it. (Aiming: A and B are the item's,
        // not Link's.)
        constexpr uint32_t kItemKeys = ntr::KeyA | ntr::KeyB;
        st::set_buttons(aiming ? held & ~kItemKeys : held, aiming ? pressed & ~kItemKeys : pressed);
        if (pad_play) play_.step(held, pressed);
        else play_.reset();
        // (the pointer up: the game does not also see its buttons - Button actions' Layout already takes them away)
        if (pointing && !pad_play) held &= ~ntr::Pointer::kKeys, pressed &= ~ntr::Pointer::kKeys;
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
        // (developer: where Link is, for the debug overlay; dev_menu.hpp)
        ntr::game::dev_tools()->frame([this](uint32_t a) { return rt_->peek32(a); });
        if (blow != last_blow_ && st::pad_debug()) std::fprintf(stderr, "pad: blow %s\n", blow ? "on" : "off");
        last_blow_ = blow;
        if (shout != last_shout_ && st::pad_debug()) std::fprintf(stderr, "pad: shout %s\n", shout ? "on" : "off");
        last_shout_ = shout;
        ntr::set_mic_blow(blow);
        ntr::set_mic_sample(blow_sample);
        ntr::set_mic_shout(shout);  // (a shout comes first: the engine plays nothing else with it)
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
            for (const char* ext : {"state", "png", "txt", "hdtext"}) fs::remove(slot_file(s_.state_dir, kResumeSlot, ext), ec);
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
        // The HD text shown in its boxes (never drawn into the DS's memory: st_text.hpp), beside the state.
        write_file_atomic(slot_file(s_.state_dir, slot, "hdtext"), st::hd_text_save());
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
        if (ok) {
            st::hd_text_reset();
            if (!load_hd_text_.empty()) st::hd_text_restore(load_hd_text_);
        }
        load_hd_text_.clear();
        std::string why = error;
#ifdef ST_PC_SETUP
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
    // Button actions' pointer (st_actions.hpp), on the touch screen drawn at `bottom` (`extra`: its wide pixels each
    // side): a ring with a dot, dark edged (aim_hud.hpp). While the choice selector is up (choice_select.hpp), its highlight on the
    // answer instead (`moves`: the HUD clusters the widescreen moved).
    void draw_pointer(const ntr::Rect& bottom, int extra, const ntr::HudMove* moves = nullptr, int count = 0) {
        if (ntr::ChoiceBox b; choice_.active && choice_sel_.highlighted(b)) {
            ntr::HighlightRect rects[ntr::kHighlightRects];
            const int n = ntr::choice_highlight(b, bottom, extra, rects, moves, count);
            for (int i = 0; i < n; i++) gl_->fill(rects[i].r, rects[i].argb);
            return;
        }
        if (aim_active_) return ntr::draw_aim_hud(*gl_, bottom, extra, aim_hud_);  // (the item-aware aiming's marks)
        if (!s_.pointer_shown.load()) return;
        ntr::draw_reticle(*gl_, bottom, extra, pointer_.x(), pointer_.y());
    }

    // The vehicle's touch controls (touch_zones.hpp), as the main loop laid them out for the fingers: the train's
    // throttle rail (its lit notch the gear), the whistle, the switch's arrows.
    void draw_vehicle_zones() {
        ntr::VehicleDraw d;
        if (!s_.vtouch.drawn(d)) return;
        ntr::draw_vehicle_layout(
            d, on_train_ ? train_hud_.gear + 1 : -1, [this](const ntr::Rect& r, uint32_t argb) { gl_->fill(r, argb); },
            [this](float x, float y, float size, const std::string& s, uint32_t argb) { gl_->text(x, y, size, s, argb); });
    }

    // A save state of the frame being shown: its picture now, the state itself when the game gives a moment.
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
        load_hd_text_ = read_file(slot_file(s_.state_dir, slot, "hdtext"));  // (none for a state from before HD text)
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

    // A developer test state (teststates/, or --load-state): any file, not a slot (with its HD text, if beside it).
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
        fs::path hd = file;
        load_hd_text_ = read_file(hd.replace_extension(".hdtext"));
        std::fprintf(stderr, "state: loading test state %s (%zu KB)\n", file.string().c_str(), data.size() / 1024);
        rt_->request_load_state(std::move(data));
    }

    // Both screens of the frame being shown, stacked (at the renderer's resolution).
    void screens(std::vector<uint32_t>& pixels, int& w, int& h) {
        if (gl_ && have_last_ && gl_->read_screens(last_, pixels, w, h)) return;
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

    // Shows the frame (and the FPS counter, a note, the PC's menu) and applies a renderer change asked for in the menu.
    void draw(const ntr::Frame& frame, bool count_game_frame = true) {
        Settings view;
        bool menu_open, video_dirty;
#ifndef __ANDROID__
        ntr::Menu menu;
#endif
        {
            std::lock_guard<std::mutex> lock(s_.view_mutex);
            view = s_.view;
            menu_open = s_.menu_open;
#ifndef __ANDROID__
            menu = s_.menu;
#endif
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
            const ntr::VideoSettings vs = video_for(view);
            st::set_wide_extra(vs.wide_extra);
            rt_->set_video(vs);
            video_asked_ = frames_;
        }
        if (!gl_->can_display(frame)) {
            if (!s_.gpu_failed.exchange(true)) {
                std::fprintf(stderr, "video: Android renderer resources were lost; using software renderer for this run\n");
                rt_->set_video(ntr::VideoSettings{});
            }
            return;
        }
        // A GPU renderer that could not start falls back to software: say so in the menu. (The runtime switches
        // between frames, so until a couple of frames after a change it still reports the renderer it had.)
        if (view.gpu && rt_->video().renderer == ntr::Renderer::Software && frames_ > video_asked_ + 2)
            s_.gpu_failed = true;
        if (frames_ > video_asked_ + 2)
            s_.compute_failed = view.gpu && view.compute && rt_->video().renderer == ntr::Renderer::OpenGL;

        // Two-screen 3D: some scenes (Zelda in the Tower of Spirits) draw their 3D on both screens, the top one frame
        // and the bottom the next, engine A moving between them (POWCNT1); each screen meanwhile shows engine B's copy
        // of its last picture (display capture), which is 256 pixels wide. In widescreen each screen then went from
        // the wide picture to a 4:3 one with black sides every frame, and the layout with it: a shaking, narrow scene.
        // While engine A changes screens every frame, each screen shows engine A's own (wide) picture from the frame
        // it was last there, kept by the presenter, and both screens are wide.
        const int extra = view.wide ? frame.wide_extra : 0;  // (0 until the renderer has made the change)
        const bool moved = last_wide_layer_ >= 0 && frame.wide_layer != last_wide_layer_;
        last_wide_layer_ = frame.wide_layer;
        dual_run_ = moved ? std::min(dual_run_ + 1, 1000) : 0;
        dual_still_ = moved ? 0 : std::min(dual_still_ + 1, 1000);
        dual_3d_ = extra > 0 && frame.gl_texture && (dual_run_ >= 4 || (dual_3d_ && dual_still_ < 3));
        st::set_dual_screen_3d(dual_3d_);
        ffcc_join_screens = dual_3d_ ? 1 : 0;  // (closes the gap the game leaves between the two halves: third_party)
        if (extra > 0 && frame.gl_texture && (moved || dual_3d_)) gl_->hold_wide(frame);
        const auto layer_wide = [&](int layer) { return extra > 0 && (dual_3d_ || layer == frame.wide_layer); };
        const auto layer_held = [&](int layer) { return dual_3d_ && layer != frame.wide_layer; };

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        s_.wide_extra = extra;
        s_.wide_layer = dual_3d_ ? 2 : frame.wide_layer;
        std::array<ntr::HudMove, 32> frame_hud{};
        int frame_hud_count = 0;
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
        // A second display (dual-screen handhelds, second_display.hpp): one screen there, the other in the window,
        // whatever the layout asked for. Drawn first, into its own EGL surface; then SDL's window is current again.
        ntr::Views v;
        int second_w = 0, second_h = 0;
        const bool two_displays = ntr::second::begin(second_w, second_h);
        bool flute_single = false;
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
            if (sl == 1)
                draw_pointer(d.second, layer_wide(1) ? extra : 0, hud_here ? frame_hud.data() : nullptr,
                             hud_here ? frame_hud_count : 0);
            ntr::second::end();
        } else {
            const Layout shown = view.layout == Layout::Top && s_.pointer_shown.load() ? Layout::Bottom : view.layout;
            flute_single = s_.flute_active.load() && (ntr::pad::flute_single.load() != 0) && shown != Layout::Both &&
                           !dual_3d_;
            if (flute_single)
                v = ntr::compute_flute_views(float(w), float(h), false, extra, frame.wide_layer);
            else
                v = ntr::compute_views(float(w), float(h), shown, false, extra, dual_3d_ ? 2 : frame.wide_layer);
        }
        gl_->begin(w, h);
        const float ui = std::max(1.0f, SDL_GetWindowDisplayScale(window_));
        if (v.top_shown) {
            gl_->screen(frame, 0, v.top, view.smooth, extra > 0, layer_held(0));
            const bool hud_top = extra > 0 && frame.wide_layer == 0;
            gl_->draw_hd_text(0, v.top, layer_wide(0) ? extra : 0, hud_top ? frame_hud.data() : nullptr,
                              hud_top ? frame_hud_count : 0);
        }
        if (v.bottom_shown) {
            gl_->screen(frame, 1, v.bottom, view.smooth, extra > 0, layer_held(1),
                        flute_single ? ntr::kFluteCropV0 : 0.0f, 1.0f);
            const bool hud_bot = extra > 0 && frame.wide_layer == 1;
            if (!flute_single) {
                gl_->draw_hd_text(1, v.bottom, layer_wide(1) ? extra : 0, hud_bot ? frame_hud.data() : nullptr,
                                  hud_bot ? frame_hud_count : 0);
            } else {  // (the flute's view shows the screen's lower part: its text placed on the whole screen, clipped)
                const float px = v.bottom.h / float(192 - ntr::kFluteCropY);  // (one DS line, in pixels)
                const ntr::Rect whole{v.bottom.x, v.bottom.y - float(ntr::kFluteCropY) * px, v.bottom.w, 192.0f * px};
                gl_->draw_hd_text(1, whole, layer_wide(1) ? extra : 0, hud_bot ? frame_hud.data() : nullptr,
                                  hud_bot ? frame_hud_count : 0, &v.bottom);
            }
            if (!v.top_shown && view.subtitles) {
                gl_->draw_top_subtitles_on_bottom(v.bottom, layer_wide(1) ? extra : 0, ui);
            }
            if (!flute_single)
                draw_pointer(v.bottom, layer_wide(1) ? extra : 0, hud_bot ? frame_hud.data() : nullptr,
                             hud_bot ? frame_hud_count : 0);
            if (!flute_single) draw_vehicle_zones();
        }
        // The minimap: the screen not shown, small, where the phone's pad put it (ntr::pad::map_*), like a game's
        // corner map. The same picture as that screen would show, kept to its own shape inside the rectangle.
        // (Hidden while the game shows no HUD for half a second: cutscenes. DsPad hides its frame too. But Spirit Tracks
        // slides its Menu button away while Link moves, so while the player moves him, by the stick, the D-pad or the
        // touch screen, and for a second after, a missing HUD is not a cutscene: the minimap stayed hidden while running.)
        // (A touch counts only when held a quarter second, as when the stylus walks Link: a tap that moves a cutscene's
        // text on does not bring the minimap back.)
        map_touch_frames_ = s_.touching.load() ? std::min(map_touch_frames_ + 1, 1000) : 0;
        const bool moving = map_touch_frames_ >= 15 || std::abs(s_.stick_x.load()) > 150 || std::abs(s_.stick_y.load()) > 150 ||
                            (s_.held.load() & (ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight)) != 0;
        map_input_quiet_ = moving ? 0 : std::min(map_input_quiet_ + 1, 1000);
        // (PC: the edit mode keeps it shown, map_hot 2: it cannot vanish while it is moved. The phone never sets it.)
        const bool map_editing = ntr::pad::map_hot.load() == 2;
        const bool map_off = frame.hud_absent >= 30 && map_input_quiet_ >= 60 && !map_editing;
        ntr::pad::map_hidden.store(map_off || dual_3d_ || two_displays || flute_single);  // (two displays: each shows its screen)  // (two-screen 3D: both screens are shown, joined)
        if (!flute_single && v.top_shown != v.bottom_shown && !two_displays && ntr::pad::map_w.load() > 0 && ntr::pad::map_h.load() > 0 && !map_off) {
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
                std::vector<st::TextBox> boxes;
                st::text_boxes(main_layer, boxes);
                float bottom = r.y + r.h;
                for (const st::TextBox& b : boxes) {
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
        // `ui` is already computed above for subtitle scaling.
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
        if (s_.sandboxed.load()) {  // Developer: the game is on the sandbox's save, not the player's (always shown)
            const char* const label = "DEV SANDBOX SAVE";
            const float size = 12 * ui, bw = size * float(std::strlen(label)) + 12 * ui, bh = size + 8 * ui;
            const float bx = (float(w) - bw) / 2, by = 6 * ui;  // (top centre: the phone's buttons are in the corners)
            gl_->fill({bx, by, bw, bh}, 0xE0A03000u);
            gl_->text(bx + 6 * ui, by + 4 * ui, size, label, 0xFFFFFFFFu);
        }
        if (s_.debug_overlay.load()) {  // Developer: live info, top left of the window, and the wide screen outlined
            const char* const renderers[] = {"Software", "Compute", "OpenGL"};
            const char* const wides[] = {"", "16:9", "21:9", "16:10"};
            const char* const speeds[] = {"1x", "2x", "4x", "max"};
            char line[160];
            std::vector<std::string> lines;
            std::snprintf(line, sizeof line, "%s %dx  wide %s  layer %s", renderers[!view.gpu ? 0 : view.compute ? 1 : 2],
                          view.gpu ? view.scale : 1, extra > 0 ? wides[std::clamp(view.wide_mode, 1, 3)] : "off",
                          !extra ? "-" : frame.wide_layer == 0 ? "top" : "bottom");
            lines.push_back(line);
            std::snprintf(line, sizeof line, "%d.%d fps  frame %.1f ms  game %.1f ms  speed %s%s", ntr::pad::game_fps10.load() / 10,
                          ntr::pad::game_fps10.load() % 10, debug_total_ms_, debug_game_ms_, speeds[std::clamp(s_.debug_speed.load(), 0, 3)],
                          s_.debug_hold.load() ? "  PAUSED" : "");
            lines.push_back(line);
            ntr::game::dev_tools()->overlay_lines(lines);  // (the game's own lines, st_dev.cpp)
            lines.push_back(s_.debug_about);
            ntr::dev::draw_overlay(*gl_, lines, float(w), float(h), ui);  // (wrapped to fit the window)
            const auto outline = [&](const ntr::Rect& r, uint32_t argb) {
                const float t = 2 * ui;
                gl_->fill({r.x, r.y, r.w, t}, argb);
                gl_->fill({r.x, r.y + r.h - t, r.w, t}, argb);
                gl_->fill({r.x, r.y, t, r.h}, argb);
                gl_->fill({r.x + r.w - t, r.y, t, r.h}, argb);
            };
            if (v.top_shown && extra > 0 && frame.wide_layer == 0) outline(v.top, 0xC000C0FFu);
            if (v.bottom_shown && extra > 0 && frame.wide_layer == 1) outline(v.bottom, 0xC000C0FFu);
        }
        if (const std::string note = s_.current_note(); !note.empty()) {  // "Saved to slot 3"
            const float size = 12 * ui, tw = size * float(note.size());
            const float x = std::max(4 * ui, (float(w) - tw) / 2);
            gl_->fill({x - 8 * ui, float(h) - size - 28 * ui, tw + 16 * ui, size + 16 * ui}, 0xC0000000);
            gl_->text(x, float(h) - size - 20 * ui, size, note, 0xFFFFFFFF);
        }
#ifndef __ANDROID__
        if (menu_open) {
            // The slots' pictures, read again when a slot changed.
            if (const int version = s_.states_version.load(); version != thumbs_version_) {
                thumbs_version_ = version;
                times_ = slot_times(s_.state_dir);
                latest_slot_ = latest_slot(s_.state_dir);
                resume_time_ = resume_time(s_.state_dir);
                for (int i = 0; i < kSlots; i++) {
                    std::vector<uint32_t> px;
                    int tw = 0, th = 0;
                    if (!times_[size_t(i)].empty() && ntr::read_png(slot_file(s_.state_dir, i + 1, "png").string(), px, tw, th) &&
                        tw == kW && th == kH * 2)
                        gl_->set_thumbnail(i, px.data());
                }
            }
            // The menu's pictures from the ROM: given to the presenter once (rom_art.hpp).
            if (!menu_art_ready_) {
                menu_art_ready_ = true;
                for (int i = 0; i < ntr::kArtSlots; i++) {
                    const ntr::RomPicture& pic = s_.menu_pictures.slot[size_t(i)];
                    if (pic.empty()) continue;
                    gl_->set_ui_image(i, pic.w, pic.h, pic.argb.data());
                    menu_art_.w[size_t(i)] = pic.w, menu_art_.h[size_t(i)] = pic.h;
                }
                menu_art_.section = s_.menu_pictures.section;
            }
            menu.open = true;
            ntr::MenuState ms{view.layout, view.gpu, view.scale, view.smooth, view.fps, view.fullscreen, s_.gpu_failed.load(),
                             view.slot, times_};
            ms.fps_corner = view.fps_corner;
            ms.resume_time = resume_time_;
            ms.latest_slot = latest_slot_;
            ms.stick = view.stick;
            ms.wide = view.wide;
            ms.wide_mode = view.wide_mode;
            ms.textures = view.textures;
            ms.fixes = view.fixes;
            ms.interp = view.interp;
            ms.compute = view.compute;
            ms.hd_text = view.hd_text;
            ms.subtitles = view.subtitles;
            ms.minimap = view.minimap;
            ms.buttons = view.buttons;
            ms.pad_face = menu.pad_face;
            ms.pad_play = view.pad_play;
            ms.train = view.train;
            ms.pad_mode = view.pad_mode;
            ms.pointer_speed = view.pointer_speed;
            ms.choice_select = view.choice_select;
            ms.aim_mode = view.aim_mode;
            ms.aim_speed = view.aim_speed;
            ms.item_hold = view.item_hold;
            ms.auto_duet = view.auto_duet;
            ms.flute_song = s_.menu_flute_song;
            ms.rom_patched = s_.rom_patched;
            ms.unpaced = ntr::pad::unpaced.load();
            ms.language = view.language;
            ms.menu_pause = view.menu_pause;
            ms.dev_tab = view.dev;
            ms.europe = s_.europe;
            {
                std::lock_guard<std::mutex> lock(s_.dev_menu_mutex);
                ms.dev = s_.dev_menu.dev;
            }
            ms.game = ntr::MenuGame::SpiritTracks;
#ifdef ST_BUILD_LABEL
            ms.build = ST_BUILD_LABEL;
#endif
            ms.rom_name = s_.rom_name;
            ms.fps_now = float(ntr::pad::game_fps10.load()) / 10.0f;
            const int layer = view.layout == Layout::Top ? 0 : 1;  // the screen the player looks at
            menu.draw(*gl_, ms, float(w), float(h), ui, menu_art_, SDL_GetTicks(),
                      [&](int slot, const ntr::Rect& r) { gl_->thumbnail(slot, layer, r); }, &menu_motion_);
        } else {
            menu_motion_ = {};
        }
#else
        (void)menu_open;
#endif
        gl_->end();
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
        // Pause in this menu: the game waits here while the menu is open, its last picture drawn again with the menu
        // over it (still inside on_frame, so the frame's pictures are the runtime's still).
        // A state saved or loaded from the menu, or a save under way, lets the game run on to do it.
        const auto hold = [this] {
            return ntr::pad::menu_hold.load() && !s_.quit.load() && !s_.paused.load() && !save_slot_ && !load_slot_ &&
                   !s_.state_save.load() && !s_.state_load.load() && !s_.restart.load();
        };
        if (hold() && have_last_) {
            while (hold()) {
                if (gl_) draw(last_, false);
                SDL_Delay(gl_ ? 1 : 16);
            }
            next_ = {}, perf_end_ = {};
        }
    }

    ntr::perf::Frame perf_;  // this frame's times so far (the frame timing log)
    double debug_total_ms_ = 0, debug_game_ms_ = 0;  // the last paced frame's times (the debug overlay)
    bool perf_cutscene_ = false;
    std::string perf_renderer_;  // (the context last given to the log)
    bool perf_context_cutscene_ = false;
    std::chrono::steady_clock::time_point perf_end_{};  // when the last frame's wait ended

    ntr::PerfHint perf_hint_;
    std::chrono::steady_clock::time_point work_start_{};  // when this frame's work began (the end of the last wait)

    Shared& s_;
    SDL_Window* window_;  // (the window the game thread draws to)
    SDL_AudioStream* audio_;
    std::vector<ScriptStep> script_;
    uint64_t exit_after_;
    uint64_t bench_start_ns_ = 0;
    bool unpaced_;
    ntr::Runtime* rt_ = nullptr;
    ntr::Frame last_{};  // (a copy: the runtime's goes when on_frame returns)
    bool have_last_ = false;
    int save_slot_ = 0, load_slot_ = 0;  // a save or load under way
    std::vector<uint8_t> load_hd_text_;  // the HD text saved beside the state being loaded (st_text.hpp)
    std::string test_name_;  // the developer test state loading (kTestSlot)
    bool test_is_dev_ = false;  // ...is a dev state (from dev_states/: it is announced as one)
    bool continue_ = false, resume_ = false;  // (set_resume)
    int start_slot_ = 0;                     // (set_start_slot)
    bool resume_cleared_ = false;  // the resume state was deleted as older than a cartridge save
    bool resume_pending_ = false;  // the resume state was asked for while another state was being saved
    std::vector<uint32_t> thumb_;        // the picture of the state being saved
    uint64_t frames_ = 0;
    uint64_t video_asked_ = 0;  // the frame of the last renderer change asked for
    uint64_t fps_since_ = 0, fps_frames_ = 0;  // (the FPS counter)
    std::chrono::steady_clock::time_point next_{};
    ntr::GlPresenter* gl_ = nullptr;  // (null: the phone's fallback, the main thread draws)
    ntr::VehicleRaw vraw_;  // the vehicle controls' input this frame (on_frame)
    ntr::TouchSeq seq_;  // the vehicle controls' taps and drags, first in the touch chain (on_frame)
    ntr::VehicleInput vehicle_;     // ...blended into one intent a frame
    st::train::Train train_;        // the train's controls (st_train.hpp)
    ntr::VehicleHud train_hud_;     // ...what they show (the touch rail lights the gear)
    bool on_train_ = false;         // the train's controls ran last frame
    uint32_t train_choice_keys_ = 0;  // the lever's Up / Down held for the choice selector last frame (on the train)
    bool train_readback_ = false;   // ...with the game's train read back
    st::actions::Pointer pointer_;   // Button actions' pointer on the game's screens (st_actions.hpp)
    ntr::ChoiceSelect choice_sel_;   // the selector for a conversation's choices (choice_select.hpp)
    ntr::ChoiceSelect::Out choice_;  // ... this frame
    size_t last_choice_boxes_ = 0, last_choice_lines_ = 0, last_choice_answers_ = 0;  // (the debug log's: log_choices)
    // The item-aware aiming (item_aim.hpp): on while an item is held ready, its marks drawn instead of the pointer.
    ntr::ItemAim aim_;
    ntr::ItemHold hold_;  // (the Item hold setting's Toggle)
    ntr::AimHud aim_hud_;
    bool aim_active_ = false;
    std::string aim_debug_;  // (the ST_PAD_DEBUG line last written)
    ntr::AimTuning aim_tuning() const {
        ntr::AimTuning t;
        t.trace_speed = t.reticle_speed = ntr::aim_speed_px(s_.aim_speed.load());
        return t;
    }
    st::actions::Flute flute_;       // ...the Spirit Flute's drag
    st::actions::Layout play_;       // Button actions: what the game still sees of the buttons (st_actions.hpp)
    st::actions::Screen last_screen_ = st::actions::Screen::Other;  // (the debug log's)
    // A cutscene with nothing to touch (the controller's pointer stays away; zeldaret/st): a cutscene scene (the scene
    // state's isCS byte, UnkStruct_027e09a4 +0x0C: the game's IsCutscene) or an event inside an ordinary one (Link in
    // PlayerDemo 1 or 2). Its messages and choices are the choice selector's (choice_select.hpp: A turns a page, Up /
    // Down and A pick an answer). Data only: the same on a patched ROM.
    // Between two scripted states (an event, then the walk out of the scene) Link is in his ordinary state for a few
    // frames, and gone while the next scene loads: an event goes on until the player has Link again, the train or
    // the flute's screen comes, or a second passes in no scripted state (kEventHold).
    bool in_cutscene(bool link_free) {
        bool event = false;
        const uint32_t p = rt_->peek32(st::kSceneState);
        if (in_ram(p) || in_dtcm(p)) event = (rt_->peek32(p + 0x0C) & 0xFF) != 0;
        uint32_t vptr = 0;
        const int state = link_state(vptr);
        if (state == kDemo1 || state == kDemo2 || state == kSceneChange) event = true, event_hold_ = kEventHold;
        else if (link_free || screen_now() != st::actions::Screen::Other) event_hold_ = 0;
        else if (event_hold_ > 0) event = true, event_hold_--;
        return event;
    }
    static bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }
    static bool in_dtcm(uint32_t a) { return a >= 0x027E0000 && a < 0x027E4000; }
    // Link's state now, as far as the pointer cares (zeldaret/st UnkStruct_ov000_020b2cec.hpp): his LinkStateBase
    // (PlayerLinkActor_A0 +0x80) by its vtable, `vptr` (0: no Link). PlayerDemo is overlay 113 and PlayerSceneChange
    // overlay 112: each only while that overlay is loaded (another one in its place has other code there).
    enum LinkState { kOther, kDemo1, kDemo2, kDemo3, kDemo4, kSceneChange };
    int link_state(uint32_t& vptr) const {
        vptr = 0;
        const uint32_t holder = rt_->peek32(st::kPlayerLink);
        if (!in_ram(holder) && !in_dtcm(holder)) return kOther;
        const uint32_t a0 = rt_->peek32(holder + 4);
        if (!in_ram(a0)) return kOther;
        const uint32_t state = rt_->peek32(a0 + 0x80);
        if (!in_ram(state)) return kOther;
        vptr = rt_->peek32(state);
        bool demo = false, scene_change = false;
        for (int i = 0; i < st::actions::kOverlaySlots; i++) {
            const uint32_t o = rt_->peek32(st::addresses().overlay_manager + 4u * uint32_t(i));
            demo |= o == kOverlayPlayerDemo, scene_change |= o == kOverlayPlayerSceneChange;
        }
        const auto& A = st::addresses();
        for (int i = 0; i < 4 && demo; i++)
            if (vptr == A.player_demo[i]) return kDemo1 + i;
        for (int i = 0; i < 2 && scene_change; i++)
            if (vptr == A.player_scene_change[i]) return kSceneChange;
        return kOther;
    }
    static constexpr uint32_t kOverlayPlayerSceneChange = 112, kOverlayPlayerDemo = 113;  // (OverlayIndex,
                                                                // zeldaret/st System/OverlayManager.hpp)
    // The game's screen now, from the overlays it has loaded (st_actions.hpp).
    // A map open on the touch screen: the map drawing (Paint, overlay index 5), the rail editor (6), the world map
    // (10) or Tetsuo's map (12) loaded (zeldaret/st docs/overlays.md).
    bool map_open() const {
        for (int i = 0; i < st::actions::kOverlaySlots; i++) {
            const uint32_t o = rt_->peek32(st::addresses().overlay_manager + 4u * uint32_t(i));
            if (o == 5 || o == 6 || o == 10 || o == 12) return true;
        }
        return false;
    }
    st::actions::Screen screen_now() const {
        uint32_t loaded[st::actions::kOverlaySlots];
        for (int i = 0; i < st::actions::kOverlaySlots; i++)
            loaded[i] = rt_->peek32(st::addresses().overlay_manager + 4u * uint32_t(i));
        return st::actions::screen_of(loaded, st::actions::kOverlaySlots);
    }
    bool last_blow_ = false;         // (the debug log's blow on / off)
    bool last_shout_ = false;
    bool last_cutscene_ = false;  // (the debug log's cutscene on / off: in_cutscene)
    bool last_dialogue_ = false;  // (the debug log's conversation on / off)
    static constexpr int kSceneSettle = 20;  // frames Link is held with no scene before the pointer comes up by itself
    int scene_quiet_ = 0;                    // ... so far
    bool scene_wait_ = false;                // a scene ended: the pointer waits for the D-pad or the stick
    // The debug log (pad-debug.txt): the touch screen's text boxes in a conversation and the answers found among
    // them, each time either changes - to check find_choices against the game's choices.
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
    uint32_t last_link_vptr_ = 0;  // (the debug log's: link_state)
    int event_hold_ = 0;           // (in_cutscene: the frames an event still goes on)
    static constexpr int kEventHold = 60;
    int map_input_quiet_ = 1000;  // frames since the player last moved Link (the minimap's cutscene check)
    int map_touch_frames_ = 0;    // frames the touch screen has been held (the same check)
    int last_wide_layer_ = -1;    // two-screen 3D: the screen engine A was on last frame,
    int dual_run_ = 0;            // frames in a row it changed screens,
    int dual_still_ = 0;          // frames since it last did,
    bool dual_3d_ = false;        // and whether the game is drawing its 3D on both screens
#ifndef __ANDROID__
    bool menu_art_ready_ = false;  // the menu's pictures given to gl_
    ntr::MenuArt menu_art_;
    int latest_slot_ = 0;          // the slot saved last (with times_)
    ntr::MenuMotion menu_motion_;  // what moves in the menu, from frame to frame
    int thumbs_version_ = -1;  // the slot pictures in gl_ (states_version)
    std::array<std::string, kSlots> times_{};
    std::string resume_time_;  // when the resume state was written ("" none)
#endif
};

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
    if (have_gl) {
        std::fprintf(stderr, "video: OpenGL %s%s\n", gl.version().c_str(), gl.gpu_ok() ? "" : " (no GPU renderer)");
        ntr::log::set_gpu("OpenGL " + gl.version() + (gl.gpu_ok() ? "" : " (no GPU renderer)"));
        a->host->set_gl(&gl);
        if (!gl.gpu_ok()) a->options.video = ntr::VideoSettings{}, a->shared->gpu_failed = true;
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
            std::unique_ptr<ntr::Runtime> rt = ntr::Runtime::create(std::move(rom), a->code, *a->host, std::move(options));
            a->host->attach(rt.get());
            a->shared->started = 1;
            a->shared->exit_code = rt->run();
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
              ntr::kPadLeft == SDL_GAMEPAD_BUTTON_DPAD_LEFT && ntr::kPadRight == SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
static_assert(SDL_SCANCODE_X == 27 && SDL_SCANCODE_Z == 29 && SDL_SCANCODE_RSHIFT == 229 && SDL_SCANCODE_BACKSPACE == 42);

// `train`: on the train, its own keys (vehicle_binds.hpp) are not the DS buttons.
uint32_t keyboard_buttons(const ntr::ButtonMap& m, const ntr::VehicleBinds* train = nullptr) {
    const bool* k = SDL_GetKeyboardState(nullptr);
    const auto down = [&](int sc) {
        return sc > 0 && sc < SDL_SCANCODE_COUNT && k[sc] &&
               !(train && ntr::vehicle_key_bits(*train, ntr::VehicleSet::Train, sc));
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

// `stick`: the left stick is the analog stick (st_stick.hpp), not the D-pad. `train`: on the train, its own buttons
// (vehicle_binds.hpp) are not the DS buttons.
uint32_t gamepad_buttons(SDL_Gamepad* pad, bool stick, const ntr::ButtonMap& m, const ntr::VehicleBinds* train = nullptr) {
    if (!pad) return 0;
    uint32_t b = 0;
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
        if (SDL_GetGamepadButton(pad, SDL_GamepadButton(i)) &&
            !(train && ntr::vehicle_pad_bits(*train, ntr::VehicleSet::Train, i)))
            b |= pad_button_bit(m, i);
    if (stick) return b;
    const float x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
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

void error_box(const std::string& text, SDL_Window* window = nullptr) {
    std::fprintf(stderr, "%s\n", text.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, text.c_str(), window);
}

#ifndef __ANDROID__
// The renderer chosen, in short, for a bug report ("Compute 4x").
std::string renderer_text(const Settings& s) {
    const char* const renderers[] = {"Software", "Compute", "OpenGL"};
    return std::string(renderers[!s.gpu ? 0 : s.compute ? 1 : 2]) + " " + std::to_string(s.gpu ? s.scale : 1) + "x";
}
#endif

#ifdef ST_PC_SETUP
// ---- first-run setup (PC): the player's ROM → st_game.dll in the data folder, built here (game_builder.cpp) ----

// The system's open-file dialog; "" when cancelled.
fs::path pick_rom_file() {
#ifdef _WIN32
    std::string error;
    const std::string picked = ntr::win_pick_rom(error);
    if (!error.empty()) error_box(error);
    return picked.empty() ? fs::path() : fs::u8path(picked);
#endif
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
bool first_run_setup(const fs::path& base, const fs::path& data_dir, fs::path& rom_path, const fs::path& module) {
    std::error_code ec;
    const fs::path kept = data_dir / "rom" / "bkie.nds";
    for (;;) {
        if (!rom_path.empty() && fs::exists(rom_path, ec)) {
            const std::vector<uint8_t> rom = read_file(rom_path);
            const ntr::KnownRom* known = ntr::find_known_rom(ntr::sha1(rom));
            if (!known) known = ntr::find_known_rom(rom);
            if (known && known->supported && st::select_release(known->game_code)) {
                if (rom_path != kept) {
                    fs::create_directories(kept.parent_path(), ec);
                    // (the ROM it replaces: kept in rom\previous\, so states made with it can be migrated)
                    const std::string new_sha1 = ntr::to_hex(ntr::sha1(rom));
                    if (fs::exists(kept, ec)) keep_previous_rom(data_dir, kept, new_sha1);
                    std::ofstream(kept, std::ios::binary).write(reinterpret_cast<const char*>(rom.data()),
                                                                std::streamsize(rom.size()));
                    rom_path = kept;
                }
                break;
            }
            error_box(rom_path.string() + " is not a supported Spirit Tracks dump (USA: clean, D-pad, or D-pad + QoL)."
                      "\nSHA-1 " + ntr::to_hex(ntr::sha1(rom)));
        }
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Select ROM..."},
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit"}};
        const SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, nullptr, kTitle,
            "Welcome! Select your own Spirit Tracks (USA) dump: the clean ROM or the D-pad / D-pad + QoL patch.\n\n"
            "The game is then built on this PC from it, once (about a minute). Nothing is downloaded.",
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
#ifdef ST_PC_CLANG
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

// Whether `path` is a Spirit Tracks dump this program can build; else `why` says what it is.
bool supported_rom(const fs::path& path, std::string& why) {
    const std::vector<uint8_t> rom = read_file(path);
    if (rom.empty()) return why = "Cannot read " + path.string(), false;
    const ntr::KnownRom* known = ntr::find_known_rom(ntr::sha1(rom));
    if (!known) known = ntr::find_known_rom(rom);  // (a patched ROM, by CRC-32 and size)
    if (known && known->supported && st::select_release(known->game_code)) return true;
    why = path.string() + " is not a supported Spirit Tracks dump (USA: clean, D-pad, or D-pad + QoL).\nSHA-1 " +
          ntr::to_hex(ntr::sha1(rom));
    return false;
}

// The ROM kept in the data folder after setup (rom/bkie.nds); "" when none.
fs::path kept_rom(const fs::path& data_dir) {
    std::error_code ec;
    return fs::exists(data_dir / "rom" / "bkie.nds", ec) ? data_dir / "rom" / "bkie.nds" : fs::path();
}

// "Report a bug" in the launcher (before the game starts): the ROM kept, if there is one, and the settings.
void launcher_bug_report(const fs::path& data_dir, const fs::path& rom, const Settings& s) {
    ntr::BugReportInfo info{data_dir, "none", "(no ROM yet)", "-", renderer_text(s)};
    if (!rom.empty()) {
        const std::vector<uint8_t> bytes = read_file(rom);
        const ntr::Sha1Digest digest = ntr::sha1(bytes);
        const ntr::KnownRom* k = ntr::find_known_rom(digest);
        if (!k) k = ntr::find_known_rom(bytes);  // (a patched ROM, by CRC-32 and size)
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
        const std::string none = "There are no save states here made with another ROM of Spirit Tracks.";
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
            " save state(s) here were made with another ROM of Spirit Tracks (a patched or clean dump), so they "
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
        info_box("Select the ROM " + slot_name + " was made with (for example your D-pad + QoL patched dump). A copy is kept for next time.");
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
// when the player builds again here; game/st_game.id is written after each build (removed when one fails, so the
// next start builds again). Saves, save states and settings stay.
int run_launcher(const fs::path& base, const fs::path& data_dir, fs::path& rom_path, const fs::path& module, const fs::path& id_path,
                 const std::string& exe_id, Migration& migration) {
    const fs::path settings_path = data_dir / "settings.ini";
    Settings s = load_settings(settings_path);
    ntr::launcher::Window win(kTitle, st::kHdFontData, st::kHdFontSize);
    if (!win.ok()) return 1;  // (no window for it: straight into the game, as before)
    const auto build = [&](fs::path rom) {
        std::error_code ec;
        win.hide();
        if (first_run_setup(base, data_dir, rom, module)) {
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
        v.app_name = "Spirit Tracks Recomp";
        v.short_name = "ST";
        v.series = "THE LEGEND OF ZELDA";
        v.title = "Spirit Tracks";
#ifdef ST_BUILD_LABEL
        v.version = ST_BUILD_LABEL;
#endif
        v.art = 1;  // (railway tracks)
        v.accent = 0xF97316;
        const fs::path rom = rom_path.empty() ? kept_rom(data_dir) : rom_path;
        const std::string name = u8_string(rom.filename());
        if (!rom.empty()) v.rom_line = name + (name == "bkie.nds" ? " (USA), " : ", ") + mib(fs::file_size(rom, ec));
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
            {"Renderer", {"Software", "Compute", "OpenGL"}, !s.gpu ? 0 : s.compute ? 1 : 2, {true, true, true}},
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
                    case 1: s.gpu = c >= 1, s.compute = c == 1; break;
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
            default: break;
        }
    }
}
#endif

}  // namespace

int main(int argc, char** argv) {
    // ---- arguments ----
    fs::path rom_path, save_path, data_dir, script_path, load_state_arg, module_path = ntr::default_module_path();
    uint64_t exit_after = 0;
    int pad_mode_arg = -1;  // --pad-mode
    bool fullscreen_arg = false, unpaced = false, dev_arg = false, read_only_save = false, continue_arg = false, wide_arg = false, wide21_arg = false, wide1610_arg = false;
    bool fps_probe_arg = false, hd_text_arg = false, setup_arg = false, no_launcher_arg = false;
    int migrate_arg = 0;
    Migration migration;
    bool perf_log_arg = false;
    bool interpolate_arg = false, gx_probe_arg = false, gx_check_arg = false;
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
        else if (a == "--hd-text") hd_text_arg = true;
        else if (a == "--no-launcher") no_launcher_arg = true;
        else if (a == "--setup") setup_arg = true;  // (PC: build the game again from the kept ROM, or a new one)
        else if (a == "--language" && has) {
            language_arg = parse_language(argv[++i]);
            if (language_arg < kLangAuto) {
                std::fprintf(stderr, "unknown language %s (expected auto, en, fr, es, ja, de or it)\n", argv[i]);
                return 2;
            }
        }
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

    // ---- where settings and saves live: --data-dir, else data\ next to the program (portable.txt), else per user ----
    std::error_code ec;
    if (data_dir.empty()) {
        if (fs::exists(base / "portable.txt", ec)) {
            data_dir = base / "data";
        } else if (char* pref = SDL_GetPrefPath("ST-Recomp", ST_DATA_NAME)) {
            data_dir = pref;
            SDL_free(pref);
        }
    }
    // Everything printed from here on also goes to <data>/log.txt (log_file.hpp), for bug reports.
    if (!testing) {
        ntr::log::start(data_dir);
        std::fprintf(stderr, "%s, %s\n", kTitle, SDL_GetPlatform());
        if (const std::string cpu = ntr::cpu_model(); !cpu.empty())
            std::fprintf(stderr, "cpu: %s, %d threads\n", cpu.c_str(), SDL_GetNumLogicalCPUCores());
    }
#ifdef __ANDROID__
    // A shell APK (built with -PstShell) carries no game: the recompiled game is copied beside the ROM instead
    // (game/libst_game.so in the app's files), so a change to the program needs only the small APK reinstalled. A
    // module there is used in either APK.
    // (SDL_GetBasePath is not the files dir on Android: use the internal storage path.)
    if (const char* files = SDL_GetAndroidInternalStoragePath();
        files && module_path == ntr::default_module_path() && fs::exists(fs::path(files) / "game" / "libst_game.so", ec))
        module_path = fs::path(files) / "game" / "libst_game.so";
#endif
#ifdef ST_PC_SETUP
    // No st_game next to the program (a release zip): the game lives in the data folder, built here from the player's
    // ROM on the first start (or with --setup); the ROM is kept there too.
    if (module_path == ntr::default_module_path() && !fs::exists(module_path, ec)) {
        module_path = data_dir / "game" / ntr::default_module_path().filename();  // (st_game.dll, libst_game.so)
        // (a migration's build of another ROM, left by the last run: Windows keeps the module it loaded until the
        // program ends, so it is removed here, the next time)
        if (!migrate_arg) fs::remove_all(data_dir / "migrate", ec);
        if (rom_path.empty() && !fs::exists(base / "rom" / "bkie.nds", ec) && fs::exists(data_dir / "rom" / "bkie.nds", ec))
            rom_path = data_dir / "rom" / "bkie.nds";
        // The built game belongs to the exe that built it (its runtime, recompiler and hook lists): a new exe (an
        // update) rebuilds it from the kept ROM, without asking. game/st_game.id holds the builder exe's SHA-1.
        const fs::path id_path = data_dir / "game" / "st_game.id";
        std::string exe_id;
        if (const std::string exe = ntr::win_exe_path(); !exe.empty())
            if (const std::vector<uint8_t> bytes = read_file(fs::u8path(exe)); !bytes.empty())
                exe_id = ntr::to_hex(ntr::sha1(bytes));
        std::string built_id;
        if (std::ifstream f(id_path); f) std::getline(f, built_id);
        const bool stale = !exe_id.empty() && built_id != exe_id;
        if (setup_arg || stale || !fs::exists(module_path, ec)) {
            if (rom_path.empty() && fs::exists(base / "rom" / "bkie.nds", ec)) rom_path = base / "rom" / "bkie.nds";
            if (!first_run_setup(base, data_dir, rom_path, module_path)) return 0;
            if (!exe_id.empty()) std::ofstream(id_path) << exe_id << '\n';
        }
        // The launcher (Change ROM, Rebuild game, settings) before the game; scripted tests and --continue skip it.
        if (!testing && !continue_arg && !no_launcher_arg) {
            const int chosen = run_launcher(base, data_dir, rom_path, module_path, id_path, exe_id, migration);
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
    if (rom_path.empty()) rom_path = base / "rom" / "bkie.nds";
    if (save_path.empty()) save_path = data_dir / "saves" / "bkie.sav";
    const fs::path settings_path = data_dir / "settings.ini";

    // ---- the ROM and the recompiled game ----
    std::vector<uint8_t> rom = read_file(rom_path);
    if (rom.empty()) return error_box("Cannot read the game ROM: " + rom_path.string()), 1;
    const ntr::Sha1Digest digest = ntr::sha1(rom);
    const std::string rom_sha1 = ntr::to_hex(digest);
    const ntr::KnownRom* known = ntr::find_known_rom(digest);
    if (!known) known = ntr::find_known_rom(rom);  // (a patched ROM, by CRC-32 and size)
    if (!known || !known->supported || !st::select_release(known->game_code, known->revision))
        return error_box(rom_path.string() + " is not a supported Spirit Tracks dump (USA: clean, D-pad, or D-pad + QoL; "
                         "Europe: Rev 0 or Rev 1).\nSHA-1 " +
                         rom_sha1), 1;
    st::train::set_release(known->game_code, known->revision);
    st::set_ptbr_glyph_remap(known->region && std::strstr(known->region, "PT-BR") != nullptr);
    ntr::GameCode code;
    std::string error, module_rom;
    if (!ntr::load_game_module(module_path, code, module_rom, error)) return error_box(error), 1;
    // The clean, D-pad and D-pad + QoL ROMs share one recompiled game (known_roms.cpp): the module's ARM9 code decides
    // the D-pad controls (a module built from a patched ROM has them, with any of the three), the ROM gives the files
    // and the ARM7 (the QoL changes). A module made from another game or an unlisted ROM is still refused.
    const ntr::KnownRom* module_known = nullptr;
    for (const ntr::KnownRom& r : ntr::known_roms())
        if (*r.sha1_hex && module_rom == r.sha1_hex) module_known = &r;
    if (!module_known || std::string(module_known->game_code) != known->game_code ||
        module_known->revision != known->revision)
        return error_box(module_path.string() + " was built from a ROM this program does not know (SHA-1 " + module_rom +
                         "): rebuild it (python scripts/build.py build) from a Spirit Tracks (USA) dump."), 1;
    SDL_Log("ROM: %s (%s); game built from %s", known->region, rom_sha1.c_str(), module_known->region);
    // A game built from a patched ROM: Button actions take over from the patch's own code where every place it
    // changes has a hook (st_actions.hpp, patch_takes_over: the USA D-pad and D-pad + QoL patches; st_pad.cpp). A game
    // built from another patched dump plays Link with the patch's own code: then no Button actions here (the menu says
    // why). For testing them on such a dump anyway, PC and phone, as in Phantom Hourglass: pad-hooks-on-patched.txt in
    // the data folder (or ST_PAD_HOOKS_ON_PATCHED=1).
    const bool module_patched = std::strstr(module_known->region, "patch") != nullptr;
    const bool takes_over = module_patched && st::actions::patch_takes_over(module_known->sha1_hex);
    std::error_code test_ec;
    const bool force_hooks =
        std::getenv("ST_PAD_HOOKS_ON_PATCHED") || fs::exists(data_dir / "pad-hooks-on-patched.txt", test_ec);
    const bool rom_patched = module_patched && !takes_over && !force_hooks;
    st::set_pad_patched(takes_over);
    if (module_patched)
        SDL_Log("pad: game built from a patched ROM (%s): Button actions %s", module_known->region,
                rom_patched ? "off (its own controls)" : takes_over ? "on (they take over)" : "on (testing)");
    std::vector<ScriptStep> script;
    if (!script_path.empty() && !load_script(script_path, script, error)) return error_box(error), 1;

    Settings settings = testing ? Settings{} : load_settings(settings_path);
    int flute_song_pick = 0;  // (the menu's "play a song" row: the song chosen)
#ifndef __ANDROID__
#ifndef __ANDROID__
    ntr::pad::flute_auto_duet.store(settings.auto_duet);  // (the menu's Auto Duet; the phone has its own switch)
#endif  // (the phone sends its own, kept as "auto_duet", before the game starts: DsPad.setAutoDuet)
#endif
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
    if (hd_text_arg) settings.hd_text = true;
    if (interpolate_arg) settings.interp = true;
    // The frame timing log (perf_log.hpp): always the summaries in perf.txt; the developer option (or --perf-log)
    // also writes them to the log, with every slow frame and melonDS's render time.
    // (--perf-log is for this run only, not saved. On Android the launcher's switch passes it: settings.ini's is not used.)
#ifdef __ANDROID__
    const bool perf_on = perf_log_arg;
#else
    const bool perf_on = perf_log_arg || settings.perf_log;
#endif
    ntr::perf::set_enabled(perf_on);
    ntr::set_render_timing(perf_on);
    if (!testing) {
        ntr::perf::start(data_dir, std::string(kTitle) + " on " + SDL_GetPlatform() + ", " +
                                      std::to_string(SDL_GetNumLogicalCPUCores()) + " CPU threads");
    }
    if (language_arg >= kLangAuto) settings.language = language_arg;
    if (renderer_arg == "gpu" || renderer_arg == "compute") settings.gpu = settings.compute = true;
    else if (renderer_arg == "opengl") settings.gpu = true, settings.compute = false;
    else if (renderer_arg == "software") settings.gpu = false;
    if (std::find(std::begin(kScales), std::end(kScales), scale_arg) != std::end(kScales)) settings.scale = scale_arg;
#ifdef __ANDROID__
    settings.layout = Layout::Bottom;  // (on the phone the on-screen pad chooses the screens: it starts on the touch screen)
#endif
    ntr::pad::fps = settings.fps;
    ntr::pad::fps_corner = settings.fps_corner;
    st::set_hd_text_enabled(settings.hd_text || settings.subtitles);

    // ---- window: the largest whole multiple of the DS screen that fits the desktop with room to spare ----
    SDL_Rect usable{0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
    const int scale = std::max(1, std::min(int(usable.w * 0.9) / kW, int(usable.h * 0.85) / kH));
    ntr::set_gl_attributes();
#ifdef __ANDROID__
    const SDL_WindowFlags window_flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_OPENGL;
#else
    const SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_OPENGL;
#endif
    SDL_Window* window = SDL_CreateWindow(kTitle, kW * scale, kH * scale, window_flags);
    if (!window) return error_box(std::string("Cannot open a window: ") + SDL_GetError()), 1;
    SDL_SetWindowMinimumSize(window, kW, kH);
    if (settings.fullscreen) SDL_SetWindowFullscreen(window, true);


    // ---- sound: 48 kHz stereo, as the runtime makes it ----
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
    SDL_AudioStream* audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (audio) SDL_ResumeAudioStreamDevice(audio);
    else std::fprintf(stderr, "audio: %s (playing without sound)\n", SDL_GetError());

    // ---- the game, on its own thread with a large stack (the recompiled code nests deeply) ----
    const bool is_europe = std::strcmp(known->game_code, "BKIP") == 0;  // (German and Italian too)
    Shared shared;
    shared.view = settings;
    shared.europe = is_europe;
    shared.rom_patched = rom_patched;
#ifndef __ANDROID__
    // The menu's pictures, from this ROM (nothing of the game's art is in the program: rom_art.hpp).
    shared.menu_pictures = ntr::menu_pictures(rom, ntr::MenuGame::SpiritTracks);
    shared.rom_name = std::string(known->region ? known->region : "") + " (" + known->game_code + ")";
#endif
#ifdef __ANDROID__
    ntr::publish_menu_pictures(ntr::menu_pictures(rom, ntr::MenuGame::SpiritTracks));  // (the phone's menu: GameMenu.java)
#endif
    if (std::error_code ec; fs::exists(data_dir / "pad-debug.txt", ec)) st::set_pad_debug(true);  // (testing)
    shared.shot_dir = data_dir / "screenshots";
    shared.state_dir = data_dir / "states";
    shared.dev_state_dir = ntr::dev::dev_states_dir(data_dir);
    shared.dev_states = int(ntr::dev::list_dev_states(shared.dev_state_dir).size());
    // Developer: the Dev rows on the menu (--dev, or dev=1), and a state to start from.
    bool dev = dev_arg || settings.dev;  // (INFO's Developer tab can turn it on or off)
    ntr::game::dev_tools()->set_on(dev);
    std::vector<ntr::dev::TestState> test_states = dev ? ntr::dev::list_test_states(data_dir)
                                                       : std::vector<ntr::dev::TestState>{};
    std::vector<ntr::dev::DevState> dev_state_list;  // (the Dev category's list of dev states, newest first)
    // The story save library (dev/saves/, dev_save.hpp; the launcher imports a save pack into it), and the save the
    // dev sandbox starts on next: one of them, or (empty) the 100% dev save.
    std::vector<ntr::dev::SandboxSave> sandbox_list = dev ? ntr::dev::list_sandbox_saves(data_dir)
                                                          : std::vector<ntr::dev::SandboxSave>{};
    std::filesystem::path sandbox_file;
    std::string sandbox_label;
    const auto sandbox_image = [&] {
        return sandbox_file.empty() ? ntr::dev::sandbox_save(data_dir) : ntr::dev::read_save_image(sandbox_file);
    };
    [[maybe_unused]] ntr::dev::State dev_pick;  // (the Dev category's choices: the test state, the dev state)
    ntr::pad::dev_enabled.store(dev);
    if (dev) {  // (the Android menu's list of test states)
        std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
        ntr::pad::test_states_list.clear();
        for (const ntr::dev::TestState& t : test_states) ntr::pad::test_states_list.push_back(t.label);
    }
    shared.debug_about = std::string(known->game_code) + " " + known->description + "  build " +
#ifdef ST_BUILD_LABEL
                         ST_BUILD_LABEL;
#else
                         "dev";
#endif
    if (!load_state_arg.empty()) {
        const fs::path f = ntr::dev::find_test_state(load_state_arg, data_dir);
        if (f.empty()) return error_box("--load-state: no such state: " + load_state_arg.string()), 2;
        shared.test_state_load = f;  // (taken by the game thread once it runs)
    }
    Host host(shared, window, audio, std::move(script), exit_after, unpaced);
    host.set_start_slot(migration.slot);
    // (a benchmark, --exit-after-frames without a script, may start from the resume state: --continue)
    // (Migrate writes no resume state: it would be one of the other ROM)
    host.set_resume(continue_arg && script_path.empty(), !testing && !migration.slot);
#ifdef __ANDROID__
    const bool lifecycle_watch_registered = SDL_AddEventWatch(watch_android_lifecycle, &shared);
    if (!lifecycle_watch_registered) std::fprintf(stderr, "android: could not register SDL lifecycle event watch: %s\n", SDL_GetError());
#endif
    GameThreadArgs args{&shared, window, &host, std::move(rom), code, {}};
    args.keep_rom = dev || !script_path.empty();  // (developers and test scripts: the dev sandbox)
    shared.can_restart = args.keep_rom;
    args.options.save_data = read_file(save_path);
    args.options.console_name = "Link";
    args.options.language = resolve_language(settings.language, is_europe);
    // Elad's performance patches (#138, #139, #140, #141), on by default:
    args.options.spi_instant = true;  // touchscreen/mic SPI transfers complete at once
    args.options.rtc_batch = 32, args.options.spu_batch = 8;  // fewer RTC/SPU scheduler events a frame
    args.options.sync_cycles = 256, args.options.sync_after_frame = 1200;  // CPU sync interval, after boot
    args.options.mic_fast = true;  // the silent mic auto-sampler natively (the real one on any mismatch)
    args.options.fps_probe = fps_probe_arg;
    args.options.gx_probe = gx_probe_arg;
    args.options.gx_check = gx_check_arg;
    args.options.gx_dump_at_frame = gx_dump_arg;
    args.options.video = video_for(settings);
    st::set_wide_extra(args.options.video.wide_extra);
    std::fprintf(stderr, "save: %s (%zu bytes), language: %s\n", save_path.string().c_str(), args.options.save_data.size(),
                 language_name(args.options.language));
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
        ntr::pad::menu_hold = menu.open && settings.menu_pause;  // (the game waits: Pause in this menu)
        if (menu.open && shared.debug_hold.load()) shared.debug_hold = false;
        shared.menu = menu;
        shared.menu_flute_song = flute_song_pick;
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
        ms.hd_text = settings.hd_text;
        ms.subtitles = settings.subtitles;
        ms.minimap = settings.minimap;
        ms.buttons = settings.buttons;
        ms.pad_face = menu.pad_face;
        ms.pad_play = settings.pad_play;
        ms.train = settings.train;
        ms.auto_duet = settings.auto_duet;
        ms.flute_song = flute_song_pick;
        ms.pad_mode = settings.pad_mode;
        ms.pointer_speed = settings.pointer_speed;
        ms.choice_select = settings.choice_select;
        ms.aim_mode = settings.aim_mode;
        ms.aim_speed = settings.aim_speed;
        ms.item_hold = settings.item_hold;
        ms.rom_patched = rom_patched;
        ms.unpaced = ntr::pad::unpaced.load();
        ms.language = settings.language;
        ms.menu_pause = settings.menu_pause;
        ms.europe = is_europe;
        ms.dev.on = dev;
        ms.dev_tab = settings.dev;
        if (dev) {
            // (files added while it runs show up)
            if (menu.on_tab(ntr::MenuTab::Dev)) test_states = ntr::dev::list_test_states(data_dir);
            for (const ntr::dev::TestState& t : test_states) ms.dev.test_states.push_back(t.label);
            ms.dev.test_state = dev_pick.test_state;
            ms.dev.overlay = shared.debug_overlay.load();
            ms.dev.speed = shared.debug_speed.load();
            ms.dev.sandbox = shared.sandboxed.load();
            ms.dev.sandbox_save = ntr::dev::has_sandbox_save(data_dir);
            if (menu.on_tab(ntr::MenuTab::Dev)) sandbox_list = ntr::dev::list_sandbox_saves(data_dir);
            for (const ntr::dev::SandboxSave& sv : sandbox_list) {
                ms.dev.sandbox_saves.push_back(sv.label);
                ms.dev.sandbox_save_files.push_back({sv.file1, sv.file2});
            }
            ms.dev.sandbox_pick = dev_pick.sandbox_pick;
            ms.dev.dev_states = shared.dev_states.load();
            if (menu.on_tab(ntr::MenuTab::Dev)) dev_state_list = ntr::dev::list_dev_states(shared.dev_state_dir);
            for (const ntr::dev::DevState& d : dev_state_list) ms.dev.dev_state_labels.push_back(ntr::dev::dev_state_label(d.info));
            ms.dev.dev_state = dev_pick.dev_state;
            ms.dev.warps = ntr::dev::warp_labels(ntr::game::dev_tools()->warps());  // (none yet: no warp rows)
            ms.dev.warp_armed = ntr::game::dev_tools()->warp_armed();
            ms.dev.flag_diff = ntr::game::dev_tools()->has_flag_diff();
            ms.dev.flag_changes = dev_pick.flag_changes;
        }
        ms.game = ntr::MenuGame::SpiritTracks;
#ifdef ST_BUILD_LABEL
        ms.build = ST_BUILD_LABEL;
#endif
        ms.rom_name = shared.rom_name;
        ms.fps_now = float(ntr::pad::game_fps10.load()) / 10.0f;
        {  // (for the game thread, which draws the menu; off too, so it drops the DEV tab)
            std::lock_guard<std::mutex> lock(shared.dev_menu_mutex);
            if (dev) shared.dev_menu = ms;
            else shared.dev_menu.dev.on = false;
        }
        return ms;
    };
    auto menu_done = [&](const ntr::MenuState& ms, ntr::MenuResult r) {
        const bool video = ms.gpu != settings.gpu || ms.compute != settings.compute || ms.scale != settings.scale ||
                           ms.wide != settings.wide || (ms.wide && ms.wide_mode != settings.wide_mode) ||
                           ((ms.layout == Layout::Both) != (settings.layout == Layout::Both) && (settings.wide || ms.wide)) ||
                           ms.textures != settings.textures || ms.fixes != settings.fixes ||
                           ms.interp != settings.interp;
        const bool lang_changed = ms.language != settings.language;
        if (r == ntr::MenuResult::Quit) request_quit();
        settings.layout = ms.layout, settings.gpu = ms.gpu, settings.scale = ms.scale;
        settings.smooth = ms.smooth, settings.fps = ms.fps, settings.slot = ms.slot;
        settings.fps_corner = ms.fps_corner;
        settings.stick = ms.stick;
        settings.buttons = ms.buttons;
        settings.pad_play = ms.pad_play;
        settings.train = ms.train;
        flute_song_pick = ms.flute_song;
#ifndef __ANDROID__  // (the phone's SONGS drawer has its own Auto Duet switch)
        if (settings.auto_duet != ms.auto_duet) ntr::pad::flute_auto_duet.store(ms.auto_duet);
#endif
        settings.auto_duet = ms.auto_duet;
        if (r == ntr::MenuResult::FluteSong) {  // (played while the flute is out: back to the game to hear it)
            ntr::pad::flute_song.store(std::clamp(flute_song_pick, 0, 4));
            menu.open = false;
        }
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
        settings.menu_pause = ms.menu_pause;
        settings.dev = ms.dev_tab;
        if (const bool now = dev_arg || settings.dev; now != dev) {  // (INFO: Developer tab)
            dev = now;
            ntr::game::dev_tools()->set_on(dev);
        }
        ntr::pad::unpaced = ms.unpaced;  // (not saved: every start is paced again)
        settings.minimap = ms.minimap;
        if (r == ntr::MenuResult::PulseLid) {  // "Close and open": back to the game, the DS shut for a moment
            menu.open = false;
            ntr::pulse_lid_close();
        }
        if (r == ntr::MenuResult::MinimapEdit && settings.minimap && settings.layout != Layout::Both) {
            menu.open = false;  // (back to the game, held, the minimap lit: minimap_draw.hpp)
            map_before = settings.map_place;
            map_edit = true;
            ntr::pad::map_hot = 2;
        }
        if (ms.hd_text != settings.hd_text || ms.subtitles != settings.subtitles) {
            settings.hd_text = ms.hd_text;
            settings.subtitles = ms.subtitles;
            st::set_hd_text_enabled(settings.hd_text || settings.subtitles);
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
            dev_pick.sandbox_pick = ms.dev.sandbox_pick;
            dev_pick.dev_state = ms.dev.dev_state;
            shared.debug_overlay = ms.dev.overlay;
            shared.debug_speed = ms.dev.speed;
            menu_state();  // (the rows as changed, for the menu drawn next)
        }
        if (act == ntr::dev::Action::LoadSandboxSave && !sandbox_list.empty()) {  // (a story save: the game starts again)
            const ntr::dev::SandboxSave& sv =
                sandbox_list[size_t(std::clamp(dev_pick.sandbox_pick, 0, int(sandbox_list.size()) - 1))];
            sandbox_file = sv.file, sandbox_label = sv.label;
            shared.sandbox_req = 1;
            menu.open = false;
        }
        if (act == ntr::dev::Action::SandboxOn) sandbox_file.clear(), sandbox_label.clear();  // (the 100% dev save)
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
        if (r == ntr::MenuResult::ReportBug) {
            // The report file in the data folder, then the folder and GitHub's new-issue page (the browser over a
            // windowed game).
            if (!testing) save_settings(settings_path, settings);
            ntr::perf::flush();  // (the report has the frame timing too)
            ntr::BugReportInfo info{data_dir, known->game_code, known->description, rom_sha1, renderer_text(settings)};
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
    // DS buttons this menu took (its Select + Start chord, or Start closing it): the game doesn't get them until they
    // are let go.
    uint32_t menu_hold_back = 0;
    // When this menu last opened or closed from a gamepad (the chord or Guide). Some pads and drivers also report
    // Guide for Select + Start (or the chord for Guide), so a second toggle this soon is the same press, not a new one.
    uint64_t menu_toggled_at = 0;
    int menu_tap = 0;  // a gamepad's Start: main-loop turns left of a tap on the game's Menu button
#ifndef __ANDROID__
    ntr::MenuRepeat menu_repeat;  // the menu: a direction held on a gamepad repeats
    uint64_t menu_hover_at = 0;   // ...when the mouse last chose a row in it
    int menu_dpad_tap = 0;        // ...and a D-pad press since the last look (1 up, 2 down, 3 left, 4 right)
#endif
    float finger_x = 0, finger_y = 0;  // window pixels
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
        // On the train (the game thread says, ntr::pad::vehicle_mode): its own buttons and keys are the train's.
        const bool on_train = ntr::pad::vehicle_mode.load() == int(ntr::VehicleMode::Train);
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
                    if (event_pad) menu.pad_face = ntr::menu_pad_face(event_pad);  // (the menu names its buttons)
                    if (map_edit) {  // the minimap's edit mode (its sticks, D-pad and L / R are read below)
                        const int ds = ntr::ds_of_pad(settings.buttons, b);
                        if (ds == ntr::kDsA) map_edit_end(true);
                        else if (ds == ntr::kDsB || ds == ntr::kDsStart) map_edit_end(false);
                        else if (ds == ntr::kDsY) settings.map_place = ntr::MapPlace{};
                        break;
                    }
                    if (menu.open && menu.capture >= 0) {  // the pad editor waits for this button
                        // (a key's binding takes no gamepad button: B cancels it)
                        if (menu.page == ntr::MenuPage::KeyboardKeys && ntr::ds_of_pad(settings.buttons, b) == ntr::kDsB) {
                            menu.capture = -1;
                            publish(false);
                            break;
                        }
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
                        if (SDL_GetTicks() - menu_toggled_at < 400) break;
                        menu.open = !menu.open;
                        menu.reset();
                        menu.pad_hints = true;
                        menu_toggled_at = SDL_GetTicks();
                        std::fprintf(stderr, "menu: %s (Select + Start)\n", menu.open ? "opened" : "closed");
                        // (The chord is this menu's, not the game's: neither button reaches the game until both are let
                        // go, a press of either still waiting for the game is taken back, and so is the tap on the
                        // game's Menu button the first Start began. A Start the game took a frame or more before this
                        // can't be taken back: it opened the game's own menu.)
                        menu_hold_back |= ntr::KeyStart | ntr::KeySelect;
                        shared.pressed &= ~(ntr::KeyStart | ntr::KeySelect);
                        menu_tap = 0;
                        publish(false);
                        break;
                    }
                    // The Guide button (where the system leaves it to games): opens or closes this menu on its own. No
                    // DS button can be put on it (button_map.hpp's reserved buttons), so the game never sees it.
                    if (b == SDL_GAMEPAD_BUTTON_GUIDE && !testing) {
                        // (Not with Select or Start held, nor right after the chord: then it is the chord's own echo.)
                        if (held_ds(ntr::kDsSelect) || held_ds(ntr::kDsStart) || SDL_GetTicks() - menu_toggled_at < 400) {
                            std::fprintf(stderr, "menu: Guide ignored (part of Select + Start)\n");
                            break;
                        }
                        menu.open = !menu.open;
                        menu.reset();
                        menu.pad_hints = true;
                        menu_toggled_at = SDL_GetTicks();
                        std::fprintf(stderr, "menu: %s (Guide)\n", menu.open ? "opened" : "closed");
                        menu_tap = 0;
                        publish(false);
                        break;
                    }
                    if (menu.open) {  // the gamepad drives the menu as the keyboard does
                        menu.pad_hints = true;  // (the footer names the gamepad's buttons)
                        SDL_Scancode k = SDL_SCANCODE_UNKNOWN;
                        switch (ds) {  // (by the map: the DS's A chooses wherever the player put it)
                            // (the D-pad: read with the left stick below, so a held one repeats)
                            case ntr::kDsUp: menu_dpad_tap = 1; break;
                            case ntr::kDsDown: menu_dpad_tap = 2; break;
                            case ntr::kDsLeft: menu_dpad_tap = 3; break;
                            case ntr::kDsRight: menu_dpad_tap = 4; break;
                            case ntr::kDsA: k = SDL_SCANCODE_RETURN; break;
                            case ntr::kDsB: k = SDL_SCANCODE_ESCAPE; break;   // back (at the top: close)
                            case ntr::kDsStart: k = SDL_SCANCODE_F1; break;   // close
                            case ntr::kDsL: k = SDL_SCANCODE_PAGEUP; break;   // tabs
                            case ntr::kDsR: k = SDL_SCANCODE_PAGEDOWN; break;
                            case ntr::kDsX: k = SDL_SCANCODE_S; break;        // save states: save; trophies: the filter
                            case ntr::kDsY: k = SDL_SCANCODE_L; break;        // ...load
                            case ntr::kDsSelect: k = SDL_SCANCODE_DELETE; break;  // trophies: Icons & reset
                            default: break;
                        }
                        if (k != SDL_SCANCODE_UNKNOWN) {
                            ntr::MenuState ms = menu_state();
                            menu_done(ms, menu.key(k, ms));
                            if (ds == ntr::kDsStart && !menu.open) start_closed_menu_at = SDL_GetTicks(), menu_hold_back |= ntr::KeyStart;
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
                    if (!(on_train && ntr::vehicle_pad_bits(settings.train_binds, ntr::VehicleSet::Train, b)))
                        shared.pressed |= pad_button_bit(settings.buttons, b);  // (on the train: the train's)
                    break;
                }
#ifndef __ANDROID__
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (testing) break;  // (a test run's input is its script's alone)
                    if (menu.open && e.button.button == SDL_BUTTON_LEFT) {
                        menu.pad_hints = false;
                        ntr::MenuState ms = menu_state();
                        menu_done(ms, menu.click(e.button.x * density, e.button.y * density, float(win_pw), float(win_ph),
                                                 ui, ms));
                    } else if (!menu.open && e.button.button == SDL_BUTTON_LEFT && !map_capture) {  // on the minimap?
                        map_capture = map_mouse.down(e.button.x * density, e.button.y * density, map_hit,
                                                     settings.map_place, float(win_pw), float(win_ph), map_aspect);
                    }
                    break;
                case SDL_EVENT_MOUSE_MOTION:  // (the menu: the row under the mouse is chosen; a look every 30 ms at most)
                    if (testing || !menu.open || SDL_GetTicks() - menu_hover_at < 30) break;
                    menu_hover_at = SDL_GetTicks();
                    menu.pad_hints = false;
                    {
                        const ntr::MenuState ms = menu_state();
                        menu.hover(e.motion.x * density, e.motion.y * density, float(win_pw), float(win_ph), ui, ms);
                    }
                    publish(false);
                    break;
                case SDL_EVENT_MOUSE_WHEEL:
                    if (testing) break;
                    if (menu.open) {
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
                    if (testing) break;  // (a test run's input is its script's alone)
                    const SDL_Scancode k = e.key.scancode;
#ifndef __ANDROID__
                    // (a held key repeats in the menu: its arrows; nowhere else)
                    if (e.key.repeat && !(menu.open && menu.capture < 0 &&
                                          (k == SDL_SCANCODE_UP || k == SDL_SCANCODE_DOWN || k == SDL_SCANCODE_LEFT ||
                                           k == SDL_SCANCODE_RIGHT)))
                        break;
                    if (menu.open) menu.pad_hints = false;
#else
                    if (e.key.repeat) break;
#endif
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
                        menu.reset();
                        menu.pad_hints = false;
                        publish(false);
                        break;
                    }
#endif
                    if (!(on_train && ntr::vehicle_key_bits(settings.train_binds, ntr::VehicleSet::Train, k)))
                        shared.pressed |= key_bit(settings.buttons, k);  // (on the train: the train's)
                    // The Lid key: a tap closes and opens the DS (a tap shorter than a frame would be lost to the
                    // held-key check below); held longer, it stays shut until let go.
                    if (settings.buttons.lid_key > 0 && int(k) == settings.buttons.lid_key && !menu_open)
                        ntr::pulse_lid_close();
                    bool layout_video = false;
                    if (k == SDL_SCANCODE_F11 || (k == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
                        set_fullscreen(!settings.fullscreen);
                    } else if (k == SDL_SCANCODE_TAB) {  // swap the screen shown
                        const bool was_both = settings.layout == Layout::Both;
                        settings.layout = settings.layout == Layout::Bottom ? Layout::Top : Layout::Bottom;
                        layout_video = settings.wide && was_both;
                    } else if (k == SDL_SCANCODE_F2) {  // both screens, stacked
                        settings.layout = settings.layout == Layout::Both ? Layout::Bottom : Layout::Both;
                        layout_video = settings.wide;
                    } else if (k == SDL_SCANCODE_F3) {  // sharp pixels / smooth
                        settings.smooth = !settings.smooth;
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
        const ntr::VehicleBinds* train_binds = on_train ? &settings.train_binds : nullptr;
        for (SDL_Gamepad* p : pads) pad_held |= gamepad_buttons(p, settings.stick, settings.buttons, train_binds);
        {  // the train's actions held: its own buttons and keys (vehicle_binds.hpp)
            uint32_t tb = 0;
            if (on_train && !menu_open) {
                const bool* kb = SDL_GetKeyboardState(nullptr);
                for (int a = 0; a < ntr::vehicle_action_count(ntr::VehicleSet::Train); a++) {
                    const int sc = settings.train_binds.key[size_t(a)], pb = settings.train_binds.pad[size_t(a)];
                    bool on = sc > 0 && sc < SDL_SCANCODE_COUNT && kb[sc];
                    for (SDL_Gamepad* p : pads)
                        if (pb >= 0 && SDL_GetGamepadButton(p, SDL_GamepadButton(pb))) on = true;
                    if (on) tb |= ntr::vehicle_action(ntr::VehicleSet::Train, a).bit;
                }
            }
            shared.train_buttons = tb;
        }
        menu_hold_back &= pad_held;  // (each button the menu took is the game's again once it is let go)
#ifndef __ANDROID__
        // The menu: a direction held on a gamepad (the D-pad by the map, or the left stick) moves its choice, again and
        // again while it is held (a press let go between two looks still counts once).
        if (menu.open && !testing) {
            uint32_t dirs = 0;
            for (SDL_Gamepad* p : pads) dirs |= gamepad_buttons(p, false, settings.buttons);
            const int want = (dirs & ntr::KeyUp) ? 1 : (dirs & ntr::KeyDown) ? 2 : (dirs & ntr::KeyLeft) ? 3
                           : (dirs & ntr::KeyRight) ? 4 : menu_dpad_tap;
            menu_dpad_tap = 0;
            if (const SDL_Scancode k = menu_repeat.step(want, SDL_GetTicks()); k != SDL_SCANCODE_UNKNOWN && menu.capture < 0) {
                ntr::MenuState ms = menu_state();
                menu_done(ms, menu.key(k, ms));
            }
        } else {
            menu_repeat = {};
            menu_dpad_tap = 0;
        }
#endif
        shared.pad_mode = settings.pad_mode;
        shared.pointer_speed = settings.pointer_speed;
        shared.choice_select = settings.choice_select;
        shared.aim_mode = settings.aim_mode;
        shared.aim_speed = settings.aim_speed;
        shared.item_hold = settings.item_hold;
        shared.held = (menu_open ? 0u : keyboard_buttons(settings.buttons, train_binds) | pad_held) | ntr::pad::held.load();
        if (const uint32_t p = ntr::pad::pressed.exchange(0); p && !menu_open) shared.pressed |= p;
        if (menu_hold_back)
            shared.held = shared.held & ~menu_hold_back, shared.pressed &= ~menu_hold_back;  // (on-screen presses)
#ifndef __ANDROID__
        // (The minimap's edit mode closed by A, B or Start: the game does not see that press until it is let go.)
        map_hold_back &= keyboard_buttons(settings.buttons) | pad_held;
        if (map_hold_back) shared.held = shared.held & ~map_hold_back, shared.pressed &= ~map_hold_back;
#endif
        // The analog stick: the gamepad's left stick or the phone's on-screen one, whichever is pushed farther.
        if (const int want = ntr::pad::stick_mode.exchange(-1); want >= 0) settings.stick = want != 0;
        shared.stick_on = settings.stick && !menu_open;
        shared.pad_play = settings.pad_play && !rom_patched && !menu_open;
        shared.train = settings.train;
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
        // The microphone, two sounds (mic_input.hpp: each fails the other's check). A blow: the Blow key (M by
        // default, the bundled blow sample), the right stick's click (R3, generated noise), the pad's BLOW. A shout:
        // N, L3 + R3 together, the pad's MIC.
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
        shared.blow_sample = key_blow || ntr::pad::blow_sample.load();
        shared.shout = key_shout || pad_shout || ntr::pad::blow.load();
        int pipe = ntr::pad::flute_pipe.load();
        if (pipe < 0 && shared.flute_active.load() && !menu_open) {
            constexpr SDL_Scancode kPipeKeys[6] = {SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3,
                                                   SDL_SCANCODE_4, SDL_SCANCODE_5, SDL_SCANCODE_6};
            for (int i = 0; i < 6; i++) {
                if (keys[kPipeKeys[i]]) {
                    pipe = i;
                    break;
                }
            }
        }
        shared.flute_pipe = pipe;
        // The lid: closed while the Lid key is held (or the pad's Lid button is on); a tap's pulse is the runtime's.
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
            st::set_hd_text_enabled(settings.hd_text || settings.subtitles);
            changed = true;
        }
        if (const int want = ntr::pad::subtitles.exchange(-1); want >= 0) {
            settings.subtitles = want != 0;
            st::set_hd_text_enabled(settings.hd_text || settings.subtitles);
            changed = true;
        }
        if (const int want = ntr::pad::pad_play.exchange(-1); want >= 0) settings.pad_play = want != 0, changed = true;
        if (const int want = ntr::pad::train_opts.exchange(-1); want >= 0) settings.train = want & 7, changed = true;
        if (const int want = ntr::pad::pad_mode.exchange(-1); want >= 0) settings.pad_mode = want, changed = true;
        if (const int want = ntr::pad::aim_mode.exchange(-1); want >= 0 && want <= 1) settings.aim_mode = want, changed = true;
        if (const int want = ntr::pad::aim_speed.exchange(-1); want >= 0 && want <= 4) settings.aim_speed = want, changed = true;
        if (const int want = ntr::pad::item_hold.exchange(-1); want >= 0 && want <= 1) settings.item_hold = want, changed = true;
        if (const int want = ntr::pad::pointer_speed.exchange(-1); want >= 0 && want <= 2)
            settings.pointer_speed = want, changed = true;
        if (const int want = ntr::pad::choice_select.exchange(-1); want >= 0) settings.choice_select = want != 0, changed = true;
        if (ntr::pad::pad_map_new.exchange(false)) {
            std::lock_guard<std::mutex> lock(ntr::pad::pad_map_mutex);
            ntr::parse_pad_map(ntr::pad::pad_map_text, settings.buttons);
            changed = true;
        }
        if (ntr::pad::vehicle_map_new[int(ntr::VehicleSet::Train)].exchange(false)) {
            std::lock_guard<std::mutex> lock(ntr::pad::pad_map_mutex);
            ntr::parse_vehicle_binds(ntr::pad::vehicle_map_text[int(ntr::VehicleSet::Train)], ntr::VehicleSet::Train,
                                     settings.train_binds);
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
            } else if (want == 1 && sandbox_image().empty()) {
                shared.sandbox_req = 0;
                if (!sandbox_file.empty()) {
                    shared.say("Cannot read that story save: " + sandbox_file.filename().string(), 5000);
                    sandbox_file.clear(), sandbox_label.clear();
                } else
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
                image = sandbox_image();
                if (!sandbox_file.empty()) std::fprintf(stderr, "sandbox: story save %s (%s)\n", sandbox_label.c_str(), sandbox_file.string().c_str());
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
            shared.say(on ? (sandbox_file.empty() ? std::string("Dev sandbox on: the dev save (your own save is not touched)")
                                                : "Dev sandbox on: " + sandbox_label + " (pick File 1 or 2)")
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
            if (ntr::pad::warp_cancel_req.exchange(false)) st::warp::disarm();
            if (const int wc = ntr::pad::warp_arm_course_req.exchange(-1); wc >= 0) {
                const int we = std::max(0, ntr::pad::warp_arm_exit_req.exchange(-1));
                st::warp::arm(wc, we >> 8, we & 0xFF);
            }
            {
                std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
                // The phone's story saves (dev/saves/): the list for its Dev page, and the one it asks to start on.
                if (const int want = ntr::pad::load_sandbox_save_req; want >= 0) {
                    ntr::pad::load_sandbox_save_req = -1;
                    sandbox_list = ntr::dev::list_sandbox_saves(data_dir);
                    if (size_t(want) < sandbox_list.size()) {
                        sandbox_file = sandbox_list[size_t(want)].file, sandbox_label = sandbox_list[size_t(want)].label;
                        shared.sandbox_req = 1;
                    }
                }
                if (ntr::pad::sandbox_saves_list.size() != sandbox_list.size()) {
                    ntr::pad::sandbox_saves_list.clear();
                    for (const ntr::dev::SandboxSave& sv : sandbox_list) {  // (the phone's label wraps: the files on lines)
                        std::string line = sv.label;
                        if (!sv.file1.empty()) line += "\n" + sv.file1;
                        if (!sv.file2.empty()) line += "\n" + sv.file2;
                        ntr::pad::sandbox_saves_list.push_back(line);
                    }
                }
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
                ntr::pad::warp_armed_text = st::warp::armed() ? "Armed" : "";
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
        if (changed) publish(video);

#ifndef __ANDROID__
        // The minimap (minimap.hpp): the screen not shown, small, where the player put it. Its rectangle goes to the
        // game thread, which draws it (ntr::pad::map_*, as the phone's pad does). The mouse moves it (a drag), sizes it
        // (a corner, the wheel) and swaps the screens (a click); the edit mode moves it with a controller or the keys.
        {
            const Layout shown = settings.layout == Layout::Top && shared.pointer_shown ? Layout::Bottom : settings.layout;
            const bool map_flute = shared.flute_active.load() && ntr::pad::flute_single.load() != 0;  // (no minimap there)
            const bool map_on = settings.minimap && shown != Layout::Both && !ntr::second::active() && !map_flute;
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
        const bool flute_single = !ntr::second::active() && shared.flute_active.load() &&
                                  (ntr::pad::flute_single.load() != 0) && settings.layout != Layout::Both &&
                                  wide_layer != 2;
        if (ntr::second::active()) {  // (two displays: as the game thread laid them out)
            int sw = 0, sh = 0;
            ntr::second::size(sw, sh);
            const ntr::DualViews d = ntr::compute_views_dual(float(win_pw), float(win_ph), float(sw), float(sh),
                                                           ntr::second::layer(), false, wide_extra, wide_layer);
            views = d.views;
            float sx = 0, sy = 0;  // a finger on the second display, when it shows the touch screen (the AYN Thor)
            if (d.second_layer == 1 && !menu_open && ntr::second::finger(sx, sy) && d.second.w > 0 && d.second.contains(sx, sy))
                on_touch = true, touch_rect = d.second, mx = sx, my = sy;
        } else if (flute_single) {
            views = ntr::compute_flute_views(float(win_pw), float(win_ph), false, wide_extra, wide_layer);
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
            const bool want = vmode != 0 && (vflags & 1) && touch_seen && settings.pad_mode != 1 && !menu_open &&
                              !ntr::second::active() && !flute_single && views.bottom_shown && views.bottom.w > 0;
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
            const bool over = mouse_here && !flute_single && views.bottom_shown && views.bottom.w > 0 &&
                              views.bottom.contains(hover_x, hover_y);
            if (over) ntr::to_ds_aim(views.bottom, wide_layer != 0 ? wide_extra : 0, hover_x, hover_y, ax, ay);
            shared.aim_mouse_x = int(std::lround(ax * 16.0f)), shared.aim_mouse_y = int(std::lround(ay * 16.0f));
            shared.aim_mouse_valid = over;
            shared.aim_mouse_l = mouse_here && (mouse_buttons & SDL_BUTTON_LMASK);
            shared.aim_mouse_r = mouse_here && (mouse_buttons & SDL_BUTTON_RMASK);
        }
        if (!on_touch && down && views.bottom_shown && views.bottom.contains(mx, my) && views.bottom.w > 0)
            on_touch = true, touch_rect = views.bottom;
        bool touching = false;
        if (on_touch) {
            touching = true;
            int tx = 0, ty = 0;
            if (flute_single)
                ntr::to_ds_crop(touch_rect, wide_layer != 0 ? wide_extra : 0, mx, my, ntr::kFluteCropY, kH - 1, tx, ty,
                                hud.data(), hud_count);
            else
                ntr::to_ds(touch_rect, wide_layer != 0 ? wide_extra : 0, mx, my, tx, ty, hud.data(), hud_count);
            shared.touch_x = tx;
            shared.touch_y = ty;
        }
        if (menu_open) menu_tap = 0;  // (a Start's tap still to come when the menu opened is not saved for its close)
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
        const SDL_FRect top{0, 0, float(kW), float(kH)};
        const SDL_FRect bottom{0, float(kH + (flute_single ? ntr::kFluteCropY : 0)), float(kW),
                               float(kH - (flute_single ? ntr::kFluteCropY : 0))};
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
