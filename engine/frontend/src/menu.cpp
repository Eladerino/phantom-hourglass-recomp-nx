// The PC's menu (menu.hpp): its layout and input. Its drawing is in menu_draw.cpp, the rows in menu_model.cpp.
#include "menu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "menu_detail.hpp"
#include "ui_text.hpp"

namespace ntr {

using namespace menu_detail;

// ---- held directions --------------------------------------------------------------------------------------------------

SDL_Scancode MenuRepeat::step(int want, uint64_t now_ms) {
    static const SDL_Scancode keys[5] = {SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT,
                                         SDL_SCANCODE_RIGHT};
    if (want < 0 || want > 4) want = 0;
    if (want != dir) {
        dir = want;
        next = now_ms + 380;  // (a pause, then it repeats)
        return keys[want];
    }
    if (want && now_ms >= next) {
        next = now_ms + 90;
        return keys[want];
    }
    return SDL_SCANCODE_UNKNOWN;
}



Menu::Geometry Menu::geometry(const MenuState& s, float win_w, float win_h) const {
    Geometry g;
    const float u = g.u = unit_for(win_w, win_h);
    g.narrow = win_w / u < 860.0f || win_h > win_w;
    if (g.narrow) {
        g.panel = {0, 0, win_w, win_h};
    } else {
        const float w = std::min(win_w * 0.86f, 1480.0f * u), h = std::min(win_h * 0.86f, 900.0f * u);
        g.panel = {std::round((win_w - w) / 2), std::round((win_h - h) / 2), std::round(w), std::round(h)};
    }
    const ntr::Rect& p = g.panel;
    const float pad = (g.narrow ? 14.0f : 26.0f) * u;
    g.header = {p.x + pad, p.y + 12 * u, p.w - 2 * pad, 54 * u};
    g.emblem = {g.header.x, g.header.y + 3 * u, 48 * u, 48 * u};
    g.tabs_bar = {p.x + pad, g.header.y + g.header.h + 8 * u, p.w - 2 * pad, 36 * u};
    g.footer = {p.x, p.y + p.h - kFooterH * u, p.w, kFooterH * u};
    const float body_top = g.tabs_bar.y + g.tabs_bar.h + 12 * u, body_bottom = g.footer.y - 10 * u;
    if (g.narrow) {
        const float help_h = std::max(110 * u, (body_bottom - body_top) * 0.3f);
        g.rows = {p.x + pad, body_top, p.w - 2 * pad, body_bottom - body_top - help_h - 10 * u};
        g.help = {p.x + pad, g.rows.y + g.rows.h + 10 * u, p.w - 2 * pad, help_h};
    } else {
        const float inner = p.w - 2 * pad, gap = 16 * u;
        // (little room - a small window, a handheld's larger text: more of it for the rows, the help is mostly a sentence)
        const float split = win_w / u < 1120.0f ? 0.64f : 0.6f;
        g.rows = {p.x + pad, body_top, std::round((inner - gap) * split), body_bottom - body_top};
        g.help = {g.rows.x + g.rows.w + gap, body_top, inner - g.rows.w - gap, body_bottom - body_top};
    }

    // The tabs: L, the tabs spread between, R.
    g.tab_ids = shown_tabs(s);
    {
        // (wide enough for the buttons L and R are on: "LB", or "D-Left" when the player put them there)
        float gw = 44 * u;
        for (const char* k : {"L", "R"}) gw = std::max(gw, ui_text_width(kGlyphPx * u, key_word(k, pad_hints, s)) + 14 * u);
        g.tab_l = {g.tabs_bar.x, g.tabs_bar.y + 4 * u, gw, g.tabs_bar.h - 8 * u};
        g.tab_r = {g.tabs_bar.x + g.tabs_bar.w - gw, g.tab_l.y, gw, g.tab_l.h};
        const float x0 = g.tab_l.x + gw + 8 * u, x1 = g.tab_r.x - 8 * u;
        const float tw = (x1 - x0) / float(std::max<size_t>(g.tab_ids.size(), 1));
        for (size_t i = 0; i < g.tab_ids.size(); i++) g.tabs.push_back({x0 + float(i) * tw, g.tabs_bar.y, tw, g.tabs_bar.h});
    }

    const MenuTab t = current();
    // ---- the setting tabs' rows
    if (t != MenuTab::States && t != MenuTab::Trophies) {
        g.rows_data = rows(s);
        // (the row chosen as shown: a read-out never is, so then the first that can be)
        g.focus = focus >= 0 && focus < int(g.rows_data.size()) && g.rows_data[size_t(focus)].focusable() ? focus : -1;
        for (size_t i = 0; g.focus < 0 && i < g.rows_data.size(); i++)
            if (g.rows_data[i].focusable()) g.focus = int(i);
        const float inset = 8 * u, row_h = kRowH * u, head_h = kHeadH * u;
        const float chip_y = (kRowH - 28) / 2 * u;  // (a value, 28 high, in the row's middle)
        const ntr::Rect area{g.rows.x + inset, g.rows.y + inset, g.rows.w - 2 * inset, g.rows.h - 2 * inset};
        float y = 0;
        float focus_mid = 0;
        // (centred on the row chosen, or where the mouse left the list while it points)
        const int center = scroll_pin >= 0 && pin_where == pin_key() && scroll_pin < int(g.rows_data.size()) ? scroll_pin : g.focus;
        g.boxes.resize(g.rows_data.size());
        for (size_t i = 0; i < g.rows_data.size(); i++) {
            const MenuRow& r = g.rows_data[i];
            Geometry::Box& b = g.boxes[i];
            if (!r.section.empty()) {
                if (i > 0) y += 6 * u;
                b.section_y = y + head_h / 2;
                y += head_h;
            }
            const float label_w = ui_text_width(kLabelPx * u, r.label) + (r.badge.empty() ? 0 : ui_text_width(kBadgePx * u, r.badge) + 24 * u);
            float h = row_h;
            const float right = area.x + area.w - 12 * u;
            const float room = area.w - kLabelInset * u - label_w - 36 * u;  // (beside the label)
            if (r.kind == RowKind::Info) {
                const float vw = ui_text_width(15 * u, r.value);
                if (vw > room) {
                    b.lines = ui_wrap(15 * u, area.w - kLabelInset * u - 16 * u, r.value);
                    h = row_h + float(b.lines.size()) * 22 * u;
                }
                b.value = {right - std::min(vw, room), 0, std::min(vw, room), row_h};
            } else if (r.kind == RowKind::Buttons) {
                float total = 0;
                std::vector<float> widths;
                for (const std::string& c : r.choices) widths.push_back(ui_text_width(15 * u, c) + 22 * u), total += widths.back();
                total += 8 * u * float(std::max<size_t>(r.choices.size(), 1) - 1);
                const bool below = total > room;
                if (below) h = row_h + 36 * u;
                float x = below ? area.x + kLabelInset * u : right - total;
                const float cy = below ? row_h - 2 * u : chip_y;
                for (float w : widths) b.chips.push_back({x, cy, w, 28 * u}), x += w + 8 * u;
            } else if (r.kind == RowKind::Toggle) {
                b.value = {right - 84 * u, (kRowH - 24) / 2 * u, 84 * u, 24 * u};  // ("OFF", then the switch, 44 wide)
            } else if (r.kind == RowKind::Choice) {
                const std::string v = r.chosen >= 0 && r.chosen < int(r.choices.size()) ? r.choices[size_t(r.chosen)] : "-";
                const float w = std::clamp(ui_text_width(15 * u, v) + 28 * u, 120 * u, std::max(120 * u, room - 40 * u));
                b.value = {right - 20 * u - w, chip_y, w, 28 * u};
                b.left = {b.value.x - 22 * u, chip_y, 20 * u, 28 * u};
                b.right = {b.value.x + w + 2 * u, chip_y, 20 * u, 28 * u};
            } else if (r.kind == RowKind::Stepper) {
                const float vw = r.verb.empty() ? 0 : ui_text_width(15 * u, r.verb) + 28 * u;
                if (vw > 0) b.verb = {right - vw, chip_y, vw, 28 * u};
                const float avail = std::max(100 * u, room - vw - 50 * u);
                const float w = std::clamp(ui_text_width(15 * u, r.value) + 28 * u, 120 * u, avail);
                const float rx = vw > 0 ? b.verb.x - 8 * u : right;
                b.value = {rx - 20 * u - w, chip_y, w, 28 * u};
                b.left = {b.value.x - 22 * u, chip_y, 20 * u, 28 * u};
                b.right = {b.value.x + w + 2 * u, chip_y, 20 * u, 28 * u};
            } else {  // Action, Page, Capture
                const std::string v = r.kind == RowKind::Capture ? r.value : r.verb;
                const float w = std::min(std::max(ui_text_width(15 * u, v) + 30 * u, 96 * u), std::max(96 * u, room));
                b.value = {right - w, chip_y, w, 28 * u};
            }
            b.band = {area.x, y, area.w, h};
            if (int(i) == center) focus_mid = y + h / 2;
            y += h + 2 * u;
        }
        // Scrolled so the row chosen stays near the middle (as far as the list allows).
        const float offset = std::clamp(focus_mid - area.h / 2, 0.0f, std::max(0.0f, y - area.h));
        g.more_above = offset > 0.5f, g.more_below = y - offset > area.h + 0.5f;
        g.scroll_total = y, g.scroll_view = area.h, g.scroll_at = offset;
        for (size_t i = 0; i < g.boxes.size(); i++) {
            Geometry::Box& b = g.boxes[i];
            const float top = area.y + b.band.y - offset;
            auto shift = [&](ntr::Rect& r) {
                if (r.w > 0) r.y += top;
            };
            if (b.section_y >= 0) b.section_y += area.y - offset;
            b.band.y = top;
            shift(b.value), shift(b.left), shift(b.right), shift(b.verb);
            for (ntr::Rect& c : b.chips) c.y += top;
            b.visible = b.band.y + b.band.h > area.y && b.band.y < area.y + area.h;
        }
    }

    // ---- States: a grid of the twelve slots; the chosen one large in the help pane, with its actions
    if (t == MenuTab::States) {
        const int cols = g.narrow && g.rows.w < 520 * u ? 3 : 4, lines = (kStateSlots + cols - 1) / cols;
        const float gap = 10 * u, inset = 12 * u;
        const float cw_w = (g.rows.w - 2 * inset - gap * float(cols - 1)) / float(cols);
        const float cap = 42 * u;  // (its name and time, under the picture)
        const float cw_h = (g.rows.h - 2 * inset - gap * float(lines - 1)) / float(lines);
        const float th = std::min(cw_w * 0.75f, cw_h - cap);
        const float tw = th / 0.75f;
        for (int i = 0; i < kStateSlots; i++) {
            const float cx = g.rows.x + inset + float(i % cols) * (cw_w + gap), cy = g.rows.y + inset + float(i / cols) * (th + cap + gap);
            g.cards[size_t(i)] = {cx, cy, cw_w, th + cap};
            g.thumbs[size_t(i)] = {cx + (cw_w - tw) / 2, cy + 4 * u, tw, th - 4 * u};
        }
        const float pw = g.help.w - 40 * u;
        const bool stacked = (pw - 16 * u) / 3 < 100 * u && g.help.h >= 360 * u;  // (a narrow pane: one under the other)
        const float ph = std::max(0.0f, std::min({pw * 0.75f, g.help.h * 0.45f, g.help.h - (stacked ? 232 : 152) * u}));
        g.preview = {g.help.x + (g.help.w - ph / 0.75f) / 2, g.help.y + 20 * u, ph / 0.75f, ph};
        const float by = g.preview.y + ph + 86 * u, bw = stacked ? pw : (pw - 16 * u) / 3;
        for (int i = 0; i < 3; i++)
            g.state_buttons[i] = {g.help.x + 20 * u + (stacked ? 0 : float(i) * (bw + 8 * u)), by + (stacked ? float(i) * 40 * u : 0),
                                  bw, 34 * u};
    }

    // ---- Trophies: the totals and the filters (side by side, or one under the other), the list
    if (t == MenuTab::Trophies && s.achievements.total_count > 0) {
        const float inset = 14 * u, x0 = g.rows.x + inset, w = g.rows.w - 2 * inset;
        const auto words = summary_words(s.achievements);
        const float sum_w = ui_text_width(40 * u, words[0]) + ui_text_width(20 * u, words[1]) + ui_text_width(16 * u, words[2]) + 22 * u;
        const auto names = filter_names(s.achievements);
        const float sign = std::max(kGlyphH * u, ui_text_width(kGlyphPx * u, key_word("X", pad_hints, s)) + 14 * u);
        float bar_w = 4 * u + sign + 6 * u + 3 * u;
        for (const std::string& n : names) bar_w += ui_text_width(14 * u, n) + 24 * u;
        const float line = 36 * u;
        g.ach_summary = {x0, g.rows.y + inset, std::min(sum_w, w), line};
        const bool beside = sum_w + 16 * u + bar_w <= w;
        g.ach_filter_bar = {beside ? x0 + w - bar_w : x0, beside ? g.ach_summary.y : g.ach_summary.y + line + 8 * u, bar_w, line};
        float fx = g.ach_filter_bar.x + 4 * u + sign + 6 * u;
        for (int i = 0; i < 3; i++) {
            const float fw = ui_text_width(14 * u, names[size_t(i)]) + 24 * u;
            g.ach_filters[i] = {fx, g.ach_filter_bar.y + 3 * u, fw, line - 6 * u};
            fx += fw;
        }
        g.ach_bar = {x0, g.ach_filter_bar.y + line + 10 * u, w, 8 * u};
        const float list_top = g.ach_bar.y + g.ach_bar.h + 12 * u, list_bottom = g.rows.y + g.rows.h - 12 * u;
        g.ach_list = {x0, list_top, w, std::max(0.0f, list_bottom - list_top)};
        const int n = int(filtered(s.achievements, ach_filter).size());
        const float item_h = 62 * u, step = item_h + 4 * u;
        const int fit = std::max(1, int((list_bottom - list_top + 4 * u) / step));
        const int anchor = ach_scroll_pin >= 0 && pin_where == pin_key() ? ach_scroll_pin : ach_focus;
        const int first = std::clamp(anchor - fit / 2, 0, std::max(0, n - fit));
        for (int i = first; i < n && i < first + fit; i++) {
            g.ach_items.push_back({x0, list_top + float(i - first) * step, w, item_h});
            g.ach_index.push_back(i);
        }
        g.more_above = first > 0, g.more_below = first + fit < n;
        g.scroll_total = float(n), g.scroll_view = float(fit), g.scroll_at = float(first);
    }

    // ---- a list open: beside the row's value, under it if there is room
    if (popup >= 0) {
        const std::vector<PopupEntry> e = popup_entries(*this, s, g.rows_data);
        float w = 220 * u;
        for (const PopupEntry& x : e)
            w = std::max(w, ui_text_width(15 * u, x.label) + (x.note.empty() ? 0 : ui_text_width(14 * u, x.note) + 8 * u) + 64 * u);
        const float ih = 34 * u, h = float(e.size()) * ih + 12 * u;
        ntr::Rect anchor = g.rows;
        if (popup == kPopupSlot) anchor = g.state_buttons[0];
        else
            for (size_t i = 0; i < g.boxes.size(); i++)
                if (g.rows_data[i].id == popup) anchor = g.boxes[i].verb.w > 0 ? g.boxes[i].verb : g.boxes[i].value;
        float x = std::clamp(anchor.x + anchor.w - w, p.x + 8 * u, p.x + p.w - w - 8 * u);
        float y = anchor.y + anchor.h + 4 * u;
        if (y + h > p.y + p.h - 8 * u) y = std::max(p.y + 8 * u, anchor.y - h - 4 * u);
        if (popup == kPopupTrophies) x = g.rows.x + 14 * u, y = std::max(p.y + 8 * u, g.footer.y - h - 8 * u);  // (over its hint)
        g.popup = {x, y, w, h};
        for (size_t i = 0; i < e.size(); i++) g.popup_items.push_back({x + 6 * u, y + 6 * u + float(i) * ih, w - 12 * u, ih});
    }

    // ---- a question open: in the middle of the panel
    if (modal >= 0) {
        std::string q;
        if (modal == kAskOverwrite)
            q = "Save over slot " + std::to_string(s.slot) + "? The state saved " +
                s.slot_time[size_t(std::clamp(s.slot, 1, kStateSlots) - 1)] + " is replaced.";
        else if (modal == kAskResetTrophies) q = "Reset every trophy? The ones you unlocked are locked again.";
        else if (modal == kAskDevChoice) q = dev_choice_question(modal_arg / 16);
        else if (const MenuRow* r = find_row(g.rows_data, modal)) q = r->confirm;
        const float w = std::min(520 * u, p.w - 40 * u);
        g.modal_lines = ui_wrap(17 * u, w - 48 * u, q);
        const float h = 24 * u + float(g.modal_lines.size()) * 26 * u + 24 * u + 38 * u + 20 * u;
        g.modal = {p.x + (p.w - w) / 2, p.y + (p.h - h) / 2, w, h};
        const float bw = 130 * u, by = g.modal.y + h - 20 * u - 38 * u;
        g.modal_buttons[1] = {g.modal.x + w - 24 * u - bw, by, bw, 38 * u};
        g.modal_buttons[0] = {g.modal_buttons[1].x - 12 * u - bw, by, bw, 38 * u};
    }

    // ---- the footer: what the buttons do now
    {
        std::vector<Hint>& h = g.hints;
        const MenuRow* row = nullptr;
        if (g.focus >= 0 && g.focus < int(g.rows_data.size())) row = &g.rows_data[size_t(g.focus)];
        if (capture >= 0) {
            h.push_back({{}, page == MenuPage::KeyboardKeys ? "Press the new key" : "Press the new button or key", {}});
            h.push_back({{"Esc"}, "Cancel", SDL_SCANCODE_ESCAPE});
        } else if (modal >= 0) {
            h.push_back({{"LEFTRIGHT"}, "Choose", {}});
            h.push_back({{"A"}, "OK", SDL_SCANCODE_RETURN});
            h.push_back({{"B"}, "Cancel", SDL_SCANCODE_ESCAPE});
        } else if (popup >= 0) {
            h.push_back({{"UPDOWN"}, "Choose", {}});
            h.push_back({{"A"}, "Pick", SDL_SCANCODE_RETURN});
            h.push_back({{"B"}, "Close", SDL_SCANCODE_ESCAPE});
        } else {
            if (t == MenuTab::States) {
                h.push_back({{"A"}, "Options", SDL_SCANCODE_RETURN});
                h.push_back({{"X"}, "Save", SDL_SCANCODE_S});
                h.push_back({{"Y"}, "Load", SDL_SCANCODE_L});
            } else if (t == MenuTab::Trophies) {
                if (s.achievements.total_count > 0) {
                    h.push_back({{"X"}, "Filter", SDL_SCANCODE_S});
                    h.push_back({{"SELECT"}, "Icons & reset", SDL_SCANCODE_DELETE});
                }
            } else if (row && row->focusable()) {
                switch (row->kind) {
                    case RowKind::Toggle: h.push_back({{"A"}, "Switch", SDL_SCANCODE_RETURN}); break;
                    case RowKind::Choice:
                        h.push_back({{"LEFTRIGHT"}, "Change", {}});
                        h.push_back({{"A"}, "List", SDL_SCANCODE_RETURN});
                        break;
                    case RowKind::Stepper:
                        h.push_back({{"LEFTRIGHT"}, "Pick", {}});
                        if (!row->verb.empty()) h.push_back({{"A"}, row->verb, SDL_SCANCODE_RETURN});
                        break;
                    case RowKind::Buttons:
                        h.push_back({{"LEFTRIGHT"}, "Pick", {}});
                        h.push_back({{"A"}, "Do it", SDL_SCANCODE_RETURN});
                        break;
                    case RowKind::Capture: h.push_back({{"A"}, "Change", SDL_SCANCODE_RETURN}); break;
                    case RowKind::Page: h.push_back({{"A"}, "Open", SDL_SCANCODE_RETURN}); break;
                    default: h.push_back({{"A"}, row->verb.empty() ? "Choose" : row->verb, SDL_SCANCODE_RETURN}); break;
                }
            }
            h.push_back({{"B"}, page != MenuPage::Main ? "Back" : "Close", SDL_SCANCODE_ESCAPE});
            h.push_back({{"L", "R"}, "Tabs", SDL_SCANCODE_PAGEDOWN});
            // (not beside "A Resume": the same thing twice)
            if (page == MenuPage::Main && !(row && std::string_view(row->key) == "game.resume"))
                h.push_back({{"START"}, "Resume", SDL_SCANCODE_F1});
        }
        std::vector<float> widths;
        float total = 0;
        for (const Hint& hint : h) {
            float w = 0;
            for (const std::string& k : hint.keys) {
                const std::string word = key_word(k, pad_hints, s);
                const bool arrows = k == "UPDOWN" || k == "LEFTRIGHT";
                w += (arrows ? kArrowsW * u : std::max(kGlyphH * u, ui_text_width(kGlyphPx * u, word) + 14 * u)) + 4 * u;
            }
            widths.push_back(w + ui_text_width(kHintPx * u, hint.label) + 6 * u);
            total += widths.back();
        }
        // (a small window: closer together, then without the last ones, which other buttons do too)
        const float room = p.w - 2 * pad;
        float gap = 22 * u;
        if (total + gap * float(h.size() - 1) > room) gap = 12 * u;
        while (h.size() > 1 && total + gap * float(h.size() - 1) > room) total -= widths.back(), widths.pop_back(), h.pop_back();
        float x = g.footer.x + pad;
        const float cy = g.footer.y + g.footer.h / 2;
        for (float w : widths) {
            g.hint_rects.push_back({x, cy - 15 * u, w, 30 * u});
            x += w + gap;
        }
    }
    return g;
}


// ---- input ----------------------------------------------------------------------------------------------------------------

void Menu::pin(const Geometry& g) {
    if (pin_where == pin_key()) return;  // (already held)
    pin_where = pin_key();
    scroll_pin = g.focus;
    ach_scroll_pin = ach_focus;
}

void Menu::reset() {
    unpin();
    if (page != MenuPage::Main) focus = 0;  // (the page's row chosen means nothing on the tab's main rows)
    page = MenuPage::Main;
    capture = popup = modal = -1;
    popup_pick = modal_pick = modal_arg = 0;
}

MenuResult Menu::result(MenuResult r) {
    if (r == MenuResult::Close) {
        open = false;
        reset();
        return MenuResult::None;
    }
    return r;
}

void Menu::first_focus(const std::vector<MenuRow>& r) {
    focus = 0;
    for (size_t i = 0; i < r.size(); i++)
        if (r[i].focusable()) {
            focus = int(i);
            return;
        }
}

void Menu::move_focus(int dir, const std::vector<MenuRow>& r) {
    const int n = int(r.size());
    if (n == 0) return;
    for (int k = 1; k <= n; k++) {
        const int i = ((focus + dir * k) % n + n) % n;
        if (r[size_t(i)].focusable()) {
            focus = i;
            chip = 0;
            return;
        }
    }
}

void Menu::go_tab(int dir, const MenuState& s) {
    const std::vector<int> t = shown_tabs(s);
    if (t.empty()) return;
    int at = 0;
    for (size_t i = 0; i < t.size(); i++)
        if (t[i] == tab) at = int(i);
    tab = t[size_t((at + dir + int(t.size())) % int(t.size()))];
    reset();
    chip = 0;
    ach_focus = 0;
    first_focus(rows(s));
}

MenuResult Menu::back() {
    if (page != MenuPage::Main) {
        page = MenuPage::Main;
        return MenuResult::None;  // (the row that opened the page is chosen again by key())
    }
    open = false;
    reset();
    return MenuResult::None;
}

MenuResult Menu::step(const MenuRow& r, int dir, MenuState& s) {
    if (!r.usable()) return MenuResult::None;
    switch (r.kind) {
        case RowKind::Toggle: {
            const int want = dir > 0 ? 1 : 0;
            return want == r.chosen ? MenuResult::None : choose_row(r.id, want, s);
        }
        case RowKind::Choice: {  // (the next choice that way that can be chosen; no wrapping)
            const int n = int(r.choices.size());
            for (int c = std::max(r.chosen, 0) + dir; c >= 0 && c < n; c += dir)
                if (c >= int(r.enabled.size()) || r.enabled[size_t(c)]) return choose_row(r.id, c, s);
            return MenuResult::None;
        }
        case RowKind::Stepper: {
            const int c = dir < 0 ? 0 : 2;
            if (c < int(r.enabled.size()) && !r.enabled[size_t(c)]) return MenuResult::None;
            return choose_row(r.id, c, s);
        }
        case RowKind::Buttons: {
            const int n = int(r.choices.size());
            for (int k = 1; k < n; k++) {
                const int c = chip + dir * k;
                if (c < 0 || c >= n) break;
                if (r.enabled[size_t(c)]) {
                    chip = c;
                    break;
                }
            }
            return MenuResult::None;
        }
        default: return MenuResult::None;
    }
}

MenuResult Menu::activate(const MenuRow& r, MenuState& s) {
    if (!r.usable()) return MenuResult::None;
    switch (r.kind) {
        case RowKind::Toggle: return choose_row(r.id, r.chosen == 1 ? 0 : 1, s);
        case RowKind::Choice:
            popup = r.id;
            popup_pick = std::max(r.chosen, 0);
            return MenuResult::None;
        case RowKind::Action:
            if (r.danger) {
                modal = r.id;
                modal_pick = 0;
                return MenuResult::None;
            }
            return result(choose_row(r.id, 0, s));
        case RowKind::Page:
            page = r.id == kRowKeyPage ? MenuPage::KeyboardKeys : MenuPage::PadButtons;
            first_focus(rows(s));
            return MenuResult::None;
        case RowKind::Capture: capture = capture_of(r.id); return MenuResult::None;
        case RowKind::Stepper: {
            const int verbs = int(r.choices.size()) - 3;
            if (verbs <= 0) return MenuResult::None;
            if (verbs == 1) {
                if (!r.enabled[3]) return MenuResult::None;
                return result(choose_row(r.id, 3, s));
            }
            popup = r.id;  // (several: Load, Keep, Delete)
            popup_pick = 0;
            return MenuResult::None;
        }
        case RowKind::Buttons: {
            const int c = std::clamp(chip, 0, int(r.choices.size()) - 1);
            if (!r.enabled[size_t(c)]) return MenuResult::None;
            if (dev_choice_asks(r.id, c)) {
                modal = kAskDevChoice, modal_arg = r.id * 16 + c, modal_pick = 0;
                return MenuResult::None;
            }
            return result(choose_row(r.id, c, s));
        }
        default: return MenuResult::None;
    }
}

MenuResult Menu::pick_popup(int entry, MenuState& s) {
    const std::vector<MenuRow> r = rows(s);
    const std::vector<PopupEntry> e = popup_entries(*this, s, r);
    const int id = popup;
    if (id == kPopupTrophies) {  // (stays open: it shows the key saved, and how far the download is; Reset asks)
        if (entry < 0 || entry >= int(e.size()) || !e[size_t(entry)].enabled) return MenuResult::None;
        popup_pick = entry;
        if (entry == 0) return MenuResult::TrophyIcons;
        if (entry == 1) return MenuResult::TrophyKey;
        popup = -1, modal = kAskResetTrophies, modal_pick = 0;
        return MenuResult::None;
    }
    popup = -1;
    if (entry < 0 || entry >= int(e.size()) || !e[size_t(entry)].enabled) return MenuResult::None;
    const int c = e[size_t(entry)].choice;
    if (id == kPopupSlot) {
        const bool used = !s.slot_time[size_t(std::clamp(s.slot, 1, kStateSlots) - 1)].empty();
        if (c == 0) return MenuResult::LoadState;
        if (used) {
            modal = kAskOverwrite, modal_pick = 0;
            return MenuResult::None;
        }
        return MenuResult::SaveState;
    }
    if (dev_choice_asks(id, c)) {
        modal = kAskDevChoice, modal_arg = id * 16 + c, modal_pick = 0;
        return MenuResult::None;
    }
    return result(choose_row(id, c, s));
}

MenuResult Menu::answer_modal(MenuState& s) {
    const int m = modal, arg = modal_arg;
    modal = -1;
    if (modal_pick != 1) return MenuResult::None;
    modal_pick = 0;
    if (m == kAskOverwrite) return MenuResult::SaveState;
    if (m == kAskResetTrophies) {
        ach_focus = 0;
        return MenuResult::ResetAchievements;
    }
    if (m == kAskDevChoice) return result(choose_row(arg / 16, arg % 16, s));
    return result(choose_row(m, 0, s));
}

MenuResult Menu::states_key(SDL_Scancode key, MenuState& s) {
    constexpr int cols = 4;
    const int i = std::clamp(s.slot, 1, kStateSlots) - 1;
    int to = i;
    if (key == SDL_SCANCODE_LEFT) to = (i + kStateSlots - 1) % kStateSlots;
    if (key == SDL_SCANCODE_RIGHT) to = (i + 1) % kStateSlots;
    if (key == SDL_SCANCODE_UP) to = (i + kStateSlots - cols) % kStateSlots;
    if (key == SDL_SCANCODE_DOWN) to = (i + cols) % kStateSlots;
    if (to != i) {
        s.slot = to + 1;
        return MenuResult::Changed;
    }
    const bool used = !s.slot_time[size_t(i)].empty();
    if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE) {
        popup = kPopupSlot;
        popup_pick = used ? 0 : 1;
        return MenuResult::None;
    }
    if (key == SDL_SCANCODE_S) {
        if (used) {
            modal = kAskOverwrite, modal_pick = 0;
            return MenuResult::None;
        }
        return MenuResult::SaveState;
    }
    if (key == SDL_SCANCODE_L && used) return MenuResult::LoadState;
    return MenuResult::None;
}

MenuResult Menu::trophies_key(SDL_Scancode key, MenuState& s) {
    if (s.achievements.total_count == 0) return MenuResult::None;  // ("Coming soon")
    if (key == SDL_SCANCODE_DELETE) {  // (Select: Icons & reset)
        popup = kPopupTrophies, popup_pick = 0;
        const std::vector<PopupEntry> e = trophy_entries(s);
        while (popup_pick + 1 < int(e.size()) && !e[size_t(popup_pick)].enabled) popup_pick++;
        if (!e[size_t(popup_pick)].enabled) popup_pick = 0;
        return MenuResult::None;
    }
    const int last = std::max(0, int(filtered(s.achievements, ach_filter).size()) - 1);
    if (key == SDL_SCANCODE_UP) ach_focus--;
    else if (key == SDL_SCANCODE_DOWN) ach_focus++;
    else if (key == SDL_SCANCODE_HOME) ach_focus = 0;
    else if (key == SDL_SCANCODE_END) ach_focus = last;
    else if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT || key == SDL_SCANCODE_S) {  // (S: X)
        ach_filter = (ach_filter + (key == SDL_SCANCODE_LEFT ? 2 : 1)) % 3;
        ach_focus = 0;
        return MenuResult::None;
    }
    ach_focus = std::clamp(ach_focus, 0, last);
    return MenuResult::None;
}

MenuResult Menu::key(SDL_Scancode key, MenuState& s) {
    if (!open) return MenuResult::None;
    unpin();  // (the keys and buttons: the list follows the row chosen again)
    const bool enter = key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE;
    const bool esc = key == SDL_SCANCODE_ESCAPE || key == SDL_SCANCODE_BACKSPACE;
    if (key == SDL_SCANCODE_F1) {  // (Start, F1: back to the game from anywhere)
        open = false;
        reset();
        return MenuResult::None;
    }
    if (capture >= 0) {
        if (esc) capture = -1;
        return MenuResult::None;
    }
    if (modal >= 0) {
        if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT || key == SDL_SCANCODE_TAB) modal_pick ^= 1;
        else if (enter) return answer_modal(s);
        else if (esc) modal = -1;
        return MenuResult::None;
    }
    if (popup >= 0) {
        const std::vector<PopupEntry> e = popup_entries(*this, s, rows(s));
        const int n = int(e.size());
        if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_DOWN) {
            const int dir = key == SDL_SCANCODE_UP ? -1 : 1;
            for (int k = 1; k <= n; k++) {
                const int i = ((popup_pick + dir * k) % n + n) % n;
                if (e[size_t(i)].enabled || popup == kPopupTrophies) {  // (there the help pane says why not)
                    popup_pick = i;
                    break;
                }
            }
        } else if (enter) {
            return pick_popup(popup_pick, s);
        } else if (esc || (popup == kPopupTrophies && key == SDL_SCANCODE_DELETE)) {
            popup = -1;
        }
        return MenuResult::None;
    }
    if (key == SDL_SCANCODE_PAGEUP || key == SDL_SCANCODE_PAGEDOWN || key == SDL_SCANCODE_TAB) {
        go_tab(key == SDL_SCANCODE_PAGEUP ? -1 : 1, s);
        return MenuResult::None;
    }
    if (esc) {
        const MenuPage was = page;
        const MenuResult r = back();
        if (was != MenuPage::Main) {  // (back on the Controls tab: the row that opened the page)
            const std::vector<MenuRow> rr = rows(s);
            for (size_t i = 0; i < rr.size(); i++)
                if (rr[i].id == (was == MenuPage::KeyboardKeys ? kRowKeyPage : kRowPadPage)) focus = int(i);
        }
        return r;
    }
    if (on_tab(MenuTab::States)) return states_key(key, s);
    if (on_tab(MenuTab::Trophies)) return trophies_key(key, s);

    const std::vector<MenuRow> r = rows(s);
    if (r.empty()) return MenuResult::None;
    if (focus < 0 || focus >= int(r.size()) || !r[size_t(focus)].focusable()) first_focus(r);
    switch (key) {
        case SDL_SCANCODE_UP: move_focus(-1, r); return MenuResult::None;
        case SDL_SCANCODE_DOWN: move_focus(1, r); return MenuResult::None;
        case SDL_SCANCODE_HOME: first_focus(r); return MenuResult::None;
        case SDL_SCANCODE_END:
            for (int i = int(r.size()) - 1; i >= 0; i--)
                if (r[size_t(i)].focusable()) {
                    focus = i;
                    break;
                }
            return MenuResult::None;
        case SDL_SCANCODE_LEFT: return step(r[size_t(focus)], -1, s);
        case SDL_SCANCODE_RIGHT: return step(r[size_t(focus)], 1, s);
        default: break;
    }
    if (enter) return activate(r[size_t(focus)], s);
    return MenuResult::None;
}

MenuResult Menu::bind_input(int pad, int scancode, MenuState& s) {
    if (capture < 0) return MenuResult::None;
    if (pad < 0 && (scancode == SDL_SCANCODE_ESCAPE || scancode == SDL_SCANCODE_F1)) {
        capture = -1;
        return MenuResult::None;
    }
    if (page == MenuPage::KeyboardKeys && pad >= 0) return MenuResult::None;  // (keys only there)
    if (capture == kDsButtons) {
        if (pad >= 0 || !bind_extra_key(s.buttons.blow_key, s.buttons, scancode)) return MenuResult::None;
    } else if (capture == kDsButtons + 1) {
        if (pad >= 0 || !bind_extra_key(s.buttons.lid_key, s.buttons, scancode)) return MenuResult::None;
    } else if (pad >= 0 ? !bind_pad(s.buttons, capture, pad) : !bind_key(s.buttons, capture, scancode)) {
        return MenuResult::None;  // (a reserved button: still waiting)
    }
    capture = -1;
    return MenuResult::Changed;
}

void Menu::wheel(float delta_y, const MenuState& s) {
    if (!open || delta_y == 0 || capture >= 0 || modal >= 0) return;
    const int dir = delta_y > 0 ? -1 : 1;
    if (popup >= 0) return;
    const bool pinned = pin_where == pin_key();
    if (on_tab(MenuTab::Trophies)) {
        const int last = std::max(0, int(filtered(s.achievements, ach_filter).size()) - 1);
        ach_focus = std::clamp(ach_focus + dir, 0, last);
        if (pinned && ach_scroll_pin >= 0) ach_scroll_pin = std::clamp(ach_scroll_pin + dir, 0, last);  // (scrolls a row)
        return;
    }
    if (on_tab(MenuTab::States)) return;
    const std::vector<MenuRow> r = rows(s);
    const auto next = [&](int from) {  // (the next row that can be chosen that way; no wrapping)
        for (int i = from + dir; i >= 0 && i < int(r.size()); i += dir)
            if (r[size_t(i)].focusable()) return i;
        return -1;
    };
    if (pinned && scroll_pin >= 0) {  // (pointing: the list scrolls a row, and the row chosen moves with it)
        if (const int p = next(scroll_pin); p >= 0) scroll_pin = p;
    }
    if (const int f = next(focus); f >= 0) focus = f, chip = 0;
}

void Menu::hover(float x, float y, float win_w, float win_h, float ui, const MenuState& s) {
    (void)ui;
    if (!open || capture >= 0) return;
    const Geometry g = geometry(s, win_w, win_h);
    if (modal >= 0) {
        for (int i = 0; i < 2; i++)
            if (g.modal_buttons[i].contains(x, y)) modal_pick = i;
        return;
    }
    if (popup >= 0) {
        for (size_t i = 0; i < g.popup_items.size(); i++)
            if (g.popup_items[i].contains(x, y)) popup_pick = int(i);
        return;
    }
    if (on_tab(MenuTab::Trophies)) {
        for (size_t i = 0; i < g.ach_items.size(); i++)
            if (g.ach_items[i].contains(x, y) && ach_focus != g.ach_index[i]) {
                pin(g);  // (the list stays where it is)
                ach_focus = g.ach_index[i];
            }
        return;
    }
    if (!g.rows.contains(x, y)) return;
    for (size_t i = 0; i < g.boxes.size(); i++)
        if (g.boxes[i].visible && g.rows_data[i].focusable() && g.boxes[i].band.contains(x, y) && focus != int(i)) {
            pin(g);  // (the list stays where it is)
            focus = int(i);
            chip = 0;
        }
}

MenuResult Menu::click(float x, float y, float win_w, float win_h, float ui, MenuState& s) {
    const MenuPage was = page;
    const MenuResult r = click_at(x, y, win_w, win_h, ui, s);
    if (open && page != was) {  // (a click that changed the page: the row chosen one the new page has)
        const std::vector<MenuRow> now = rows(s);
        if (focus < 0 || focus >= int(now.size()) || !now[size_t(focus)].focusable()) first_focus(now);
    }
    return r;
}

MenuResult Menu::click_at(float x, float y, float win_w, float win_h, float ui, MenuState& s) {
    (void)ui;
    if (!open) return MenuResult::None;
    const Geometry g = geometry(s, win_w, win_h);
    if (capture >= 0) return MenuResult::None;  // (waiting for a button or key: Esc cancels)
    if (modal >= 0) {
        for (int i = 0; i < 2; i++)
            if (g.modal_buttons[i].contains(x, y)) {
                modal_pick = i;
                return answer_modal(s);
            }
        if (!g.modal.contains(x, y)) modal = -1;
        return MenuResult::None;
    }
    if (popup >= 0) {
        for (size_t i = 0; i < g.popup_items.size(); i++)
            if (g.popup_items[i].contains(x, y)) return pick_popup(int(i), s);
        popup = -1;  // (a click beside it closes it, and does nothing else)
        return MenuResult::None;
    }
    if (!g.panel.contains(x, y)) {
        open = false;
        reset();
        return MenuResult::None;
    }
    for (size_t i = 0; i < g.tabs.size(); i++)
        if (g.tabs[i].contains(x, y)) {
            if (tab != g.tab_ids[i]) {
                tab = g.tab_ids[i];
                reset();
                chip = 0, ach_focus = 0;
                first_focus(rows(s));
            }
            return MenuResult::None;
        }
    if (g.tab_l.contains(x, y)) return key(SDL_SCANCODE_PAGEUP, s);
    if (g.tab_r.contains(x, y)) return key(SDL_SCANCODE_PAGEDOWN, s);
    for (size_t i = 0; i < g.hint_rects.size(); i++)
        if (g.hint_rects[i].contains(x, y) && g.hints[i].send != SDL_SCANCODE_UNKNOWN) return key(g.hints[i].send, s);

    if (on_tab(MenuTab::States)) {
        for (int i = 0; i < kStateSlots; i++)
            if (g.cards[size_t(i)].contains(x, y)) {
                if (s.slot == i + 1) return key(SDL_SCANCODE_RETURN, s);  // (the chosen one again: its options)
                s.slot = i + 1;
                return MenuResult::Changed;
            }
        if (g.state_buttons[0].contains(x, y)) return key(SDL_SCANCODE_RETURN, s);
        if (g.state_buttons[1].contains(x, y)) return key(SDL_SCANCODE_S, s);
        if (g.state_buttons[2].contains(x, y)) return key(SDL_SCANCODE_L, s);
        return MenuResult::None;
    }
    if (on_tab(MenuTab::Trophies)) {
        for (int i = 0; i < 3; i++)
            if (g.ach_filters[i].contains(x, y)) ach_filter = i, ach_focus = 0, unpin();
        for (size_t i = 0; i < g.ach_items.size(); i++)
            if (g.ach_items[i].contains(x, y)) ach_focus = g.ach_index[i];
        return MenuResult::None;
    }
    for (size_t i = 0; i < g.boxes.size(); i++) {
        const Geometry::Box& b = g.boxes[i];
        const MenuRow& r = g.rows_data[i];
        if (!b.visible || !r.focusable() || !b.band.contains(x, y) || !g.rows.contains(x, y)) continue;
        focus = int(i);
        if (b.left.w > 0 && b.left.contains(x, y)) return step(r, -1, s);
        if (b.right.w > 0 && b.right.contains(x, y)) return step(r, 1, s);
        for (size_t c = 0; c < b.chips.size(); c++)
            if (b.chips[c].contains(x, y) && r.enabled[c]) {
                chip = int(c);
                return activate(r, s);
            }
        if (r.kind == RowKind::Stepper && b.value.contains(x, y)) return MenuResult::None;
        if (r.kind == RowKind::Buttons) return MenuResult::None;
        return activate(r, s);  // (a switch flips, a list opens, an action asks or acts)
    }
    return MenuResult::None;
}

}  // namespace ntr
