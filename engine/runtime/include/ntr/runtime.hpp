// Runtime for recompiled NDS games: the recompiled ARM9 code runs natively and drives the melonDS core,
// which emulates the rest of the console (ARM7, video, sound, timers, DMA, cartridge, Wi-Fi).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ntr/recomp.h"

namespace ntr {

// Recompiled code tables (from the generated func_table.c).
struct GameCode {
    std::string game_code;
    const NtrFuncEntry* functions = nullptr;
    size_t function_count = 0;
    const NtrOverlayInfo* overlays = nullptr;
    size_t overlay_count = 0;
};

// DS buttons (KEYINPUT bit order, with X and Y following L).
enum Key : uint32_t {
    KeyA = 1u << 0, KeyB = 1u << 1, KeySelect = 1u << 2, KeyStart = 1u << 3,
    KeyRight = 1u << 4, KeyLeft = 1u << 5, KeyUp = 1u << 6, KeyDown = 1u << 7,
    KeyR = 1u << 8, KeyL = 1u << 9, KeyX = 1u << 10, KeyY = 1u << 11,
};

// How the DS video output is rendered.
enum class Renderer {
    Software,  // melonDS's software renderer: exact, native 256x192 only
    OpenGL,    // classic OpenGL renderer: 2D and 3D at `scale` x the native resolution (GL 3.2)
    Compute,   // compute-shader renderer: more accurate than OpenGL when upscaled, also at `scale` x (GL 4.3)
    Deko,      // deko3d renderer (Switch): 2D and 3D on the GPU at `scale` x (1-4), texture smoothing as OpenGL
};

const char* renderer_name(Renderer r);

// Filtering of the game's 3D textures (OpenGL renderer): the DS reads each texture with nearest sampling, so upscaled
// textures show their texels as blocks. Smooth blends the four texels around a point; Sharp keeps the texels crisp and
// blends only in a band one pixel wide between them. Xbr redraws the texels' edges as lines (xBR level 2, the pixel-art
// scaler of the xBRZ family, worked out per pixel at any scale: third_party/ffcc_smooth_tex.glsl).
enum class TextureSmoothing { Off, Smooth, Sharp, Xbr };

// The game's HUD, for VideoSettings::hud_sides (third_party: the HUD sides patch, FfccHudProfile).
struct HudProfile {
    bool menu_bar_right = false;   // the Menu button, and the menu bar that slides out with it, are at the right
                                   // (Spirit Tracks); else at the left (Phantom Hourglass)
    bool hanging_from_top = false; // a cluster hanging from the top edge goes to its side whatever its length (Spirit
                                   // Tracks' train horn cord, which swings and is pulled)
    bool hearts_top_left = false;  // the hearts at the top left show that the HUD is up (Phantom Hourglass)
};

struct VideoSettings {
    Renderer renderer = Renderer::Software;
    int scale = 1;                   // internal resolution multiplier for the GL renderers (1-16)
    bool better_polygons = false;    // OpenGL: split quads better (fewer seams in upscaled 3D)
    bool hires_coordinates = true;   // Compute: keep sub-pixel vertex positions when upscaling
    bool stable_textures = false;    // all renderers: cut quads whose texture coordinates no perspective transform fits
                                     // into a grid, so the texture stays on the surface (the DS bends it by the view)
    TextureSmoothing texture_smoothing = TextureSmoothing::Off;  // OpenGL: filtering of the game's textures
    bool threaded = true;            // Software: render 3D on a worker thread
    bool interpolate = false;        // 3D at 60 fps: blend the game's 30 Hz scenes (one frame of latency)
    bool display_rate = false;       // with interpolate and a GL renderer: blend for each displayed frame instead,
                                     // through render_between() (3D at the display's refresh rate)
    int wide_extra = 0;              // OpenGL/Compute: extra 3D pixels on each side of the 256-wide picture, at 1x (widescreen);
                                     // the game's projection must be widened to match (cfie::aspect)
    bool hud_edges = false;          // OpenGL: the HUD's sprite clusters sit at the edges of the wide picture, not in the middle
    int hud_scale = 100;             // OpenGL: the HUD's size in percent
    bool hud_sides = false;          // with hud_edges: clusters in the HUD's top and bottom bands go to their side even
                                     // when not touching the edge, and a full-width bottom bar with the Menu button
    HudProfile hud_profile;          // with hud_sides: where the game has its HUD (the game sets it)
    bool wide_follow_scene = false;  // widescreen: a full-screen viewport is set again each frame from the scene's
                                     // wide state (a game that sets its viewport once per scene: Spirit Tracks)
    bool deko_diag = false;          // deko3d (Switch): the bring-up [diag] log lines and frame dumps (testing only)
    bool present_thread = true;      // deko3d (Switch): the frontend presents on its own thread (opt12, default on since opt13): GetFramebuffers
                                     // does not wait the frame's fence; the presenter waits it via wait_frame_fence
};

// One finished frame of both screens.
struct Frame {
    // Software renderer: the two 256x192 screens (0xAARRGGBB); deko3d (Switch): the same, (256 x 192) * scale each.
    // Null for the GL renderers.
    const uint32_t* top = nullptr;
    const uint32_t* bottom = nullptr;
    // GL renderers: a GL_TEXTURE_2D_ARRAY of (256 x 192) * scale texels (wider with widescreen), layer 0 the top screen,
    // layer 1 the bottom.
    unsigned gl_texture = 0;
    int scale = 1;
    // VideoSettings::present_thread with the deko3d renderer: the staging slot (0 or 1) top/bottom point into.
    // The presenter thread calls Runtime::wait_frame_fence(fb_slot) before reading them. -1: no fence to wait
    // (the software renderer's buffers, or the setting off: GetFramebuffers already waited).
    int fb_slot = -1;
    // Widescreen: the array texture is (256 + 2 * wide_extra) * scale texels wide (0: 256 * scale). The screen that
    // shows engine A (the 3D one), layer `wide_layer`, fills it; the other screen's 256 pixels are in the middle.
    int wide_extra = 0;
    int wide_layer = 0;
    // VideoSettings::hud_edges: the HUD's sprite clusters moved out to the wide picture's edges (DS pixels before the
    // move, and how far they moved): a touch on one belongs to the DS pixel it covers before the move.
    struct HudMove {
        int x0, y0, x1, y1, dx;
    };
    int hud_moves = 0;
    int hud_absent = 0;  // frames without the game's HUD on screen (GPU renderers; 0 with the software one)
    HudMove hud_move[32]{};
    // Measurements of the emulation up to this frame (testing, see docs/TESTING.md).
    double emu_ms = 0;               // host time spent emulating this frame (not the frontend's pacing or presenting)
    double render_ms = 0;            // of that, melonDS's renderers on the CPU (only with set_render_timing on)
    uint64_t interp_steps = 0;       // instructions the interpreter ran for the frames' functions this frame
    uint64_t state_hash = 0;         // RuntimeOptions::frame_hash: a hash of the emulated memory and the CPU's clock
};

// Callbacks into the frontend.
class Host {
public:
    virtual ~Host() = default;
    // Called once per emulated frame. Return false to quit.
    virtual bool on_frame(const Frame& frame) = 0;
    // Host time spent presenting the last frame, in ms (Host::draw: the framebuffer copy plus the presenter,
    // including the swap); 0 when the host draws elsewhere (the phone's fallback draws on the main thread).
    // The runtime reads it after on_frame returns, for the frame-time probe (RuntimeOptions::frame_time).
    virtual double last_present_ms() const { return 0; }
    // Interleaved stereo samples at 48000 Hz produced during the last frame.
    virtual void on_audio(const int16_t* samples, size_t frames) {}
    virtual void on_save(const uint8_t* data, size_t size) {}
    // The save state asked for with Runtime::request_save_state (empty: the game gave no moment to take it, see
    // there). Called on the game thread.
    virtual void on_state_saved(std::vector<uint8_t> state) {}
    // The state given to Runtime::request_load_state was loaded, or not (`error` says why; the game then goes on as
    // it was). Called on the game thread.
    virtual void on_state_loaded(bool ok, const std::string& error) {}
};

struct RuntimeOptions {
    std::vector<uint8_t> save_data;  // initial cartridge save memory (may be empty)
    bool trace_calls = false;
    bool trace_threads = false;
    bool perf = false;         // log emulation cost and interpreter use every 60 frames
    bool fps_probe = false;    // log how often the game makes a new 3D frame, display capture and 3D screen use
    bool frame_time = false;   // log a per-frame time split (ARM9 / 3D / system / present / audio) every 60 frames
    bool gx_probe = false;     // log how well each 3D scene's GX command stream matches the previous one
    bool arm7_pc = false;      // log where the ARM7 executes (per region) and ARM9 bypass stores into ARM7 code
                               // every 60 frames (arm7_pc_probe.hpp; interpreter builds only)
    bool arm7_hot = false;     // log where the interpreted ARM7 spends its time (sampled PCs) every 600 frames
                               // (arm7_hot_probe.hpp)
    bool arm7_idle = false;    // skip proven ARM7 polling loops to the end of their slice (arm7_idle.hpp)
    bool gx_check = false;     // replay each 3D scene's GX commands and check the polygon list comes out the same
    uint64_t gx_dump_at_frame = 0;  // write the first 3D scene swapped in at or after this frame to gx_scene.txt
    bool frame_hash = false;   // Frame::state_hash (a few hundred microseconds a frame)
    bool trace_files = false;  // log which ROM file each cartridge read hits (with the frame number)
    // Speed-ups (set_fast_cart, set_cpu_speed) at start.
    bool fast_cart = true;
    int cpu_speed = 4;
    uint8_t language = 1;      // the firmware's language, which the game plays in: 0 Japanese, 1 English, 2 French, 3 German, 4 Italian, 5 Spanish
    std::string console_name;  // the console's name (its firmware nickname, up to 10 characters, UTF-8; empty: melonDS's)
    // Builds with FFCC_TRACE_ENTRY only: write each function's first/last frame and call count here on exit.
    std::string profile_path;
    uint64_t dump_at_frame = 0;  // print the CPU state and recent function entries at this frame (debugging)
    // Write the 4 MB main RAM to <path> after these frames (reverse engineering: diff two dumps to find a variable).
    std::vector<std::pair<uint64_t, std::string>> ram_dumps;
    // The CPU sync interval: the melonDS NextTarget cap in system cycles (64 = melonDS's value).
    int sync_cycles = 64;
    uint64_t sync_after_frame = 0;  // keep 64 until this frame, then sync_cycles (0 = from the start)
    // Scheduler event batching (melonDS ffcc patches): how many RTC ticks and SPU samples run per
    // scheduler event. 1 is melonDS's behaviour; larger values cut how often the ARM7's run is sliced.
    int rtc_batch = 1;
    int spu_batch = 1;
    // Touchscreen/mic SPI transfers complete at once instead of over a scheduled event (melonDS ffcc patch).
    bool spi_instant = false;
    // PH only: the game's silent mic auto-sampler runs natively once a frame, its ARM7 timer IRQ masked
    // (melonDS ffcc patch). Off by default; the runtime re-validates the sampler's layout every frame
    // and runs the real handler on any mismatch or on mic input.
    bool mic_fast = false;
    // The GL renderers need a current OpenGL context (3.2 core, or 4.3 for Compute) with its functions loaded through
    // melonDS's glad (gladLoadGLLoader) on the thread that calls run(). Without one they fall back to Software.
    VideoSettings video;
};

class Runtime {
public:
    virtual ~Runtime() = default;
    static std::unique_ptr<Runtime> create(std::vector<uint8_t> rom, const GameCode& code, Host& host,
                                           RuntimeOptions options = {});

    // Boots the game and runs until the host asks to quit. Returns a process exit code.
    virtual int run() = 0;

    // Input (thread-safe to call from Host::on_frame).
    // Key bits that are held, and those that went down since the last call even if already released (input events
    // see taps shorter than a frame).
    virtual void set_buttons(uint32_t held, uint32_t pressed) = 0;
    virtual void touch(int x, int y) = 0;
    virtual void release_touch() = 0;

    // Video settings. A change takes effect at the next frame boundary; video() reports what is in use (a GL
    // renderer that failed to start falls back to Software).
    virtual void set_video(const VideoSettings& settings) = 0;
    virtual VideoSettings video() const = 0;

    // Speed-ups against the game's stalls. When an attack lands, the game loads and sets up data for a frame or two
    // of ARM9 time, more than its 30 Hz tick leaves: the tick runs late and the picture hitches (on the DS as well).
    // Cartridge reads without the card's delays (most of that load time; the game waits on every word):
    virtual void set_fast_cart(bool on) = 0;
    // The ARM9 at 1, 2 or 4 times the DS's 67 MHz (from the next frame). The game is paced by VBlank, so a faster
    // CPU only waits longer in between.
    virtual void set_cpu_speed(int multiplier) = 0;

    // With VideoSettings::display_rate, from Host::on_frame: a frame shown `x` (0 to 1) of an emulated frame after
    // the current one, its 3D blended between the game's last two scenes. Returns a GL texture laid out like
    // Frame::gl_texture (valid until the next call), or 0 when the current frame is the one to show.
    virtual unsigned render_between(double x) = 0;

    // Save states: the whole console and the game's threads, in a byte string (savestate.cpp). Both from
    // Host::on_frame. A state is taken at the next moment every guest thread but the running one is parked, which
    // comes within a frame or two (Host::on_state_saved gets it); after about five seconds without one the request
    // ends with an empty state. A state loads at the end of the frame (Host::on_state_loaded). The cartridge's save
    // memory comes back with the state (the game's RAM and its save must match); the player's save file changes
    // only when the game next saves (Host::on_save).
    virtual void request_save_state() = 0;
    virtual void request_load_state(std::vector<uint8_t> state) = 0;
    // Marks the states taken from now on (kStateSandbox...; 0, the start value: none). A state with no marks is
    // written as before, so other builds read it; one with marks is read only by builds that know them.
    virtual void set_state_flags(uint32_t flags) = 0;

    // Reads the ARM9's view of main RAM, DTCM or ITCM (a game hook in the frontend looking at the game's state),
    // without touching the bus: 0 elsewhere. From Host::on_frame.
    virtual uint32_t peek32(uint32_t address) const = 0;

    // VideoSettings::present_thread (opt12): wait until the deko3d frame in staging `slot` (Frame::fb_slot)
    // is complete and its CPU cache is flushed, so the calling (presenter) thread may read Frame::top/bottom.
    // A no-op for other renderers and slots. Thread-safe: the slot's fence lives in stable storage in the
    // renderer, and the game thread does not wait it in this mode.
    virtual void wait_frame_fence(int slot) {}
};

// A save state's marks (Runtime::set_state_flags).
constexpr uint32_t kStateSandbox = 1u << 0;  // taken in the developer sandbox: its save memory is not the player's
// The marks of the save state in `data` (0: none, as in every state from before there were marks), or -1 if `data` is
// not a save state. Reads its header only.
int state_flags(const uint8_t* data, size_t size);

// The microphone: while on, the DS's mic hears loud noise, as when the player blows into it or shouts (a button can
// stand in for the mic). Thread-safe.
void set_mic_blow(bool on);
// The frame timing log (the frontend's Performance log): measure the CPU time melonDS's renderers take each frame
// (Frame::render_ms). Off by default: a few hundred clock reads a frame.
void set_render_timing(bool on);
// Widescreen with the HUD at the sides: a cluster at a side edge half way down the touch screen goes to that edge too
// (a vehicle's controls - Phantom Hourglass's Go / Stop lever; never on foot, where such sprites are the scene's).
// From the game thread (Host::on_frame), which also draws.
void set_hud_edge_controls(bool on);
bool mic_blow();
// Play the embedded blow sample while held (separate from generated noise for shout interactions).
void set_mic_sample(bool on);
bool mic_sample_active();
// A shout while held: full-scale noise with no blow in it, for the places that ask the player to shout (a blow fails
// them, and a shout is not a blow). It comes before the two above. Thread-safe.
void set_mic_shout(bool on);
bool mic_shout();

// The lid: closed while on (games that ask to close the DS, e.g. to stamp a map from one screen onto the other). The
// runtime applies it at the next frame boundary. Thread-safe.
void set_lid_closed(bool closed);
bool lid_closed();

// The message of the last fatal error ("" if there was none). A crash report quotes it: the log may not have it yet.
const char* last_fatal();

}  // namespace ntr
