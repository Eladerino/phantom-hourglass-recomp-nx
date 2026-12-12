// The menu's text measures (ui_text.hpp).
#include "ui_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "hd_text.hpp"
#include "stb_truetype.h"

namespace ntr {

std::vector<uint32_t> utf8_codepoints(const std::string& s) {
    std::vector<uint32_t> out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = uint8_t(s[i]);
        int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0 || i + size_t(extra) >= s.size() + (extra ? 0 : 1)) {
            out.push_back(0xFFFD);
            i++;
            continue;
        }
        uint32_t cp = extra == 0 ? c : extra == 1 ? c & 0x1F : extra == 2 ? c & 0x0F : c & 0x07;
        bool ok = true;
        for (int k = 1; k <= extra; k++) {
            const uint8_t n = uint8_t(s[i + size_t(k)]);
            if ((n & 0xC0) != 0x80) ok = false;
            cp = cp << 6 | (n & 0x3F);
        }
        out.push_back(ok ? cp : 0xFFFD);
        i += ok ? size_t(extra) + 1 : 1;
    }
    return out;
}

int ui_font_px(float px) { return std::clamp(int(std::lround(px)), 4, 240); }

float ui_font_scale(const stbtt_fontinfo* font, float px) { return stbtt_ScaleForPixelHeight(font, px); }

float ui_cap_height(const stbtt_fontinfo* font, float px) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetCodepointBox(font, 'H', &x0, &y0, &x1, &y1);
    const float cap = float(y1 - y0) * ui_font_scale(font, px);
    return cap > 1.0f ? cap : px * 0.7f;
}

float ui_text_width(float px, const std::string& s) {
    const std::vector<uint32_t> cps = utf8_codepoints(s);
    const stbtt_fontinfo* font = game::hd_font_info();
    if (!font) return float(cps.size()) * px * kUiFallbackScale;
    const float scale = ui_font_scale(font, float(ui_font_px(px)));
    float w = 0;
    uint32_t prev = 0;
    for (uint32_t c : cps) {
        if (prev) w += float(stbtt_GetCodepointKernAdvance(font, int(prev), int(c))) * scale;
        int advance = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(font, int(c), &advance, &bearing);
        w += float(advance) * scale;
        prev = c;
    }
    return w;
}

std::vector<std::string> ui_wrap(float px, float width, const std::string& s) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t nl = s.find('\n', start);
        const std::string para = s.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::string line;
        size_t i = 0;
        while (i < para.size()) {
            size_t j = para.find(' ', i);
            if (j == std::string::npos) j = para.size();
            std::string word = para.substr(i, j - i);
            const std::string tried = line.empty() ? word : line + " " + word;
            if (ui_text_width(px, tried) <= width || line.empty()) {
                if (line.empty() && ui_text_width(px, word) > width) word = ui_fit(px, width, word);
                line = line.empty() ? word : line + " " + word;
            } else {
                lines.push_back(line);
                line = ui_text_width(px, word) > width ? ui_fit(px, width, word) : word;
            }
            i = j + 1;
        }
        lines.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

std::string ui_fit(float px, float width, const std::string& s) {
    if (ui_text_width(px, s) <= width) return s;
    const std::vector<uint32_t> cps = utf8_codepoints(s);
    std::string out;
    for (size_t n = cps.size(); n > 0; n--) {
        out.clear();
        for (size_t i = 0; i < n - 1; i++) {
            const uint32_t c = cps[i];
            if (c < 0x80) out += char(c);
            else if (c < 0x800) out += char(0xC0 | c >> 6), out += char(0x80 | (c & 0x3F));
            else if (c < 0x10000)
                out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 0x3F)), out += char(0x80 | (c & 0x3F));
            else
                out += char(0xF0 | c >> 18), out += char(0x80 | (c >> 12 & 0x3F)), out += char(0x80 | (c >> 6 & 0x3F)),
                    out += char(0x80 | (c & 0x3F));
        }
        out += "...";
        if (ui_text_width(px, out) <= width) return out;
    }
    return "...";
}

}  // namespace ntr
