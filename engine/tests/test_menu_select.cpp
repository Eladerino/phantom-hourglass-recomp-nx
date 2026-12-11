// The touch menus' selector (frontend/src/menu_select.hpp, obj_rect.hpp): OAM entries as boxes, a panel known by
// its pieces, and the selector's contract - it takes a panel only once two snapshots show it, the press that was down
// when it came is not a press, A and B tap only while the newest snapshot shows the panel, it lets go at once when
// the game says so, Select + D-pad stays the game's, a finger comes first.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "menu_select.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using ntr::MenuSelect;
using ntr::ObjRect;

namespace {

ObjRect obj(float x, float y, float w, float h, int pal) {
    ObjRect o;
    o.x0 = x, o.y0 = y, o.x1 = x + w, o.y1 = y + h, o.palette = pal;
    return o;
}

void oam() {
    ObjRect r;
    // 32x16 (shape 1, size 2) at (200, 176), palette 3, priority 1.
    CHECK(ntr::obj_rect(uint16_t(176 | (1 << 14)), uint16_t(200 | (2 << 14)), uint16_t((3 << 12) | (1 << 10)), r));
    CHECK(r.x0 == 200 && r.y0 == 176 && r.w() == 32 && r.h() == 16 && r.palette == 3 && r.priority == 1);
    CHECK(!ntr::obj_rect(uint16_t(10 | 0x0200), 10, 0, r));               // hidden
    CHECK(!ntr::obj_rect(uint16_t(10 | (2 << 10)), 10, 0, r));            // an OBJ window
    CHECK(!ntr::obj_rect(uint16_t(10 | (3 << 10)), 10, 0, r));            // a bitmap sprite with alpha 0
    CHECK(ntr::obj_rect(uint16_t(10 | (3 << 10)), 10, uint16_t(15 << 12), r) && r.palette == -1);  // ... alpha 15
    CHECK(ntr::obj_rect(uint16_t(20 | 0x2000), uint16_t(40), uint16_t(5 << 12), r) && r.palette == -1);  // 256 colours
    CHECK(ntr::obj_rect(uint16_t(20 | (3 << 14)), uint16_t(40 | (3 << 14)), 0, r) && r.w() == 8);  // shape 3: 8x8
    CHECK(ntr::obj_rect(uint16_t(20 | 0x0300), uint16_t(40 | (1 << 14)), 0, r) && r.w() == 32);   // affine, double
    CHECK(ntr::obj_rect(uint16_t(250), uint16_t(500 | (1 << 14)), 0, r) && r.x0 == -12 && r.y0 == -6);  // wrapped
    CHECK(!ntr::obj_rect(uint16_t(100), uint16_t(300), 0, r));            // off screen
    std::vector<uint16_t> mem(128 * 4, 0x0200);
    mem[0] = 16, mem[1] = 16, mem[2] = 0;
    mem[4] = 40, mem[5] = 16, mem[6] = 0;
    std::vector<ObjRect> got;
    ntr::read_oam([&](uint32_t a) { return mem[(a - 0x07000000u) / 2]; }, 0x07000000u, got);
    CHECK(got.size() == 2);
    const uint32_t h = ntr::obj_hash(got);
    mem[4] = 41;
    ntr::read_oam([&](uint32_t a) { return mem[(a - 0x07000000u) / 2]; }, 0x07000000u, got);
    CHECK(ntr::obj_hash(got) != h);
}

void anchors() {
    // Two sprites of one palette making a 40x24 button; the bar behind it (another palette, and wider) is not a piece.
    std::vector<ObjRect> v = {obj(24, 165, 32, 16, 2), obj(56, 165, 8, 16, 2), obj(24, 181, 32, 8, 2),
                              obj(56, 181, 8, 8, 2), obj(0, 160, 32, 32, 3), obj(32, 160, 32, 32, 3)};
    CHECK(ntr::anchor_found(v, {2, 24, 165, 40, 24}));
    CHECK(!ntr::anchor_found(v, {2, 100, 165, 40, 24}));  // not there
    CHECK(!ntr::anchor_found(v, {6, 24, 165, 40, 24}));   // not that palette
    CHECK(!ntr::anchor_found(v, {2, 24, 165, 48, 24}));   // not that size
    CHECK(ntr::anchor_found(v, {3, 0, 160, 32, 32}));     // a sprite reaching out of the box is not its piece
    v.push_back(obj(64, 165, 16, 16, 2));                 // the next button of that palette, touching: not a piece
    CHECK(ntr::anchor_found(v, {2, 24, 165, 40, 24}));
}

// A bar: close arrow (back), three buttons, the middle one optional.
ntr::MenuPanel bar() {
    ntr::MenuPanel p;
    p.name = "bar";
    const auto b = [](int pal, float x, bool req, bool back = false) {
        ntr::MenuButton m;
        m.shows = {pal, x, 162, 32, 32};
        m.box = m.shows.box();
        m.required = req, m.back = back;
        return m;
    };
    p.buttons = {b(3, 0, true, true), b(2, 50, true), b(6, 100, false), b(7, 150, true)};
    return p;
}
std::vector<ObjRect> bar_objs(bool middle = true) {
    std::vector<ObjRect> v = {obj(0, 162, 32, 32, 3), obj(50, 162, 32, 32, 2), obj(150, 162, 32, 32, 7)};
    if (middle) v.push_back(obj(100, 162, 32, 32, 6));
    return v;
}

void panels() {
    const ntr::MenuPanel p = bar();
    ntr::MenuMatch m;
    CHECK(ntr::match_panel(bar_objs(), p, m));
    CHECK(m.targets.size() == 4 && m.back == 0 && m.initial == 1);  // (the first button that is not the close arrow)
    CHECK(ntr::match_panel(bar_objs(false), p, m) && m.targets.size() == 3);  // an optional button missing
    std::vector<ObjRect> v = bar_objs();
    v.erase(v.begin() + 2);  // a required one missing: not this panel
    CHECK(!ntr::match_panel(v, p, m));
    // Two panels that would both match: none (never a guess).
    CHECK(!ntr::find_panel(bar_objs(), {p, p}, m) && m.panel == nullptr);
    CHECK(ntr::find_panel(bar_objs(), {p}, m) && m.panel != nullptr);
    // The frame around a button sets where the highlight starts.
    ntr::MenuPanel framed = p;
    framed.frame_palette = 8, framed.frame_size = 40;
    v = bar_objs();
    v.push_back(obj(146, 158, 20, 20, 8)), v.push_back(obj(166, 178, 20, 20, 8));  // 40x40 around Map
    CHECK(ntr::match_panel(v, framed, m) && m.targets[size_t(m.initial)].id == 3);
    // Neighbours along the bar.
    CHECK(ntr::match_panel(bar_objs(), p, m));
    CHECK(ntr::menu_neighbour(m.targets, 1, 1, 0) == 2);
    CHECK(ntr::menu_neighbour(m.targets, 1, -1, 0) == 0);
    CHECK(ntr::menu_neighbour(m.targets, 0, -1, 0) == -1);
    CHECK(ntr::menu_neighbour(m.targets, 1, 0, 1) == -1);  // (a bar: nothing below)
}

struct Rig {
    ntr::MenuPanel panel = bar();
    ntr::MenuMatch match;
    MenuSelect sel;
    uint32_t seq = 0;
    Rig() { ntr::match_panel(bar_objs(), panel, match); }
    // One frame: the panel shown or not, a new snapshot or not.
    MenuSelect::Out step(uint32_t held, uint32_t pressed, bool shown = true, bool fresh = true, bool wanted = true,
                         bool select = false, bool touching = false) {
        if (fresh) seq++;
        MenuSelect::In in;
        in.wanted = wanted, in.match = shown ? &match : nullptr, in.seq = seq;
        in.held = held, in.pressed = pressed, in.select = select, in.touching = touching;
        return sel.step(in);
    }
    void settle() {
        step(0, 0), step(0, 0);
        for (int i = 0; i < MenuSelect::kArmFrames; i++) step(0, 0, true, false);
    }
};

void contract() {
    {  // Taken over two snapshots; the D-pad and A, B are the game's until then.
        Rig r;
        MenuSelect::Out o = r.step(ntr::KeyRight, ntr::KeyRight);
        CHECK(!o.active && o.keys == 0);
        o = r.step(0, 0, true, false);  // (the same snapshot again: not settled)
        CHECK(!o.active);
        o = r.step(ntr::KeyA, ntr::KeyA);  // second snapshot: taken; this A is the opening press
        CHECK(o.active && !o.touch && (o.keys & ntr::KeyA));
        CHECK(r.sel.focus() == 1);
    }
    {  // The opening press does not move the highlight either.
        Rig r;
        r.step(0, 0);
        MenuSelect::Out o = r.step(ntr::KeyRight, ntr::KeyRight);
        CHECK(o.active && r.sel.focus() == 1 && (o.keys & ntr::KeyRight));
        o = r.step(ntr::KeyRight, 0);
        CHECK(r.sel.focus() == 1);  // (still held: no step)
    }
    {  // Right, A taps there; B taps the close arrow; A and B wait out the arming.
        Rig r;
        r.step(0, 0), r.step(0, 0);
        MenuSelect::Out o = r.step(ntr::KeyA, ntr::KeyA);
        CHECK(!o.touch);  // (armed: not yet)
        for (int i = 0; i < MenuSelect::kArmFrames; i++) r.step(0, 0);
        r.step(ntr::KeyRight, ntr::KeyRight);
        CHECK(r.sel.focus() == 2);
        r.step(0, 0);
        o = r.step(ntr::KeyA, ntr::KeyA);
        CHECK(o.touch && o.x == 116 && o.y == 178 && (o.keys & ntr::KeyA));
        o = r.step(ntr::KeyA, 0);
        CHECK(o.touch);
        o = r.step(0, 0);
        o = r.step(0, 0);
        CHECK(!o.touch);
        o = r.step(ntr::KeyB, ntr::KeyB);
        CHECK(o.touch && o.x == 16 && (o.keys & ntr::KeyB));
    }
    {  // The game says no (a conversation, an item held ready): gone at once, no tap on what was there.
        Rig r;
        r.settle();
        MenuSelect::Out o = r.step(ntr::KeyA, ntr::KeyA, true, true, false);
        CHECK(!o.active && !o.touch && !r.sel.panel());
        CHECK(o.keys == 0);  // (the A was not the selector's: the game has it)
    }
    {  // Keys the selector had stay away from the game until let go, even once it has let go itself.
        Rig r;
        r.settle();
        r.step(ntr::KeyRight, ntr::KeyRight);
        MenuSelect::Out o = r.step(ntr::KeyRight, 0, true, true, false);
        CHECK(!o.active && (o.keys & ntr::KeyRight));
        o = r.step(0, 0, true, true, false);
        CHECK(o.keys == 0);
    }
    {  // No new snapshot for a while (the game stopped sending sprites): the old one no longer counts.
        Rig r;
        r.settle();
        MenuSelect::Out o = r.step(0, 0);  // (a new snapshot)
        for (int i = 0; i < MenuSelect::kStaleFrames; i++) o = r.step(0, 0, true, false);
        CHECK(o.active);
        o = r.step(ntr::KeyA, ntr::KeyA, true, false);
        CHECK(o.active && !o.touch);  // (stale: no tap)
        for (int i = 0; i < MenuSelect::kLostFrames + 1; i++) o = r.step(0, 0, true, false);
        CHECK(!o.active && !r.sel.panel());
    }
    {  // A tap under way when the game says no (the tap opened a message): the stylus is lifted at once.
        Rig r;
        r.settle();
        MenuSelect::Out o = r.step(ntr::KeyA, ntr::KeyA);
        CHECK(o.touch);
        o = r.step(ntr::KeyA, 0, true, true, false);
        CHECK(!o.touch && !o.active);
    }
    {  // The panel missing from a snapshot (an animation): the highlight stays, A does not tap; gone after a while.
        Rig r;
        r.settle();
        MenuSelect::Out o = r.step(ntr::KeyA, ntr::KeyA, false);
        CHECK(o.active && !o.touch);
        r.step(0, 0, false);
        for (int i = 0; i < MenuSelect::kLostFrames; i++) o = r.step(0, 0, false);
        CHECK(!o.active && !r.sel.panel());
    }
    {  // Select held: the D-pad is the game's (Select + D-pad, its screens); the highlight does not move.
        Rig r;
        r.settle();
        MenuSelect::Out o = r.step(ntr::KeySelect | ntr::KeyRight, ntr::KeyRight, true, true, true, true);
        CHECK(!(o.keys & ntr::KeyRight) && r.sel.focus() == 1);
    }
    {  // A finger on the screen: A does not tap under it.
        Rig r;
        r.settle();
        MenuSelect::Out o = r.step(ntr::KeyA, ntr::KeyA, true, true, true, false, true);
        CHECK(!o.touch);
    }
    {  // A direction held repeats after a delay.
        Rig r;
        r.match.targets.push_back({4, {200, 162, 232, 194}});
        r.settle();
        r.step(ntr::KeyLeft, ntr::KeyLeft);
        CHECK(r.sel.focus() == 0);
        r.step(0, 0);
        r.step(ntr::KeyRight, ntr::KeyRight);
        CHECK(r.sel.focus() == 1);
        for (int i = 1; i < MenuSelect::kRepeatDelay; i++) r.step(ntr::KeyRight, 0, true, i % 3 == 0);
        CHECK(r.sel.focus() == 2);
        for (int i = 0; i < MenuSelect::kRepeatEvery; i++) r.step(ntr::KeyRight, 0, true, i % 3 == 0);
        CHECK(r.sel.focus() == 3);
    }
    {  // The highlighted button disappears: the highlight goes to the nearest one; it follows its button by id.
        Rig r;
        r.settle();
        r.step(ntr::KeyRight, ntr::KeyRight), r.step(0, 0);
        CHECK(r.sel.focus() == 2);
        r.match.targets.erase(r.match.targets.begin() + 2);  // (the optional one gone)
        r.step(0, 0);
        CHECK(r.sel.focus() == 1 || r.sel.focus() == 3);
    }
    {  // A reset (a state loaded): nothing counts until two new snapshots; a key held stays away until let go.
        Rig r;
        r.settle();
        r.step(ntr::KeyA, ntr::KeyA);
        r.sel.reset();
        MenuSelect::Out o = r.step(ntr::KeyA, 0, false);
        CHECK(!o.active && (o.keys & ntr::KeyA));
    }
}

// The pointer and the selector (MenuYield): the right stick's pointer has the bar until it is put away, the D-pad is
// pressed, or a bar opens with the right stick at rest; the keys held then stay away until let go.
void yield() {
    using ntr::MenuYield;
    auto in = [](float rx, bool up, bool bar, uint32_t held, uint32_t pressed) {
        MenuYield::In i;
        i.right_x = rx, i.pointer_up = up, i.bar = bar, i.held = held, i.pressed = pressed;
        return i;
    };
    {  // No pointer: never yields.
        MenuYield y;
        for (int i = 0; i < 10; i++) CHECK(!y.step(in(0, false, true, 0, 0)).yield);
    }
    {  // The right stick on the field brings the pointer; its A opens a bar: the selector takes it at once.
        MenuYield y;
        CHECK(y.step(in(0.8f, false, false, 0, 0)).yield);  // (pushed: the pointer comes next)
        for (int i = 0; i < 20; i++) CHECK(y.step(in(0, true, false, 0, 0)).yield);
        CHECK(y.step(in(0, true, false, ntr::KeyA, ntr::KeyA)).yield);  // (the pointer taps Menu)
        CHECK(y.step(in(0, true, false, ntr::KeyA, 0)).yield);          // (the bar slides in)
        MenuYield::Out o = y.step(in(0, true, true, ntr::KeyA, 0));      // (the bar is there)
        CHECK(!o.yield && o.put_away && o.opened && (o.keys & ntr::KeyA));
        o = y.step(in(0, false, true, ntr::KeyA, 0));
        CHECK(!o.yield && !o.put_away && (o.keys & ntr::KeyA));  // (A still down: not the game's, not the selector's)
        o = y.step(in(0, false, true, 0, 0));
        CHECK(!o.yield && o.keys == 0);
        o = y.step(in(0.8f, false, true, 0, 0));  // (the right stick again: the pointer again, the bar still open)
        CHECK(o.yield && !o.put_away);
        for (int i = 0; i < 10; i++) CHECK(y.step(in(0, true, true, 0, 0)).yield);  // (a bar already open: it waits)
    }
    {  // The pointer up over an open bar: the D-pad hands the bar back; that press is not a step.
        MenuYield y;
        y.step(in(0, false, true, 0, 0));
        y.step(in(0.8f, false, true, 0, 0));
        for (int i = 0; i < 10; i++) CHECK(y.step(in(0, true, true, 0, 0)).yield);
        MenuYield::Out o = y.step(in(0, true, true, ntr::KeyRight, ntr::KeyRight));
        CHECK(!o.yield && o.put_away && !o.opened && (o.keys & ntr::KeyRight));
        o = y.step(in(0, false, true, ntr::KeyRight, 0));
        CHECK(o.keys & ntr::KeyRight);
        o = y.step(in(0, false, true, 0, 0));
        CHECK(o.keys == 0 && !o.yield);
    }
    {  // The right stick still pushed when the bar opens: the pointer keeps it until the stick is let go.
        MenuYield y;
        y.step(in(0.8f, false, false, 0, 0));
        for (int i = 0; i < 10; i++) y.step(in(0, true, false, 0, 0));
        MenuYield::Out o = y.step(in(0.8f, true, true, 0, 0));
        CHECK(o.yield && !o.put_away);
        for (int i = 0; i < 10; i++) CHECK(y.step(in(0.8f, true, true, 0, 0)).yield);
        o = y.step(in(0, true, true, 0, 0));  // (let go)
        CHECK(!o.yield && o.put_away && o.opened);
    }
    {  // ... but not long after (the pointer used over an open bar), and the D-pad with no bar is the pointer's.
        MenuYield y;
        y.step(in(0.8f, false, false, 0, 0));
        y.step(in(0, true, false, 0, 0));
        y.step(in(0.8f, true, true, 0, 0));
        for (int i = 0; i < MenuYield::kFreshFrames + 5; i++) y.step(in(0.8f, true, true, 0, 0));
        MenuYield::Out o = y.step(in(0, true, true, 0, 0));
        CHECK(o.yield && !o.put_away);
        MenuYield z;
        z.step(in(0.8f, false, false, 0, 0));
        o = z.step(in(0, true, false, ntr::KeyLeft, ntr::KeyLeft));
        CHECK(o.yield && !o.put_away && o.keys == 0);
    }
    {  // Select + D-pad with the pointer up over a bar: the game's screens - not taken, not kept from the game.
        MenuYield y;
        y.step(in(0, false, true, 0, 0));
        y.step(in(0.8f, false, true, 0, 0));
        for (int i = 0; i < 10; i++) y.step(in(0, true, true, 0, 0));
        MenuYield::In i = in(0, true, true, ntr::KeySelect | ntr::KeyRight, ntr::KeyRight);
        i.select = true;
        MenuYield::Out o = y.step(i);
        CHECK(o.yield && !o.put_away && o.keys == 0);
    }
    {  // Select + Right opening Items with the pointer up: the selector takes the new bar; the D-pad is not kept.
        MenuYield y;
        y.step(in(0.8f, false, false, 0, 0));
        for (int i = 0; i < 10; i++) y.step(in(0, true, false, 0, 0));
        MenuYield::In i = in(0, true, true, ntr::KeySelect | ntr::KeyRight, 0);
        i.select = true;
        MenuYield::Out o = y.step(i);
        CHECK(!o.yield && o.put_away && o.opened && !(o.keys & ntr::KeyRight));
    }
    {  // A blink (a bar missing a frame or two): not an opening.
        MenuYield y;
        y.step(in(0, false, true, 0, 0));
        y.step(in(0.8f, false, true, 0, 0));
        y.step(in(0, true, true, 0, 0));
        y.step(in(0, true, false, 0, 0));
        MenuYield::Out o = y.step(in(0, true, true, 0, 0));
        CHECK(o.yield && !o.put_away);
    }
    {  // The rest boundary: 0.3 is at rest (the D-pad takes the bar), a hair more is the pointer's.
        MenuYield y;
        y.step(in(0, false, true, 0, 0));
        y.step(in(0.8f, false, true, 0, 0));
        y.step(in(0, true, true, 0, 0));
        MenuYield::Out o = y.step(in(0.31f, true, true, ntr::KeyUp, ntr::KeyUp));
        CHECK(o.yield && !o.put_away);
        y.step(in(0, true, true, 0, 0));
        o = y.step(in(0.3f, true, true, ntr::KeyUp, ntr::KeyUp));
        CHECK(!o.yield && o.put_away);
    }
    {  // The bar not looked for a while (a conversation, an item held ready), then seen again: not an opening.
        MenuYield y;
        y.step(in(0, false, true, 0, 0));
        y.step(in(0.8f, false, true, 0, 0));
        for (int i = 0; i < MenuYield::kGoneFrames + 4; i++) {
            MenuYield::In i2 = in(0, true, false, 0, 0);
            i2.looking = false;
            y.step(i2);
        }
        MenuYield::Out o = y.step(in(0, true, true, 0, 0));
        CHECK(o.yield && !o.put_away);
    }
    {  // A state loaded with the pointer up over a bar: it still has it; with the pointer gone the selector has it.
        MenuYield y;
        y.step(in(0, false, true, 0, 0));
        y.step(in(0.8f, false, true, 0, 0));
        y.step(in(0, true, true, 0, 0));
        y.reset();
        MenuYield::Out o = y.step(in(0, true, true, 0, 0));
        CHECK(o.yield && !o.put_away);
        y.reset();
        o = y.step(in(0, false, true, 0, 0));
        CHECK(!o.yield);
    }
    {  // The pointer put away (B, or unused): the selector has the bar again.
        MenuYield y;
        y.step(in(0, false, true, 0, 0));
        y.step(in(0.8f, false, true, 0, 0));
        CHECK(y.step(in(0, true, true, 0, 0)).yield);
        CHECK(!y.step(in(0, false, true, 0, 0)).yield);
    }
}

// A left stick set to the D-pad (MenuSelect::buttons_held, stick_keys): its directions are held in the player's
// buttons and the stick still walks Link, so the selector has the buttons' own directions only. The game's wiring
// is not here (main.cpp publishes the buttons alone beside the buttons and the stick); what is checked is the
// cleaning it does and the selector fed as it feeds it.
void stick() {
    const uint32_t move = MenuSelect::kMove;
    // The cleaning: stick directions out, every other button as it was, a button's own direction kept, and no
    // direction made up where the buttons held have one the player no longer holds.
    CHECK(MenuSelect::buttons_held(ntr::KeyRight | ntr::KeyA | ntr::KeyL, ntr::KeyA) == (ntr::KeyA | ntr::KeyL));
    CHECK(MenuSelect::buttons_held(ntr::KeyRight | ntr::KeyLeft, ntr::KeyRight) == ntr::KeyRight);
    CHECK(MenuSelect::buttons_held(ntr::KeyA, ntr::KeyRight) == ntr::KeyA);
    CHECK(MenuSelect::buttons_held(move, move) == move);
    // Kept from the game while a bar is the selector's; Select held, or no bar, the stick is the game's as ever.
    CHECK(MenuSelect::stick_keys(true, false) == move);
    CHECK(MenuSelect::stick_keys(true, true) == 0);
    CHECK(MenuSelect::stick_keys(false, false) == 0);
    {  // The stick pushed and held well past the repeat (Link walking): the highlight never moves, and no
        // direction is left for the game either.
        Rig r;
        r.settle();
        for (int i = 0; i < MenuSelect::kRepeatDelay + 4 * MenuSelect::kRepeatEvery + 20; i++) {
            const uint32_t held = ntr::KeyRight | ntr::KeyDown;  // (the stick's, in the buttons held)
            MenuSelect::Out o = r.step(MenuSelect::buttons_held(held, 0), 0, true, i % 3 == 0);
            CHECK(o.active && r.sel.focus() == 1);
            CHECK((held & ~o.keys & ~MenuSelect::stick_keys(o.active, false)) == 0);
        }
    }
    {  // The D-pad itself, the stick pushed the other way: the press steps and the hold repeats, the D-pad's way.
        Rig r;
        r.settle();
        const uint32_t held = ntr::KeyLeft | ntr::KeyRight;  // (the stick left, the D-pad right)
        r.step(MenuSelect::buttons_held(held, ntr::KeyRight), ntr::KeyRight);
        CHECK(r.sel.focus() == 2);
        for (int i = 1; i < MenuSelect::kRepeatDelay; i++)
            r.step(MenuSelect::buttons_held(held, ntr::KeyRight), 0, true, i % 3 == 0);
        CHECK(r.sel.focus() == 3);
    }
    {  // The D-pad and the stick the same way: still the D-pad's press and repeat, not eaten with the stick's.
        Rig r;
        r.settle();
        r.step(MenuSelect::buttons_held(ntr::KeyRight, ntr::KeyRight), ntr::KeyRight);
        CHECK(r.sel.focus() == 2);
        for (int i = 1; i < MenuSelect::kRepeatDelay; i++)
            r.step(MenuSelect::buttons_held(ntr::KeyRight, ntr::KeyRight), 0, true, i % 3 == 0);
        CHECK(r.sel.focus() == 3);
    }
    {  // A D-pad tap with the stick at rest, and the pointer's bar: a direction only held (the stick's) does not
        // take it back - a press does.
        Rig r;
        r.settle();
        r.step(MenuSelect::buttons_held(ntr::KeyRight, ntr::KeyRight), ntr::KeyRight);
        r.step(0, 0);
        CHECK(r.sel.focus() == 2);
        using ntr::MenuYield;
        MenuYield y;
        auto in = [](float rx, bool up, uint32_t held, uint32_t pressed) {
            MenuYield::In i;
            i.right_x = rx, i.pointer_up = up, i.bar = true, i.held = held, i.pressed = pressed;
            return i;
        };
        y.step(in(0, false, 0, 0));
        y.step(in(0.8f, false, 0, 0));
        for (int i = 0; i < 30; i++) CHECK(y.step(in(0, true, ntr::KeyRight, 0)).yield);  // (held, never pressed)
        MenuYield::Out o = y.step(in(0, true, ntr::KeyRight, ntr::KeyRight));
        CHECK(!o.yield && o.put_away && !o.opened);
    }
}

}  // namespace

int main() {
    oam();
    anchors();
    panels();
    contract();
    stick();
    yield();
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("menu_select: ok\n");
    return 0;
}
