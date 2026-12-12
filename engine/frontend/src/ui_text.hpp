// The menu's text (menu.cpp, GlPresenter::ui_text): its sizes, widths and line breaks, in the game's HD font (Inter
// Bold, hd_text.hpp), or in the 8x8 font when there is none. No OpenGL here: the main thread lays the menu out with
// these as the game thread draws it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct stbtt_fontinfo;

namespace ntr {

// Without the HD font, the 8x8 font's letters are this much of `px` (as wide as they are tall).
constexpr float kUiFallbackScale = 0.62f;

std::vector<uint32_t> utf8_codepoints(const std::string& s);  // (a bad byte: U+FFFD)
int ui_font_px(float px);                                     // the size glyphs are made at (whole pixels)
float ui_font_scale(const stbtt_fontinfo* font, float px);    // font units to pixels
float ui_cap_height(const stbtt_fontinfo* font, float px);    // a capital's height, pixels
// How wide `s` is at `px`.
float ui_text_width(float px, const std::string& s);
// `s` broken into lines no wider than `width` (at spaces; a word too long alone is cut); "\n" breaks too.
std::vector<std::string> ui_wrap(float px, float width, const std::string& s);
// `s` cut to fit `width`, with "..." at the end when it is cut.
std::string ui_fit(float px, float width, const std::string& s);

}  // namespace ntr
