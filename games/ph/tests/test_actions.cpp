// Button actions (frontend/src/ph_actions.cpp): what the game itself still sees of the buttons.
#include <cstdint>
#include <cstdio>

#include "layout.hpp"
#include "ntr/runtime.hpp"
#include "ph_actions.hpp"
#include "ph_aim.hpp"
#include "ph_pad_hooks.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace ph::actions;

namespace {
struct Frame {
    uint32_t held, pressed;
};
Frame step(Layout& l, uint32_t held, uint32_t pressed) {
    l.step(held, pressed);
    return {held, pressed};
}
constexpr uint32_t kDpad = ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight;
constexpr uint32_t kFace = ntr::KeyA | ntr::KeyB | ntr::KeyX | ntr::KeyY;
}  // namespace

// The face buttons and the D-pad never reach the game (they are Link's moves); L, R and Start do.
static void test_strip() {
    Layout l;
    Frame f = step(l, kFace | kDpad, kFace | kDpad);
    CHECK(f.held == 0 && f.pressed == 0);
    f = step(l, ntr::KeyL | ntr::KeyR | ntr::KeyStart | ntr::KeyA, ntr::KeyStart);
    CHECK(f.held == (ntr::KeyL | ntr::KeyR | ntr::KeyStart) && f.pressed == ntr::KeyStart);
}

// Select + D-pad: the D-pad's own screens (Up excepted: the Collection); Select itself is not passed on meanwhile.
static void test_select_dpad() {
    Layout l;
    Frame f = step(l, ntr::KeySelect, ntr::KeySelect);
    CHECK(f.held == 0 && f.pressed == 0);
    f = step(l, ntr::KeySelect | ntr::KeyLeft, ntr::KeyLeft);
    CHECK(f.held == ntr::KeyLeft && f.pressed == ntr::KeyLeft);
    f = step(l, ntr::KeySelect | ntr::KeyLeft | ntr::KeyA, ntr::KeyA);
    CHECK(f.held == ntr::KeyLeft && f.pressed == 0);
    // Let go after using the D-pad: no Collection.
    f = step(l, 0, 0);
    CHECK(f.held == 0 && f.pressed == 0);
    for (int i = 0; i < 6; i++) CHECK(step(l, 0, 0).held == 0);
}

// Select alone, let go: the Collection (Select tapped for the game for a few frames, pressed once).
static void test_select_tap() {
    Layout l;
    step(l, ntr::KeySelect, ntr::KeySelect);
    step(l, ntr::KeySelect, 0);
    Frame f = step(l, 0, 0);
    CHECK(f.held == ntr::KeySelect && f.pressed == ntr::KeySelect);
    int frames = 1;
    while ((f = step(l, 0, 0)).held & ntr::KeySelect) {
        CHECK(f.pressed == 0);
        frames++;
    }
    CHECK(frames >= 2 && frames <= 8);
}

// Select + Up: the Collection too, at once; Up itself does not reach the game.
static void test_select_up() {
    Layout l;
    step(l, ntr::KeySelect, ntr::KeySelect);
    Frame f = step(l, ntr::KeySelect | ntr::KeyUp, ntr::KeyUp);
    CHECK(!(f.held & ntr::KeyUp) && (f.pressed & ntr::KeySelect));
    f = step(l, ntr::KeySelect | ntr::KeyUp, 0);
    CHECK(!(f.held & ntr::KeyUp) && !(f.pressed & ntr::KeySelect));
    // Let go: no second Collection.
    for (int i = 0; i < 8; i++) step(l, 0, 0);
    f = step(l, 0, 0);
    CHECK(f.held == 0 && f.pressed == 0);
}

// A Select pressed and let go before the next frame (a quick tap on the phone's screen): a tap all the same.
static void test_select_quick_tap() {
    Layout l;
    Frame f = step(l, 0, ntr::KeySelect);
    CHECK(f.held == ntr::KeySelect && f.pressed == ntr::KeySelect);
    f = step(l, 0, 0);
    CHECK(f.held == ntr::KeySelect && f.pressed == 0);
}

// The pointer: hidden where Link moves; elsewhere the D-pad and stick move it, A touches there, B the back arrow.
static void test_pointer() {
    Pointer p;
    CHECK(!p.step(false, ntr::KeyA, ntr::KeyA, 0, 0).on && !p.shown());
    Pointer::Touch t = p.step(true, 0, 0, 0, 0);
    CHECK(p.shown() && !t.on && p.x() == 128.0f && p.y() == 96.0f);
    for (int i = 0; i < 10; i++) p.step(true, ntr::KeyRight, 0, 0, 0);
    CHECK(p.x() > 140.0f && p.y() == 96.0f);
    const float x = p.x();
    p.step(true, 0, 0, 0.0f, -1.0f);  // (the stick, pushed up all the way)
    CHECK(p.x() == x && p.y() < 92.0f);
    t = p.step(true, ntr::KeyA, ntr::KeyA, 0, 0);
    CHECK(t.on && t.x == int(p.x() + 0.5f) && t.y == int(p.y() + 0.5f));
    t = p.step(true, 0, ntr::KeyB, 0, 0);
    CHECK(t.on && t.x == Pointer::kBackX && t.y == Pointer::kBackY);
    for (int i = 0; i < 3; i++) p.step(true, 0, 0, 0, 0);
    CHECK(!p.step(true, 0, 0, 0, 0).on);
    for (int i = 0; i < 200; i++) p.step(true, ntr::KeyLeft | ntr::KeyUp, 0, 0, 0);
    CHECK(p.x() == 0.0f && p.y() == 0.0f);  // (kept on the screen)
}

// Select + Start (the program's menu): the game gets neither, and no Collection after; reset() forgets a Select.
static void test_select_start() {
    Layout l;
    step(l, ntr::KeySelect, ntr::KeySelect);
    Frame f = step(l, ntr::KeySelect | ntr::KeyStart, ntr::KeyStart);
    CHECK(f.held == 0 && f.pressed == 0);
    for (int i = 0; i < 6; i++) CHECK(step(l, 0, 0).held == 0);
    Layout m;
    step(m, ntr::KeySelect, ntr::KeySelect);
    m.reset();
    for (int i = 0; i < 6; i++) CHECK(step(m, 0, 0).held == 0);
}

// An item held: the pointer starts where it is placed (on Link) and B is not the back arrow.
static void test_pointer_item() {
    Pointer p;
    p.place(40.0f, 150.0f);
    Pointer::Touch t = p.step(true, ntr::KeyR, ntr::KeyB, 0, 0, true);
    CHECK(p.x() == 40.0f && p.y() == 150.0f && !t.on);
    t = p.step(true, ntr::KeyR | ntr::KeyA, ntr::KeyA, 0, 0, true);
    CHECK(t.on && t.x == 40 && t.y == 150);
    p.place(400.0f, -5.0f);
    CHECK(p.x() == 255.0f && p.y() == 0.0f);
}

// The pointer is drawn with a controller connected, else only once its keys are used.
static void test_pointer_visible() {
    Pointer p;
    p.step(true, 0, 0, 0, 0);
    CHECK(p.shown() && p.visible(true) && !p.visible(false));
    p.step(true, ntr::KeyRight, 0, 0, 0);
    CHECK(p.visible(false));
    p.step(false, 0, 0, 0, 0);
    p.step(true, 0, 0, 0, 0);
    CHECK(!p.visible(false));  // (a new screen: hidden again)
    p.step(true, 0, ntr::KeyB, 0, 0);
    CHECK(p.visible(false));
    p.step(false, 0, 0, 0, 0);
    p.step(true, 0, ntr::KeyLeft, 0, 0);  // (a quick tap: pressed, not held)
    CHECK(p.visible(false));
}

// In widescreen, the pointer reaches into both margins [-wide_extra, 255 + wide_extra], marks A taps as wide-view
// (`!is_ds`) so moved HUD icons unmap back to DS pixels, marks B back-arrow taps `is_ds`, and clamps back to 4:3.
static void test_pointer_widescreen() {
    Pointer p;
    for (int i = 0; i < 80; i++) p.step(true, 0, 0, -1.0f, 0.0f, false, 96);
    CHECK(p.x() == -96.0f);
    Pointer::Touch t = p.step(true, ntr::KeyA, ntr::KeyA, 0.0f, 0.0f, false, 96);
    CHECK(t.on && !t.is_ds && t.x == -96);

    for (int i = 0; i < 120; i++) p.step(true, 0, 0, 1.0f, 0.0f, false, 96);
    CHECK(p.x() == 351.0f);
    t = p.step(true, ntr::KeyA, ntr::KeyA, 0.0f, 0.0f, false, 96);
    CHECK(t.on && !t.is_ds && t.x == 351);

    t = p.step(true, 0, ntr::KeyB, 0.0f, 0.0f, false, 96);
    CHECK(t.on && t.is_ds && t.x == Pointer::kBackX && t.y == Pointer::kBackY);

    // Returning to a 4:3 screen (e.g., Shop bottom screen) clamps back to [0, 255].
    p.step(true, 0, 0, 0.0f, 0.0f, false, 0);
    CHECK(p.x() == 255.0f);
}

static void test_unmove_hud_and_touch() {
    const ntr::HudMove moves[2] = {
        {0, 160, 48, 192, -96},
        {208, 156, 256, 192, 96},
    };
    CHECK(ntr::unmove_hud_x(-80, 176, moves, 2) == 16);
    CHECK(ntr::unmove_hud_x(320, 176, moves, 2) == 224);
    CHECK(ntr::unmove_hud_x(50, 180, moves, 2) == 50);

    const ntr::Rect r{0.0f, 0.0f, 448.0f, 192.0f};
    int tx = 0, ty = 0;
    ntr::to_ds(r, 96, 16.0f, 176.0f, tx, ty, moves, 2);
    CHECK(tx == 16 && ty == 176);
    ntr::to_ds(r, 96, 416.0f, 176.0f, tx, ty, moves, 2);
    CHECK(tx == 224 && ty == 176);
    ntr::to_ds(r, 96, 146.0f, 184.0f, tx, ty, moves, 2);
    CHECK(tx == 50 && ty == 184);
}

// The item-aware aiming's way for each item an L / R press holds ready (ph_aim.hpp; ItemFlag, zeldaret/ph).
static void test_aim_profiles() {
    using ntr::AimProfile;
    CHECK(ph::aim::profile_of(5) == AimProfile::Radial);   // Bow
    CHECK(ph::aim::profile_of(4) == AimProfile::Radial);   // Bombs
    CHECK(ph::aim::profile_of(2) == AimProfile::Path);     // Boomerang
    CHECK(ph::aim::profile_of(7) == AimProfile::Path);     // Bombchus
    CHECK(ph::aim::profile_of(6) == AimProfile::Reticle);  // Grappling Hook
    CHECK(ph::aim::profile_of(8) == AimProfile::Reticle);  // Hammer
    CHECK(ph::aim::profile_of(3) == AimProfile::Reticle);  // Shovel
    for (int other : {-1, 0, 1, 9, 10, 32})  // (none, sword, shield, the potions, the hourglass: the pointer)
        CHECK(ph::aim::profile_of(other) == AimProfile::None);
}

// A block held: the buttons' way against the way Link faces (at the block).
void test_grab_step() {
    using namespace ph::padhooks;
    for (int facing : {0x0000, 0x4000, 0x8000, 0xC000, 0x1234}) {
        CHECK(grab_step(facing, facing) == kGrabPush);
        CHECK(grab_step((facing + 0x2000) & 0xFFFF, facing) == kGrabPush);  // (a diagonal, towards it)
        CHECK(grab_step((facing - 0x2000) & 0xFFFF, facing) == kGrabPush);
        CHECK(grab_step((facing + 0x8000) & 0xFFFF, facing) == kGrabPull);
        CHECK(grab_step((facing + 0x6000) & 0xFFFF, facing) == kGrabPull);  // (a diagonal, away)
        CHECK(grab_step((facing - 0x6000) & 0xFFFF, facing) == kGrabPull);
        CHECK(grab_step((facing + 0x4000) & 0xFFFF, facing) == kGrabLetGo);  // (to the side)
        CHECK(grab_step((facing - 0x4000) & 0xFFFF, facing) == kGrabLetGo);
        CHECK(grab_step((facing + 0x2800) & 0xFFFF, facing) == kGrabNone);  // (between: nothing)
        CHECK(grab_step((facing - 0x5800) & 0xFFFF, facing) == kGrabNone);
    }
}

// A patched ROM: which dumps Button actions take over from, and the flag a hook sets before a branch the patch may
// have turned round (beq on a clean ROM, bne on the patch's), so that the branch goes the clean ROM's way.
void test_patched_rom() {
    using namespace ph::padhooks;
    CHECK(patch_takes_over("7e0d26d143992f1eee182b24f1abb9e7f038eacf"));  // USA, D-pad patch
    CHECK(patch_takes_over("7E0D26D143992F1EEE182B24F1ABB9E7F038EACF"));
    CHECK(!patch_takes_over("7e0d26d143992f1eee182b24f1abb9e7f038eac"));  // (shorter)
    CHECK(!patch_takes_over("7e0d26d143992f1eee182b24f1abb9e7f038eacf0"));
    CHECK(!patch_takes_over("2e61c66d449c64e4d79a4b8694712803f45878c1"));  // USA, D-pad patch PT-BR: not checked
    CHECK(!patch_takes_over("8e3bbda6056c47f06fecf1a06d9f144a19283d88"));  // Europe, D-pad patch: not checked
    CHECK(!patch_takes_over("8915d99da2dd99bd2c05bc7a79fd2660a5e8ce5e"));  // USA, Button controls patch
    CHECK(!patch_takes_over(""));
    CHECK(!patch_takes_over(nullptr));
    // beq (cond 0) and bne (cond 1), as the ROM has them: taken exactly when the clean ROM's beq is.
    const uint32_t beq = 0x0A000004, bne = 0x1A000004;
    for (bool clean_z : {false, true}) {
        const bool clean_taken = clean_z;
        CHECK((z_for_branch(beq, clean_z) == 1) == clean_taken);   // beq: taken on Z
        CHECK((z_for_branch(bne, clean_z) == 0) == clean_taken);   // bne: taken on not Z
    }
}

int main() {
    test_aim_profiles();
    test_strip();
    test_pointer_visible();
    test_select_start();
    test_pointer_item();
    test_pointer();
    test_pointer_widescreen();
    test_unmove_hud_and_touch();
    test_select_quick_tap();
    test_select_dpad();
    test_select_tap();
    test_select_up();
    test_grab_step();
    test_patched_rom();
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("actions: ok\n");
    return 0;
}
