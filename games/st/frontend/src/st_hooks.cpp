// Spirit Tracks's hooks (frontend/config/<code>/hooks.txt): the NitroSDK routines the runtime replaces, and DS Protect.
#include "st_hooks.hpp"
#include "game.hpp"
#include "st_text.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ntr/nitro.h"
#include "ntr/recomp.h"
#include "st_stick.hpp"

#include <algorithm>

namespace {
// BKIE (USA). The decomp (zeldaret/st) leaves the NitroSDK ones unnamed (OS_func_00nn); each was matched to Phantom
// Hourglass's (same SDK): the same sizes in the same order, and the same literals (ST-PORT.md, "Addresses").
// BKIP (Europe, Revision 0 and 1): the same symbols in the decomp's config/eur and config/eur1 (main's bss sits 0x20
// higher; overlay 0 differs between the two revisions). Mapped by name, not tested on a European ROM yet.
using st::Addresses;
constexpr Addresses kUsa = {0x027E0198, 0x01FFBDC8, 0x0204AEFC, 0x0204C38C, 0x0204AEDC, 0x02078678, 0x020764A0,
                         0x020BE554, 0x02088964, 0x020BCF60, 0x0218321C, 0x02070128, 0x01FFD43C, 0x02014230,
                         0x02043E30, 0x02102904, 0x020D8690, 0x02070A7C,
                         {0x021855E8, 0x02185610, 0x02185638, 0x02185660},  // (player_demo: read in the ROM's ov113)
                         {0x021864E8, 0x02186510}};                          // (and ov112)
constexpr Addresses kEur = {0x027E0198, 0x01FFBDC8, 0x0204AF1C, 0x0204C3AC, 0x0204AEFC, 0x02078698, 0x020764C0,
                         0x020BE574, 0x02088984, 0x020BCF80, 0x0218323C, 0x02070148, 0x01FFD43C, 0x02014230,
                         0x02043E50, 0x02102924, 0x020D86B0, 0x02070A9C,
                         {0x02185608, 0x02185630, 0x02185658, 0x02185680}, {0x02186508, 0x02186530}};
constexpr Addresses kEur1 = {0x027E0198, 0x01FFBDC8, 0x0204AF1C, 0x0204C3AC, 0x0204AEFC, 0x020786CC, 0x020764F4,
                          0x020BE5B4, 0x020889D0, 0x020BCFC0, 0x0218343C, 0x0207017C, 0x01FFD43C, 0x02014230,
                          0x02043E50, 0x02102A44, 0x020D87D0, 0x02070AD0,
                          {0x02185808, 0x02185830, 0x02185858, 0x02185880}, {0x02186708, 0x02186730}};
const Addresses* A = &kUsa;
}  // namespace

// Main 0x02022BCC: MTX_PerspectiveW (G3i_PerspectiveW_; r2 = the aspect ratio, 4.12, the DS's 4:3 0x1555), `before`.
// It builds a projection into the game's memory (the camera's at + 0x88), which the game also uses to turn a touch into
// a point in the world (drawing a path for Zelda, tapping things). So the game's copy stays 4:3, and the widened one
// goes to the geometry engine only (st_load_mtx44, below): a wide copy here drew right but put touches up to 1.75 times
// too far out to the sides at 21:9.
extern "C" int ffcc_wide_scene;
extern "C" int ffcc_wide_block;
namespace {
std::atomic<uint32_t> g_aspect{0x1555};
}
extern "C" void st_perspective_aspect(NtrCpu*) {}

// Main 0x020249EC: G3_LoadMtx44 (r0 = the matrix), `instead`: the game's command 0x16 (MTX_LOAD_4x4) and the matrix's
// 16 words, written to the geometry FIFO (0x04000400), as the function itself does. A perspective matrix (_33 = 0,
// _23 < 0, nothing off the diagonal in the first two rows) whose aspect (_11 / _00) is one of ours (4:3 to 21:9) is sent
// with the aspect chosen now instead, and its scene marked wide; the game's own copy is left at, or put back to, 4:3
// (a save state from before kept a widened one). Spirit Tracks loads its camera's projection this way every frame and
// builds it only when the field of view changes, so a widescreen change shows at once.
extern "C" int st_load_mtx44(NtrCpu* c) {
    const uint32_t m = c->r[0];
    if (ntr_rd32(c, m + 0x3C) != 0) return 0;                                // _33: not a perspective projection
    if (int32_t(ntr_rd32(c, m + 0x2C)) >= 0) return 0;                       // _23
    const int32_t m00 = int32_t(ntr_rd32(c, m + 0x00)), m11 = int32_t(ntr_rd32(c, m + 0x14));
    if (m00 <= 0 || m11 <= 0) return 0;
    if (ntr_rd32(c, m + 0x04) | ntr_rd32(c, m + 0x08) | ntr_rd32(c, m + 0x10) | ntr_rd32(c, m + 0x18)) return 0;
    const int64_t now = int64_t(m11) * 4096 / m00;                           // the matrix's aspect, 4.12
    if (now < 0x1500 || now > 0x2800) return 0;                              // (not one of ours: leave it)
    if (std::llabs(now - 0x1555) > 8) ntr_wr32(c, m + 0x00, uint32_t(int64_t(m11) * 4096 / 0x1555));  // the game's: 4:3
    const uint32_t want = ffcc_wide_block == 0 ? g_aspect.load(std::memory_order_relaxed) : 0x1555u;
    if (want == 0x1555u) return 0;                                           // (4:3: the game's own load)
    ntr_wr32(c, 0x04000400u, 0x16u);                                         // MTX_LOAD_4x4
    for (uint32_t i = 0; i < 16; i++)
        ntr_wr32(c, 0x04000400u, i == 0 ? uint32_t(int64_t(m11) * 4096 / int64_t(want)) : ntr_rd32(c, m + i * 4));
    ffcc_wide_scene = 8;
    return 1;
}

// Overlay 0 0x020764A0 (func_ov000_020764c0), `before`: the camera builds its view planes, which decide which actors
// are drawn, from its field of view and the DS's shape: one pair of planes is the other scaled by 3/4 (192 / 256), a
// value the function computes once into a table, with its square (two "done" bits guard them). In widescreen NPCs,
// grass and signs then popped in and out at the sides. Here the table holds the picture's own 1 / aspect (and its
// square) and the "done" bits are set, so the planes take in the whole wide picture; back in 4:3, the DS's 3/4. The
// table and the bits are found in the function's literal pool (+0x1C8, +0x1CC; the same function in every release).
extern "C" void st_dev_warp_request(NtrCpu* c);  // (st_dev.cpp)

extern "C" void st_camera_planes(NtrCpu* c) {
    const uint32_t fn = A->camera_planes;
    const uint32_t guards = ntr_rd32(c, fn + 0x1C8), table = ntr_rd32(c, fn + 0x1CC);
    if (guards - 0x02000000u >= 0x400000u || table - 0x02000000u >= 0x400000u) return;  // (not the expected code)
    const uint32_t aspect = ffcc_wide_block == 0 ? g_aspect.load(std::memory_order_relaxed) : 0x1555u;
    const uint32_t inv = uint32_t((4096u * 4096u + aspect / 2) / aspect);  // 4.12: 0x0C00 at 4:3
    if (ntr_rd32(c, table + 4) != inv) {
        ntr_wr32(c, table + 4, inv);
        ntr_wr32(c, table + 0, (inv * inv + 0x800u) >> 12);
    }
    ntr_wr32(c, guards + 12, ntr_rd32(c, guards + 12) | 1u);
    ntr_wr32(c, guards + 8, ntr_rd32(c, guards + 8) | 1u);
}

// The native D-pad controls (st_pad.cpp).
extern "C" void st_pad_field(NtrCpu* c);
extern "C" int st_pad_move(NtrCpu* c);
extern "C" int st_pad_action(NtrCpu* c);
extern "C" int st_pad_a_hold(NtrCpu* c);
extern "C" int st_pad_a_tap(NtrCpu* c);
extern "C" int st_pad_roll(NtrCpu* c);
extern "C" int st_pad_by(NtrCpu* c);
extern "C" int st_pad_call_move(NtrCpu* c);
extern "C" int st_pad_call_action(NtrCpu* c);
extern "C" int st_pad_call_by(NtrCpu* c);
extern "C" int st_pad_keys_load(NtrCpu* c);
extern "C" int st_pad_keys_right(NtrCpu* c);
extern "C" int st_pad_keys_down(NtrCpu* c);
extern "C" int st_pad_keys_select(NtrCpu* c);
extern "C" int st_pad_keys_load93(NtrCpu* c);
extern "C" int st_pad_keys_left(NtrCpu* c);
extern "C" int st_train_speed(NtrCpu* c);

// ITCM 0x01FFBD70: OS_IrqHandler.
extern "C" void st_os_irq_handler(NtrCpu* c) { ntr::nitro::irq_handler(c, A->os_irq_table, A->os_irq_handler_thread_switch); }

// DS Protect (overlay 1): its checks are encrypted in the ROM and decrypted only while they run, so their recompiled
// code would be noise. The game calls them through the DSProt_* wrappers, which these replace with the answers of a
// genuine cartridge. DSProt_Detect<X>(callback): nothing detected, returns 0 and never calls the callback.
extern "C" void st_dsprot_detect(NtrCpu* c) { c->r[0] = 0; }
// DSProt_DetectNot<X>(callback): "not X" holds, so the callback (if any) is called and the result is 1.
extern "C" void st_dsprot_detect_not(NtrCpu* c) {
    const uint32_t callback = c->r[0];
    if (callback) ntr_call(c, callback);
    c->r[0] = 1;
}

namespace {
std::atomic<int> g_flute_pipe{-1};
std::atomic<bool> g_flute_blow{false};
std::atomic<bool> g_flute_auto_duet{false};
std::atomic<int> g_duet_pipe{-1};
std::atomic<bool> g_duet_blow{false};
std::atomic<bool> g_duet_turn{false};
// Frames left before the duet's state lapses: st_duet_update refreshes it whenever it runs, st::duet_frame counts it
// down. The duet's update runs only while a duet is on, so when the duet ends (and the flute's screen stays up, free
// play) nothing else would clear "Link's turn", and st_flute_touch_active would keep the stylus on the flute: the back
// arrow (or B) could no longer put it away.
// (a second's grace: the duet's update need not run every frame, and Link must keep playing between its calls)
constexpr int kDuetGrace = 60;
std::atomic<int> g_duet_live{0};
// Frames since the Spirit Flute's update last ran (st_flute_update). The flute's overlay stays loaded after the flute
// is put away (a song played, its message up, back on the field), so the overlay alone does not say the flute is out.
std::atomic<int> g_flute_age{1 << 20};
}  // namespace

// ov012 0x020B7AD4 (`instead`): returns 1 when the stylus is holding the flute, which raises the flute to Link's
// face and enables sound/animation. Report active while pressing a pipe button, auto-playing a song, or during
// Link's turn in Auto Duet so Link holds the flute up and plays visibly without touching the DS screen.
extern "C" int st_flute_touch_active(NtrCpu* c) {
    if (g_flute_blow.load(std::memory_order_relaxed) ||
        g_duet_blow.load(std::memory_order_relaxed) ||
        g_duet_turn.load(std::memory_order_relaxed)) {
        c->r[0] = 1u;
        return 1;
    }
    return 0;
}

// ov012 0x020B7EB4 (`before`): Spirit Flute update. Forces the exact pipe index (self + 16), touch-hold state
// (self + 10 = 1), and the game's built-in auto-blow flag (self + 13 = 1, giving 120 mic volume for this frame).
namespace {
// The pipe the flute is made to play this frame (a song from the drawer, a pipe button, Auto Duet), or -1.
int forced_pipe() {
    const bool manual_blow = g_flute_blow.load(std::memory_order_relaxed);
    const int pipe = manual_blow ? g_flute_pipe.load(std::memory_order_relaxed)
                                 : g_duet_pipe.load(std::memory_order_relaxed);
    const bool blow = manual_blow || g_duet_blow.load(std::memory_order_relaxed);
    return blow && pipe >= 0 && pipe < 6 ? pipe : -1;
}
}  // namespace

// ov012 0x020B7768 (`before`): the flute screen's update, r2 = the pipe under Link's mouth (from the pipes' slide). It
// shows that pipe, hands it to the flute's sound (0x020B8114) and records it for the songs: the pipe forced here, so
// the game hears the song's notes, not the pipe the slide rests on (else every song came out as the Song of
// Awakening, the two middle pipes).
extern "C" void st_flute_screen(NtrCpu* c) {
    if (const int pipe = forced_pipe(); pipe >= 0) c->r[2] = uint32_t(pipe);
}

extern "C" void st_flute_update(NtrCpu* c) {
    g_flute_age.store(0, std::memory_order_relaxed);
    if (const int pipe = forced_pipe(); pipe >= 0) {
        const uint32_t self = c->r[0];
        ntr_wr8(c, self + 10u, 1u);
        ntr_wr32(c, self + 16u, uint32_t(pipe));
        ntr_wr8(c, self + 13u, 1u);
    }
}

// ov063 0x0215EA54 (`before`): Lokomo duet per-frame update during Link's turn. Reads the current song tick and
// phrase notes so Link plays every note on beat when Auto Duet is enabled.
extern "C" void st_duet_update(NtrCpu* c) {
    g_duet_live.store(kDuetGrace, std::memory_order_relaxed);
    if (!g_flute_auto_duet.load(std::memory_order_relaxed)) {
        g_duet_pipe.store(-1, std::memory_order_relaxed);
        g_duet_blow.store(false, std::memory_order_relaxed);
        g_duet_turn.store(false, std::memory_order_relaxed);
        return;
    }
    const uint32_t self = c->r[0];
    if (ntr_rd8(c, self + 160u) == 0) {
        g_duet_pipe.store(-1, std::memory_order_relaxed);
        g_duet_blow.store(false, std::memory_order_relaxed);
        g_duet_turn.store(false, std::memory_order_relaxed);
        return;
    }
    g_duet_turn.store(true, std::memory_order_relaxed);
    const uint32_t phrase = ntr_rd32(c, self + 68u);
    const uint32_t bar_len = ntr_rd16(c, self + 140u);
    const uint32_t flute_sound = ntr_rd32(c, 0x027E0CF0u);
    if (!phrase || !bar_len || !flute_sound) {
        g_duet_pipe.store(-1, std::memory_order_relaxed);
        g_duet_blow.store(false, std::memory_order_relaxed);
        return;
    }

    const uint32_t r0 = c->r[0], r1 = c->r[1], r2 = c->r[2], r3 = c->r[3], r12 = c->r[12], r14 = c->r[14];
    const uint32_t fn = c->n, fz = c->z, fc = c->c, fv = c->v;
    c->r[0] = flute_sound;
    ntr_call(c, 0x020B819Du);
    const uint32_t tick = c->r[0];
    c->r[0] = r0, c->r[1] = r1, c->r[2] = r2, c->r[3] = r3, c->r[12] = r12, c->r[14] = r14;
    c->n = fn, c->z = fz, c->c = fc, c->v = fv;

    int32_t rem = int32_t(tick - 2u * bar_len) % int32_t(bar_len);
    if (((tick / bar_len) & 1u) == 0u)
        rem = (rem < int32_t(bar_len / 2u)) ? (rem + int32_t(bar_len)) : (rem - int32_t(bar_len));

    const uint32_t num_notes = std::min<uint32_t>(ntr_rd8(c, phrase + 24u), 8u);
    int want_pipe = -1;
    bool want_blow = false;
    for (uint32_t i = 0; i < num_notes; i++) {
        const int note_pipe = int(ntr_rd8(c, phrase + 4u * i));
        const int32_t note_tick = int32_t(ntr_rd16(c, phrase + 4u * i + 2u));
        const int32_t next_tick =
            (i + 1u < num_notes) ? int32_t(ntr_rd16(c, phrase + 4u * (i + 1u) + 2u)) : (note_tick + 30);
        const int32_t end_tick = std::min(note_tick + 18, next_tick - 6);
        if (rem >= note_tick - 10 && rem <= end_tick) {
            want_pipe = note_pipe;
            want_blow = true;
            break;
        }
    }
    g_duet_pipe.store(want_pipe, std::memory_order_relaxed);
    g_duet_blow.store(want_blow, std::memory_order_relaxed);
}

// ov063 0x0215E860 (`before`): Lokomo duet phrase judge. When Auto Duet is enabled, marks all notes in the current
// phrase as hit, ensures the good-blow frame count (self + 156) is in the passing range [32, 60], and clears the
// Lokomo-turn blow counter (self + 158) and pipe-switch distance (self + 0x11A) so ov063_0215e968 returns 3 (pass).
extern "C" void st_duet_judge(NtrCpu* c) {
    if (!g_flute_auto_duet.load(std::memory_order_relaxed)) return;
    const uint32_t self = c->r[0];
    const uint32_t phrase = ntr_rd32(c, self + 68u);
    if (!phrase) return;
    const uint32_t n = std::min<uint32_t>(ntr_rd8(c, phrase + 24u), 8u);
    for (uint32_t i = 0; i < n; i++) ntr_wr8(c, self + 0x10Cu + i, 1u);
    const uint16_t blow_frames = ntr_rd16(c, self + 156u);
    if (blow_frames < 32u || blow_frames >= 64u) ntr_wr16(c, self + 156u, 40u);
    ntr_wr16(c, self + 158u, 0u);
    ntr_wr16(c, self + 0x11Au, 0u);
}

namespace st {

const Addresses& addresses() { return *A; }

bool select_release(const std::string& game_code, int revision) {
    if (game_code == "BKIE") A = &kUsa;
    else if (game_code == "BKIP" && revision == 0) A = &kEur;
    else if (game_code == "BKIP" && revision == 1) A = &kEur1;
    else return false;
    return true;
}

void* find_hook(const char* name) {
    static const struct {
        const char* name;
        void* fn;
    } kHooks[] = {
        {"st_os_irq_handler", reinterpret_cast<void*>(&st_os_irq_handler)},
        {"st_perspective_aspect", reinterpret_cast<void*>(&st_perspective_aspect)},
        {"st_load_mtx44", reinterpret_cast<void*>(&st_load_mtx44)},
        {"st_camera_planes", reinterpret_cast<void*>(&st_camera_planes)},
        {"st_dsprot_detect", reinterpret_cast<void*>(&st_dsprot_detect)},
        {"st_dsprot_detect_not", reinterpret_cast<void*>(&st_dsprot_detect_not)},
        {"st_stick_move", reinterpret_cast<void*>(&st_stick_move)},
        {"st_pad_field", reinterpret_cast<void*>(&st_pad_field)},
        {"st_pad_move", reinterpret_cast<void*>(&st_pad_move)},
        {"st_pad_action", reinterpret_cast<void*>(&st_pad_action)},
        {"st_pad_a_hold", reinterpret_cast<void*>(&st_pad_a_hold)},
        {"st_pad_a_tap", reinterpret_cast<void*>(&st_pad_a_tap)},
        {"st_pad_roll", reinterpret_cast<void*>(&st_pad_roll)},
        {"st_pad_by", reinterpret_cast<void*>(&st_pad_by)},
        {"st_pad_call_move", reinterpret_cast<void*>(&st_pad_call_move)},
        {"st_pad_call_action", reinterpret_cast<void*>(&st_pad_call_action)},
        {"st_pad_call_by", reinterpret_cast<void*>(&st_pad_call_by)},
        {"st_pad_keys_load", reinterpret_cast<void*>(&st_pad_keys_load)},
        {"st_pad_keys_right", reinterpret_cast<void*>(&st_pad_keys_right)},
        {"st_pad_keys_down", reinterpret_cast<void*>(&st_pad_keys_down)},
        {"st_pad_keys_select", reinterpret_cast<void*>(&st_pad_keys_select)},
        {"st_pad_keys_load93", reinterpret_cast<void*>(&st_pad_keys_load93)},
        {"st_pad_keys_left", reinterpret_cast<void*>(&st_pad_keys_left)},
        {"st_train_speed", reinterpret_cast<void*>(&st_train_speed)},
        {"st_dev_warp_request", reinterpret_cast<void*>(&st_dev_warp_request)},
        {"ntr_nitro_save_context", reinterpret_cast<void*>(&ntr_nitro_save_context)},
        {"ntr_nitro_load_context", reinterpret_cast<void*>(&ntr_nitro_load_context)},
        {"ntr_nitro_init_context", reinterpret_cast<void*>(&ntr_nitro_init_context)},
        {"st_text_obj_init", reinterpret_cast<void*>(&st_text_obj_init)},
        {"st_text_obj_deinit", reinterpret_cast<void*>(&st_text_obj_deinit)},
        {"st_text_clear", reinterpret_cast<void*>(&st_text_clear)},
        {"st_text_obj_clear", reinterpret_cast<void*>(&st_text_obj_clear)},
        {"st_text_clear_area", reinterpret_cast<void*>(&st_text_clear_area)},
        {"st_text_draw_char", reinterpret_cast<void*>(&st_text_draw_char)},
        {"st_text_obj_draw", reinterpret_cast<void*>(&st_text_obj_draw)},
        {"st_text_oam_flush", reinterpret_cast<void*>(&st_text_oam_flush)},
        {"st_flute_touch_active", reinterpret_cast<void*>(&st_flute_touch_active)},
        {"st_flute_update", reinterpret_cast<void*>(&st_flute_update)},
        {"st_flute_screen", reinterpret_cast<void*>(&st_flute_screen)},
        {"st_duet_update", reinterpret_cast<void*>(&st_duet_update)},
        {"st_duet_judge", reinterpret_cast<void*>(&st_duet_judge)},
    };
    for (const auto& h : kHooks)
        if (std::strcmp(h.name, name) == 0) return h.fn;
    return nullptr;
}

void set_wide_extra(int extra) {
    g_aspect = extra > 0 ? uint32_t(((256 + 2 * extra) * 4096 + 96) / 192) : 0x1555u;
}

void set_flute_override(int pipe, bool blow) {
    g_flute_pipe.store(pipe, std::memory_order_relaxed);
    g_flute_blow.store(blow, std::memory_order_relaxed);
}

void set_flute_auto_duet(bool on) {
    g_flute_auto_duet.store(on, std::memory_order_relaxed);
    if (!on) clear_duet_override();
}

bool flute_frame() {
    const int age = g_flute_age.load(std::memory_order_relaxed);
    if (age < (1 << 20)) g_flute_age.store(age + 1, std::memory_order_relaxed);
    return age < 10;  // (a few frames' grace: the flute's update may skip a frame)
}

void duet_frame() {
    const int n = g_duet_live.load(std::memory_order_relaxed);
    if (n <= 0) return;
    g_duet_live.store(n - 1, std::memory_order_relaxed);
    if (n == 1) clear_duet_override();  // (the duet's update has not run for a second: the duet is over)
}

void clear_duet_override() {
    g_duet_pipe.store(-1, std::memory_order_relaxed);
    g_duet_blow.store(false, std::memory_order_relaxed);
    g_duet_turn.store(false, std::memory_order_relaxed);
}

}  // namespace st

// ntr::game (game.hpp): the hooks, by name.
void* ntr::game::find_hook(const char* name) { return st::find_hook(name); }
