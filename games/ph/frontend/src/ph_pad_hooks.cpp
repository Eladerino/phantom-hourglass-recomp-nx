#include "ph_pad_hooks.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "ntr/runtime.hpp"

namespace ph::padhooks {
namespace {

// The two releases (zeldaret/ph config/{usa,eur}): code that moves between them; the data below is the same in both.
struct Addresses {
    uint32_t move_site, init_touch_movement;  // PlayerControl::func_020b7924's call of InitTouchMovement
    uint32_t roll_site, roll_check;           // LinkStateRoll::vfunc_20's call of PlayerControl::func_020b12d0
    uint32_t camera_get;                      // UnkStruct_027e0f64::func_0208b180 (the map's camera)
    uint32_t seller_get;                      // ActorItemSellerBase::GetCurrentSeller (overlay 31, the shops)
    uint32_t touch_on_point;                  // func_0202b8f8: a touch on a point of the world (a shop's ware)?
    uint32_t touch_on_button;                 // func_02034b90: a touch on a 2D button (the shop's Buy / Quit)?
    // A block held (LinkStateInteract's push hold, ov005): its call of PlayerControl::func_020b0778 (the stylus on
    // the push/pull arrows), and the push step's call of PlayerControl::CheckNotTouching (let go after the step).
    uint32_t push_site, push_check, hold_site, not_touching;
};
constexpr Addresses kUsa = {0x020B79B0, 0x020B7888, 0x020AEC04, 0x020B1270, 0x0208B120, 0x0217CE7C,
                            0x0202B8E0, 0x02034B4C, 0x0210B0E4, 0x020B0718, 0x0210B284, 0x020B0A54};
constexpr Addresses kEur = {0x020B7A10, 0x020B78E8, 0x020AEC64, 0x020B12D0, 0x0208B180, 0x0217CF1C,
                            0x0202B8F8, 0x02034B90, 0x0210B164, 0x020B0778, 0x0210B304, 0x020B0AB4};
const Addresses* A = &kUsa;

constexpr uint32_t kCameraHolder = 0x027E0F64;  // UnkStruct_027e0f64* (DTCM)
constexpr uint32_t kPlayerAngle = 0x027E0FAC;   // gPlayerAngle (DTCM): the way Link faces, in the world
constexpr uint32_t kPlayerPos = 0x027E0F94;     // gPlayerPos (DTCM): Link's Vec3p (x, y, z; 4096 = 1)
constexpr uint32_t kActorManager = 0x027E0FE4;  // gActorManager (DTCM): ActorManager*
// ActorManager: u16 mMaxActors +0, mMaxActorIndex +4, Actor** mActorTable +0x10. Actor: ActorTypeId mType +4,
// Vec3p mPos +0x48 (include/Actor/ActorManager.hpp, Actor.hpp).
constexpr uint32_t kActorTable = 0x10, kActorMaxIndex = 0x04, kActorMax = 0x00, kActorType = 0x04, kActorPos = 0x48;
// Actor: Cylinder mHitbox +0x7C: Vec3p pos (above the actor's), q20 size +0xC (its radius; <= 0: none - a marker, not
// something there to touch).
constexpr uint32_t kActorHitbox = 0x7C, kActorHitboxSize = 0x88;
// A: whom it is for - the nearest actor whose edge is this close to Link, this near the way he faces.
// (5 units - Link walks over to them, as after a stylus tap - and within 60 degrees of his facing)
constexpr double kReach = 5.0 * 4096, kReachCos = 0.5;
// A held thing (over Link, see aim_actor): this near him across the ground, and this far above his feet.
constexpr double kHeldNear = 1.5 * 4096, kHeldAbove = 0.75 * 4096;
constexpr uint32_t kWorldToScreen = 0x01FFE468; // ITCM: a point of the world -> touch-screen pixels
// PlayerControl's fields (include/Player/PlayerControl.hpp, TouchControl.hpp).
constexpr uint32_t kTouchDist = 0x58, kTouchDuration = 0x60, kTouchFastTime = 0x64, kTouchAngle = 0x6A;
constexpr uint32_t kRun = 0x5F0000, kWalk = 0x060000;  // the stylus's distance from Link (q12): far = run
constexpr int kNear = 0x1E;                            // A: a touch this many pixels in front of Link

constexpr uint32_t kDpad = ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight;
// The block held: its flags, whether it can go away from Link (a push) or come with him (a pull) (Actor +0x159, +0x158);
// a step's size, as the stylus's arrows give it (q12, +: push, -: pull).
constexpr uint32_t kBlockCanPush = 0x159, kBlockCanPull = 0x158;
constexpr int32_t kBlockStep = 0x1000;

bool g_active = false;
bool g_clean_keys = false;  // the game reads its buttons as a clean dump does (a patched ROM's own checks set aside)
float g_stick_x = 0, g_stick_y = 0;  // the analog stick, when pushed past kStickDead (else 0 0)
constexpr float kStickDead = 0.25f, kStickWalk = 0.6f;
bool g_debug = std::getenv("PH_PAD_DEBUG") != nullptr;  // (A's presses and taps in the log)
uint32_t g_held = 0;
uint64_t g_frame = 0;
constexpr int kTapFrames = 4;  // A's tap in front of Link: this many frames
int g_tap_x = 0, g_tap_y = 0, g_tap_frames = 0;
int g_link_x = -1, g_link_y = -1;  // Link on the touch screen, each frame he can move
int g_facing = -1;                 // ... and the way he faces there (0 down the screen, 0x4000 right); -1 not known
uint64_t g_pressed_at[16] = {};  // frame each button was last pressed
uint64_t g_grab_frame = 0;       // the last frame Link held a block (A does not tap then: a tap away from it lets go)
bool g_pad_grip = false;         // the last push or pull was the buttons': Link keeps hold after the step

// The shop's wares (ph_shop_ware), as each was last seen: the frame (g_frame) it was seen on.
struct SeenWare {
    ShopWareSpot spot;
    uint64_t frame = 0;
};
std::mutex g_shop_mutex;
std::vector<SeenWare> g_wares;
// Each ware's box where the game takes a touch on it, kept while the ware stays put (found again when it moves).
struct WareArea {
    uint32_t actor = 0;
    int pos[2] = {-1, -1};  // (where the world-to-screen put the ware when it was found; a 2D button: -1 -1)
    bool found = false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // (x1, y1 past the box)
    uint64_t seen = 0;                   // (the frame (g_frame) it was last seen: gone a while, forgotten)
};
std::vector<WareArea> g_areas;
int g_seller_state = -1;  // the shopkeeper's (ActorItemSellerBase +0x474) when a ware was last seen; -1 none
uint64_t g_seller_frame = 0;

// Each hook takes a press once (a press may land on a frame the game does not look): pressed in the last few frames
// and not taken by this hook yet.
enum Site { kSlash, kRoll, kInteract, kDialog, kLetGo, kSites };
uint64_t g_taken[kSites][16] = {};
bool take(Site site, uint32_t buttons) {
    for (int b = 0; b < 16; b++) {
        if (!(buttons & (1u << b)) || !g_pressed_at[b] || g_frame - g_pressed_at[b] > 3) continue;
        if (g_taken[site][b] == g_pressed_at[b]) continue;
        g_taken[site][b] = g_pressed_at[b];
        return true;
    }
    return false;
}

// The D-pad's way as the game's angle (0 down, 0x4000 right, 0x8000 up, 0xC000 left); -1: none.
int dpad_angle(uint32_t held) {
    switch (held & kDpad) {
        case ntr::KeyUp: return 0x8000;
        case ntr::KeyDown: return 0x0000;
        case ntr::KeyLeft: return 0xC000;
        case ntr::KeyRight: return 0x4000;
        case ntr::KeyUp | ntr::KeyRight: return 0x6000;
        case ntr::KeyDown | ntr::KeyRight: return 0x2000;
        case ntr::KeyUp | ntr::KeyLeft: return 0xA000;
        case ntr::KeyDown | ntr::KeyLeft: return 0xE000;
        default: return -1;
    }
}

// The way the stick or the D-pad points on the screen (0 down, 0x4000 right), or -1: neither.
int pad_angle() {
    if (g_stick_x != 0 || g_stick_y != 0)
        return int(std::lround(std::atan2(g_stick_x, g_stick_y) * (65536.0 / 6.283185307179586))) & 0xFFFF;
    return dpad_angle(g_held);
}

// A call into the game from a hook, as a bl from `site` would make it (r0-r3, r12 and lr as the call leaves them).
void bl(NtrCpu* c, uint32_t site, uint32_t target) {
    R(14) = site + 4;
    ntr_call(c, target);
}

// A call into the game that leaves every register as it was (the hook's own extra work).
uint32_t call_kept(NtrCpu* c, uint32_t target, uint32_t r0, uint32_t r1 = 0, uint32_t r2 = 0, uint32_t r3 = 0,
                   uint32_t sp = 0) {
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    const uint32_t flags[5] = {c->n, c->z, c->c, c->v, c->q};
    R(0) = r0, R(1) = r1, R(2) = r2, R(3) = r3;
    if (sp) R(13) = sp;
    R(14) = saved[15];
    ntr_call(c, target);
    const uint32_t result = R(0);
    std::memcpy(c->r, saved, sizeof saved);
    c->n = flags[0], c->z = flags[1], c->c = flags[2], c->v = flags[3], c->q = flags[4];
    return result;
}

// An actor A can be for: not Ciela, nor something Link has thrown or shot.
bool aim_type(uint32_t t) {
    auto id = [](const char* s) { return uint32_t(s[0]) << 24 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 8 | uint32_t(s[3]); };
    static const uint32_t kSkip[] = {id("NULL"), id("NAVI"), id("FCNV"), id("WSNV"), id("PLDM"),
                                     id("ARRW"), id("BOMB"), id("BMTY")};
    for (uint32_t s : kSkip)
        if (t == s) return false;
    return t != 0;
}

// The actor A is for (its address in guest memory), or 0: the nearest in reach, the way Link faces.
uint32_t aim_actor(NtrCpu* c, int facing) {
    const uint32_t mgr = ntr_rd32(c, kActorManager);
    if (mgr < 0x02000000 || mgr >= 0x02400000) return 0;
    const uint32_t table = ntr_rd32(c, mgr + kActorTable);
    if (table < 0x02000000 || table >= 0x02400000) return 0;
    const uint32_t count = std::min<uint32_t>(ntr_rd32(c, mgr + kActorMaxIndex) + 1, ntr_rd16(c, mgr + kActorMax));
    const double lx = double(int32_t(ntr_rd32(c, kPlayerPos))), lz = double(int32_t(ntr_rd32(c, kPlayerPos + 8)));
    const double ly = double(int32_t(ntr_rd32(c, kPlayerPos + 4)));
    const double r = double(facing) * (6.283185307179586 / 65536.0), fx = std::sin(r), fz = std::cos(r);
    uint32_t best = 0;
    double best_score = 1e30;
    for (uint32_t i = 0; i < count && i < 1024; i++) {
        const uint32_t a = ntr_rd32(c, table + 4 * i);
        if (a < 0x02000000 || a >= 0x02400000) continue;
        const uint32_t type = ntr_rd32(c, a + kActorType);
        if (!aim_type(type)) continue;
        const double dx = double(int32_t(ntr_rd32(c, a + kActorPos))) - lx;
        const double dz = double(int32_t(ntr_rd32(c, a + kActorPos + 8))) - lz;
        const double d = std::hypot(dx, dz);
        const double size = double(int32_t(ntr_rd32(c, a + kActorHitboxSize)));
        if (d < 1.0 || d > 7.0 * 4096) continue;
        // Something Link holds up (a barrel, a pot): over his own footprint and above his head. Then A aims at
        // nothing at all, not even someone else in reach: it taps directly in front of him, and he throws it
        // straight ahead.
        const double above = double(int32_t(ntr_rd32(c, a + kActorPos + 4))) - ly;
        if (d < kHeldNear && above > kHeldAbove) {
            if (g_debug)
                std::fprintf(stderr, "pad: A skips %c%c%c%c, held (%.2f units off, %.2f up): straight ahead\n",
                             char(type >> 24), char(type >> 16), char(type >> 8), char(type), d / 4096.0,
                             above / 4096.0);
            return 0;
        }
        const double cosine = (dx * fx + dz * fz) / d, edge = d - std::max(0.0, size);
        if (g_debug)
            std::fprintf(stderr, "pad: A sees %c%c%c%c at %.2f units (hitbox %.2f), %.0f degrees off\n",
                         char(type >> 24), char(type >> 16), char(type >> 8), char(type), d / 4096.0, size / 4096.0,
                         std::acos(std::clamp(cosine, -1.0, 1.0)) * 57.29577951308232);
        if (size <= 0 || edge > kReach || cosine < kReachCos) continue;
        const double score = edge * (2.0 - cosine);  // (near, and straight ahead, first)
        if (score < best_score) best_score = score, best = a;
    }
    return best;
}

// The map's camera's angle around the vertical (the D-pad's directions are the screen's).
int camera_angle(NtrCpu* c) {
    const uint32_t holder = ntr_rd32(c, kCameraHolder);
    if (!holder) return 0;
    const uint32_t camera = call_kept(c, A->camera_get, holder);
    return camera ? int(int16_t(ntr_rd16(c, camera + 0x200 + 0x26))) : 0;
}

}  // namespace

void set_release(bool europe) { A = europe ? &kEur : &kUsa; }

bool shop_wares(std::vector<ShopWareSpot>& out, int& seller_state) {
    out.clear();
    std::lock_guard<std::mutex> lock(g_shop_mutex);
    // (seen this frame or the last two: the game may skip an update; older ones have gone)
    g_wares.erase(std::remove_if(g_wares.begin(), g_wares.end(),
                                 [](const SeenWare& w) { return w.frame + 2 < g_frame; }),
                  g_wares.end());
    for (const SeenWare& w : g_wares) out.push_back(w.spot);
    seller_state = g_seller_frame + 2 >= g_frame ? g_seller_state : -1;
    return !out.empty();
}
void set_active(bool on) { g_active = on; }
void set_clean_keys(bool on) { g_clean_keys = on; }
void set_debug(bool on) { g_debug = on; }
bool debug() { return g_debug; }

bool link_on_screen(int& x, int& y) {
    if (g_link_x < 0) return false;
    x = g_link_x, y = g_link_y;
    return true;
}

bool link_facing(float& x, float& y) {
    if (g_facing < 0) return false;
    const double r = double(g_facing) * (6.283185307179586 / 65536.0);
    x = float(std::sin(r)), y = float(std::cos(r));
    return true;
}

bool holding_block() { return g_grab_frame != 0 && g_frame - g_grab_frame <= 2; }

bool tap(int& x, int& y) {
    if (g_tap_frames <= 0) return false;
    if (g_debug && g_tap_frames == kTapFrames) std::fprintf(stderr, "pad: A taps %d,%d\n", g_tap_x, g_tap_y);
    g_tap_frames--;
    x = g_tap_x, y = g_tap_y;
    return true;
}

void set_stick(float x, float y) {
    const bool pushed = std::hypot(x, y) > kStickDead;
    g_stick_x = pushed ? x : 0.0f, g_stick_y = pushed ? y : 0.0f;
}

void set_buttons(uint32_t held, uint32_t pressed) {
    g_frame++;
    // (the stick pushed is a direction held, as the D-pad's nearest of eight ways)
    if (g_stick_x != 0 || g_stick_y != 0) {
        const float d = 0.38268343f * std::hypot(g_stick_x, g_stick_y);  // sin(22.5 degrees)
        if (g_stick_x < -d) held |= ntr::KeyLeft;
        if (g_stick_x > d) held |= ntr::KeyRight;
        if (g_stick_y < -d) held |= ntr::KeyUp;
        if (g_stick_y > d) held |= ntr::KeyDown;
    }
    g_held = held;
    if (g_debug && (pressed & ntr::KeyA))
        std::fprintf(stderr, "pad: A pressed (held %03x, active %d)\n", unsigned(held), g_active ? 1 : 0);
    for (int b = 0; b < 16; b++)
        if (pressed & (1u << b)) g_pressed_at[b] = g_frame;
}

}  // namespace ph::padhooks

using namespace ph::padhooks;

// The movement: after InitTouchMovement, the D-pad holds the stylus far that way (a run), or near with Y (a walk), as
// the screen shows it (the camera's angle added). Select held: the D-pad is the screens'.
extern "C" int ph_pad_move(NtrCpu* c) {
    if (!g_active) return 0;
    bl(c, A->move_site, A->init_touch_movement);
    // The stick's exact way (0 down the screen, 0x4000 right), else the D-pad's.
    const bool stick = g_stick_x != 0 || g_stick_y != 0;
    const int angle = pad_angle();
    if (angle < 0 || (g_held & ntr::KeySelect)) return 1;
    const uint32_t pc = R(4);
    const bool walk = (g_held & ntr::KeyY) || (stick && std::hypot(g_stick_x, g_stick_y) < kStickWalk);
    ntr_wr32(c, pc + kTouchDist, walk ? kWalk : kRun);
    ntr_wr16(c, pc + kTouchAngle, uint32_t(angle + camera_angle(c)) & 0xFFFF);
    ntr_wr16(c, pc + kTouchDuration, 0);
    ntr_wr16(c, pc + kTouchFastTime, 0);
    return 1;
}

// The sword: where the game finds no stroke of the stylus, B is one - a wide slash, or with the D-pad a long one.
extern "C" int ph_pad_slash(NtrCpu* c) {
    if (!g_active || !take(kSlash, ntr::KeyB)) return 0;  // (0: "mov r0, #0", no stroke)
    const uint32_t kind = (g_held & kDpad) ? 3 : 2;
    ntr_wr32(c, R(5), kind);  // *pCardinal
    R(0) = 1;
    return 1;
}

// The spin attack: Y + B held (or X) is the circle drawn around Link.
extern "C" int ph_pad_spin(NtrCpu* c) {
    if (!g_active) return 0;
    ntr_wr8(c, R(0) + 4, R(1) & 0xFF);
    const uint32_t yb = ntr::KeyY | ntr::KeyB;
    if ((g_held & yb) == yb || (g_held & ntr::KeyX)) ntr_wr32(c, R(0) + 4, 1);
    return 1;
}

// The roll: A with the D-pad held.
extern "C" int ph_pad_roll(NtrCpu* c) {
    if (!g_active) return 0;
    bl(c, A->roll_site, A->roll_check);
    if ((g_held & kDpad) && take(kRoll, ntr::KeyA)) R(0) = 1;
    return 1;
}

// A (without the D-pad): a touch just in front of Link, the way he faces - whoever or whatever is there.
extern "C" int ph_pad_interact(NtrCpu* c) {
    if (!g_active) return 0;
    const uint32_t pc = R(4);
    ntr_wr16(c, pc + 0x62, R(1) & 0xFFFF);  // (the instruction's own work)
    // Link on the touch screen, every frame (where an item's pointer starts): the game's own world-to-screen (its
    // arguments as its caller has them here).
    const uint32_t sp = R(13), out = sp - 0x20, point = sp - 0x30, call_sp = sp - 0x50;
    call_kept(c, kWorldToScreen, R(5), sp + 0x2C, out + 4, out, call_sp);
    int y = int(int16_t(ntr_rd16(c, out))), x = int(int16_t(ntr_rd16(c, out + 4)));
    if (x >= 0 && x < 256 && y >= 0 && y < 192) g_link_x = x, g_link_y = y;
    // (his facing as the screen shows it: the world's angle less the camera's, as ph_pad_move adds it - the item-aware
    // aiming's default aim, ph_aim.cpp)
    g_facing = (int(ntr_rd16(c, kPlayerAngle)) - camera_angle(c)) & 0xFFFF;
    // (holding a block: no tap - one off the block lets it go; the D-pad and B do the block's moves, ph_pad_push)
    if (g_frame - g_grab_frame <= 2) return 1;
    if ((g_held & kDpad) || !take(kInteract, ntr::KeyA)) return 1;
    if (g_debug) std::fprintf(stderr, "pad: A taken at the touch check\n");
    const int stored = int(ntr_rd16(c, kPlayerAngle)), cam = camera_angle(c);
    // Someone or something in reach the way he faces: a tap on them (on their middle, half a unit up).
    if (const uint32_t actor = aim_actor(c, stored)) {
        const uint32_t pos = actor + kActorPos;
        // (its hitbox's middle: the hitbox is that far above it; at most 2 units)
        const int32_t up = std::clamp(int32_t(ntr_rd32(c, actor + kActorHitbox + 4)), 1024, 8192);
        ntr_wr32(c, point, ntr_rd32(c, pos));
        ntr_wr32(c, point + 4, ntr_rd32(c, pos + 4) + uint32_t(up));
        ntr_wr32(c, point + 8, ntr_rd32(c, pos + 8));
        call_kept(c, kWorldToScreen, R(5), point, out + 4, out, call_sp);
        const int ty = int(int16_t(ntr_rd16(c, out))), tx = int(int16_t(ntr_rd16(c, out + 4)));
        if (tx >= 0 && tx < 256 && ty >= 0 && ty < 192) {
            if (g_debug) std::fprintf(stderr, "pad: A aims at an actor: link %d,%d -> touch %d,%d\n", x, y, tx, ty);
            g_tap_x = tx, g_tap_y = ty, g_tap_frames = kTapFrames;
            return 1;
        }
    }
    // Else: the way he faces, on the screen (his angle is the world's, the camera's angle in it); a step that way.
    // (Not the last touch's angle: after the analog stick, a stylus or a save state that is not where he looks.)
    const int a = (stored - cam) & 0xFFFF;
    // (exactly that way: 0 is down the screen, 0x4000 right)
    const double r = double(a) * (6.283185307179586 / 65536.0);
    const int dx = int(std::lround(std::sin(r) * kNear)), dy = int(std::lround(std::cos(r) * kNear));
    if (g_debug)
        std::fprintf(stderr, "pad: A at link %d,%d angle %04x camera %04x -> touch %d,%d\n", x, y, stored,
                     cam & 0xFFFF, x + dx, y + dy);
    // A tap there, on the touch screen itself, from the next frame (the game decides whom a touch is for before this
    // point of the frame, from the touch screen).
    g_tap_x = x + dx, g_tap_y = y + dy, g_tap_frames = kTapFrames;
    return 1;
}

// A message: A or B is a touch (its next page).
extern "C" int ph_pad_dialog(NtrCpu* c) {
    if (!g_active) return 0;
    R(1) = ntr_rd16(c, R(0) + 0x34);
    if (take(kDialog, ntr::KeyA | ntr::KeyB)) R(1) |= 1;
    return 1;
}

// A shop's ware, each frame (ActorShopItemBase::vfunc_14, on entry: r0 the ware), for the controller's shop selector
// (shop_select.hpp; frontend/src/main.cpp says when it is up): where the game takes a touch on it, found with the
// game's own checks - a ware: ActorShopItemBase::vfunc_b4's (a touch within 0x4CD of its position, as the screen shows
// it); the shop's three 2D buttons (ITBY Buy, ITCC and ITBK the Quits): ActorShopItemBK/CC/BY::vfunc_b4's. So the box is
// where the game, and the player's own finger, takes it. Only looks: the game's own work goes on as ever.
extern "C" void ph_shop_ware(NtrCpu* c) {
    const uint32_t ware = R(0);
    if (ware < 0x02000000 || ware >= 0x02400000) return;
    const uint32_t type = ntr_rd32(c, ware + kActorType);
    auto id = [](const char* t) { return uint32_t(t[0]) << 24 | uint32_t(t[1]) << 16 | uint32_t(t[2]) << 8 | uint32_t(t[3]); };
    if ((type >> 16) != ((uint32_t('I') << 8) | uint32_t('T'))) return;  // (the wares and buttons: 'IT..')
    // (a 2D button: its index in the shop's layout, as its own check asks; -1 a ware)
    const int button = type == id("ITBY") ? 0 : type == id("ITCC") ? 1 : type == id("ITBK") ? 2 : -1;
    ShopWareSpot spot;
    spot.actor = ware, spot.button = button >= 0;
    if (button >= 0) {
        // (shown and taking touches: ActorShopItemUnk +0x160 its fade, 0 = all there; +0x164 shown)
        if (int32_t(ntr_rd32(c, ware + 0x160)) != 0 || (ntr_rd8(c, ware + 0x164) & 0xFF) == 0) return;
    } else {
        spot.raised = (ntr_rd8(c, ware + 0x174) & 0xFF) != 0;  // ActorShopItem::mUnk_174: held up to look at
    }
    const uint32_t sp = R(13), call_sp = sp - 0x80;
    auto touches = [&](int x, int y) {
        if (button >= 0) return call_kept(c, A->touch_on_button, 0x5C, uint32_t(button), uint32_t(x), uint32_t(y)) != 0;
        ntr_wr32(c, call_sp, 1);  // (the 5th argument, as the ware's own check passes it)
        return call_kept(c, A->touch_on_point, ware + kActorPos, 0x4CD, uint32_t(x), uint32_t(y), call_sp) != 0;
    };
    // Where the game's world-to-screen puts the ware this frame (its 5th argument as the touch check's): the area is
    // found again when that changes (the ware or the camera moved), and the sweep for it starts there.
    int ex = -1, ey = -1;
    if (button < 0) {
        const uint32_t holder = ntr_rd32(c, kCameraHolder);
        const uint32_t camera = holder >= 0x02000000 && holder < 0x02800000 ? call_kept(c, A->camera_get, holder) : 0;
        const uint32_t point = sp - 0x40, out_x = sp - 0x48, out_y = sp - 0x44;
        if (camera >= 0x02000000 && camera < 0x02800000) {
            for (int k = 0; k < 3; k++) ntr_wr32(c, point + 4 * k, ntr_rd32(c, ware + kActorPos + 4 * k));
            ntr_wr32(c, call_sp, 1);
            if (call_kept(c, kWorldToScreen, camera, point, out_x, out_y, call_sp))
                ex = int(int32_t(ntr_rd32(c, out_x))), ey = int(int32_t(ntr_rd32(c, out_y)));
        }
    }
    // The shopkeeper's state: the areas are looked for only while the player chooses (2) - not while the camera
    // moves in, nor while a ware is held up and moves every frame.
    const uint32_t seller = call_kept(c, A->seller_get, 0);
    const int state = seller >= 0x02000000 && seller < 0x02400000 ? int(ntr_rd32(c, seller + 0x474)) : -1;
    // (the areas are this hook's alone: no lock is held while the game's code runs - it may switch to another of its
    // threads, on this same host thread, whose frame end takes g_shop_mutex. Nor is an area held across the game's
    // code: it is copied, and written back after.)
    g_areas.erase(std::remove_if(g_areas.begin(), g_areas.end(),
                                 [](const WareArea& a) { return a.seen + 120 < g_frame; }),
                  g_areas.end());
    WareArea area;
    area.actor = ware;
    for (const WareArea& a : g_areas)
        if (a.actor == ware) area = a;
    area.seen = g_frame;
    if (state == 2 && !spot.raised && (!area.found || area.pos[0] != ex || area.pos[1] != ey)) {
        area.pos[0] = ex, area.pos[1] = ey, area.found = false;
        // A point it takes: a ware, down or up its column from where the world-to-screen puts it; a button (found
        // once while it is shown), a sweep of the screen.
        int sx = -1, sy = -1;
        if (button < 0 && ex >= 0 && ex < 256)
            for (int d = 0; d < 96 && sx < 0; d += 2)
                for (int yy : {ey + d, ey - d})
                    if (sx < 0 && yy >= 0 && yy < 192 && touches(ex, yy)) sx = ex, sy = yy;
        if (button >= 0)
            for (int y = 2; y < 192 && sx < 0; y += 4)
                for (int x = 2; x < 256 && sx < 0; x += 4)
                    if (touches(x, y)) sx = x, sy = y;
        if (sx >= 0) {  // (none: not on the screen)
            // Its edges: as far as a touch still takes it each way from that point.
            int l = sx, r = sx;
            while (l > 0 && touches(l - 1, sy)) l--;
            while (r < 255 && touches(r + 1, sy)) r++;
            const int mx = (l + r) / 2;
            int t = sy, b = sy;
            while (t > 0 && touches(mx, t - 1)) t--;
            while (b < 191 && touches(mx, b + 1)) b++;
            area.x0 = l, area.x1 = r + 1, area.y0 = t, area.y1 = b + 1, area.found = true;
            if (g_debug)
                std::fprintf(stderr, "pad: shop %s %c%c%c%c takes touches at (%d,%d)-(%d,%d)\n",
                             button >= 0 ? "button" : "ware", char(type >> 24), char(type >> 16), char(type >> 8),
                             char(type), area.x0, area.y0, area.x1, area.y1);
        }
    }
    {
        bool kept = false;
        for (WareArea& a : g_areas)
            if (a.actor == ware) a = area, kept = true;
        if (!kept) g_areas.push_back(area);
    }
    if (area.found) spot.x0 = area.x0, spot.y0 = area.y0, spot.x1 = area.x1, spot.y1 = area.y1;
    std::lock_guard<std::mutex> lock(g_shop_mutex);  // (no more of the game's code from here)
    if (g_debug && state != g_seller_state)
        std::fprintf(stderr, "pad: shop seller state %d (frame %llu)\n", state, (unsigned long long)g_frame);
    g_seller_state = state, g_seller_frame = g_frame;
    for (SeenWare& w : g_wares)
        if (w.spot.actor == ware) {
            w.spot = spot, w.frame = g_frame;
            return;
        }
    g_wares.push_back({spot, g_frame});
}

// A block held (a rock, a box, a crate, after A walked Link to it): the stylus's arrows ask for a push or a pull each
// frame (the game's own check, kept). Where the stylus asks nothing, the D-pad or the stick towards the block pushes
// it, away from it pulls it, to the side lets go; B lets go. Select held: the D-pad is the game's screens', not the
// block's.
extern "C" int ph_pad_push(NtrCpu* c) {
    g_grab_frame = g_frame;  // (a block is held here, hooks on or off: holding_block())
    if (!g_active) return 0;
    const uint32_t out = R(3), block = R(4);
    const int facing = int(R(2) & 0xFFFF);  // Link's angle in the world (he faces the block)
    bl(c, A->push_site, A->push_check);
    if (R(0) == 0) return 1;  // (the stylus let go)
    if (ntr_rd32(c, out) != 0) {
        g_pad_grip = false;  // (the stylus asked)
        return 1;
    }
    if (take(kLetGo, ntr::KeyB)) {
        if (g_debug) std::fprintf(stderr, "pad: B lets go of the block\n");
        g_pad_grip = false;
        R(0) = 0;
        return 1;
    }
    if (g_held & ntr::KeySelect) return 1;  // (Select held: the D-pad is the screens', as for the movement)
    const int angle = pad_angle();
    if (angle < 0) return 1;
    const int step = grab_step((angle + camera_angle(c)) & 0xFFFF, facing);
    if (step == kGrabLetGo) {
        if (g_debug) std::fprintf(stderr, "pad: to the side, lets go of the block\n");
        g_pad_grip = false;
        R(0) = 0;
    } else if (step == kGrabPush || step == kGrabPull) {
        const bool can = ntr_rd8(c, block + (step == kGrabPush ? kBlockCanPush : kBlockCanPull)) != 0;
        if (g_debug)
            std::fprintf(stderr, "pad: block %s%s\n", step == kGrabPush ? "push" : "pull", can ? "" : " (it cannot)");
        if (can) {
            ntr_wr32(c, out, uint32_t(step == kGrabPush ? kBlockStep : -kBlockStep));
            g_pad_grip = true;
        }
    }
    return 1;
}

// A push or pull step: after it, Link lets go where the stylus is no longer down - not when the buttons asked for it.
extern "C" int ph_pad_push_hold(NtrCpu* c) {
    g_grab_frame = g_frame;  // (still holding it through the step, hooks on or off: holding_block())
    if (!g_active) return 0;
    bl(c, A->hold_site, A->not_touching);
    if (R(0) != 0 && g_pad_grip) R(0) = 0;  // (0: "touching", he keeps hold)
    return 1;
}

// ---- A patched ROM's button checks, as a clean dump's (frontend/config/azee/hooks.txt) ----
// StraDaMa's D-pad patch also opens the game's screens with Select + the D-pad, and Select + Up the Collection, in its
// own code, and reads the buttons on every frame. Button actions' Layout (ph_actions.hpp) gives the game the buttons a
// clean dump wants for these, so while it does, each hook below does the clean ROM's own instruction (on a clean ROM
// the same work as the instruction itself) and the patch's is skipped. With Button actions off, the patch's own code
// runs: its controls.
namespace {
constexpr uint32_t kKeys = 0x027E05F8;  // UnkStruct_027e05f8 (DTCM): u16 held +0, pressed +2, released +4
constexpr uint32_t kCollectionBranch = 0x0211B2B8;  // ov009 (USA): the branch after ph_keys_collection's tst
uint32_t keys_pressed(NtrCpu* c) { return ntr_rd16(c, kKeys + 2); }
// tst rN, #mask (an immediate with no rotation leaves C; a rotated one sets C to its bit 31: 0 here)
void tst(NtrCpu* c, uint32_t value, uint32_t mask, bool rotated) {
    ntr_nz(c, value & mask);
    if (rotated) c->c = 0;
}
}  // namespace

// Each frame's buttons: on a frame the game skips (r2 set), no new presses or releases (func_02037480), and no read.
// (The patch reads them on every frame.)
extern "C" int ph_keys_read(NtrCpu* c) {
    if (!g_clean_keys || R(2) == 0) return 0;
    ntr_wr16(c, R(0) + 2, 0);
    ntr_wr16(c, R(0) + 4, 0);
    return 1;
}

// ov009 (the game's screens from the buttons): the presses, then B or Down, then Left or Y.
extern "C" int ph_keys_screens_load(NtrCpu* c) {
    if (!g_clean_keys) return 0;
    R(2) = keys_pressed(c);
    return 1;
}
extern "C" int ph_keys_screens_down(NtrCpu* c) {
    if (!g_clean_keys) return 0;
    tst(c, R(2), 0x82, false);
    return 1;
}
extern "C" int ph_keys_screens_left(NtrCpu* c) {
    if (!g_clean_keys) return 0;
    tst(c, R(2), 0x820, true);
    return 1;
}

// ov009: Select pressed - the Collection. The branch after it is the clean ROM's beq or the patch's bne.
extern "C" int ph_keys_collection_load(NtrCpu* c) {
    if (!g_clean_keys) return 0;
    R(0) = keys_pressed(c);
    return 1;
}
extern "C" int ph_keys_collection(NtrCpu* c) {
    if (!g_clean_keys) return 0;
    const uint32_t res = R(0) & ntr::KeySelect;
    c->n = 0;
    c->z = z_for_branch(ntr_rd32(c, kCollectionBranch), res == 0);
    return 1;
}

// ov014 (the game's screens from the buttons, elsewhere): the presses, then A or Right.
extern "C" int ph_keys_screens2_load(NtrCpu* c) {
    if (!g_clean_keys) return 0;
    R(0) = keys_pressed(c);
    return 1;
}
extern "C" int ph_keys_screens2_right(NtrCpu* c) {
    if (!g_clean_keys) return 0;
    tst(c, R(0), 0x11, false);
    return 1;
}
