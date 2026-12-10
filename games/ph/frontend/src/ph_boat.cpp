#include "ph_boat.hpp"

#include <algorithm>
#include <cmath>

namespace ph::boat {

Addresses addresses_for(const std::string& game_code, int revision) {
    (void)revision;
    // USA: the sprite buffer the game fills before it goes to the OAM; the lever's lit half was at 0x02063F9C and
    // 0x02063FAC in every state measured (the window scanned is wider: the sprites before it vary). Europe: not
    // measured (no ROM to hand), so nothing is read there and the controls go by the course alone.
    if (game_code == "AZEE") return {0x02063C00, 0x02064400};
    return {};
}

namespace {
Addresses g_release;
}  // namespace

void set_release(const std::string& game_code, int revision) { g_release = addresses_for(game_code, revision); }
const Addresses& release_addresses() { return g_release; }

Readback read(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek) {
    Readback r;
    if (!a.oam_lo || a.oam_hi <= a.oam_lo || !peek) return r;
    r.valid = true;
    // A sprite: attribute 0 (y, bits 8-9 the affine / hidden flags), 1 (x), 2 (tile, palette in the top 4 bits).
    for (uint32_t p = a.oam_lo; p + 8 <= a.oam_hi; p += 4) {
        const uint32_t w0 = peek(p);
        const uint32_t a0 = w0 & 0xFFFF, a1 = w0 >> 16;
        if ((a1 & 0x1FF) != 222 || (a0 & 0x300) == 0x200) continue;
        const uint32_t y = a0 & 0xFF, pal = (peek(p + 4) & 0xFFFF) >> 12;
        if (y < 80 || y > 135 || (pal != 8 && pal != 9)) continue;
        r.lever = true;
        r.going = pal == 8;
        break;
    }
    return r;
}

void sight_tap(float ox, float oy, float sx, float sy, int& tx, int& ty) {
    constexpr float x0 = float(kSightEdge), x1 = float(255 - kSightEdge), y0 = float(kSightTop), y1 = 191.0f;
    ox = std::clamp(ox, x0, x1), oy = std::clamp(oy, y0, y1);  // (the cannon itself kept inside: a start in the box)
    float t = 1.0f;  // how far along the cannon -> sight line the tap goes
    const float dx = sx - ox, dy = sy - oy;
    if (sx < x0) t = std::min(t, (x0 - ox) / dx);
    if (sx > x1) t = std::min(t, (x1 - ox) / dx);
    if (sy < y0) t = std::min(t, (y0 - oy) / dy);
    if (sy > y1) t = std::min(t, (y1 - oy) / dy);
    t = std::max(t, 0.0f);
    tx = std::clamp(int(std::lround(ox + dx * t)), kSightEdge, 255 - kSightEdge);
    ty = std::clamp(int(std::lround(oy + dy * t)), kSightTop, 191);
}

ntr::VehicleMode mode(int course, const Readback& rb) {
    if (rb.valid) {
        if (rb.lever) return ntr::VehicleMode::Boat;
        return course == 0 ? ntr::VehicleMode::Map : ntr::VehicleMode::None;
    }
    return course == 0 ? ntr::VehicleMode::Boat : ntr::VehicleMode::None;  // (not read: the sea is the ship's)
}

void Boat::reset() {
    going_ = false;
    want_ = -1;
    attempts_ = settle_ = fire_wait_ = 0;
    looking_ = false;
}

void Boat::start(ntr::TouchSeq& seq) {
    if (looking_) seq.release();  // (a tap must start as a new touch, not slide on from the view's)
    looking_ = false;
}

void Boat::step(const ntr::VehicleIntent& in, const Readback& rb, ntr::TouchSeq& seq, ntr::TouchPoint& look) {
    look = {};
    if (settle_ > 0) settle_--;
    if (fire_wait_ > 0) fire_wait_--;
    const bool readable = rb.valid && rb.lever;
    if (readable && settle_ == 0) going_ = rb.going;

    // Go / stop: the lever flips with any tap, so it is tapped only when it shows the other way (read back), at most
    // twice for one ask. Not read: each ask is one tap, taken as made.
    int ask = -1;
    if (in.throttle == 0 || in.throttle == 1) ask = in.throttle;
    else if (in.gear_step > 0) ask = 1;
    else if (in.gear_step < 0) ask = 0;
    if (ask >= 0 && ask != want_) want_ = ask, attempts_ = 0;
    if (want_ >= 0 && !seq.busy() && settle_ == 0) {
        if (readable && going_ == (want_ == 1)) {
            want_ = -1;
        } else if (readable && attempts_ >= 2) {
            want_ = -1;  // (the lever did not move: leave it to the player)
        } else if (rb.valid && !rb.lever) {
            want_ = -1;  // (no lever on the screen now: the chart, a scene)
        } else {
            start(seq);
            seq.tap(kLeverX, want_ == 1 ? kLeverGoY : kLeverStopY, kTapFrames);
            attempts_++, settle_ = kLeverSettle;
            if (!rb.valid) going_ = want_ == 1, want_ = -1;
        }
    }

    // The jump and the chart: a tap on the game's own button.
    if (in.jump_pressed) {
        if (seq.busy()) seq.release();
        else start(seq);
        seq.tap(kJumpX, kJumpY, kTapFrames);
    }
    if (in.map_pressed) {
        if (seq.busy()) seq.release();
        else start(seq);
        seq.tap(kRouteX, kRouteY, kTapFrames);
    }

    // A tap on the view (the touch zones) is the game's where it was: the cannon fires there, the game's buttons take
    // it. The Fire button shoots straight ahead, again every kFireGap frames while held.
    if (in.fire_pressed && in.aim_valid) {
        if (seq.busy()) seq.release();
        else start(seq);
        seq.tap(int(in.aim_x), int(in.aim_y));
        fire_wait_ = kFireGap;
    } else if (in.fire && !in.aim_valid && fire_wait_ == 0 && !seq.busy()) {
        start(seq);
        seq.tap(kAheadX, kAheadY);
        fire_wait_ = kFireGap;
    }

    // The view: a touch held at the screen's edge the stick (or the mouse) points to, the stronger way.
    if (!seq.busy()) {
        const float dx = in.cam_dx, dy = in.cam_dy;
        if (std::max(std::fabs(dx), std::fabs(dy)) > 0.5f) {
            const int* p = std::fabs(dx) >= std::fabs(dy) ? (dx < 0 ? kLookLeft : kLookRight)
                                                           : (dy < 0 ? kLookUp : kLookDown);
            look = {true, p[0], p[1]};
        }
    }
    looking_ = look.on;
}

ntr::VehicleHud Boat::hud() const {
    ntr::VehicleHud h;
    h.gear = (want_ >= 0 ? want_ == 1 : going_) ? 1 : 0;
    return h;
}

}  // namespace ph::boat
