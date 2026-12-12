// The PC's menu (menu.hpp): its drawing, with the presenter's shapes, text and the pictures from the ROM.
#include "menu.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "gl_present.hpp"
#include "menu_detail.hpp"
#include "ui_text.hpp"

namespace ntr {

using namespace menu_detail;

// ---- drawing ----------------------------------------------------------------------------------------------------------

namespace {

// The keys' names on the Keyboard page: SDL's ("Left Shift"). (The model's own are "Key 225", for its tests.) Set
// before main, so both threads only read it.
std::string sdl_key_name(int scancode) {
    if (!scancode) return "-";
    const char* n = SDL_GetScancodeName(SDL_Scancode(scancode));
    return n && *n ? std::string(n) : "Key " + std::to_string(scancode);
}
[[maybe_unused]] const bool kSdlKeyNames = (menu_key_name = sdl_key_name, true);

// A picture from the ROM, as large as fits `box` (whole pixels when it is larger), in its middle.
void art(GlPresenter& gl, const MenuArt& a, int slot, const ntr::Rect& box, float alpha = 1.0f) {
    const float w = float(a.w[size_t(slot)]), h = float(a.h[size_t(slot)]);
    float k = std::min(box.w / w, box.h / h);
    if (k >= 0.9f) k = std::max(1.0f, std::floor(k));  // (pixel art: whole pixels, a pixel over the box rather than blurred)
    const float dw = w * k, dh = h * k;
    gl.ui_image(slot, {std::round(box.x + (box.w - dw) / 2), std::round(box.y + (box.h - dh) / 2), dw, dh}, alpha);
}

// The drawn emblems, for a menu without the ROM's art: a compass rose (Phantom Hourglass), a rail signal (Spirit Tracks).
void drawn_emblem(GlPresenter& gl, const MenuState& s, const ntr::Rect& b, float u) {
    const float cx = b.x + b.w / 2, cy = b.y + b.h / 2, r = std::min(b.w, b.h) / 2;
    if (s.game == MenuGame::SpiritTracks) {
        gl.round_rect({cx - 2.5f * u, cy - r * 0.1f, 5 * u, r * 1.1f}, 2 * u, kEdge);
        const ntr::Rect head{cx - r * 0.42f, cy - r, r * 0.84f, r * 1.2f};
        gl.round_rect(head, r * 0.42f, kChip);
        gl.round_rect(head, r * 0.42f, kBrass, 2 * u);
        gl.round_rect({cx - r * 0.24f, head.y + r * 0.14f, r * 0.48f, r * 0.48f}, r * 0.24f, kSignal);
        gl.round_rect({cx - r * 0.24f, head.y + r * 0.64f, r * 0.48f, r * 0.48f}, r * 0.24f, 0xFF33403A);
        return;
    }
    gl.round_rect({cx - r, cy - r, 2 * r, 2 * r}, r, kChip);
    gl.round_rect({cx - r, cy - r, 2 * r, 2 * r}, r, kBrass, 2 * u);
    const float n = r * 0.78f, w = r * 0.2f;
    gl.triangle(cx, cy - n, cx - w, cy, cx + w, cy, kSea);
    gl.triangle(cx, cy + n, cx - w, cy, cx + w, cy, kMuted);
    gl.triangle(cx - n, cy, cx, cy - w, cx, cy + w, dim(kMuted, 0.6f));
    gl.triangle(cx + n, cy, cx, cy - w, cx, cy + w, dim(kMuted, 0.6f));
    gl.round_rect({cx - 2.5f * u, cy - 2.5f * u, 5 * u, 5 * u}, 2.5f * u, kBrass);
}

// The row pointer without the ROM's: a brass arrowhead.
void drawn_cursor(GlPresenter& gl, const ntr::Rect& b, float u) {
    const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
    gl.triangle(cx - 5 * u, cy - 7 * u, cx + 6 * u, cy, cx - 5 * u, cy + 7 * u, kBrass);
}

void arrow(GlPresenter& gl, float cx, float cy, float s, int dir, uint32_t c) {  // dir 0 up, 1 down, 2 left, 3 right
    switch (dir) {
        case 0: gl.triangle(cx - s, cy + s * 0.6f, cx + s, cy + s * 0.6f, cx, cy - s * 0.6f, c); break;
        case 1: gl.triangle(cx - s, cy - s * 0.6f, cx + s, cy - s * 0.6f, cx, cy + s * 0.6f, c); break;
        case 2: gl.triangle(cx + s * 0.6f, cy - s, cx + s * 0.6f, cy + s, cx - s * 0.6f, cy, c); break;
        default: gl.triangle(cx - s * 0.6f, cy - s, cx - s * 0.6f, cy + s, cx + s * 0.6f, cy, c); break;
    }
}

// A button's sign in the footer (a gamepad's face button round, the others a key cap). Returns its width.
float glyph_width(const std::string& k, bool pad, const MenuState& s, float u) {
    if (k == "UPDOWN" || k == "LEFTRIGHT") return kArrowsW * u;
    const std::string word = key_word(k, pad, s);
    const bool round = pad && word.size() == 1 && std::strchr("ABXY", word[0]);
    return round ? kGlyphH * u : std::max(kGlyphH * u, ui_text_width(kGlyphPx * u, word) + 14 * u);
}

float glyph(GlPresenter& gl, const std::string& k, bool pad, const MenuState& s, float x, float cy, float u) {
    const float h = kGlyphH * u;
    if (k == "UPDOWN" || k == "LEFTRIGHT") {
        const ntr::Rect b{x, cy - h / 2, kArrowsW * u, h};
        gl.round_rect(b, 6 * u, kChip);
        gl.round_rect(b, 6 * u, kEdge, 1 * u);
        if (k == "UPDOWN") arrow(gl, b.x + 12 * u, cy, 5 * u, 0, kText), arrow(gl, b.x + 26 * u, cy, 5 * u, 1, kText);
        else arrow(gl, b.x + 12 * u, cy, 5 * u, 2, kText), arrow(gl, b.x + 26 * u, cy, 5 * u, 3, kText);
        return b.w;
    }
    const std::string word = key_word(k, pad, s);
    const bool round = pad && word.size() == 1 && std::strchr("ABXY", word[0]);
    const float w = round ? h : std::max(h, ui_text_width(kGlyphPx * u, word) + 14 * u);
    const ntr::Rect b{x, cy - h / 2, w, h};
    gl.round_rect(b, round ? h / 2 : 6 * u, kChip);
    gl.round_rect(b, round ? h / 2 : 6 * u, kEdge, 1 * u);
    gl.ui_text(b.x + w / 2, cy, kGlyphPx * u, word, kText, 1);
    return w;
}

void badge(GlPresenter& gl, const std::string& text, float x, float cy, float u) {
    const uint32_t c = text == "RESTART" || text == "LATEST" ? kBrass : text == "TEST" ? kSea : kMuted;
    const float w = ui_text_width(kBadgePx * u, text) + 14 * u;
    const ntr::Rect b{x, cy - 10 * u, w, 20 * u};
    gl.round_rect(b, 4 * u, c, 1 * u);
    gl.ui_text(b.x + w / 2, cy, kBadgePx * u, text, c, 1);
}

// The row chosen: its band, a brass bar at its left.
void focus_band(GlPresenter& gl, const ntr::Rect& b, float u) {
    gl.round_rect(b, 8 * u, kSelection);
    gl.round_rect(b, 8 * u, dim(kBrass, 0.55f), 1.5f * u);
    gl.round_rect({b.x, b.y + 7 * u, 3 * u, b.h - 14 * u}, 1.5f * u, kBrass);
}

// The player asked the system for less motion (Windows: Settings, Accessibility, Visual effects, Animation effects off).
bool less_motion() {
#ifdef _WIN32
    BOOL on = TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) && !on;
#else
    return false;
#endif
}

constexpr float kOpenMs = 120, kBodyMs = 100;  // the menu opening, a tab's rows coming
// How far something that began at `at` is, 0 to 1, slowing as it arrives.
float eased(uint64_t at, uint64_t now, float ms) {
    const float t = now <= at ? 0.0f : std::min(1.0f, float(now - at) / ms);
    return 1 - (1 - t) * (1 - t);
}

constexpr float kGlideMs = 80;         // the focus band, from row to row
constexpr uint64_t kScrollLitMs = 500;  // the scroll bar stays lit this long after the list moved

// Where the focus band is now, on its way to `to`.
ntr::Rect glide(MenuMotion* m, const ntr::Rect& to, uint64_t now) {
    if (!m) return to;
    const auto at = [&] {
        const float k = eased(m->band_at, now, kGlideMs);
        return ntr::Rect{m->to.x, m->from.y + (m->to.y - m->from.y) * k, m->to.w, m->from.h + (m->to.h - m->from.h) * k};
    };
    if (m->to.w <= 0) m->from = m->to = to;  // (the first time here: at once)
    else if (to.x != m->to.x || to.y != m->to.y || to.w != m->to.w || to.h != m->to.h) m->from = at(), m->to = to, m->band_at = now;
    return at();
}

// A switch at the right of `b`, with its word beside it (never told by its colour alone).
void toggle(GlPresenter& gl, const ntr::Rect& b, bool on, bool usable, uint32_t acc, float u) {
    const ntr::Rect track{b.x + b.w - 44 * u, b.y + (b.h - 24 * u) / 2, 44 * u, 24 * u};
    const float knob = 18 * u, in = 3 * u;
    const float a = usable ? 1.0f : 0.45f;
    gl.round_rect(track, track.h / 2, dim(on ? acc : kSwitchOff, a));
    gl.round_rect({on ? track.x + track.w - in - knob : track.x + in, track.y + in, knob, knob}, knob / 2,
                  dim(on ? 0xFFFFFFFF : kSwitchOffKnob, a));
    gl.ui_text(track.x - 8 * u, b.y + b.h / 2, 13 * u, on ? "ON" : "OFF", !usable ? kDisabled : on ? acc : kMuted, 2);
}

// A trophy's picture in `box` (square): the player's icon if there is one (its locked look, or faded), at a whole
// number of times its own size where that nearly fills the box; else a plain medal of our own, with its number.
void trophy_picture(GlPresenter& gl, const MenuArt& a, const AchievementView& av, const ntr::Rect& box, float u) {
    const int lock_cell = av.unlocked ? -1 : a.trophy_icon(av.number, true);
    const int cell = lock_cell >= 0 ? lock_cell : a.trophy_icon(av.number, false);
    if (cell < 0 || a.trophy_cols <= 0 || a.trophy_rows <= 0) {
        const ntr::Rect disc{std::round(box.x), std::round(box.y), std::round(box.w), std::round(box.w)};  // (a round edge)
        gl.round_rect(disc, disc.w / 2, av.unlocked ? kBrass : kChip);
        gl.round_rect(disc, disc.w / 2, av.unlocked ? kText : kEdge, std::max(1.5f * u, box.w / 40));
        gl.ui_text(box.x + box.w / 2, box.y + box.h / 2, box.w * 0.38f, std::to_string(av.number), av.unlocked ? kInk : kMuted, 1);
        return;
    }
    constexpr float kCell = float(MenuArt::kTrophyCell);
    const float whole = std::floor(box.w / kCell) * kCell;
    const bool sharp = whole >= box.w * 0.8f;
    const float size = sharp ? whole : std::round(box.w);
    const ntr::Rect r{std::round(box.x + (box.w - size) / 2), std::round(box.y + (box.h - size) / 2), size, size};
    // (smoothed: half a pixel in from the cell's edges, so the next cell's never show)
    const float in = sharp ? 0 : 0.5f / kCell, cu = 1.0f / float(a.trophy_cols), cv = 1.0f / float(a.trophy_rows);
    const float cx = float(cell % a.trophy_cols), cy = float(cell / a.trophy_cols);
    gl.ui_image_part(MenuArt::kArtTrophyIcons, r, (cx + in) * cu, (cy + in) * cv, (cx + 1 - in) * cu, (cy + 1 - in) * cv,
                     av.unlocked || lock_cell >= 0 ? 1.0f : 0.35f);
}

// A bar `part` full.
void progress_bar(GlPresenter& gl, const ntr::Rect& b, float part, uint32_t c) {
    gl.round_rect(b, b.h / 2, kChip);
    part = std::clamp(part, 0.0f, 1.0f);
    if (part > 0) gl.round_rect({b.x, b.y, std::max(b.h, b.w * part), b.h}, b.h / 2, c);
}

float progress_of(const AchievementView& av) { return float(av.progress_cur) / float(std::max(1, av.progress_max)); }

// The help pane for a trophy: its picture large (at the side in a low pane), its name, what it asks for, how far it is;
// at the foot whether it is unlocked, and its points.
void trophy_help(GlPresenter& gl, const MenuArt& a, const AchievementView& av, const ntr::Rect& p, uint32_t acc, float u) {
    float x = p.x + 20 * u, w = p.w - 40 * u, y;
    const float foot = p.y + p.h - 44 * u;
    if (p.h < 340 * u) {
        const float size = std::min(64 * u, foot - p.y - 24 * u);
        trophy_picture(gl, a, av, {x, p.y + 14 * u, size, size}, u);
        x += size + 16 * u, w -= size + 16 * u, y = p.y + 28 * u;
    } else {
        trophy_picture(gl, a, av, {p.x + (p.w - 128 * u) / 2, p.y + 22 * u, 128 * u, 128 * u}, u);
        y = p.y + 180 * u;
    }
    for (const std::string& l : ui_wrap(22 * u, w, av.title)) gl.ui_text(x, y, 22 * u, l, kBrass), y += 28 * u;
    y += 2 * u;
    const bool counts = av.progress_max > 0;
    const float bottom = foot - (counts ? 46 : 12) * u;
    for (const std::string& l : ui_wrap(16 * u, w, av.description)) {
        if (y > bottom) break;
        gl.ui_text(x, y, 16 * u, l, kHelpText), y += 23 * u;
    }
    if (counts && y <= bottom + 8 * u) {
        progress_bar(gl, {x, y, w, 6 * u}, progress_of(av), acc);
        gl.ui_text(x, y + 22 * u, 14 * u, std::to_string(av.progress_cur) + " of " + std::to_string(av.progress_max), kMuted);
    }
    gl.fill({p.x + 20 * u, foot, p.w - 40 * u, 1 * u}, kEdge);
    const float fy = foot + 22 * u, right = p.x + p.w - 20 * u;
    gl.ui_text(p.x + 20 * u, fy, 15 * u, av.unlocked ? "Unlocked" : "Locked", av.unlocked ? kBrass : kMuted);
    const std::string points = av.points == 1 ? " point" : " points";
    gl.ui_text(right, fy, 15 * u, points, kMuted, 2);
    gl.ui_text(right - ui_text_width(15 * u, points), fy, 15 * u, std::to_string(av.points), kText, 2);
}

// Why a row can't be used, as the help pane says it: "Not available: needs the GPU renderer."
std::string not_available(const std::string& reason) {
    std::string r = reason;
    if (r.size() > 1 && !std::isupper(static_cast<unsigned char>(r[1]))) r[0] = char(std::tolower(static_cast<unsigned char>(r[0])));
    return "Not available: " + r;
}

}  // namespace

void Menu::draw(GlPresenter& gl, const MenuState& s, float win_w, float win_h, float ui, const MenuArt& a,
                uint64_t now_ms, const std::function<void(int, const ntr::Rect&)>& thumbnail, MenuMotion* motion) const {
    (void)ui;
    const Geometry g = geometry(s, win_w, win_h);
    const float u = g.u;
    const ntr::Rect& p = g.panel;
    const uint32_t acc = accent(s);
    const MenuTab t = current();
    float shown = 1, body = 1;  // (the menu, the tab's rows and help: how far they have come)
    if (motion) {
        if (!motion->opened_at) motion->opened_at = std::max<uint64_t>(now_ms, 1), motion->still = less_motion();
        if (motion->body != pin_key()) motion->body_at = motion->body < 0 ? 0 : now_ms, motion->body = pin_key();
        const int where = pin_key() * 4 + (t == MenuTab::Trophies ? ach_filter : 0);
        if (motion->where != where || motion->win_w != win_w || motion->win_h != win_h) {
            motion->where = where, motion->win_w = win_w, motion->win_h = win_h;
            motion->from = motion->to = {}, motion->band_at = 0;
            motion->scroll = -1, motion->scroll_at = 0;
        }
        if (!motion->still) {
            shown = eased(motion->opened_at, now_ms, kOpenMs);
            if (motion->body_at) body = eased(motion->body_at, now_ms, kBodyMs);
        }
    }
    MenuMotion* const moves = motion && !motion->still ? motion : nullptr;  // (what the focus band glides by)

    // The panel over the game: it fades in, rising a little.
    const float rise = std::round((1 - shown) * 8 * u);
    gl.ui_layer(shown, 0);
    gl.fill({0, 0, win_w, win_h}, kScrim);
    gl.ui_layer(shown, rise);
    gl.round_rect(p, g.narrow ? 0 : 14 * u, kPanel);
    if (!g.narrow) gl.round_rect(p, 14 * u, kEdge, 1 * u);

    // The header: the emblem, the game's name. (The build is on the Info tab.)
    if (const int frames = a.emblem_frames())
        art(gl, a, kArtEmblem0 + int((now_ms / 900) % uint64_t(frames)), g.emblem);
    else
        drawn_emblem(gl, s, g.emblem, u);
    const float title_x = g.emblem.x + g.emblem.w + 16 * u, hy = g.header.y + g.header.h / 2;
    gl.ui_text(title_x, hy - 2 * u, 28 * u, game_title(s), kText);
    {
        const float tw = ui_text_width(28 * u, game_title(s));
        gl.ui_text(title_x + tw + 14 * u, hy + 1 * u, 14 * u, "MENU", acc);
    }
    // (the rail under it: the game's colour, then brass)
    const float rail_y = g.header.y + g.header.h + 2 * u;
    gl.fill({g.header.x, rail_y, g.header.w * 0.28f, 2 * u}, acc);
    gl.fill({g.header.x + g.header.w * 0.28f, rail_y, g.header.w * 0.72f, 1 * u}, kEdge);

    // The tabs.
    glyph(gl, "L", pad_hints, s, g.tab_l.x + (g.tab_l.w - glyph_width("L", pad_hints, s, u)) / 2,
          g.tab_l.y + g.tab_l.h / 2, u);
    glyph(gl, "R", pad_hints, s, g.tab_r.x + (g.tab_r.w - glyph_width("R", pad_hints, s, u)) / 2,
          g.tab_r.y + g.tab_r.h / 2, u);
    for (size_t i = 0; i < g.tabs.size(); i++) {
        const ntr::Rect& b = g.tabs[i];
        const bool on = g.tab_ids[i] == tab;
        const char* name = menu_tab_name(MenuTab(g.tab_ids[i]));
        const float px = ui_text_width(15 * u, name) > b.w - 12 * u ? 13 * u : 15 * u;
        if (on) gl.round_rect({b.x + 2 * u, b.y, b.w - 4 * u, b.h}, 8 * u, kBrass);
        gl.ui_text(b.x + b.w / 2, b.y + b.h / 2, px, name, on ? kInk : kMuted, 1);
    }

    // The two panes.
    gl.round_rect(g.rows, 10 * u, kRowsBg);
    gl.round_rect(g.help, 10 * u, kHelpBg);
    gl.ui_layer(shown * body, rise);

    std::string help_title, help_body, help_reason, help_badge;
    Applies help_applies = Applies::Nothing;
    Kept help_kept = Kept::Nothing;
    const AchievementView* trophy_shown = nullptr;  // (Trophies: the help pane is this trophy's)

    if (t == MenuTab::States) {
        // ---- States
        for (int i = 0; i < kStateSlots; i++) {
            const ntr::Rect& c = g.cards[size_t(i)];
            const ntr::Rect& th = g.thumbs[size_t(i)];
            const bool chosen = i + 1 == s.slot;
            const std::string& when = s.slot_time[size_t(i)];
            gl.round_rect(c, 8 * u, chosen ? kSelection : kChip);
            if (chosen) gl.round_rect(c, 8 * u, kBrass, 2 * u);
            if (!when.empty()) gl.fill(th, kTabBg), thumbnail(i, th);
            else gl.round_rect(th, std::min(6 * u, th.h / 4), chosen ? kMuted : kEdge, 1.5f * u);
            if (when.empty() && th.h >= 28 * u && th.w >= ui_text_width(14 * u, "Empty") + 12 * u) {
                gl.ui_text(th.x + th.w / 2, th.y + th.h / 2, 14 * u, "Empty", chosen ? kMuted : kDisabled, 1);
            }
            const float ly = th.y + th.h + 12 * u;
            gl.ui_text(c.x + 10 * u, ly, 15 * u, "Slot " + std::to_string(i + 1), chosen ? kText : kMuted);
            if (i + 1 == s.latest_slot && !when.empty()) {  // (beside its name, on the picture's corner, or a dot)
                const float bw = ui_text_width(kBadgePx * u, "LATEST") + 14 * u, bx = c.x + c.w - 8 * u - bw;
                const float name_end = c.x + 16 * u + ui_text_width(15 * u, "Slot " + std::to_string(i + 1));
                if (bx > name_end) {
                    badge(gl, "LATEST", bx, ly, u);
                } else if (th.h < 48 * u) {
                    gl.round_rect({name_end, ly - 4 * u, 8 * u, 8 * u}, 4 * u, kBrass);
                } else {
                    gl.round_rect({th.x + th.w - bw - 3 * u, th.y + 3 * u, bw, 20 * u}, 4 * u, kChip);
                    badge(gl, "LATEST", th.x + th.w - bw - 3 * u, th.y + 13 * u, u);
                }
            }
            if (!when.empty()) gl.ui_text(c.x + 10 * u, ly + 18 * u, 13 * u, ui_fit(13 * u, c.w - 20 * u, when), kMuted);
        }
        // The chosen slot, large, with its actions.
        const int i = std::clamp(s.slot, 1, kStateSlots) - 1;
        const std::string& when = s.slot_time[size_t(i)];
        if (!when.empty()) gl.fill(g.preview, kTabBg), thumbnail(i, g.preview);
        else gl.round_rect(g.preview, 8 * u, kEdge, 1.5f * u);
        if (when.empty()) {
            gl.ui_text(g.preview.x + g.preview.w / 2, g.preview.y + g.preview.h / 2, 15 * u,
                       ui_fit(15 * u, g.preview.w - 12 * u, "Nothing saved here yet"), kDisabled, 1);
        }
        float y = g.preview.y + g.preview.h + 26 * u;
        gl.ui_text(g.help.x + 20 * u, y, 19 * u, "Slot " + std::to_string(i + 1), kText);
        y += 26 * u;
        gl.ui_text(g.help.x + 20 * u, y, 15 * u, when.empty() ? "Empty" : "Saved " + when, kHelpText);
        const char* labels[3] = {"Options", "Save", "Load"};
        const char* keys[3] = {"A", "X", "Y"};
        for (int k = 0; k < 3; k++) {
            const ntr::Rect& b = g.state_buttons[k];
            const bool can = k != 2 || !when.empty();
            gl.round_rect(b, 8 * u, kChip);
            gl.round_rect(b, 8 * u, can ? kEdge : dim(kEdge, 0.5f), 1 * u);
            const float gw = glyph(gl, keys[k], pad_hints, s, b.x + 6 * u, b.y + b.h / 2, u);
            if (ui_text_width(14 * u, labels[k]) > b.w - gw - 16 * u) continue;  // (no room: the footer says what it does)
            gl.ui_text(b.x + gw + 12 * u, b.y + b.h / 2, 14 * u, labels[k], can ? kText : kDisabled);
        }
        const float ny = g.state_buttons[2].y + 34 * u + 28 * u;
        const auto lines = ui_wrap(14 * u, g.help.w - 40 * u,
                                   "Twelve states of your own, apart from the game's saves. While you play, F5 saves to "
                                   "the chosen slot and F8 loads it.");
        for (size_t l = 0; l < lines.size() && ny + float(l) * 20 * u < g.help.y + g.help.h - 12 * u; l++)
            gl.ui_text(g.help.x + 20 * u, ny + float(l) * 20 * u, 14 * u, lines[l], kMuted);
    } else if (t == MenuTab::Trophies) {
        // ---- Trophies
        const AchievementsSnapshot& snap = s.achievements;
        if (snap.total_count == 0) {
            gl.ui_text(g.rows.x + g.rows.w / 2, g.rows.y + g.rows.h / 2 - 16 * u, 24 * u, "Coming soon", kBrass, 1);
            gl.ui_text(g.rows.x + g.rows.w / 2, g.rows.y + g.rows.h / 2 + 16 * u, 15 * u,
                       "Trophies for this game are on the way.", kMuted, 1);
            help_title = "Trophies";
            help_body = "This game has no trophies yet.";
        } else {
            // (the totals: three sizes on one line)
            const auto words = summary_words(snap);
            float sx = g.ach_summary.x;
            const float sy = g.ach_summary.y + g.ach_summary.h / 2;
            sx += gl.ui_text(sx, sy, 40 * u, words[0], kText) + 8 * u;
            sx += gl.ui_text(sx, sy + 6 * u, 20 * u, words[1], kMuted) + 14 * u;
            gl.ui_text(sx, sy + 7 * u, 16 * u, words[2], kBrass);
            progress_bar(gl, g.ach_bar, float(snap.unlocked_count) / float(snap.total_count), kBrass);
            // (the filters, and the button that goes through them)
            const ntr::Rect& fb = g.ach_filter_bar;
            gl.round_rect(fb, 10 * u, kChip);
            glyph(gl, "X", pad_hints, s, fb.x + 4 * u, fb.y + fb.h / 2, u);
            const auto names = filter_names(snap);
            for (int f = 0; f < 3; f++) {
                const ntr::Rect& b = g.ach_filters[f];
                if (ach_filter == f) {  // (a brass edge showing under it)
                    gl.round_rect(b, 7 * u, kBrass);
                    gl.round_rect({b.x, b.y, b.w, b.h - 2 * u}, 7 * u, kSelection);
                }
                gl.ui_text(b.x + b.w / 2, b.y + b.h / 2 - 1 * u, 14 * u, names[size_t(f)], ach_filter == f ? kText : kMuted, 1);
            }
            const auto items = filtered(snap, ach_filter);
            const int n = int(items.size());
            for (size_t k = 0; k < g.ach_items.size(); k++)  // (the row chosen: under all of them, as it moves)
                if (g.ach_index[k] == ach_focus) focus_band(gl, glide(moves, g.ach_items[k], now_ms), u);
            for (size_t k = 0; k < g.ach_items.size(); k++) {
                const ntr::Rect& b = g.ach_items[k];
                const AchievementView& av = *items[size_t(g.ach_index[k])];
                trophy_picture(gl, a, av, {b.x + 12 * u, b.y + (b.h - 48 * u) / 2, 48 * u, 48 * u}, u);
                const std::string pts = std::to_string(av.points) + (av.points == 1 ? " pt" : " pts");
                const float pw = ui_text_width(14 * u, pts) + 18 * u;
                const ntr::Rect pill{b.x + b.w - 12 * u - pw, b.y + (b.h - 26 * u) / 2, pw, 26 * u};
                gl.round_rect(pill, pill.h / 2, av.unlocked ? kBrass : kChip);
                gl.ui_text(pill.x + pw / 2, pill.y + pill.h / 2, 14 * u, pts, av.unlocked ? kInk : kMuted, 1);
                const bool counts = av.progress_max > 0;
                const float tx = b.x + 74 * u, tw = pill.x - 14 * u - tx, up = counts ? 5 * u : 0;
                gl.ui_text(tx, b.y + 21 * u - up, 18 * u, ui_fit(18 * u, tw, av.title), av.unlocked ? kText : kHelpText);
                gl.ui_text(tx, b.y + 43 * u - up, 14 * u, ui_fit(14 * u, tw, av.description), kMuted);
                if (counts) progress_bar(gl, {tx, b.y + b.h - 10 * u, tw * 0.7f, 4 * u}, progress_of(av), acc);
            }
            if (popup == kPopupTrophies) {  // (Icons & reset open: what the entry chosen does)
                const std::vector<PopupEntry> e = trophy_entries(s);
                const PopupEntry& x = e[size_t(std::clamp(popup_pick, 0, int(e.size()) - 1))];
                help_title = x.label, help_body = x.help, help_reason = x.reason;
            } else if (ach_focus >= 0 && ach_focus < n) {
                trophy_shown = items[size_t(ach_focus)];
            }
            if (n == 0) {
                gl.ui_text(g.rows.x + g.rows.w / 2, g.ach_list.y + g.ach_list.h / 2, 15 * u,
                           ach_filter == 2 ? "No trophies unlocked yet." : "Every trophy is unlocked.", kMuted, 1);
            }
        }
    } else {
        // ---- the setting tabs' rows
        gl.clip(&g.rows);
        if (g.focus >= 0 && g.boxes[size_t(g.focus)].visible) {  // (the row chosen: under all of them, as it moves)
            const ntr::Rect band = glide(moves, g.boxes[size_t(g.focus)].band, now_ms);
            focus_band(gl, band, u);
            const ntr::Rect mark{band.x + 5 * u, band.y + (kRowH / 2 - 12) * u, 34 * u, 24 * u};
            if (a.has(kArtCursor)) art(gl, a, kArtCursor, mark);
            else drawn_cursor(gl, mark, u);
        }
        for (size_t i = 0; i < g.boxes.size(); i++) {
            const Geometry::Box& b = g.boxes[i];
            const MenuRow& r = g.rows_data[i];
            if (b.section_y >= 0) {
                float sx = b.band.x + 12 * u;
                for (int k = 0; k < 2; k++)
                    if (!a.section[size_t(k)].empty() && a.section[size_t(k)] == r.section && a.has(kArtSection0 + k)) {
                        art(gl, a, kArtSection0 + k, {sx, b.section_y - 12 * u, 24 * u, 24 * u});
                        sx += 30 * u;
                    }
                gl.ui_text(sx, b.section_y, kHeadPx * u, r.section, acc);
                // (the rule after it: a brass tick, then the edge's colour)
                const float rx = sx + ui_text_width(kHeadPx * u, r.section) + 12 * u, rw = b.band.x + b.band.w - 12 * u - rx;
                gl.fill({rx, b.section_y, rw, 1 * u}, kEdge);
                gl.fill({rx, b.section_y, std::min(40 * u, rw), 1 * u}, kBrass);
            }
            if (!b.visible) continue;
            const bool on = int(i) == g.focus && popup < 0;
            const bool usable = r.usable();
            const float cy = b.band.y + kRowH / 2 * u;
            const uint32_t label_c = !usable ? (on ? kMuted : kDisabled) : r.kind == RowKind::Info ? kMuted : kText;
            const float lx = b.band.x + kLabelInset * u;
            gl.ui_text(lx, cy, kLabelPx * u, r.label, r.danger && usable ? (on ? kDanger : kText) : label_c);
            if (!r.badge.empty()) badge(gl, r.badge, lx + ui_text_width(kLabelPx * u, r.label) + 10 * u, cy, u);
            switch (r.kind) {
                case RowKind::Toggle: toggle(gl, b.value, r.chosen == 1, usable, acc, u); break;
                case RowKind::Choice:
                case RowKind::Stepper: {
                    const std::string v = r.kind == RowKind::Stepper ? r.value
                                        : r.chosen >= 0 && r.chosen < int(r.choices.size()) ? r.choices[size_t(r.chosen)]
                                                                                          : "-";
                    gl.round_rect(b.value, 6 * u, kChip);
                    gl.ui_text(b.value.x + b.value.w / 2, b.value.y + b.value.h / 2, 15 * u,
                               ui_fit(15 * u, b.value.w - 16 * u, v), usable ? kText : kDisabled, 1);
                    if (on && usable) {
                        const bool can_l = r.kind == RowKind::Stepper ? r.enabled.size() > 0 && r.enabled[0] : r.chosen > 0;
                        const bool can_r = r.kind == RowKind::Stepper ? r.enabled.size() > 2 && r.enabled[2]
                                                                      : r.chosen < int(r.choices.size()) - 1;
                        arrow(gl, b.left.x + b.left.w / 2, b.left.y + b.left.h / 2, 5 * u, 2, can_l ? kBrass : dim(kMuted, 0.4f));
                        arrow(gl, b.right.x + b.right.w / 2, b.right.y + b.right.h / 2, 5 * u, 3, can_r ? kBrass : dim(kMuted, 0.4f));
                    }
                    if (r.kind == RowKind::Stepper && b.verb.w > 0) {
                        const bool can = r.enabled.size() > 3 && r.enabled[3];
                        gl.round_rect(b.verb, 6 * u, on && can ? kBrass : kChip);
                        if (!(on && can)) gl.round_rect(b.verb, 6 * u, kEdge, 1 * u);
                        gl.ui_text(b.verb.x + b.verb.w / 2, b.verb.y + b.verb.h / 2, 14 * u,
                                   int(r.choices.size()) > 4 ? r.verb + "..." : r.verb, on && can ? kInk : can ? kText : kDisabled, 1);
                    }
                    break;
                }
                case RowKind::Buttons:
                    for (size_t c = 0; c < b.chips.size(); c++) {
                        const bool en = r.enabled[c], lit = int(c) == r.chosen, picked = on && int(c) == chip;
                        gl.round_rect(b.chips[c], 6 * u, lit ? kTabBg : kChip);
                        gl.round_rect(b.chips[c], 6 * u, picked ? kBrass : kEdge, picked ? 2 * u : 1 * u);
                        gl.ui_text(b.chips[c].x + b.chips[c].w / 2, b.chips[c].y + b.chips[c].h / 2, 14 * u, r.choices[c],
                                   en ? (lit ? acc : kText) : kDisabled, 1);
                    }
                    break;
                case RowKind::Info:
                    if (b.lines.empty()) {
                        gl.ui_text(b.band.x + b.band.w - 12 * u, cy, 15 * u, r.value, kText, 2);
                    } else {
                        for (size_t l = 0; l < b.lines.size(); l++)
                            gl.ui_text(lx, b.band.y + (kRowH + 4) * u + float(l) * 22 * u, 15 * u, b.lines[l], kHelpText);
                    }
                    break;
                default: {  // Action, Page, Capture
                    const bool waiting = r.kind == RowKind::Capture && capture == capture_of(r.id);
                    const std::string v = r.kind == RowKind::Capture ? (waiting ? "Press..." : r.value) : r.verb;
                    const uint32_t fill = waiting ? kBrass : on && usable && r.kind != RowKind::Capture ? (r.danger ? kDanger : kBrass) : kChip;
                    gl.round_rect(b.value, 6 * u, fill);
                    if (fill == kChip) gl.round_rect(b.value, 6 * u, on ? kBrass : kEdge, 1 * u);
                    gl.ui_text(b.value.x + b.value.w / 2 - (r.kind == RowKind::Page ? 6 * u : 0), b.value.y + b.value.h / 2, 15 * u,
                               ui_fit(15 * u, b.value.w - 20 * u, v), fill == kChip ? (usable ? kText : kDisabled) : kInk, 1);
                    if (r.kind == RowKind::Page)
                        arrow(gl, b.value.x + b.value.w - 12 * u, b.value.y + b.value.h / 2, 4 * u, 3, fill == kChip ? kMuted : kInk);
                    break;
                }
            }
            if (int(i) == g.focus) {
                help_title = r.label;
                help_body = r.help;
                help_reason = r.reason;
                help_badge = r.badge;
                help_applies = r.applies;
                help_kept = r.kept;
            }
        }
        // More above or below: the rows fade out at that edge, an arrow in the middle of it.
        const float fade = 22 * u;
        const int steps = std::max(8, int(fade));
        for (int k = 0; k < steps; k++) {
            const float a = 1.0f - float(k) / float(steps), y0 = std::floor(float(k) * fade / float(steps));
            const float y1 = std::floor(float(k + 1) * fade / float(steps));
            if (y1 <= y0) continue;
            if (g.more_above) gl.fill({g.rows.x + 4 * u, std::floor(g.rows.y + 4 * u) + y0, g.rows.w - 8 * u, y1 - y0}, dim(kRowsBg, a));
            if (g.more_below)
                gl.fill({g.rows.x + 4 * u, std::floor(g.rows.y + g.rows.h - 4 * u) - y1, g.rows.w - 8 * u, y1 - y0}, dim(kRowsBg, a));
        }
        gl.clip(nullptr);
        if (g.more_above) arrow(gl, g.rows.x + g.rows.w / 2, g.rows.y + 11 * u, 5 * u, 0, kMuted);
        if (g.more_below) arrow(gl, g.rows.x + g.rows.w / 2, g.rows.y + g.rows.h - 11 * u, 5 * u, 1, kMuted);
    }
    if (t == MenuTab::Trophies && !g.ach_items.empty()) {
        if (g.more_above) arrow(gl, g.rows.x + g.rows.w - 16 * u, g.ach_items.front().y - 8 * u, 5 * u, 0, kMuted);
        if (g.more_below) arrow(gl, g.rows.x + g.rows.w - 16 * u, g.rows.y + g.rows.h - 6 * u, 5 * u, 1, kMuted);
    }

    if (t != MenuTab::States && (g.more_above || g.more_below)) {  // the scroll bar, at the pane's right edge
        const ntr::Rect in = t == MenuTab::Trophies ? g.ach_list : ntr::Rect{g.rows.x, g.rows.y + 10 * u, g.rows.w, g.rows.h - 20 * u};
        const ntr::Rect track{g.rows.x + g.rows.w - 6 * u, in.y, 4 * u, in.h};
        const float h = std::max(24 * u, track.h * std::min(1.0f, g.scroll_view / g.scroll_total));
        const float y = track.y + (track.h - h) * std::clamp(g.scroll_at / (g.scroll_total - g.scroll_view), 0.0f, 1.0f);
        if (motion && motion->scroll != g.scroll_at) {
            if (motion->scroll >= 0) motion->scroll_at = now_ms;
            motion->scroll = g.scroll_at;
        }
        const bool lit = motion && motion->scroll_at && now_ms - motion->scroll_at < kScrollLitMs;
        gl.round_rect(track, 2 * u, kHelpBg);
        gl.round_rect({track.x, y, track.w, h}, 2 * u, lit ? kMuted : kEdge);
    }

    // ---- the help pane: what the chosen row does
    if (trophy_shown) {
        trophy_help(gl, a, *trophy_shown, g.help, acc, u);
    } else if (t != MenuTab::States) {
        const float hx = g.help.x + 20 * u, hw = g.help.w - 40 * u;
        float y = g.help.y + 30 * u;
        if (capture >= 0) {
            help_title = "Waiting for a " + std::string(page == MenuPage::KeyboardKeys ? "key" : "button");
            help_body = std::string("Press the ") + (page == MenuPage::KeyboardKeys ? "key" : "gamepad button or key") +
                        " for " + (capture == kDsButtons ? "Blow" : capture == kDsButtons + 1 ? "the lid" : std::string("the DS's ") + kDsButtonNames[capture]) +
                        ". One already in use swaps places with it. Esc cancels.";
            help_reason.clear();
            help_applies = Applies::Nothing;
        }
        if (!help_title.empty()) {
            for (const std::string& l : ui_wrap(19 * u, hw, help_title)) gl.ui_text(hx, y, 19 * u, l, kText), y += 26 * u;
            y += 6 * u;
            if (!help_badge.empty()) {
                badge(gl, help_badge, hx, y, u);
                y += 28 * u;
            }
            if (!help_reason.empty()) {
                const std::vector<std::string> why = ui_wrap(14 * u, hw - 20 * u, not_available(help_reason));
                gl.round_rect({hx, y - 12 * u, hw, 24 * u + float(why.size() - 1) * 20 * u}, 6 * u, dim(kBrass, 0.14f));
                for (const std::string& l : why)
                    gl.ui_text(hx + 10 * u, y, 14 * u, l, kBrass), y += 20 * u;
                y += 14 * u;
            }
            const float bottom = g.help.y + g.help.h - (help_applies != Applies::Nothing ? 84 : 46) * u;
            for (const std::string& l : ui_wrap(15 * u, hw, help_body)) {
                if (y > bottom) break;
                gl.ui_text(hx, y, 15 * u, l, kHelpText);
                y += 22 * u;
            }
        }
        float fy = g.help.y + g.help.h - 22 * u;
        if (help_applies != Applies::Nothing && capture < 0) {
            const float ky = fy - 54 * u;
            gl.fill({hx, ky - 14 * u, hw, 1 * u}, kEdge);
            gl.ui_text(hx, ky + 4 * u, 14 * u, "APPLIES", kMuted);
            gl.ui_text(hx + 80 * u, ky + 4 * u, 14 * u, applies_text(help_applies), kHelpText);
            if (help_kept != Kept::Nothing) {
                gl.ui_text(hx, ky + 24 * u, 14 * u, "KEPT", kMuted);
                gl.ui_text(hx + 80 * u, ky + 24 * u, 14 * u, kept_text(help_kept), kHelpText);
            }
        }
        gl.ui_text(hx, fy, 14 * u, ui_fit(14 * u, hw, menu_tab_intro(t)), kMuted);
    }

    gl.ui_layer(shown, rise);

    // ---- the footer
    gl.fill({p.x + 14 * u, g.footer.y, p.w - 28 * u, 1 * u}, kEdge);
    for (size_t i = 0; i < g.hints.size(); i++) {
        const Hint& h = g.hints[i];
        float x = g.hint_rects[i].x;
        const float cy = g.hint_rects[i].y + g.hint_rects[i].h / 2;
        for (const std::string& k : h.keys) x += glyph(gl, k, pad_hints, s, x, cy, u) + 4 * u;
        gl.ui_text(x + 4 * u, cy, kHintPx * u, h.label, h.keys.empty() ? kBrass : kMuted);
    }

    // ---- a list open
    if (popup >= 0) {
        const std::vector<PopupEntry> e = popup_entries(*this, s, g.rows_data);
        gl.round_rect({g.popup.x + 3 * u, g.popup.y + 5 * u, g.popup.w, g.popup.h}, 10 * u, 0x66000000);
        gl.round_rect(g.popup, 10 * u, kHelpBg);
        gl.round_rect(g.popup, 10 * u, kEdge, 1 * u);
        for (size_t i = 0; i < e.size() && i < g.popup_items.size(); i++) {
            const ntr::Rect& b = g.popup_items[i];
            if (int(i) == popup_pick) focus_band(gl, b, u);
            if (e[i].chosen) gl.round_rect({b.x + 12 * u, b.y + b.h / 2 - 4 * u, 8 * u, 8 * u}, 4 * u, acc);
            gl.ui_text(b.x + 30 * u, b.y + b.h / 2, 15 * u, e[i].label, !e[i].enabled ? kDisabled : e[i].danger ? kDanger : kText);
            if (!e[i].note.empty()) gl.ui_text(b.x + b.w - 14 * u, b.y + b.h / 2, 14 * u, e[i].note, kMuted, 2);
        }
    }

    // ---- a question open
    if (modal >= 0) {
        gl.round_rect(p, g.narrow ? 0 : 14 * u, kModalScrim);
        gl.round_rect(g.modal, 12 * u, kHelpBg);
        gl.round_rect(g.modal, 12 * u, kEdge, 1 * u);
        float y = g.modal.y + 24 * u + 13 * u;
        for (const std::string& l : g.modal_lines) gl.ui_text(g.modal.x + 24 * u, y, 17 * u, l, kText), y += 26 * u;
        std::string verb = "OK";
        if (modal == kAskOverwrite) verb = "Save";
        else if (modal == kAskResetTrophies) verb = "Reset";
        else if (modal == kAskDevChoice) verb = modal_arg % 16 == 5 ? "Delete" : "Load";
        else if (const MenuRow* r = find_row(g.rows_data, modal)) verb = r->confirm_verb.empty() ? "OK" : r->confirm_verb;
        const std::string labels[2] = {"Cancel", verb};
        for (int k = 0; k < 2; k++) {
            const ntr::Rect& b = g.modal_buttons[k];
            const bool on = modal_pick == k;
            const uint32_t c = k == 1 ? kDanger : kText;
            if (on) gl.round_rect(b, 8 * u, k == 1 ? kDanger : kSelection);
            gl.round_rect(b, 8 * u, on ? (k == 1 ? kDanger : kBrass) : kEdge, 1.5f * u);
            gl.ui_text(b.x + b.w / 2, b.y + b.h / 2, 15 * u, labels[k], on ? (k == 1 ? kInk : kText) : c, 1);
        }
    }
    gl.ui_layer(1, 0);
}

}  // namespace ntr
