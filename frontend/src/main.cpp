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
//                        [--scale 2|4|6|8] [--continue] [--wide] [--wide21] [--textures pixels|smooth|sharp|xbr]
//                        [--fixes 0-3] [--language auto|en|fr|de|it|es] [--hd-text] [--setup] [--no-launcher]
//                        [--interpolate] [--fps-probe] [--gx-probe] [--gx-check] [--gx-dump-at-frame N]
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
#include <sstream>
#include <string>
#include <vector>

#include "achievements.hpp"
#include "game_module.hpp"
#include "layout.hpp"
#include "log_file.hpp"
#include "ntr/rom.hpp"
#include "ntr/runtime.hpp"
#include "pad_input.hpp"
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
namespace ph { std::string win_pick_rom(std::string& error); std::string win_exe_path(); }  // win_pick.cpp
#endif
#endif
#endif

namespace fs = std::filesystem;
using ph::Layout;

namespace ph::pad {
std::atomic<uint32_t> held{0};
std::atomic<uint32_t> pressed{0};
std::atomic<bool> blow{false};
std::atomic<bool> blow_sample{false};
std::atomic<bool> lid{false};
std::atomic<int> show{-1};
std::atomic<int> smooth{-1};
std::atomic<bool> fps{false};
std::atomic<int> fps_corner{1};
std::atomic<int> stretch{-1};
std::atomic<int> game_fps10{0};
std::atomic<int> state_save{0};
std::atomic<int> state_load{0};
std::atomic<int> video{-1};
std::atomic<bool> gpu_failed{false};
std::atomic<bool> resume_request{false};
std::atomic<int> stick_x{0}, stick_y{0};
std::atomic<int> stick_mode{-1};
std::atomic<int> textures{-1};
std::atomic<int> fixes{-1};
std::atomic<int> interpolate{-1};
std::atomic<int> compute{-1};
std::atomic<bool> compute_failed{false};
std::atomic<bool> resume_done{false};
std::atomic<int> wide_mode{-1};
std::atomic<int> hd_text{-1};
std::atomic<int> subtitles{-1};
std::atomic<int> pad_play{-1};
std::mutex pad_map_mutex;
std::string pad_map_text;
std::atomic<bool> pad_map_new{false};
std::atomic<bool> unpaced{false};  // developer option (testing only): no frame limit
std::atomic<int> map_x{0}, map_y{0}, map_w{0}, map_h{0};
std::atomic<bool> map_hidden{false};
std::atomic<int> map_dy{0};
std::atomic<ph::Achievements*> achievements{nullptr};
}  // namespace ph::pad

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
// Phantom Hourglass's Menu button on the touch screen (DS pixels, the HUD's bottom band, at the left): a gamepad's
// Start taps it, since the game opens its menu only by touch (issue #24).
constexpr int kMenuButtonX = 20, kMenuButtonY = 182;
constexpr int kResumeSlot = 99;  // the state written at quit, for Continue (resume.*)
constexpr uint64_t kResumeStaleFrames = 1800;  // a cartridge save after this much play makes the resume state old

// ---- save state slots: <dir>/slot-NN.state, .png (both screens, 256 x 384) and .txt (when, "MM-DD HH:MM") ----------
fs::path slot_file(const fs::path& dir, int slot, const char* ext) {
    char name[32];
    if (slot == kResumeSlot) std::snprintf(name, sizeof name, "resume.%s", ext);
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
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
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

// ---- settings.ini: a few key=value lines --------------------------------------------------------------------------
struct Settings {
    Layout layout = Layout::Bottom;
    bool fullscreen = false;
    bool smooth = false;  // linear filtering instead of sharp pixels
    bool fps = false;
    bool gpu = true;      // the GPU renderer
    bool compute = true;  // with gpu: melonDS's compute-shader renderer (OpenGL 4.3 / GLES 3.1+)
    int scale = 4;        // its internal resolution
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
    int wide_mode = 1;    // 1: 16:9, 2: 21:9
    int textures = 0;     // the 3D's textures with the GPU renderer: 0 the DS's pixels, 1 smooth, 2 sharp, 3 xBR
    int fixes = 0;        // 3D fixes, bits: 1 fewer seams (GPU renderer's better polygons), 2 stable textures (no warp)
    int language = kLangAuto;  // DS firmware language: -1 auto (system locale), 0-5 explicit DS code
    bool hd_text = false; // render OBJ dialogue text with an embedded vector TrueType font
    bool interp = false;  // 3D at 60 fps: the game's 30 fps 3D blended (a test; one frame more latency)
    bool subtitles = false; // mirror top screen dialogue text as a styled balloon on touch screen
    bool frame_time = false;  // log a per-frame time split every 60 frames (a flight toggle, not a menu row)
    bool gx_probe = false;     // log the gx-probe scene-match stats and the gx-interp counts every 60 frames
                               // (a flight toggle, not a menu row; the gx-interp line needs interpolate on too).
    bool trace_files = false;  // log "frame N: cart read <offset> <file>" each time the cart read moves to another
                               // ROM file (a flight toggle, not a menu row: names the file behind an event burst).
    bool arm7_pc = false;      // log where the ARM7 executes and ARM9 stores into ARM7 code every 60 frames
                               // (a flight toggle, not a menu row; the JIT-safety measurement, interpreter builds).
    bool gyro = true;          // aim the touch cursor with the controller gyro while it is on (a flight toggle,
                               // not a menu row: 0 forces stick-only; the sensor is read only while cursor_active).
    bool pad_play = true;  // Button actions: Link's sword, roll and talk on the buttons (ph_actions.hpp)
    ph::ButtonMap buttons = ph::default_button_map();  // the pad editor's map (button_map.hpp)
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
        else if (k == "scale") s.scale = std::atoi(v.c_str());
        else if (k == "slot") s.slot = std::clamp(std::atoi(v.c_str()), 1, kSlots);
        else if (k == "fps_corner") s.fps_corner = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "stretch") s.stretch = v == "1";
        else if (k == "stick") s.stick = v == "1";
        else if (k == "wide") s.wide = v == "1";
        else if (k == "wide_mode") s.wide_mode = std::clamp(std::atoi(v.c_str()), 1, 2);
        else if (k == "textures") s.textures = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "fixes") s.fixes = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "language") {
            const int parsed = parse_language(v);
            if (parsed >= kLangAuto) s.language = parsed;
        }
        else if (k == "hd_text") s.hd_text = v == "1";
        else if (k == "interpolate") s.interp = v == "1";
        else if (k == "subtitles") s.subtitles = v == "1";
        else if (k == "gx_probe") s.gx_probe = v == "1";
        else if (k == "trace_files") s.trace_files = v == "1";
        else if (k == "arm7_pc") s.arm7_pc = v == "1";
        else if (k == "gyro") s.gyro = v == "1";
        else if (k == "pad_play") s.pad_play = v == "1";
        else if (k == "pad_map") ph::parse_pad_map(v, s.buttons);
        else if (k == "key_map") ph::parse_key_map(v, s.buttons);
    }
    if (std::find(std::begin(kScales), std::end(kScales), s.scale) == std::end(kScales)) s.scale = 4;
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
    f << "scale=" << s.scale << "\n";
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
    f << "subtitles=" << (s.subtitles ? 1 : 0) << "\n";
    f << "frame_time=" << (s.frame_time ? 1 : 0) << "\n";
    f << "gx_probe=" << (s.gx_probe ? 1 : 0) << "\n";
    f << "trace_files=" << (s.trace_files ? 1 : 0) << "\n";
    f << "arm7_pc=" << (s.arm7_pc ? 1 : 0) << "\n";
    f << "gyro=" << (s.gyro ? 1 : 0) << "\n";
    f << "pad_play=" << (s.pad_play ? 1 : 0) << "\n";
    f << "pad_map=" << ph::pad_map_string(s.buttons) << "\n";
    f << "key_map=" << ph::key_map_string(s.buttons) << "\n";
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
    v.wide_extra = s.gpu && s.wide ? (s.wide_mode == 2 ? kUltraWideExtra : kWideExtra) : 0;
    v.hud_edges = v.wide_extra > 0;  // the HUD at the wide picture's edges (touches on it are mapped back: to_ds)
    v.hud_sides = v.hud_edges;       // (the rupee count with its icon, the menu bar with the Menu button)
    v.texture_smoothing = s.textures == 1 ? ntr::TextureSmoothing::Smooth
                          : s.textures == 2 ? ntr::TextureSmoothing::Sharp
                          : s.textures == 3 ? ntr::TextureSmoothing::Xbr : ntr::TextureSmoothing::Off;
    v.better_polygons = (s.fixes & 1) != 0;  // (seams between polygons in upscaled 3D)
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
    std::atomic<bool> blow{false};  // the player's "blow into the mic" input is held
    std::atomic<bool> blow_sample{false};
    std::atomic<bool> stick_on{false};       // the analog stick moves Link (ph_stick.hpp)
    std::atomic<bool> pad_play{false};       // the buttons act (ph_actions.hpp): on, and the ROM not patched
    std::atomic<int> stick_x{0}, stick_y{0};  // where it is, -1000..1000 (y down)
    std::atomic<int> pointer_stick_x{0}, pointer_stick_y{0};  // the stick for the pointer (always, -1000..1000)
    // Widescreen as drawn: the extra pixels each side of the wide screen (0: none), and its layer (0 top, 1 bottom).
    std::atomic<int> wide_extra{0}, wide_layer{1};
    std::mutex hud_mutex;  // the HUD clusters moved to the edges in the frame shown (ph::to_ds)
    std::array<ph::HudMove, 32> hud{};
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
    void set_gl(ph::GlPresenter* gl) { gl_ = gl; }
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
        if (gl_ && !s_.paused.load()) draw(frame);  // (in the background the window may be gone)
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
        const bool pointing = pad_play && (!link_free || item);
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
        if (const int slot = s_.state_save.exchange(0)) start_save(slot);
        if (const int slot = s_.state_load.exchange(0)) start_load(slot);
        ntr::set_mic_blow(blow);
        ntr::set_mic_sample(blow_sample);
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
            if (gl_) {
                ph::second::release();  // (Java may take its window away while the game waits: it does not wait for us)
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
        if (!audio_ || unpaced_ || ph::pad::unpaced.load() || s_.fast_forward.load()) return;
        // Keep at most ~100 ms queued: if the output falls behind (a hitch), drop rather than lag.
        if (SDL_GetAudioStreamQueued(audio_) > 48000 * 4 / 10) return;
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
        if (!thumb_.empty()) ph::write_png(slot_file(s_.state_dir, slot, "png").string(), thumb_.data(), kW, kH * 2);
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
        if (ok) ph::hd_text_reset();
        if (ok) s_.achievements.on_state_loaded();
        if (slot == kResumeSlot) return s_.say(ok ? "Continued from where you left off" : "Could not continue: " + error);
        s_.say(ok ? "Loaded slot " + std::to_string(slot) : "Slot " + std::to_string(slot) + " not loaded: " + error);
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
        if (!ph::write_png(path, pixels.data(), w, h)) std::fprintf(stderr, "screenshot: cannot write %s\n", path.c_str());
    }

    // Shows the frame (and the FPS counter, a note, the PC's menu) and applies a renderer change asked for in the menu.
    void draw(const ntr::Frame& frame, bool count_game_frame = true) {
        Settings view;
        bool menu_open, video_dirty, ach_reset_confirm = false;
        int selected, page, category = 0, ach_filter = 0, ach_scroll = 0, capture = -1, bind_focus = 0;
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
        if (video_dirty) {
            const ntr::VideoSettings vs = video_for(view);
            ph::set_wide_extra(vs.wide_extra);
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
        // (gpu_ok() reports the outcome of the apply_video fallback check: true exactly when the
        // deko3d renderer is selected and stayed selected. The game-thread force above is its only
        // reader at startup; this keeps the value honest for the menu (Slice 4) and any later reader.)
        if (gl_) gl_->set_gpu_ok(rt_->video().renderer == ntr::Renderer::Deko);
        if (frames_ > video_asked_ + 2)
            s_.compute_failed = view.gpu && view.compute && rt_->video().renderer == ntr::Renderer::OpenGL;

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        const float ui = std::max(1.0f, SDL_GetWindowDisplayScale(window_));
        const int extra = view.wide ? frame.wide_extra : 0;  // (0 until the renderer has made the change)
        s_.wide_extra = extra;
        s_.wide_layer = frame.wide_layer;
        std::array<ph::HudMove, 32> frame_hud{};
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
        ph::Views v;
        int second_w = 0, second_h = 0;
        const bool two_displays = ph::second::begin(second_w, second_h);
        if (two_displays) {
            const ph::DualViews d = ph::compute_views_dual(float(w), float(h), float(second_w), float(second_h),
                                                           ph::second::layer(), view.stretch, extra, frame.wide_layer);
            v = d.views;
            const int sl = d.second_layer;
            gl_->begin(second_w, second_h);
            gl_->screen(frame, sl, d.second, view.smooth, extra > 0);
            const bool wide_here = extra > 0 && frame.wide_layer == sl;
            gl_->draw_hd_text(sl, d.second, wide_here ? extra : 0, wide_here ? frame_hud.data() : nullptr,
                              wide_here ? frame_hud_count : 0);
            ph::second::end();
        } else {
            v = ph::compute_views(float(w), float(h), view.layout, view.stretch, extra, frame.wide_layer);
        }
        gl_->begin(w, h);
        if (v.top_shown) {
            gl_->screen(frame, 0, v.top, view.smooth, extra > 0);
            const bool wide_top = extra > 0 && frame.wide_layer == 0;
            gl_->draw_hd_text(0, v.top, wide_top ? extra : 0, wide_top ? frame_hud.data() : nullptr,
                              wide_top ? frame_hud_count : 0);
        }
        if (v.bottom_shown) {
            gl_->screen(frame, 1, v.bottom, view.smooth, extra > 0);
            const bool wide_bot = extra > 0 && frame.wide_layer == 1;
            gl_->draw_hd_text(1, v.bottom, wide_bot ? extra : 0, wide_bot ? frame_hud.data() : nullptr,
                              wide_bot ? frame_hud_count : 0);
            if (!v.top_shown && view.subtitles) {
                gl_->draw_top_subtitles_on_bottom(v.bottom, wide_bot ? extra : 0, ui);
            }
            if (pointer_.shown()) {  // Button actions' pointer: a ring with a dot, dark edged
                const float sx = v.bottom.w / (256.0f + 2.0f * float(wide_bot ? extra : 0)), sy = v.bottom.h / 192.0f;
                const float cx = v.bottom.x + (pointer_.x() + float(wide_bot ? extra : 0)) * sx;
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
        // The minimap: the screen not shown, small, where the phone's pad put it (ph::pad::map_*), like a game's
        // corner map. The same picture as that screen would show, kept to its own shape inside the rectangle.
        // (Hidden while the game shows no HUD for half a second: cutscenes. DsPad hides its frame too.)
        ph::pad::map_hidden.store(frame.hud_absent >= 30 || two_displays);  // (two displays: each shows its screen)
        if (v.top_shown != v.bottom_shown && !two_displays && ph::pad::map_w.load() > 0 && ph::pad::map_h.load() > 0 && frame.hud_absent < 30) {
            const int layer = v.top_shown ? 1 : 0;
            const int layer_extra = layer == frame.wide_layer ? extra : 0;
            const float aspect = (256.0f + 2.0f * float(layer_extra)) / 192.0f;
            const float bx = float(ph::pad::map_x.load()), by = float(ph::pad::map_y.load());
            const float bw = float(ph::pad::map_w.load()), bh = float(ph::pad::map_h.load());
            ph::Rect r{bx, by, bw, bh};
            if (bw / bh > aspect) r.w = bh * aspect, r.x = bx;  // (anchored to the corner it sits in: left and bottom)
            else r.h = bw / aspect, r.y = by + bh - r.h;
            // A text box under it (dialogue, a choice): the minimap goes up, just above the highest such box.
            {
                const ph::Rect& main_r = v.top_shown ? v.top : v.bottom;
                const int main_layer = v.top_shown ? 0 : 1;
                const int main_extra = main_layer == frame.wide_layer ? extra : 0;
                const float mx = main_r.w / (256.0f + 2.0f * float(main_extra)), my = main_r.h / 192.0f;
                std::vector<ph::TextBox> boxes;
                ph::text_boxes(main_layer, boxes);
                float bottom = r.y + r.h;
                for (const ph::TextBox& b : boxes) {
                    const float x0 = main_r.x + (b.x0 + float(main_extra)) * mx, x1 = main_r.x + (b.x1 + float(main_extra)) * mx;
                    const float y0 = main_r.y + b.y0 * my, y1 = main_r.y + b.y1 * my;
                    if (x0 < r.x + r.w && x1 > r.x && y0 < bottom && y1 > r.y) bottom = std::min(bottom, y0 - 6.0f);
                }
                const float dy = std::min(0.0f, std::max(bottom - r.h, 0.0f) - r.y);
                r.y += dy;
                ph::pad::map_dy.store(int(std::lround(dy)));
            }
            gl_->screen(frame, layer, r, view.smooth, extra > 0);
            // (Not the top screen's text when it is already shown as subtitles: drawn twice, at two sizes, the HD
            // font's atlas would be rebuilt every frame.)
            if (!(view.subtitles && layer == 0))
                gl_->draw_hd_text(layer, r, layer_extra, layer_extra ? frame_hud.data() : nullptr, layer_extra ? frame_hud_count : 0);
        }
        // Frames per second: the game's frames shown, counted over a second.
        if (count_game_frame) fps_frames_++;
        if (count_game_frame) if (const uint64_t now = SDL_GetTicks(); now - fps_since_ >= 1000) {
            ph::pad::game_fps10 = int(fps_frames_ * 10000 / (now - fps_since_));
            fps_frames_ = 0;
            fps_since_ = now;
        }
        if (ph::pad::fps.load()) {  // (the PC menu, F4 and the phone menu all set it)
            char text[16];
            std::snprintf(text, sizeof text, "%d.%d", ph::pad::game_fps10.load() / 10, ph::pad::game_fps10.load() % 10);
            // In a corner of the picture (not of the window: on the phone its bars hold the controls).
            ph::Rect pic = v.top_shown ? v.top : v.bottom;
            if (v.top_shown && v.bottom_shown) {
                const float x1 = std::max(v.top.x + v.top.w, v.bottom.x + v.bottom.w);
                const float y1 = std::max(v.top.y + v.top.h, v.bottom.y + v.bottom.h);
                pic.x = std::min(v.top.x, v.bottom.x), pic.y = std::min(v.top.y, v.bottom.y);
                pic.w = x1 - pic.x, pic.h = y1 - pic.y;
            }
            const float size = 12 * ui, bw = size * float(std::strlen(text)) + 8 * ui, bh = size + 8 * ui;
            const int corner = ph::pad::fps_corner.load();
            const float bx = (corner & 1) ? pic.x + pic.w - bw - 4 * ui : pic.x + 4 * ui;
            const float by = (corner & 2) ? pic.y + pic.h - bh - 4 * ui : pic.y + 4 * ui;
            gl_->fill({bx, by, bw, bh}, 0xA0000000);
            gl_->text(bx + 4 * ui, by + 4 * ui, size, text, 0xFFFFFFFF);
        }
        if (const std::string pick = ph::temple::picker_text(); !pick.empty()) {  // the lobby's floor picker
            const ph::Rect pic = v.top_shown ? v.top : v.bottom;
            const float size = 14 * ui, tw = size * float(pick.size());
            const float x = pic.x + std::max(4 * ui, (pic.w - tw) / 2), y = pic.y + 28 * ui;
            gl_->fill({x - 8 * ui, y - 8 * ui, tw + 16 * ui, size + 16 * ui}, 0xC0000000);
            gl_->text(x, y, size, pick, 0xFFFFFFFF);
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
                    if (!times_[size_t(i)].empty() && ph::read_png(slot_file(s_.state_dir, i + 1, "png").string(), px, tw, th) &&
                        tw == kW && th == kH * 2)
                        gl_->set_thumbnail(i, px.data());
                }
            }
            ph::Menu menu;
            menu.open = true;
            menu.page = page;
            menu.category = category;
            menu.capture = capture;
            menu.bind_focus = bind_focus;
            menu.selected = selected;
            menu.ach_filter = ach_filter;
            menu.ach_scroll = ach_scroll;
            menu.ach_reset_confirm = ach_reset_confirm;
            ph::MenuState ms{view.layout, view.gpu, view.scale, view.smooth, view.fps, view.fullscreen, s_.gpu_failed.load(),
                             view.slot, times_};
            ms.fps_corner = view.fps_corner;
            ms.stretch = view.stretch;
            ms.resume_time = resume_time_;
            ms.stick = view.stick;
            ms.wide = view.wide;
            ms.textures = view.textures;
            ms.fixes = view.fixes;
            ms.interp = view.interp;
            ms.compute = view.compute;
            ms.language = view.language;
            ms.europe = s_.europe;
            ms.hd_text = view.hd_text;
            ms.unpaced = ph::pad::unpaced.load();
            ms.subtitles = view.subtitles;
            ms.buttons = view.buttons;
            ms.pad_play = view.pad_play;
            ms.rom_patched = s_.rom_patched;
            if (page == 2) ms.achievements = s_.achievements.snapshot();
            const int layer = view.layout == Layout::Top ? 0 : 1;  // the screen the player looks at
            menu.draw(*gl_, ms, float(w), float(h), ui, float(ph::pad::game_fps10.load()) / 10.0f,
                      [&](int slot, const ph::Rect& r) { gl_->thumbnail(slot, layer, r); });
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
        if (unpaced_ || ph::pad::unpaced.load() || s_.fast_forward.load()) {
            next_ = now;
            work_start_ = clock::now();
            return;
        }
        const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(kFrameSeconds));
        if (next_.time_since_epoch().count() == 0 || now - next_ > std::chrono::milliseconds(100)) next_ = now;
        next_ += period;
        if (next_ > now) SDL_DelayPrecise(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(next_ - now).count()));
        work_start_ = clock::now();
    }

    ph::PerfHint perf_hint_;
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
    bool continue_ = false, resume_ = false;  // (set_resume)
    bool resume_cleared_ = false;  // the resume state was deleted as older than a cartridge save
    bool resume_pending_ = false;  // the resume state was asked for while another state was being saved
    std::vector<uint32_t> thumb_;        // the picture of the state being saved
    uint64_t frames_ = 0;
    double last_present_ms_ = 0;  // (present time of the last frame, for the frame-time probe)
    uint64_t video_asked_ = 0;  // the frame of the last renderer change asked for
    uint64_t fps_since_ = 0, fps_frames_ = 0;  // (the FPS counter)
    std::chrono::steady_clock::time_point next_{};
    ph::GlPresenter* gl_ = nullptr;  // (null: the phone's fallback, the main thread draws)
    ph::Stick stick_;
    ph::actions::Layout play_;    // Button actions (ph_actions.hpp)
    ph::actions::Pointer pointer_;  // ... and its pointer on the game's screens
#ifndef __ANDROID__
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
};

int SDLCALL game_thread(void* p) {
    auto* a = static_cast<GameThreadArgs*>(p);
    // The display's OpenGL context lives on this thread: the runtime's GPU renderer draws with it here.
    ph::GlPresenter gl;
    std::string error;
    const bool have_gl = gl.init(a->window, error);
    std::fprintf(stderr, "[diag] game_thread: gl.init done, have_gl=%d\n", have_gl ? 1 : 0);
    if (have_gl) {
        std::fprintf(stderr, "video: OpenGL %s%s\n", gl.version().c_str(), gl.gpu_ok() ? "" : " (no GPU renderer)");
        ph::log::set_gpu("OpenGL " + gl.version() + (gl.gpu_ok() ? "" : " (no GPU renderer)"));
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
        ph::log::set_gpu("no OpenGL ES 3: " + error);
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
        // (rt is destroyed here, on this thread: the GPU renderer's resources need the context)
    }
    if (have_gl) {
        ph::second::release();
        gl.shutdown();
    }
    a->shared->game_done = true;
    return 0;
}

// The keyboard and gamepad through the player's button map (the menu's Buttons category; button_map.hpp). The
// numbers it keeps are SDL's own:
static_assert(ph::kPadSouth == SDL_GAMEPAD_BUTTON_SOUTH && ph::kPadEast == SDL_GAMEPAD_BUTTON_EAST &&
              ph::kPadWest == SDL_GAMEPAD_BUTTON_WEST && ph::kPadNorth == SDL_GAMEPAD_BUTTON_NORTH &&
              ph::kPadBack == SDL_GAMEPAD_BUTTON_BACK && ph::kPadGuide == SDL_GAMEPAD_BUTTON_GUIDE &&
              ph::kPadStart == SDL_GAMEPAD_BUTTON_START && ph::kPadLeftStick == SDL_GAMEPAD_BUTTON_LEFT_STICK &&
              ph::kPadRightStick == SDL_GAMEPAD_BUTTON_RIGHT_STICK &&
              ph::kPadLeftShoulder == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER &&
              ph::kPadRightShoulder == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER &&
              ph::kPadUp == SDL_GAMEPAD_BUTTON_DPAD_UP && ph::kPadDown == SDL_GAMEPAD_BUTTON_DPAD_DOWN &&
              ph::kPadLeft == SDL_GAMEPAD_BUTTON_DPAD_LEFT && ph::kPadRight == SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
static_assert(SDL_SCANCODE_X == 27 && SDL_SCANCODE_Z == 29 && SDL_SCANCODE_RSHIFT == 229 && SDL_SCANCODE_BACKSPACE == 42);

uint32_t keyboard_buttons(const ph::ButtonMap& m) {
    const bool* k = SDL_GetKeyboardState(nullptr);
    uint32_t b = 0;
    for (int i = 0; i < ph::kDsButtons; i++)
        if (const int sc = m.key[size_t(i)]; sc > 0 && sc < SDL_SCANCODE_COUNT && k[sc]) b |= ph::ds_bit(i);
    if (m.select_key2 > 0 && m.select_key2 < SDL_SCANCODE_COUNT && k[m.select_key2]) b |= ntr::KeySelect;
    return b;
}

uint32_t key_bit(const ph::ButtonMap& m, SDL_Scancode sc) { return ph::key_bits(m, int(sc)); }

// Gamepad: by position by default (the DS's A is the right face button, as on a Nintendo pad), else as remapped.
uint32_t pad_button_bit(const ph::ButtonMap& m, int button) { return ph::pad_bits(m, button); }

// `stick`: the left stick is the analog stick (ph_stick.hpp), not the D-pad.
uint32_t gamepad_buttons(SDL_Gamepad* pad, bool stick, const ph::ButtonMap& m) {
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
    const ph::Views v = ph::compute_views(float(win_w), float(win_h), layout, stretch, wide_extra, wide_layer);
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
    const std::string picked = ph::win_pick_rom(error);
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
        error = ph::unpack_toolchain(u8(tools));
#ifdef PH_PC_CLANG
        // clang first (pc_optimizer.cpp): recompile to C, then clang -O2 compiles it; TinyCC only when that fails.
        if (error.empty()) {
            const fs::path opt = ph::pc_opt_dir(data_dir);
            std::error_code opt_ec;
            std::atomic<int> step{0};
            std::string clang_error = ph::build_game(u8(rom_path), u8(tools), u8(module), u8(data_dir / "build-work"),
                                                     step, u8(opt / "gen"), false);
            if (clang_error.empty()) {
                fs::rename(tools / "tcc" / "include", opt / "inc", opt_ec);
                if (!opt_ec) fs::rename(tools / "rt", opt / "rt", opt_ec);
                if (opt_ec) clang_error = "cannot keep the compiler's headers: " + opt_ec.message();
            }
            if (clang_error.empty()) {
                clang_phase = true;
                clang_error = ph::pc_clang_build(data_dir, module, progress);
            }
            fs::remove_all(opt, opt_ec);
            if (!clang_error.empty()) {  // (TinyCC: a working, slower game)
                std::fprintf(stderr, "setup: clang failed, TinyCC instead: %s\n", clang_error.c_str());
                clang_phase = false;
                error = ph::build_game(u8(rom_path), u8(tools), u8(module), u8(data_dir / "build-work"), progress);
            }
        }
#else
        if (error.empty())
            error = ph::build_game(u8(rom_path), u8(tools), u8(module), u8(data_dir / "build-work"), progress);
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
    ph::BugReportInfo info{data_dir, "none", "(no ROM yet)", "-", renderer_text(s)};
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
    const fs::path report = ph::write_bug_report(info, error);
    if (!report.empty()) ph::open_bug_report(report, info, error);
    if (!error.empty()) error_box(error);
}

std::string mib(uintmax_t bytes) { return std::to_string((bytes + (1u << 19)) >> 20) + " MB"; }

std::string u8_string(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

// 0: quit, 1: start the game, 2: continue from the resume state. `rom_path` becomes the ROM the game was built from
// when the player builds again here; game/ph_game.id is written after each build (removed when one fails, so the
// next start builds again). Saves, save states and settings stay.
int run_launcher(const fs::path& data_dir, fs::path& rom_path, const fs::path& module, const fs::path& id_path,
                 const std::string& exe_id) {
    const fs::path settings_path = data_dir / "settings.ini";
    Settings s = load_settings(settings_path);
    ph::launcher::Window win(kTitle, ph::kHdFontData, ph::kHdFontSize);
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
        ph::launcher::View v;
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
        const bool gl = s.gpu && !s.compute;  // (texture filtering: the OpenGL renderer only)
        int res = 1;
        for (int i = 0; i < 4; i++)
            if (kScales[i] == s.scale) res = i;
        v.options = {
            {"Screen", {"Touch", "Top", "Both"}, int(s.layout), {true, true, true}},
            {"Renderer", {"Software", "GPU", "Compute"}, !s.gpu ? 0 : s.compute ? 2 : 1, {true, true, true}},
            {"Resolution", {"2x", "4x", "6x", "8x"}, res, {s.gpu, s.gpu, s.gpu, s.gpu}},
            {"3D textures", {"Pixels", "Smooth", "Sharp", "xBR"}, gl ? s.textures : 0, {true, gl, gl, gl}},
            {"Widescreen", {"4:3", "16:9", "21:9"}, s.gpu && s.wide ? s.wide_mode : 0, {true, s.gpu, s.gpu}},
            // 3D at 60 fps by blending the game's 30 fps 3D (a test: off until tried; one frame more latency).
            {"3D frame rate (test)", {"30 fps", "60 fps"}, s.interp ? 1 : 0, {true, true}},
            {"Fullscreen", {"Off", "On"}, s.fullscreen ? 1 : 0, {true, true}},
            {"HD text", {"Off", "On"}, s.hd_text ? 1 : 0, {true, true}},
            // Developer option, for testing only (gameplay bugs may happen; not saved): no 60 fps limit, no sound.
            {"Developer (testing only)", {"60 fps", "Unpaced"}, ph::pad::unpaced.load() ? 1 : 0, {true, true}},
        };
        switch (win.run(v)) {
            case ph::launcher::Action::Quit: return 0;
            case ph::launcher::Action::Play: return 1;
            case ph::launcher::Action::Continue: return 2;
            case ph::launcher::Action::Rebuild: {
                const fs::path from = kept_rom(data_dir);
                build(from.empty() ? rom_path : from);  // (none at all: the setup asks for one)
                break;
            }
            case ph::launcher::Action::ChangeRom: {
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
            case ph::launcher::Action::OpenFolder: {
                fs::create_directories(data_dir, ec);
                const auto u8 = fs::absolute(data_dir, ec).generic_u8string();
                const std::string url = "file:///" + std::string(u8.begin(), u8.end());
                if (!SDL_OpenURL(url.c_str())) error_box("Cannot open " + url + ": " + SDL_GetError());
                break;
            }
            case ph::launcher::Action::ReportBug: launcher_bug_report(data_dir, rom, s); break;
            case ph::launcher::Action::Changed: {
                const int c = v.options[size_t(win.changed_option)].chosen;
                switch (win.changed_option) {
                    case 0: s.layout = Layout(c); break;
                    case 1: s.gpu = c >= 1, s.compute = c == 2; break;
                    case 2: s.scale = kScales[c]; break;
                    case 3: s.textures = c; break;
                    case 4:
                        s.wide = c != 0;
                        if (c) s.wide_mode = c;
                        break;
                    case 5: s.interp = c == 1; break;
                    case 6: s.fullscreen = c == 1; break;
                    case 7: s.hd_text = c == 1; break;
                    case 8: ph::pad::unpaced = c == 1; break;  // (not saved: the next start is paced)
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
    // ---- arguments ----
    fs::path rom_path, save_path, data_dir, script_path, module_path = ph::default_module_path();
    uint64_t exit_after = 0;
    bool fullscreen_arg = false, unpaced = false, read_only_save = false, continue_arg = false, wide_arg = false, wide21_arg = false;
    bool fps_probe_arg = false, hd_text_arg = false, frame_time_arg = false, setup_arg = false, no_launcher_arg = false;
    bool interpolate_arg = false, gx_probe_arg = false, gx_check_arg = false, arm7_pc_arg = false;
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
        else if (a == "--read-only-save") read_only_save = true;
        else if (a == "--continue") continue_arg = true;
        else if (a == "--wide") wide_arg = true;
        else if (a == "--wide21") wide_arg = wide21_arg = true;
        else if (a == "--fps-probe") fps_probe_arg = true;
        else if (a == "--interpolate") interpolate_arg = true;
        else if (a == "--gx-probe") gx_probe_arg = true;
        else if (a == "--gx-check") gx_check_arg = true;
        else if (a == "--gx-dump-at-frame" && has) gx_dump_arg = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--frame-time") frame_time_arg = true;
        else if (a == "--arm7-pc") arm7_pc_arg = true;
        else if (a == "--textures" && has) textures_arg = argv[++i];
        else if (a == "--fixes" && has) fixes_arg = std::atoi(argv[++i]);
        else if (a == "--language" && has) {
            language_arg = parse_language(argv[++i]);
            if (language_arg < kLangAuto) {
                std::fprintf(stderr, "unknown language %s (expected auto, en, fr, es, ja, de or it)\n", argv[i]);
                return 2;
            }
        }
        else if (a == "--hd-text") hd_text_arg = true;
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
    // Everything printed from here on also goes to <data>/log.txt (log_file.hpp), for bug reports.
    if (!testing) {
        ph::log::start(data_dir);
        std::fprintf(stderr, "%s, %s\n", kTitle, SDL_GetPlatform());
    }
#ifdef __ANDROID__
    // A shell APK (built with -PphShell) carries no game: the game is built on the phone from the player's ROM into
    // game/libph_game.so in the app's files (LauncherActivity + GameBuilder), so a change to the program needs only the
    // small APK reinstalled. A module there is used in either APK.
    // (SDL_GetBasePath is not the files dir on Android: use the internal storage path.)
    if (const char* files = SDL_GetAndroidInternalStoragePath();
        files && module_path == ph::default_module_path() && fs::exists(fs::path(files) / "game" / "libph_game.so", ec))
        module_path = fs::path(files) / "game" / "libph_game.so";
#endif
#ifdef PH_PC_SETUP
    // No ph_game next to the program (a release download): the game lives in the data folder, built here from the
    // player's ROM on the first start (or with --setup); the ROM is kept there too.
    if (module_path == ph::default_module_path() && !fs::exists(module_path, ec)) {
        module_path = data_dir / "game" / "ph_game.dll";
        const bool rom_beside = fs::exists(base / "rom" / "azee.nds", ec) || fs::exists(base / "rom" / "azep.nds", ec);
        if (rom_path.empty() && !rom_beside) rom_path = kept_rom(data_dir);
        // The built game belongs to the exe that built it (its runtime, recompiler and hook lists): a new exe (an
        // update) rebuilds it from the kept ROM, without asking. game/ph_game.id holds the builder exe's SHA-1.
        const fs::path id_path = data_dir / "game" / "ph_game.id";
        std::string exe_id;
        if (const std::string exe = ph::win_exe_path(); !exe.empty())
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
            const int chosen = run_launcher(data_dir, rom_path, module_path, id_path, exe_id);
            if (chosen == 0) return 0;
            continue_arg = chosen == 2;
        }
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
    const fs::path settings_path = data_dir / "settings.ini";
    ph::temple::set_dir(data_dir);

    // ---- the ROM and the recompiled game ----
    std::vector<uint8_t> rom = read_file(rom_path);
    if (rom.empty()) return error_box("Cannot read the game ROM: " + rom_path.string()), 1;
    const ntr::Sha1Digest rom_digest = ntr::sha1(rom);
    const ntr::KnownRom* known = ntr::find_known_rom(rom_digest);
    if (!known || !known->supported || !ph::select_release(known->game_code))
        return error_box(rom_path.string() + " is not a supported Phantom Hourglass dump (USA or Europe, clean or patched)."), 1;
    if (save_path.empty()) {
        std::string lower_code = known->game_code;
        for (char& ch : lower_code)
            if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
        save_path = data_dir / "saves" / (lower_code + ".sav");
    }
    ntr::GameCode code;
    std::string error;
    if (!ph::load_game_module(module_path, code, error)) return error_box(error), 1;
    if (!code.game_code.empty() && code.game_code != known->game_code)
        return error_box("The recompiled game module (" + module_path.string() + ") was built for " + code.game_code +
                         ", not " + known->game_code + ": rebuild it (2-BUILD.ps1) with the matching ROM."),
               1;
    std::vector<ScriptStep> script;
    if (!script_path.empty() && !load_script(script_path, script, error)) return error_box(error), 1;

    Settings settings = testing ? Settings{} : load_settings(settings_path);
    if (testing) settings.language = kLangEn;  // scripted tests stay deterministic unless --language overrides it
    if (fullscreen_arg) settings.fullscreen = true;
    if (wide_arg) settings.wide = true;
    if (wide21_arg) settings.wide_mode = 2;
    if (textures_arg == "pixels") settings.textures = 0;
    else if (textures_arg == "smooth") settings.textures = 1;
    else if (textures_arg == "sharp") settings.textures = 2;
    else if (textures_arg == "xbr") settings.textures = 3;
    if (fixes_arg >= 0 && fixes_arg <= 3) settings.fixes = fixes_arg;
    if (language_arg >= kLangAuto) settings.language = language_arg;
    if (hd_text_arg) settings.hd_text = true;
    if (interpolate_arg) settings.interp = true;
    // "opengl" = "gpu" (melonDS's OpenGL renderer), the name ST and phoneperf use.
    if (renderer_arg == "gpu" || renderer_arg == "opengl") settings.gpu = true, settings.compute = false;
    else if (renderer_arg == "compute") settings.gpu = settings.compute = true;
    else if (renderer_arg == "software") settings.gpu = false;
    if (std::find(std::begin(kScales), std::end(kScales), scale_arg) != std::end(kScales)) settings.scale = scale_arg;
#ifdef __ANDROID__
    settings.layout = Layout::Bottom;  // (on the phone the on-screen pad chooses the screens: it starts on the touch screen)
#endif
    ph::pad::fps = settings.fps;
    ph::pad::fps_corner = settings.fps_corner;
    ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);

    // ---- window: the largest whole multiple of the DS screen that fits the desktop with room to spare ----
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
    ph::set_gl_attributes();
#ifdef __ANDROID__
    const SDL_WindowFlags window_flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_OPENGL;
#else
    const SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_OPENGL;
#endif
    SDL_Window* window = SDL_CreateWindow(kTitle, win_w, win_h, window_flags);
    if (!window) return error_box(std::string("Cannot open a window: ") + SDL_GetError()), 1;
    SDL_SetWindowMinimumSize(window, kW, kH);
    if (settings.fullscreen) SDL_SetWindowFullscreen(window, true);


    // ---- sound: 48 kHz stereo, as the runtime makes it ----
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
    SDL_AudioStream* audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (audio) SDL_ResumeAudioStreamDevice(audio);
    else std::fprintf(stderr, "audio: %s (playing without sound)\n", SDL_GetError());

    // ---- the game, on its own thread with a large stack (the recompiled code nests deeply) ----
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
    shared.achievements.load(data_dir / "saves" / "achievements.txt", read_only_save || testing);
    ph::pad::achievements.store(&shared.achievements);
    Host host(shared, window, audio, std::move(script), exit_after, unpaced);
    // (a benchmark, --exit-after-frames without a script, may start from the resume state: --continue)
    host.set_resume(continue_arg && script_path.empty(), !testing);
#ifdef __ANDROID__
    const bool lifecycle_watch_registered = SDL_AddEventWatch(watch_android_lifecycle, &shared);
    if (!lifecycle_watch_registered) std::fprintf(stderr, "android: could not register SDL lifecycle event watch: %s\n", SDL_GetError());
#endif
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
    args.options.video = video_for(settings);
    ph::set_wide_extra(args.options.video.wide_extra);
    std::fprintf(stderr, "save: %s (%zu bytes), language: %s\n", save_path.string().c_str(), args.options.save_data.size(),
                 language_name(args.options.language));
    if (args.options.frame_time)
        std::fprintf(stderr, "frame-time: probe on (settings frame_time=1 or --frame-time); one line every 60 frames\n");
    if (settings.interp)
        std::fprintf(stderr, "interpolate: 3D scenes blended to 60 fps (one frame of latency; smooths motion, does not fix speed)\n");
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
    open_first_pad();
    auto flush_save = [&] {
        std::vector<uint8_t> data;
        {
            std::lock_guard<std::mutex> lock(shared.save_mutex);
            if (!shared.save_dirty) return;
            shared.save_dirty = false;
            data = shared.save;
        }
        if (read_only_save) return;
        if (!write_file_atomic(save_path, data)) std::fprintf(stderr, "save: cannot write %s\n", save_path.string().c_str());
    };
    // Quitting: first the resume state (for Continue), at the game's next moment; quit without it after a while.
    uint64_t quit_deadline = 0;
    auto request_quit = [&] {
        if (testing || shared.started.load() != 1 || quit_deadline || shared.resume_done.load()) {
            shared.quit = true;
            return;
        }
        quit_deadline = SDL_GetTicks() + 7000;  // (the runtime gives up after about five seconds)
        shared.state_save = kResumeSlot;
    };
#ifndef __ANDROID__
    // (On the phone the start screen has a Continue button.)
    if (!testing && !continue_arg && !resume_time(shared.state_dir).empty())
        shared.say("F9: continue from where you quit", 8000);
#endif
#ifndef __ANDROID__
    ph::Menu menu;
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
        ph::MenuState ms{settings.layout, settings.gpu, settings.scale, settings.smooth, settings.fps,
                         settings.fullscreen, shared.gpu_failed.load(), settings.slot, slot_times(shared.state_dir)};
        ms.fps_corner = settings.fps_corner;
        ms.stretch = settings.stretch;
        ms.resume_time = resume_time(shared.state_dir);
        ms.stick = settings.stick;
        ms.wide = settings.wide;
        ms.textures = settings.textures;
        ms.fixes = settings.fixes;
        ms.interp = settings.interp;
        ms.compute = settings.compute;
        ms.language = settings.language;
        ms.europe = is_europe;
        ms.hd_text = settings.hd_text;
        ms.unpaced = ph::pad::unpaced.load();
        ms.subtitles = settings.subtitles;
        ms.buttons = settings.buttons;
        ms.pad_play = settings.pad_play;
        ms.rom_patched = rom_patched;
        if (menu.page == 2) ms.achievements = shared.achievements.snapshot();
        return ms;
    };
    auto menu_done = [&](const ph::MenuState& ms, ph::MenuResult r) {
        const bool video = ms.gpu != settings.gpu || ms.compute != settings.compute || ms.scale != settings.scale ||
                           ms.wide != settings.wide ||
                           ms.textures != settings.textures || ms.fixes != settings.fixes ||
                           ms.textures != settings.textures || ms.fixes != settings.fixes ||
                           ms.interp != settings.interp;
        const bool lang_changed = ms.language != settings.language;
        if (r == ph::MenuResult::Quit) request_quit();
        settings.layout = ms.layout, settings.gpu = ms.gpu, settings.scale = ms.scale;
        settings.smooth = ms.smooth, settings.fps = ms.fps, settings.slot = ms.slot;
        settings.fps_corner = ms.fps_corner, settings.stretch = ms.stretch;
        settings.stick = ms.stick;
        settings.buttons = ms.buttons;
        settings.pad_play = ms.pad_play;
        settings.wide = ms.wide;
        settings.textures = ms.textures;
        settings.fixes = ms.fixes;
        settings.interp = ms.interp;
        settings.compute = ms.compute;
        settings.language = ms.language;
        ph::pad::unpaced = ms.unpaced;  // (not saved: every start is paced again)
        if (ms.hd_text != settings.hd_text || ms.subtitles != settings.subtitles) {
            settings.hd_text = ms.hd_text;
            settings.subtitles = ms.subtitles;
            ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);
        }
        if (ms.fullscreen != settings.fullscreen) set_fullscreen(ms.fullscreen);
        ph::pad::fps = settings.fps;
        ph::pad::fps_corner = settings.fps_corner;
        if (lang_changed) {
            if (!testing) save_settings(settings_path, settings);
            shared.say("Language applies on next launch (not Continue)", 5000);
        }
        if (r == ph::MenuResult::SaveState) shared.state_save = settings.slot;
        if (r == ph::MenuResult::LoadState) {  // (back to the game to see it)
            shared.state_load = settings.slot;
            menu.open = false;
        }
        if (r == ph::MenuResult::Continue) {
            shared.state_load = kResumeSlot;
            menu.open = false;
        }
        if (r == ph::MenuResult::ResetAchievements) {
            shared.achievements.reset_all();
            shared.say("Achievements reset");
        }
        if (r == ph::MenuResult::ReportBug) {
            // The report file in the data folder, then the folder and GitHub's new-issue page (the browser over a
            // windowed game).
            if (!testing) save_settings(settings_path, settings);
            ph::BugReportInfo info{data_dir, known->game_code, known->description, ntr::to_hex(rom_digest),
                                   renderer_text(settings)};
            std::string report_error;
            const fs::path report = ph::write_bug_report(info, report_error);
            if (!report.empty()) {
                if (settings.fullscreen) set_fullscreen(false);
                menu.open = false;
                ph::open_bug_report(report, info, report_error);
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
                        ph::MenuState ms = menu_state();
                        menu_done(ms, menu.bind_input(b, 0, ms));
                        break;
                    }
                    const int ds = ph::ds_of_pad(settings.buttons, b);  // (the DS button it is, -1: none)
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
                        // menu keys here: L3 is Tab, R3 saves a state.)
                        if (b == SDL_GAMEPAD_BUTTON_LEFT_STICK) k = SDL_SCANCODE_TAB;
                        else if (b == SDL_GAMEPAD_BUTTON_RIGHT_STICK) k = SDL_SCANCODE_S;
                        else switch (ds) {  // (by the map: the DS's A chooses wherever the player put it)
                            case ph::kDsUp: k = SDL_SCANCODE_UP; break;
                            case ph::kDsDown: k = SDL_SCANCODE_DOWN; break;
                            case ph::kDsLeft: k = SDL_SCANCODE_LEFT; break;
                            case ph::kDsRight: k = SDL_SCANCODE_RIGHT; break;
                            case ph::kDsA: k = SDL_SCANCODE_RETURN; break;
                            case ph::kDsB:
                            case ph::kDsStart: k = SDL_SCANCODE_ESCAPE; break;
                            case ph::kDsL: k = SDL_SCANCODE_PAGEUP; break;    // category
                            case ph::kDsR: k = SDL_SCANCODE_PAGEDOWN; break;
                            case ph::kDsSelect: k = SDL_SCANCODE_TAB; break;  // next page
                            case ph::kDsX: k = SDL_SCANCODE_S; break;         // save states: save
                            case ph::kDsY: k = SDL_SCANCODE_L; break;         // ...load
                            default: break;
                        }
                        if (k != SDL_SCANCODE_UNKNOWN) {
                            ph::MenuState ms = menu_state();
                            menu_done(ms, menu.key(k, ms));
                        }
                        break;
                    }
                    // (No L3 screen swap here: the fork's L3 toggles the touch cursor, and ZL already swaps screens.)
                    // Start: also a tap on the game's Menu button, which is on the touch screen (issue #24).
                    // (fork: the physical START button, like the chord above — not the mapped DS Start.)
                    if (b == SDL_GAMEPAD_BUTTON_START && !testing) menu_tap = 6;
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
                        ph::MenuState ms = menu_state();
                        menu_done(ms, menu.click(e.button.x * density, e.button.y * density, float(win_pw), float(win_ph),
                                                 ui, ms));
                    }
                    break;
                case SDL_EVENT_MOUSE_WHEEL:
                    if (testing) break;
                    if (menu.open && menu.page == 2) {
                        ph::MenuState ms = menu_state();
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
                        ph::MenuState ms = menu_state();
                        menu_done(ms, menu.bind_input(-1, int(k), ms));
                        break;
                    }
                    if (menu.open) {  // the menu has the keyboard
                        ph::MenuState ms = menu_state();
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
                        ph::pad::fps = settings.fps;
                    } else if (k == SDL_SCANCODE_F12) {  // screenshot of both screens
                        shared.shot_request = true;
                    } else if (k == SDL_SCANCODE_F5) {  // save state, to the slot chosen in the menu
                        shared.state_save = settings.slot;
                    } else if (k == SDL_SCANCODE_F8) {  // load it
                        shared.state_load = settings.slot;
                    } else if (k == SDL_SCANCODE_F9) {  // continue from where the game was quit
                        shared.state_load = kResumeSlot;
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
        uint32_t gamepad_held =
            (menu_open || cursor_active ? 0u : gamepad_buttons(pad, settings.stick, settings.buttons));
        // (a half-chord waiting, or a chord's half still held, is not a held button for the game)
        if (chord_pending_back || chord_swallowed_back)
            gamepad_held &= ~pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_BACK);
        if (chord_pending_start || chord_swallowed_start)
            gamepad_held &= ~pad_button_bit(settings.buttons, SDL_GAMEPAD_BUTTON_START);
        shared.held = (menu_open ? 0u : keyboard_buttons(settings.buttons)) | gamepad_held | ph::pad::held.load();
        if (const uint32_t p = ph::pad::pressed.exchange(0); p && !menu_open) shared.pressed |= p;  // (on-screen presses)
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
        if (const int want = ph::pad::stick_mode.exchange(-1); want >= 0) settings.stick = want != 0;
        shared.stick_on = settings.stick && !menu_open && !cursor_active;
        // (fork: Button actions are off while the touch cursor is on too — the cursor owns the pad then,
        // so the pointer and the hooks must not also read it.)
        shared.pad_play = settings.pad_play && !rom_patched && !menu_open && !cursor_active;
        {
            float sx = float(ph::pad::stick_x.load()) / 1000.0f, sy = float(ph::pad::stick_y.load()) / 1000.0f;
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
            float px = float(ph::pad::stick_x.load()) / 1000.0f, py = float(ph::pad::stick_y.load()) / 1000.0f;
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
                      ph::pad::blow.load();
        shared.blow_sample = (!menu_open && keys[SDL_SCANCODE_N]) || rstick_dir == 4 || ph::pad::blow_sample.load();
        // The lid: closed while C is held (or the pad's Lid button is on).
        ntr::set_lid_closed((!menu_open && keys[SDL_SCANCODE_C]) || rstick_dir == 3 || ph::pad::lid.load());
        // Choices from the Android app's on-screen pad and menu.
        bool changed = false;
        if (const int want = ph::pad::show.exchange(-1); want >= 0 && want <= 2) settings.layout = Layout(want), changed = true;
        if (const int want = ph::pad::smooth.exchange(-1); want >= 0) settings.smooth = want != 0, changed = true;
        if (const int want = ph::pad::hd_text.exchange(-1); want >= 0) {
            settings.hd_text = want != 0;
            ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);
            changed = true;
        }
        if (const int want = ph::pad::subtitles.exchange(-1); want >= 0) {
            settings.subtitles = want != 0;
            ph::set_hd_text_enabled(settings.hd_text || settings.subtitles);
            changed = true;
        }
        if (const int want = ph::pad::pad_play.exchange(-1); want >= 0) settings.pad_play = want != 0, changed = true;
        if (ph::pad::pad_map_new.exchange(false)) {
            std::lock_guard<std::mutex> lock(ph::pad::pad_map_mutex);
            ph::parse_pad_map(ph::pad::pad_map_text, settings.buttons);
            changed = true;
        }
        if (const int want = ph::pad::stretch.exchange(-1); want >= 0) settings.stretch = want != 0, changed = true;
        bool video = false;
        if (const int want = ph::pad::wide_mode.exchange(-1); want >= 0 && want <= 2) {
            const bool on = want != 0;
            const int mode = on ? want : settings.wide_mode;
            if (settings.wide != on || (on && settings.wide_mode != mode))
                settings.wide = on, settings.wide_mode = mode, changed = video = true;
        }
        if (const int want = ph::pad::textures.exchange(-1); want >= 0 && want <= 3 && want != settings.textures)
            settings.textures = want, changed = video = true;
        if (const int want = ph::pad::fixes.exchange(-1); want >= 0 && want <= 3 && want != settings.fixes)
            settings.fixes = want, changed = video = true;
        if (const int want = ph::pad::interpolate.exchange(-1); want >= 0 && (want != 0) != settings.interp)
            settings.interp = want != 0, changed = video = true;
        if (const int want = ph::pad::compute.exchange(-1); want >= 0 && (want != 0) != settings.compute)
            settings.compute = want != 0, changed = video = true;
        ph::pad::compute_failed = shared.compute_failed.load();
        if (const int want = ph::pad::video.exchange(-1); want >= 0) {  // (gpu << 8) | scale
            settings.gpu = (want >> 8) != 0;
            if (std::find(std::begin(kScales), std::end(kScales), want & 0xFF) != std::end(kScales)) settings.scale = want & 0xFF;
            changed = video = true;
        }
        ph::pad::gpu_failed = shared.gpu_failed.load();
        if (ph::pad::resume_request.exchange(false)) {  // (the phone's Quit, before it ends the app)
            shared.resume_done = false;
            if (testing || shared.started.load() != 1) shared.resume_done = true;
            else shared.state_save = kResumeSlot;
        }
        ph::pad::resume_done = shared.resume_done.load();
        if (const int slot = ph::pad::state_save.exchange(0); slot >= 1 && slot <= kSlots) shared.state_save = slot;
        if (const int slot = ph::pad::state_load.exchange(0); slot >= 1 && slot <= kSlots) shared.state_load = slot;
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
            ph::MenuState ms = menu_state();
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
        ph::Views views;
        ph::Rect touch_rect;  // the touch screen where the stylus is on it
        bool on_touch = false;
        if (ph::second::active()) {  // (two displays: as the game thread laid them out)
            int sw = 0, sh = 0;
            ph::second::size(sw, sh);
            const ph::DualViews d = ph::compute_views_dual(float(win_pw), float(win_ph), float(sw), float(sh),
                                                           ph::second::layer(), settings.stretch, wide_extra, wide_layer);
            views = d.views;
            float sx = 0, sy = 0;  // a finger on the second display, when it shows the touch screen (the AYN Thor)
            if (d.second_layer == 1 && !menu_open && ph::second::finger(sx, sy) && d.second.w > 0 && d.second.contains(sx, sy))
                on_touch = true, touch_rect = d.second, mx = sx, my = sy;
        } else {
            views = ph::compute_views(float(win_pw), float(win_ph), settings.layout, settings.stretch, wide_extra, wide_layer);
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
        // map it to window pixels through the bottom rect — the inverse of ph::to_ds below (which then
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
            std::array<ph::HudMove, 32> hud{};
            int hud_count = 0;
            if (wide_layer == 1 && wide_extra) {
                std::lock_guard<std::mutex> lock(shared.hud_mutex);
                hud = shared.hud;
                hud_count = shared.hud_count;
            }
            ph::to_ds(touch_rect, wide_layer == 1 ? wide_extra : 0, mx, my, tx, ty, hud.data(), hud_count);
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
            ph::pad::game_fps10 = int(fps_frames * 10000 / (now - fps_since));
            fps_frames = 0;
            fps_since = now;
        }
        if (ph::pad::fps.load()) {
            char text[16];
            std::snprintf(text, sizeof text, "%d.%d", ph::pad::game_fps10.load() / 10, ph::pad::game_fps10.load() % 10);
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
    ph::pad::achievements.store(nullptr);
#ifdef __ANDROID__
    if (lifecycle_watch_registered) SDL_RemoveEventWatch(watch_android_lifecycle, &shared);
#endif
    flush_save();
    if (shared.started == -1) error_box(shared.start_error, window);
    if (!testing) save_settings(settings_path, settings);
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
