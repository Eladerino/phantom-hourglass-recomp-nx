#include "ph_boat.hpp"

#include <algorithm>
#include <cmath>

namespace ph::boat {

Addresses addresses_for(const std::string& game_code, int revision) {
    (void)revision;
    // USA: the sprite buffer the game fills before it goes to the OAM; the lever's lit half was at 0x02063F9C and
    // 0x02063FAC in every state measured (the window scanned is wider: the sprites before it vary). Europe: the same
    // buffer 0x80 on, 0x0206401C and 0x0206402C (two states, Go and Stop), inside the same window.
    if (game_code == "AZEE" || game_code == "AZEP") return {0x02063C00, 0x02064400, game_code == "AZEE" ? 0x021F56E0u : 0u,
                game_code == "AZEE" ? 0x02060D78u : 0x02063100u};  // (Europe: 7 states, deck / chart / slate)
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

int read_deck(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek) {
    if (!a.chart || !peek) return -1;
    return (peek(a.chart & ~3u) >> (8 * (a.chart & 3u)) & 0xFF) != 0 ? 1 : 0;
}

SalvageRead read_salvage(const Addresses& a, const std::function<uint32_t(uint32_t)>& peek) {
    SalvageRead r;
    if (!a.salvage || !peek) return r;
    if (peek(a.salvage - 0x10) != a.salvage + 0x760) return r;
    const int x = int32_t(peek(a.salvage + 4)), y = int32_t(peek(a.salvage + 8));
    if (x < -kSlideW - 2 || x > kSlideW + 2 || y < -kSlideH - 2 || y > kSlideH + 2) return r;
    r.on = true, r.x = x, r.y = y;
    return r;
}

ntr::TouchPoint Salvage::step(const SalvageRead& rd, float stick_x, float stick_y) {
    if (!rd.on) {
        down_ = false;
        return {};
    }
    constexpr float kRest = 0.2f, kSpeed = 6.0f;
    const bool pushed = std::hypot(stick_x, stick_y) > kRest;
    if (!down_ && !pushed) return {};
    if (!down_) down_ = true, x_ = float(rd.x), y_ = float(rd.y);  // (picked up where the handle is)
    const float tx = pushed ? std::clamp(stick_x, -1.0f, 1.0f) * kSlideW : 0.0f;
    const float ty = pushed ? std::clamp(stick_y, -1.0f, 1.0f) * kSlideH : 0.0f;
    const auto toward = [](float v, float t, float step) { return v < t ? std::min(t, v + step) : std::max(t, v - step); };
    x_ = toward(x_, tx, kSpeed), y_ = toward(y_, ty, kSpeed);
    if (!pushed && std::fabs(x_) < 0.5f && std::fabs(y_) < 0.5f) {  // (back in the middle: let go)
        down_ = false;
        return {};
    }
    return {true, kSlideX + int(std::lround(x_)), kSlideY + int(std::lround(y_))};
}

void sight_tap(float ox, float oy, float sx, float sy, int& tx, int& ty) {
    ntr::edge_safe_touch(ox, oy, sx, sy, tx, ty);
}

ntr::VehicleMode mode(int course, const Readback& rb, int deck) {
    if (rb.valid) {
        if (course == 0 && deck == 0) return ntr::VehicleMode::Map;  // (the chart, the slate: a lever read is not shown)
        if (rb.lever) return ntr::VehicleMode::Boat;
        if (course == 0 && deck == 1) return ntr::VehicleMode::Boat;  // (the deck with no route: no lever)
        return course == 0 ? ntr::VehicleMode::Map : ntr::VehicleMode::None;
    }
    return course == 0 ? ntr::VehicleMode::Boat : ntr::VehicleMode::None;  // (not read: the sea is the ship's)
}

void Boat::reset() {
    going_ = false;
    want_ = -1;
    attempts_ = settle_ = fire_wait_ = 0;
    looking_ = false;
    look_frames_ = look_held_ = 0;
}

void Boat::start(ntr::TouchSeq& seq) {
    // (a tap must start as a new touch, not slide on from the view's: the stylus up a few frames first, or the game
    // still takes the new touch for the drag's end and lets the tap go)
    if (looking_) seq.wait(kLookGap);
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
        // (a stick resting a little off centre - drift - must not touch the sea: a touch let go at once is the game's
        // tap, a shot at the screen's edge, and one held turns the view on its own. So the stick must ask a few frames
        // running, and once down the touch is held long enough to read as the view's drag, never a tap.)
        const bool ask_look = std::max(std::fabs(dx), std::fabs(dy)) > 0.5f;
        look_frames_ = ask_look ? std::min(look_frames_ + 1, kLookStart) : 0;
        if ((ask_look && look_frames_ >= kLookStart) || (looking_ && look_held_ < kLookMinHold)) {
            const int* p = !ask_look && looking_ ? last_look_
                           : std::fabs(dx) >= std::fabs(dy) ? (dx < 0 ? kLookLeft : kLookRight)
                                                            : (dy < 0 ? kLookUp : kLookDown);
            look = {true, p[0], p[1]};
            last_look_ = p;
        }
    }
    look_held_ = look.on ? look_held_ + 1 : 0;
    looking_ = look.on;
}

ntr::VehicleHud Boat::hud() const {
    ntr::VehicleHud h;
    h.gear = (want_ >= 0 ? want_ == 1 : going_) ? 1 : 0;
    return h;
}

}  // namespace ph::boat
