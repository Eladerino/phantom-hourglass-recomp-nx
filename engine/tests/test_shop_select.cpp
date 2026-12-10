// The shop's selector (frontend/src/shop_select.hpp): the highlight moved between the wares, A's tap where the game
// wants it, the keys kept from the game, and the box at every width of screen.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "shop_select.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using ntr::ChoiceBox;
using ntr::ShopSelect;
using ntr::ShopWare;

namespace {
ShopWare ware(uint32_t id, float x, float y) {
    ShopWare w;
    w.box = ntr::ware_box(x, y, 10);
    w.tap_x = int(x), w.tap_y = int(y), w.id = id;
    return w;
}

// Phantom Hourglass's counter: five wares in a zigzag, back, front, back, front, back (left to right), drawn in any
// order.
std::vector<ShopWare> counter() {
    return {ware(0x30, 140, 80), ware(0x10, 60, 80), ware(0x20, 100, 110), ware(0x40, 180, 110), ware(0x50, 220, 80)};
}

uint32_t highlighted(const ShopSelect& s) { return s.highlighted_id(); }

void arm(ShopSelect& s, const std::vector<ShopWare>& w) {
    for (int i = 0; i < ShopSelect::kArmFrames + 1; i++) s.step(w, 0, 0);
}

void move() {
    const std::vector<ShopWare> w = counter();
    ShopSelect s;
    ShopSelect::Out o = s.step(w, 0, 0);
    CHECK(o.active && !o.touch);
    CHECK(highlighted(s) == 0x10);  // (the leftmost first)
    // Right: the next one across, front or back.
    s.step(w, ntr::KeyRight, ntr::KeyRight);
    CHECK(highlighted(s) == 0x20);
    s.step(w, 0, 0);
    s.step(w, ntr::KeyRight, ntr::KeyRight);
    CHECK(highlighted(s) == 0x30);
    s.step(w, ntr::KeyRight, 0);  // (held: one step a press)
    CHECK(highlighted(s) == 0x30);
    // Down: the nearest below (the front one to the right is as near as the one to the left: either).
    s.step(w, ntr::KeyDown, ntr::KeyDown);
    CHECK(highlighted(s) == 0x20 || highlighted(s) == 0x40);
    // Up from the front: back up.
    s.step(w, ntr::KeyUp, ntr::KeyUp);
    CHECK(highlighted(s) != 0x20 && highlighted(s) != 0x40);
    // The far right, then no further.
    for (int i = 0; i < 6; i++) s.step(w, 0, 0), s.step(w, ntr::KeyRight, ntr::KeyRight);
    CHECK(highlighted(s) == 0x50);
    // Nothing above the back row: it stays.
    s.step(w, ntr::KeyUp, ntr::KeyUp);
    CHECK(highlighted(s) == 0x50);
    // The stick: once per push, back to the middle before the next.
    s.step(w, 0, 0, -0.9f, 0.1f);
    CHECK(highlighted(s) == 0x40);
    s.step(w, 0, 0, -0.9f, 0.1f);
    CHECK(highlighted(s) == 0x40);
    s.step(w, 0, 0, 0, 0);
    s.step(w, 0, 0, -0.9f, 0.0f);
    CHECK(highlighted(s) == 0x30);
    // The move keys and A are the selector's: neither the pointer nor the game sees them.
    o = s.step(w, ntr::KeyLeft | ntr::KeyB, ntr::KeyLeft | ntr::KeyB);
    CHECK((o.keys & ntr::KeyLeft) && !(o.keys & ntr::KeyB));
}

void tap() {
    const std::vector<ShopWare> w = counter();
    ShopSelect s;
    // A mashed through the shopkeeper's words does not pick anything up at once.
    ShopSelect::Out o = s.step(w, ntr::KeyA, ntr::KeyA);
    CHECK(!o.touch && (o.keys & ntr::KeyA));
    o = s.step(w, 0, 0);
    o = s.step(w, ntr::KeyA, ntr::KeyA);
    CHECK(!o.touch);
    arm(s, w);
    s.step(w, ntr::KeyRight, ntr::KeyRight);
    s.step(w, 0, 0);
    o = s.step(w, ntr::KeyA, ntr::KeyA);
    CHECK(o.touch && o.x == 100 && o.y == 110);  // (where the game wants it)
    int down = 1;
    for (int i = 0; i < 10; i++) {
        o = s.step({}, ntr::KeyA, 0);  // (the wares gone as the thing is picked up: the tap still ends)
        down += o.touch ? 1 : 0;
        CHECK(o.keys & ntr::KeyA);  // (A held from the tap stays away from the game)
    }
    CHECK(down == ShopSelect::kTapFrames);
    s.step({}, 0, 0);
    for (int i = 0; i < ShopSelect::kLostFrames + 1; i++) o = s.step({}, 0, 0);
    CHECK(!o.active && !s.active());
    // A key held when the wares came is not a press.
    ShopSelect t;
    arm(t, {});
    o = t.step(w, ntr::KeyRight, 0);
    CHECK(o.keys & ntr::KeyRight);
}

void follow() {
    // The camera moves: the highlight stays on the same thing.
    std::vector<ShopWare> w = counter();
    ShopSelect s;
    s.step(w, 0, 0);
    s.step(w, ntr::KeyRight, ntr::KeyRight);
    CHECK(highlighted(s) == 0x20);
    for (ShopWare& x : w) x.box.x0 += 30, x.box.x1 += 30;
    s.step(w, 0, 0);
    CHECK(highlighted(s) == 0x20);
    // It goes (sold, picked up): the nearest one to where it was.
    std::vector<ShopWare> less;
    for (const ShopWare& x : w)
        if (x.id != 0x20) less.push_back(x);
    s.step(less, 0, 0);
    CHECK(highlighted(s) == 0x10 || highlighted(s) == 0x30);
    ChoiceBox b;
    CHECK(s.highlighted(b));
    // Gone a frame or two is not the end.
    s.step({}, 0, 0);
    CHECK(s.active());
}

void boxes() {
    // 4:3: where the game says, its size at least 8 pixels each way.
    ChoiceBox b = ntr::ware_box(100, 90, 4);
    CHECK(b.cx() == 100 && b.cy() == 90 && b.w() == 16 && b.h() == 16);
    // Widescreen (16:9 on the touch screen, 43 pixels each side): the game's 0..255 spread over -43..298, the middle
    // staying put.
    const float wide = (256.0f + 2 * 43) / 256.0f;
    b = ntr::ware_box(128, 90, 10, wide);
    CHECK(b.cx() == 128);
    b = ntr::ware_box(255, 90, 10, wide);
    CHECK(b.cx() > 297.5f && b.cx() < 298.5f);
    b = ntr::ware_box(0, 90, 10, wide);
    CHECK(b.cx() > -43.5f && b.cx() < -42.5f);
    // The highlight drawn over it lines up with the screen at every width (choice_highlight's mapping).
    ntr::HighlightRect r[ntr::kHighlightRects];
    const ntr::Rect screen{0, 0, 342 * 2, 192 * 2};
    CHECK(ntr::choice_highlight(b, screen, 43, r) > 0);
    const float mid = r[0].r.x + r[0].r.w * 0.5f;  // (its middle on the wide picture's left edge)
    CHECK(mid > -1.5f && mid < 1.5f);
}
}  // namespace

int main() {
    move();
    tap();
    follow();
    boxes();
    if (failures == 0) std::printf("test_shop_select: all passed\n");
    return failures == 0 ? 0 : 1;
}
