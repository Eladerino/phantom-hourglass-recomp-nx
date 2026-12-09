// The PC launcher (pc_launcher.hpp): SDL3 2D renderer, embedded Inter font (stb_truetype), embedded PNGs (SDL_LoadPNG_IO).
// Sidebar rail + Hero view + Unified Settings (7 categories + Game scope stepper) + Two-card About view.
#include "pc_launcher.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "stb_truetype.h"

namespace ntr::launcher {
namespace {

constexpr float kBaseW = 960.0f, kBaseH = 600.0f;
constexpr float kSidebarW = 220.0f;
constexpr float kCatW = 156.0f;
constexpr float kFooterH = 52.0f;
constexpr float kRowH = 44.0f;

// Midnight slate palette
constexpr uint32_t kBg = 0x0B0F17;
constexpr uint32_t kRailBg = 0x0E131D;
constexpr uint32_t kCardBg = 0x131A27;
constexpr uint32_t kCardHover = 0x1A2334;
constexpr uint32_t kBorder = 0x222E42;
constexpr uint32_t kText = 0xF1F5F9;
constexpr uint32_t kMuted = 0x94A3B8;
constexpr uint32_t kDim = 0x475569;
constexpr uint32_t kInk = 0x0B0F17;
constexpr uint32_t kGood = 0x34D399;
constexpr uint32_t kWarn = 0xFBBF24;
constexpr uint32_t kAccentAll = 0x38BDF8;

constexpr float kSizes[] = {12, 13, 15, 18, 24, 34};
enum { kSmall, kNote, kBody, kButton, kHeading, kTitle };
constexpr int kExtra[] = {0xB7, 0x2013, 0x2014, 0x2026};
constexpr int kGlyphs = 95 + 4;

const char* const kCatNames[] = {"Display", "Graphics", "Controls", "Game", "Launcher", "Games", "Advanced"};
const char* const kCatDescs[] = {
    "Screen layout, window mode, and on-screen overlays.",
    "Renderer backend, internal resolution, and 3D enhancements.",
    "Gamepad presets, touch control, and button bindings.",
    "Firmware language, save slot, and per-game behavior.",
    "Application version and automatic GitHub updates.",
    "ROM installation, rebuilds, and data folders.",
    "Developer tools, test states, performance logs, and bug reports.",
};

uint8_t R(uint32_t c) { return uint8_t(c >> 16); }
uint8_t G(uint32_t c) { return uint8_t(c >> 8); }
uint8_t B(uint32_t c) { return uint8_t(c); }
SDL_FColor fcolor(uint32_t c, int a) { return {R(c) / 255.0f, G(c) / 255.0f, B(c) / 255.0f, a / 255.0f}; }
bool inside(const SDL_FRect& f, float x, float y) { return x >= f.x && x < f.x + f.w && y >= f.y && y < f.y + f.h; }

int next_code(const std::string& s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) return c;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n == 0) return '?';
    int code = c & (0x3F >> n);
    while (n-- > 0 && i < s.size()) code = (code << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    return code;
}

int glyph_index(int code) {
    if (code >= 32 && code < 127) return code - 32;
    for (int i = 0; i < 4; i++)
        if (kExtra[i] == code) return 95 + i;
    return '?' - 32;
}

SDL_Texture* make_texture(SDL_Renderer* r, int size, bool soft) {
    std::vector<uint32_t> px(size_t(size * size));
    const float c = size / 2.0f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float d = std::hypot(x + 0.5f - c, y + 0.5f - c);
            float a = soft ? std::max(0.0f, 1.0f - d / c) : std::clamp(c - d + 0.5f, 0.0f, 1.0f);
            if (soft) a = a * a;
            px[size_t(y * size + x)] = (uint32_t(a * 255.0f + 0.5f) << 24) | 0xFFFFFF;
        }
    SDL_Texture* t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, px.data(), size * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    return t;
}

int map_sdl_pad(SDL_GamepadButton b) {
    switch (b) {
        case SDL_GAMEPAD_BUTTON_SOUTH: return ntr::kPadSouth;
        case SDL_GAMEPAD_BUTTON_EAST: return ntr::kPadEast;
        case SDL_GAMEPAD_BUTTON_WEST: return ntr::kPadWest;
        case SDL_GAMEPAD_BUTTON_NORTH: return ntr::kPadNorth;
        case SDL_GAMEPAD_BUTTON_BACK: return ntr::kPadBack;
        case SDL_GAMEPAD_BUTTON_GUIDE: return ntr::kPadGuide;
        case SDL_GAMEPAD_BUTTON_START: return ntr::kPadStart;
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return ntr::kPadLeftStick;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return ntr::kPadRightStick;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return ntr::kPadLeftShoulder;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return ntr::kPadRightShoulder;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return ntr::kPadUp;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return ntr::kPadDown;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return ntr::kPadLeft;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ntr::kPadRight;
        default: return ntr::kPadNone;
    }
}

std::string key_label(int sc) {
    if (sc <= 0) return "None";
    const char* n = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
    return (n && *n) ? std::string(n) : ("Key " + std::to_string(sc));
}

}  // namespace

struct Window::Fonts {
    SDL_Texture* atlas = nullptr;
    int aw = 2048, ah = 2048;
    float scale = 1.0f;
    std::array<std::array<stbtt_packedchar, kGlyphs>, std::size(kSizes)> chars{};
    std::array<float, std::size(kSizes)> ascent{};
};

Window::Window(const char* title, const unsigned char* font, size_t font_size) : font_(font), font_size_(font_size) {
    SDL_Rect usable{0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
    float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (scale <= 0) scale = 1.0f;
    scale = std::min({scale, usable.w * 0.92f / kBaseW, usable.h * 0.90f / kBaseH});
    window_ = SDL_CreateWindow(title, int(kBaseW * scale), int(kBaseH * scale),
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_MAXIMIZED);
    if (!window_) return;
    SDL_SetWindowMinimumSize(window_, int(kBaseW * 0.75f), int(kBaseH * 0.75f));
    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) return;
    SDL_SetRenderVSync(renderer_, 1);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    disc_ = make_texture(renderer_, 64, false);
    soft_ = make_texture(renderer_, 128, true);
    start_ = SDL_GetTicks();
    fonts_ = std::make_unique<Fonts>();
    fit_window();

    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; i++)
            if (SDL_Gamepad* pad = SDL_OpenGamepad(ids[i])) pads_.push_back(pad);
        SDL_free(ids);
    }
}

Window::~Window() {
    for (SDL_Gamepad* pad : pads_) SDL_CloseGamepad(pad);
    for (auto& c : png_cache_)
        if (c.tex) SDL_DestroyTexture(c.tex);
    if (fonts_ && fonts_->atlas) SDL_DestroyTexture(fonts_->atlas);
    if (disc_) SDL_DestroyTexture(disc_);
    if (soft_) SDL_DestroyTexture(soft_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
}

void Window::hide() {
    if (window_) SDL_HideWindow(window_);
}

void Window::show() {
    if (window_) {
        SDL_ShowWindow(window_);
        SDL_RaiseWindow(window_);
    }
}

uint32_t Window::active_accent(const View& view) const {
    if (page_ == 1 && view.suite_settings && category_ <= int(Category::Game)) {
        if (view.settings_scope == 0) return kAccentAll;
        const size_t gi = size_t(view.settings_scope - 1);
        if (gi < view.games.size()) return view.games[gi].accent;
    }
    return view.accent;
}

SDL_Texture* Window::ensure_png_texture(const unsigned char* data, size_t size, int* w_out, int* h_out) {
    if (!data || size == 0 || !renderer_) return nullptr;
    for (const auto& c : png_cache_) {
        if (c.ptr == data) {
            if (w_out) *w_out = c.w;
            if (h_out) *h_out = c.h;
            return c.tex;
        }
    }
    SDL_IOStream* io = SDL_IOFromConstMem(data, size);
    SDL_Surface* surf = io ? SDL_LoadPNG_IO(io, true) : nullptr;
    if (!surf) return nullptr;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, surf);
    const int tw = surf->w, th = surf->h;
    SDL_DestroySurface(surf);
    if (!tex) return nullptr;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    png_cache_.push_back({data, tex, tw, th});
    if (w_out) *w_out = tw;
    if (h_out) *h_out = th;
    return tex;
}

void Window::fit_window() {
    if (!renderer_) return;
    int pw = 0, ph = 0;
    SDL_GetRenderOutputSize(renderer_, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    if (float(pw) / float(ph) >= kBaseW / kBaseH) {
        h_ = kBaseH;
        w_ = std::max(kBaseW, kBaseH * float(pw) / float(ph));
    } else {
        w_ = kBaseW;
        h_ = std::max(kBaseH, kBaseW * float(ph) / float(pw));
    }
    SDL_SetRenderLogicalPresentation(renderer_, int(std::lround(w_)), int(std::lround(h_)),
                                     SDL_LOGICAL_PRESENTATION_STRETCH);
    const float pixel_scale = std::clamp(float(pw) / w_, 1.0f, 3.0f);
    if (!fonts_->atlas || std::abs(pixel_scale - fonts_->scale) > 0.12f) pack_font(pixel_scale);
}

void Window::pack_font(float scale) {
    fonts_->scale = scale;
    const int aw = int(2048 * std::min(scale, 2.0f));
    const int ah = aw;
    fonts_->aw = aw;
    fonts_->ah = ah;
    std::vector<uint8_t> alpha(size_t(aw * ah), 0);
    stbtt_pack_context pc{};
    if (stbtt_PackBegin(&pc, alpha.data(), aw, ah, 0, 2, nullptr)) {
        stbtt_PackSetOversampling(&pc, 2, 2);
        std::vector<int> codes(kGlyphs);
        for (int i = 0; i < 95; i++) codes[size_t(i)] = 32 + i;
        for (int i = 0; i < 4; i++) codes[size_t(95 + i)] = kExtra[i];
        stbtt_fontinfo info{};
        stbtt_InitFont(&info, font_, 0);
        int a = 0, d = 0, g = 0;
        stbtt_GetFontVMetrics(&info, &a, &d, &g);
        for (size_t s = 0; s < std::size(kSizes); s++) {
            const float px = kSizes[s] * scale;
            stbtt_pack_range range{};
            range.font_size = px;
            range.array_of_unicode_codepoints = codes.data();
            range.num_chars = kGlyphs;
            range.chardata_for_range = fonts_->chars[s].data();
            stbtt_PackFontRanges(&pc, font_, 0, &range, 1);
            fonts_->ascent[s] = a * stbtt_ScaleForPixelHeight(&info, px) / scale;
        }
        stbtt_PackEnd(&pc);
    }
    std::vector<uint32_t> argb(size_t(aw * ah));
    for (size_t i = 0; i < argb.size(); i++) argb[i] = (uint32_t(alpha[i]) << 24) | 0xFFFFFF;
    if (fonts_->atlas) SDL_DestroyTexture(fonts_->atlas);
    fonts_->atlas = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, aw, ah);
    if (fonts_->atlas) {
        SDL_UpdateTexture(fonts_->atlas, nullptr, argb.data(), aw * 4);
        SDL_SetTextureBlendMode(fonts_->atlas, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(fonts_->atlas, SDL_SCALEMODE_LINEAR);
    }
}

void Window::round_rect(const SDL_FRect& r, float radius, uint32_t rgb, int alpha) {
    if (r.w <= 0 || r.h <= 0 || alpha <= 0) return;
    const float rad = std::min({radius, r.w * 0.5f, r.h * 0.5f});
    if (rad <= 0.5f || !disc_) {
        SDL_SetRenderDrawColor(renderer_, R(rgb), G(rgb), B(rgb), Uint8(alpha));
        SDL_RenderFillRect(renderer_, &r);
        return;
    }
    SDL_SetTextureColorMod(disc_, R(rgb), G(rgb), B(rgb));
    SDL_SetTextureAlphaMod(disc_, Uint8(alpha));
    const float c = 32.0f;
    const SDL_FRect sTL{0, 0, c, c}, sTR{c, 0, c, c}, sBL{0, c, c, c}, sBR{c, c, c, c};
    const SDL_FRect dTL{r.x, r.y, rad, rad}, dTR{r.x + r.w - rad, r.y, rad, rad};
    const SDL_FRect dBL{r.x, r.y + r.h - rad, rad, rad}, dBR{r.x + r.w - rad, r.y + r.h - rad, rad, rad};
    SDL_RenderTexture(renderer_, disc_, &sTL, &dTL);
    SDL_RenderTexture(renderer_, disc_, &sTR, &dTR);
    SDL_RenderTexture(renderer_, disc_, &sBL, &dBL);
    SDL_RenderTexture(renderer_, disc_, &sBR, &dBR);
    SDL_SetRenderDrawColor(renderer_, R(rgb), G(rgb), B(rgb), Uint8(alpha));
    const SDL_FRect top{r.x + rad, r.y, r.w - 2 * rad, rad};
    const SDL_FRect mid{r.x, r.y + rad, r.w, r.h - 2 * rad};
    const SDL_FRect bot{r.x + rad, r.y + r.h - rad, r.w - 2 * rad, rad};
    SDL_RenderFillRect(renderer_, &top);
    SDL_RenderFillRect(renderer_, &mid);
    SDL_RenderFillRect(renderer_, &bot);
}

void Window::round_border(const SDL_FRect& r, float radius, uint32_t rgb, int alpha) {
    if (r.w <= 2 || r.h <= 2 || alpha <= 0) return;
    SDL_SetRenderDrawColor(renderer_, R(rgb), G(rgb), B(rgb), Uint8(alpha));
    const float pad = std::min(radius * 0.45f, 4.0f);
    SDL_RenderLine(renderer_, r.x + pad, r.y, r.x + r.w - pad, r.y);
    SDL_RenderLine(renderer_, r.x + pad, r.y + r.h - 1, r.x + r.w - pad, r.y + r.h - 1);
    SDL_RenderLine(renderer_, r.x, r.y + pad, r.x, r.y + r.h - pad);
    SDL_RenderLine(renderer_, r.x + r.w - 1, r.y + pad, r.x + r.w - 1, r.y + r.h - pad);
}

void Window::gradient(const SDL_FRect& r, uint32_t top, int top_alpha, uint32_t bottom, int bottom_alpha) {
    const SDL_FColor tc = fcolor(top, top_alpha), bc = fcolor(bottom, bottom_alpha);
    const SDL_Vertex v[] = {
        {{r.x, r.y}, tc, {0, 0}},
        {{r.x + r.w, r.y}, tc, {0, 0}},
        {{r.x + r.w, r.y + r.h}, bc, {0, 0}},
        {{r.x, r.y + r.h}, bc, {0, 0}},
    };
    const int idx[] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(renderer_, nullptr, v, 4, idx, 6);
}

void Window::glow(float cx, float cy, float radius, uint32_t rgb, int alpha) {
    if (!soft_ || alpha <= 0) return;
    SDL_SetTextureColorMod(soft_, R(rgb), G(rgb), B(rgb));
    SDL_SetTextureAlphaMod(soft_, Uint8(alpha));
    const SDL_FRect dst{cx - radius, cy - radius, radius * 2, radius * 2};
    SDL_RenderTexture(renderer_, soft_, nullptr, &dst);
}

float Window::text_width(const std::string& s, int size) const {
    if (!fonts_) return 0;
    const float inv = 1.0f / fonts_->scale;
    float x = 0;
    for (size_t i = 0; i < s.size();) {
        const int g = glyph_index(next_code(s, i));
        x += fonts_->chars[size_t(size)][size_t(g)].xadvance * inv;
    }
    return x;
}

float Window::text(float x, float y, const std::string& s, int size, uint32_t rgb, int alpha) {
    if (!fonts_ || !fonts_->atlas || s.empty()) return x;
    SDL_SetTextureColorMod(fonts_->atlas, R(rgb), G(rgb), B(rgb));
    SDL_SetTextureAlphaMod(fonts_->atlas, Uint8(alpha));
    const float inv = 1.0f / fonts_->scale;
    const float base = y + fonts_->ascent[size_t(size)];
    float cx = x;
    for (size_t i = 0; i < s.size();) {
        const stbtt_packedchar& pc = fonts_->chars[size_t(size)][size_t(glyph_index(next_code(s, i)))];
        const SDL_FRect src{float(pc.x0), float(pc.y0), float(pc.x1 - pc.x0), float(pc.y1 - pc.y0)};
        const SDL_FRect dst{cx + pc.xoff * inv, base + pc.yoff * inv, (pc.xoff2 - pc.xoff) * inv,
                            (pc.yoff2 - pc.yoff) * inv};
        if (src.w > 0 && src.h > 0) SDL_RenderTexture(renderer_, fonts_->atlas, &src, &dst);
        cx += pc.xadvance * inv;
    }
    return cx;
}

std::string Window::fit(const std::string& s, int size, float max_w) const {
    if (max_w <= 0 || text_width(s, size) <= max_w) return s;
    std::string out = s;
    while (out.size() > 1) {
        out.pop_back();
        if (text_width(out + "...", size) <= max_w) return out + "...";
    }
    return "...";
}

// ---- Layout -----------------------------------------------------------------------------------------------------

std::vector<Window::Stop> Window::layout(const View& view) const {
    std::vector<Stop> stops;
    const bool has_games = !view.games.empty();

    // Sidebar stops
    float sy = 84.0f;
    if (has_games) {
        sy += 22.0f;  // "GAMES" label
        for (size_t i = 0; i < view.games.size(); i++) {
            stops.push_back({{12, sy, kSidebarW - 24, 48}, Action::SelectGame, 0, int(i)});
            sy += 54.0f;
        }
    } else {
        stops.push_back({{12, sy, kSidebarW - 24, 44}, Action::None, 0, -1});
        sy += 50.0f;
    }

    const float nav_y = std::max(sy + 18.0f, h_ - 196.0f);
    stops.push_back({{12, nav_y, kSidebarW - 24, 40}, Action::None, 1, -1});
    stops.push_back({{12, nav_y + 44, kSidebarW - 24, 40}, Action::None, 2, -1});
    stops.push_back({{12, nav_y + 88, kSidebarW - 24, 40}, Action::Quit, -1, -1});

    // Sidebar footer links
    stops.push_back({{12, h_ - 40, (kSidebarW - 28) * 0.5f, 28}, Action::OpenGitHub, -1, -1});
    stops.push_back({{16 + (kSidebarW - 28) * 0.5f, h_ - 40, (kSidebarW - 28) * 0.5f, 28}, Action::ReportBug, -1, -1});

    const float cx = kSidebarW;
    const float cw = w_ - kSidebarW;

    if (page_ == 0) {
        // Hero view
        if (view.update_available || view.update_ready) {
            const Action ua = view.update_ready ? Action::ApplyUpdate : Action::DownloadUpdate;
            stops.push_back({{w_ - 268, 22, 240, 34}, ua, -1, -1, -1, 0, -1, 0, -1, -1, -1, -1, "", !view.update_downloading});
        }
        const float btn_h = 44.0f;
        const float btn_y = h_ - 76.0f;
        if (view.can_play) {
            if (!view.resume_time.empty()) {
                Stop s;
                s.at = {w_ - 208, btn_y, 176, btn_h};
                s.action = Action::Continue;
                s.primary = true;
                s.text = "Continue";
                stops.push_back(s);

                Stop s2;
                s2.at = {w_ - 352, btn_y, 132, btn_h};
                s2.action = Action::Play;
                s2.text = "New / Start";
                stops.push_back(s2);
            } else {
                Stop s;
                s.at = {w_ - 208, btn_y, 176, btn_h};
                s.action = Action::Play;
                s.primary = true;
                s.text = "Play";
                stops.push_back(s);

                Stop s2;
                s2.at = {w_ - 352, btn_y, 132, btn_h};
                s2.action = Action::ChangeRom;
                s2.text = "Change ROM";
                stops.push_back(s2);
            }
        } else if (has_games && !view.games[size_t(std::clamp(view.selected_game, 0, int(view.games.size()) - 1))].installed) {
            Stop s;
            s.at = {w_ - 216, btn_y, 184, btn_h};
            s.action = Action::Install;
            s.primary = true;
            s.text = "Choose ROM";
            stops.push_back(s);
        } else {
            Stop s;
            s.at = {w_ - 216, btn_y, 184, btn_h};
            s.action = Action::Play;
            s.primary = true;
            s.text = !view.rom_line.empty() ? "Build & Play" : "Choose ROM";
            if (view.rom_line.empty()) s.action = Action::ChangeRom;
            stops.push_back(s);
        }
    } else if (page_ == 1) {
        // Settings view
        const int num_cats = view.suite_settings ? int(Category::Count) : 2;
        const float cat_x = cx + 24.0f;
        float cy = 104.0f;
        for (int c = 0; c < num_cats; c++) {
            Stop s;
            s.at = {cat_x, cy, kCatW, 38};
            s.category = c;
            stops.push_back(s);
            cy += 44.0f;
        }

        const float card_x = cat_x + kCatW + 20.0f;
        const float card_y = 104.0f;
        const float card_w = w_ - card_x - 24.0f;
        const float card_h = h_ - card_y - 24.0f;
        const float body_top = card_y + 62.0f;
        const float body_bot = card_y + card_h - kFooterH;

        float ry = body_top + 8.0f - scroll_y_;
        const float ctrl_x = card_x + card_w - 224.0f;

        auto in_view = [&](const SDL_FRect& r) { return r.y + r.h > body_top && r.y < body_bot; };

        // Game scope stepper on game-scoped categories (0..3)
        if (view.suite_settings && category_ <= int(Category::Game)) {
            const SDL_FRect prev_r{ctrl_x, ry + 4, 34, 34};
            const SDL_FRect next_r{ctrl_x + 170, ry + 4, 34, 34};
            if (in_view(prev_r)) {
                Stop sp;
                sp.at = prev_r;
                sp.action = Action::ChangeScope;
                sp.scope_delta = -1;
                stops.push_back(sp);
                Stop sn;
                sn.at = next_r;
                sn.action = Action::ChangeScope;
                sn.scope_delta = +1;
                stops.push_back(sn);
            }
            ry += kRowH + 4.0f;
        }

        // Options belonging to active category
        for (size_t i = 0; i < view.options.size(); i++) {
            const auto& opt = view.options[i];
            if (view.suite_settings && opt.category != category_) continue;
            if (!view.suite_settings && category_ == 1) continue;  // standalone Game files tab

            if (opt.kind == Option::Kind::Toggle) {
                const SDL_FRect tog{card_x + card_w - 68.0f, ry + 9.0f, 48.0f, 26.0f};
                if (in_view(tog)) {
                    Stop s;
                    s.at = tog;
                    s.action = Action::Changed;
                    s.option = int(i);
                    s.option_delta = 1;
                    stops.push_back(s);
                }
            } else if (opt.kind == Option::Kind::Action) {
                const SDL_FRect btn{ctrl_x + 36.0f, ry + 5.0f, 168.0f, 32.0f};
                if (in_view(btn)) {
                    Stop s;
                    s.at = btn;
                    s.action = Action::Changed;
                    s.option = int(i);
                    s.option_delta = 1;
                    stops.push_back(s);
                }
            } else {
                const SDL_FRect prev_r{ctrl_x, ry + 4.0f, 34.0f, 34.0f};
                const SDL_FRect next_r{ctrl_x + 170.0f, ry + 4.0f, 34.0f, 34.0f};
                if (in_view(prev_r)) {
                    Stop sp;
                    sp.at = prev_r;
                    sp.action = Action::Changed;
                    sp.option = int(i);
                    sp.option_delta = -1;
                    stops.push_back(sp);
                    Stop sn;
                    sn.at = next_r;
                    sn.action = Action::Changed;
                    sn.option = int(i);
                    sn.option_delta = +1;
                    stops.push_back(sn);
                }
            }
            ry += kRowH;
        }

        // Controls extra: button to open the interactive Controller Mapping page
        if (view.has_controls && ((view.suite_settings && category_ == int(Category::Controls)) ||
                                  (!view.suite_settings && category_ == 0))) {
            const SDL_FRect btn{ctrl_x + 36.0f, ry + 5.0f, 168.0f, 32.0f};
            if (in_view(btn)) {
                Stop s;
                s.at = btn;
                s.action = Action::OpenControllerMap;
                stops.push_back(s);
            }
            ry += kRowH;
        }

        // Games category actions
        if ((view.suite_settings && category_ == int(Category::Games)) ||
            (!view.suite_settings && category_ == 1)) {
            const struct {
                Action act;
                bool enabled;
            } rows[] = {
                {Action::ChangeRom, true},
                {Action::Rebuild, !view.rom_line.empty()},
                {Action::OpenFolder, true},
                {Action::Uninstall, !view.rom_line.empty()},
                {Action::ImportLegacy, has_games && view.games[size_t(std::clamp(view.selected_game, 0, int(view.games.size()) - 1))].can_import_legacy},
                {Action::Migrate, view.can_migrate},
            };
            for (const auto& row : rows) {
                if (row.act == Action::ImportLegacy && !row.enabled) continue;
                if (row.act == Action::Migrate && !row.enabled) continue;
                const SDL_FRect btn{ctrl_x + 36.0f, ry + 5.0f, 168.0f, 32.0f};
                if (in_view(btn)) {
                    Stop s;
                    s.at = btn;
                    s.action = row.act;
                    s.enabled = row.enabled;
                    stops.push_back(s);
                }
                ry += kRowH;
            }
        }

        // Advanced category extra buttons (Open folder, Report bug, Test states)
        if (view.suite_settings && category_ == int(Category::Advanced)) {
            const SDL_FRect fbtn{ctrl_x + 36.0f, ry + 5.0f, 168.0f, 32.0f};
            if (in_view(fbtn)) stops.push_back({fbtn, Action::OpenFolder});
            ry += kRowH;
            const SDL_FRect bbtn{ctrl_x + 36.0f, ry + 5.0f, 168.0f, 32.0f};
            if (in_view(bbtn)) stops.push_back({bbtn, Action::ReportBug});
            ry += kRowH;

            if (view.dev_enabled && !view.test_states.empty()) {
                ry += 28.0f;
                for (size_t t = 0; t < view.test_states.size(); t++) {
                    const SDL_FRect tbtn{ctrl_x + 36.0f, ry + 4.0f, 168.0f, 30.0f};
                    if (in_view(tbtn)) {
                        Stop s;
                        s.at = tbtn;
                        s.action = Action::LaunchTestState;
                        s.test_state = int(t);
                        stops.push_back(s);
                    }
                    ry += 38.0f;
                }
            }
        }

        // Restore defaults in pinned card footer
        if (view.suite_settings) {
            Stop rd;
            rd.at = {card_x + card_w - 172.0f, card_y + card_h - kFooterH + 10.0f, 152.0f, 32.0f};
            rd.action = Action::RestoreDefaults;
            stops.push_back(rd);
        }
    } else if (page_ == 2) {
        // About view: GitHub & Report Bug buttons on left card
        const float left_x = cx + 28.0f;
        const float left_w = (cw - 76.0f) * 0.5f;
        stops.push_back({{left_x + 24.0f, h_ - 134.0f, left_w - 48.0f, 38.0f}, Action::OpenGitHub});
        stops.push_back({{left_x + 24.0f, h_ - 88.0f, left_w - 48.0f, 38.0f}, Action::ReportBug});
    } else if (page_ == 3) {
        // Interactive Controller Mapping view
        const float px = cx + 24.0f;
        const float pw = w_ - px - 24.0f;
        stops.push_back({{w_ - 136.0f, 28.0f, 112.0f, 36.0f}, Action::CloseControllerMap});
        if (view.vehicle_pages) {  // On foot / Train / Boat, left of Back
            const char* names[3] = {"On foot", "Train", "Boat"};
            float mx = w_ - 136.0f - 12.0f - 3 * 92.0f;
            for (int m = 0; m < 3; m++) {
                Stop s;
                s.at = {mx, 32.0f, 86.0f, 28.0f};
                s.control_mode = m;
                s.text = names[m];
                stops.push_back(s);
                mx += 92.0f;
            }
        }

        const float card_y = 104.0f;
        const float card_h = h_ - card_y - 24.0f;
        const float left_w = std::min(500.0f, (pw - 18.0f) * 0.52f);
        const float right_x = px + left_w + 18.0f;
        const float right_w = pw - left_w - 18.0f;

        // Diagram clickable hotspots for each mapped physical pad button
        const float diag_x = px + 18.0f;
        const float diag_y = card_y + 46.0f;
        const float diag_w = left_w - 36.0f;
        const float diag_h = std::max(180.0f, card_h - 160.0f);
        const float gcx = diag_x + diag_w * 0.5f;
        const float gcy = diag_y + diag_h * 0.48f;
        const float sc = std::min(diag_w / 340.0f, diag_h / 210.0f);

        if (view.vehicle_pages && controls_mode_ > 0) {  // a vehicle's page: its reset, its actions down the right
            const ntr::VehicleSet set = ntr::VehicleSet(controls_mode_ - 1);
            Stop rs;
            rs.at = {px + 18.0f, card_y + card_h - 46.0f, left_w - 36.0f, 30.0f};
            rs.control_preset = 4;
            stops.push_back(rs);
            const float row_h = std::clamp((card_h - 52.0f) / 14.0f, 26.0f, 34.0f);
            const float btn_w = std::min(210.0f, right_w * 0.56f);
            const float btn_x = right_x + right_w - btn_w - 18.0f;
            float ry = card_y + 42.0f;
            for (int a = 0; a < ntr::vehicle_action_count(set); a++) {
                Stop s;
                s.at = {btn_x, ry + 2.0f, btn_w, row_h - 4.0f};
                s.control_action = a;
                stops.push_back(s);
                ry += row_h;
            }
            return stops;
        }
        auto add_pad_spot = [&](int pad_b, SDL_FRect r) {
            const int ds = ntr::ds_of_pad(view.buttons, pad_b);
            if (ds < 0) return;
            Stop s;
            s.at = r;
            s.control_ds = ds;
            stops.push_back(s);
        };
        add_pad_spot(ntr::kPadLeftShoulder, {gcx - 118 * sc, gcy - 86 * sc, 56 * sc, 20 * sc});
        add_pad_spot(ntr::kPadRightShoulder, {gcx + 62 * sc, gcy - 86 * sc, 56 * sc, 20 * sc});
        add_pad_spot(ntr::kPadBack, {gcx - 36 * sc, gcy - 28 * sc, 26 * sc, 16 * sc});
        add_pad_spot(ntr::kPadStart, {gcx + 10 * sc, gcy - 28 * sc, 26 * sc, 16 * sc});
        const float dpx = gcx - 86 * sc, dpy = gcy - 18 * sc, dpr = 16 * sc;
        add_pad_spot(ntr::kPadUp, {dpx - 10 * sc, dpy - dpr - 10 * sc, 20 * sc, 20 * sc});
        add_pad_spot(ntr::kPadDown, {dpx - 10 * sc, dpy + dpr - 10 * sc, 20 * sc, 20 * sc});
        add_pad_spot(ntr::kPadLeft, {dpx - dpr - 10 * sc, dpy - 10 * sc, 20 * sc, 20 * sc});
        add_pad_spot(ntr::kPadRight, {dpx + dpr - 10 * sc, dpy - 10 * sc, 20 * sc, 20 * sc});
        const float fcx = gcx + 86 * sc, fcy = gcy - 18 * sc, fcr = 22 * sc, fbr = 12 * sc;
        add_pad_spot(ntr::kPadNorth, {fcx - fbr, fcy - fcr - fbr, fbr * 2, fbr * 2});
        add_pad_spot(ntr::kPadSouth, {fcx - fbr, fcy + fcr - fbr, fbr * 2, fbr * 2});
        add_pad_spot(ntr::kPadWest, {fcx - fcr - fbr, fcy - fbr, fbr * 2, fbr * 2});
        add_pad_spot(ntr::kPadEast, {fcx + fcr - fbr, fcy - fbr, fbr * 2, fbr * 2});

        // 4 preset buttons at the bottom of left card
        const float pbw = (left_w - 36.0f - 18.0f) / 4.0f;
        const float pby = card_y + card_h - 46.0f;
        for (int p = 0; p < 4; p++) {
            Stop s;
            s.at = {px + 18.0f + p * (pbw + 6.0f), pby, pbw, 30.0f};
            s.control_preset = p;
            stops.push_back(s);
        }

        // 12 DS button rows + 2 extra key rows on right card
        const float row_h = std::clamp((card_h - 52.0f) / 14.0f, 26.0f, 34.0f);
        float ry = card_y + 42.0f;
        const float btn_w = std::min(210.0f, right_w * 0.56f);
        const float btn_x = right_x + right_w - btn_w - 18.0f;
        for (int ds = 0; ds < ntr::kDsButtons; ds++) {
            Stop s;
            s.at = {btn_x, ry + 2.0f, btn_w, row_h - 4.0f};
            s.control_ds = ds;
            stops.push_back(s);
            ry += row_h;
        }
        for (int ex = 0; ex < 2; ex++) {
            Stop s;
            s.at = {btn_x, ry + 2.0f, btn_w, row_h - 4.0f};
            s.control_extra = ex;
            stops.push_back(s);
            ry += row_h;
        }
    }

    return stops;
}

// ---- Drawing ----------------------------------------------------------------------------------------------------

void Window::draw_background(const View& view) {
    SDL_SetRenderDrawColor(renderer_, R(kBg), G(kBg), B(kBg), 255);
    SDL_RenderClear(renderer_);
    const uint32_t acc = active_accent(view);
    gradient({kSidebarW, 0, w_ - kSidebarW, h_}, acc, 16, kBg, 0);
    if (page_ == 0) {
        glow(kSidebarW + (w_ - kSidebarW) * 0.5f, h_ * 0.42f, 300.0f, acc, 36);
    }
}

void Window::draw_sidebar(const View& view, const std::vector<Stop>& stops, uint32_t accent) {
    const SDL_FRect rail{0, 0, kSidebarW, h_};
    round_rect(rail, 0, kRailBg, 255);
    SDL_SetRenderDrawColor(renderer_, R(kBorder), G(kBorder), B(kBorder), 255);
    SDL_RenderLine(renderer_, kSidebarW - 1, 0, kSidebarW - 1, h_);

    // Brand header
    float bx = 18.0f;
    if (SDL_Texture* ico = ensure_png_texture(view.suite_icon_png, view.suite_icon_png_size)) {
        const SDL_FRect dst{18.0f, 20.0f, 30.0f, 30.0f};
        SDL_RenderTexture(renderer_, ico, nullptr, &dst);
        bx = 56.0f;
    }
    text(bx, 24.0f, view.app_name.empty() ? "Phantom Tracks" : view.app_name, kButton, kText);

    if (!view.games.empty()) {
        text(20.0f, 84.0f, "GAMES", kSmall, kDim);
    }

    for (size_t i = 0; i < stops.size(); i++) {
        const auto& s = stops[i];
        if (s.at.x >= kSidebarW) continue;
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        const bool is_game = s.rail_game >= 0 && size_t(s.rail_game) < view.games.size();
        const bool is_nav = s.rail_page >= 0 && !is_game;
        const bool active = (is_game && page_ == 0 && s.rail_game == view.selected_game) ||
                            (is_nav && page_ == s.rail_page);

        if (s.action == Action::OpenGitHub || s.action == Action::ReportBug) {
            if (hot) round_rect(s.at, 6, kCardHover, 255);
            const char* lbl = s.action == Action::OpenGitHub ? "GitHub" : "Report Bug";
            const float tw = text_width(lbl, kNote);
            text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + 6.0f, lbl, kNote, hot ? kText : kMuted);
            continue;
        }

        if (active) {
            round_rect(s.at, 8, kCardBg, 255);
            const uint32_t bar_c = is_game ? view.games[size_t(s.rail_game)].accent : accent;
            round_rect({s.at.x + 2, s.at.y + 8, 3, s.at.h - 16}, 2, bar_c, 255);
        } else if (hot) {
            round_rect(s.at, 8, kCardHover, 200);
        }

        if (is_game) {
            const auto& g = view.games[size_t(s.rail_game)];
            text(s.at.x + 14.0f, s.at.y + 8.0f, fit(g.title, kBody, s.at.w - 30.0f), kBody,
                 active ? kText : kMuted);
            const uint32_t dot = g.can_play ? kGood : g.installed ? kWarn : kDim;
            round_rect({s.at.x + s.at.w - 14.0f, s.at.y + 19.0f, 7.0f, 7.0f}, 4, dot, 255);
            text(s.at.x + 14.0f, s.at.y + 27.0f, g.can_play ? "Ready" : g.installed ? "Needs build" : "ROM required",
                 kSmall, g.can_play ? kGood : kDim);
        } else if (s.rail_page == 0) {
            text(s.at.x + 14.0f, s.at.y + 13.0f, fit(view.title, kBody, s.at.w - 24.0f), kBody, active ? kText : kMuted);
        } else if (s.rail_page == 1) {
            text(s.at.x + 14.0f, s.at.y + 11.0f, "Settings", kBody, active ? kText : kMuted);
        } else if (s.rail_page == 2) {
            text(s.at.x + 14.0f, s.at.y + 11.0f, "About", kBody, active ? kText : kMuted);
        } else if (s.action == Action::Quit) {
            text(s.at.x + 14.0f, s.at.y + 11.0f, "Quit", kBody, hot ? kText : kMuted);
        }
    }
}

void Window::draw_hero(const View& view, const std::vector<Stop>& stops, uint32_t accent) {
    const float cx = kSidebarW;
    const float cw = w_ - kSidebarW;

    // Cover art in center
    const unsigned char* cover_ptr = nullptr;
    size_t cover_sz = 0;
    if (!view.games.empty()) {
        const auto& g = view.games[size_t(std::clamp(view.selected_game, 0, int(view.games.size()) - 1))];
        cover_ptr = g.cover_png;
        cover_sz = g.cover_png_size;
    }
    int img_w = 0, img_h = 0;
    if (SDL_Texture* cov = ensure_png_texture(cover_ptr, cover_sz, &img_w, &img_h); cov && img_w > 0 && img_h > 0) {
        const float max_w = std::min(420.0f, cw - 96.0f);
        const float max_h = std::min(300.0f, h_ - 240.0f);
        const float sc = std::min(max_w / float(img_w), max_h / float(img_h));
        const float dw = img_w * sc, dh = img_h * sc;
        const SDL_FRect dst{cx + (cw - dw) * 0.5f, 64.0f + (max_h - dh) * 0.5f, dw, dh};
        round_rect({dst.x - 4, dst.y + 6, dst.w + 8, dst.h + 4}, 14, 0x000000, 110);
        SDL_RenderTexture(renderer_, cov, nullptr, &dst);
    } else {
        text(cx + 48.0f, 160.0f, view.title, kTitle, kText);
    }

    // Top-right update pill
    for (size_t i = 0; i < stops.size(); i++) {
        const auto& s = stops[i];
        if (s.action == Action::DownloadUpdate || s.action == Action::ApplyUpdate) {
            const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
            round_rect(s.at, 17, kCardBg, 240);
            round_border(s.at, 17, accent, hot ? 255 : 160);
            if (view.update_downloading) {
                round_rect({s.at.x + 2, s.at.y + s.at.h - 4, (s.at.w - 4) * std::clamp(view.update_progress, 0.0f, 1.0f), 3},
                           2, accent, 255);
            }
            const std::string lbl = view.update_ready ? "Restart to Update"
                                  : view.update_downloading ? "Downloading update..."
                                                            : fit(view.update_banner, kNote, s.at.w - 24.0f);
            text(s.at.x + 14.0f, s.at.y + 9.0f, lbl, kNote, accent);
        }
    }

    // Bottom-left status pill + title + subtitle
    const float lx = cx + 32.0f;
    const std::string status_txt = view.can_play ? "Ready" : !view.rom_line.empty() ? "Needs build" : "ROM required";
    const uint32_t status_c = view.can_play ? kGood : !view.rom_line.empty() ? kWarn : kMuted;
    const float pill_w = text_width(status_txt, kSmall) + 28.0f;
    const SDL_FRect pill{lx, h_ - 156.0f, pill_w, 24.0f};
    round_rect(pill, 12, kCardBg, 235);
    round_border(pill, 12, kBorder, 255);
    round_rect({pill.x + 10.0f, pill.y + 8.0f, 8.0f, 8.0f}, 4, status_c, 255);
    text(pill.x + 22.0f, pill.y + 5.0f, status_txt, kSmall, status_c);

    text(lx, h_ - 124.0f, fit(view.title, kHeading, cw - 410.0f), kHeading, kText);
    const std::string desc = !view.subtitle.empty() ? view.subtitle : view.series;
    text(lx, h_ - 90.0f, fit(desc, kNote, cw - 410.0f), kNote, kMuted);
    const std::string foot = !view.resume_time.empty()
                                 ? ("Last played " + view.resume_time)
                                 : (!view.rom_line.empty() ? view.rom_line : "Drop a .nds ROM here or click Choose ROM");
    text(lx, h_ - 68.0f, fit(foot, kSmall, cw - 410.0f), kSmall, kDim);

    // Bottom-right CTAs
    for (size_t i = 0; i < stops.size(); i++) {
        const auto& s = stops[i];
        if (s.at.x < cx || s.at.y < h_ - 100.0f) continue;
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        if (s.primary) {
            round_rect(s.at, 10, accent, hot ? 255 : 230);
            const float tw = text_width(s.text, kButton);
            text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + 11.0f, s.text, kButton, kInk);
        } else {
            round_rect(s.at, 10, hot ? kCardHover : kCardBg, 240);
            round_border(s.at, 10, kBorder, 255);
            const float tw = text_width(s.text, kBody);
            text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + 13.0f, s.text, kBody, kText);
        }
    }
}

void Window::draw_controls_extra(const View& view, const std::vector<Stop>& stops, const SDL_FRect& card,
                                 float y, uint32_t accent) {
    const float lx = card.x + 20.0f;
    const auto pl = ntr::pad_layout(view.buttons);
    const auto kl = ntr::key_layout(view.buttons);
    const char* p_str = pl == ntr::PadLayout::Nintendo ? "Nintendo Pad" : (pl == ntr::PadLayout::Xbox ? "Xbox Pad" : "Custom Pad");
    const char* k_str = kl == ntr::KeyLayout::Default ? "Default Keys" : (kl == ntr::KeyLayout::Wasd ? "WASD Keys" : "Custom Keys");
    text(lx, y + 5.0f, "Controller mapping", kBody, kText);
    text(lx, y + 24.0f, std::string(p_str) + "  •  " + k_str + "  —  Visual pad & key mapper", kSmall, kMuted);
    for (size_t i = 0; i < stops.size(); i++) {
        if (stops[i].action != Action::OpenControllerMap) continue;
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        round_rect(stops[i].at, 6, hot ? kCardHover : kBg, 255);
        round_border(stops[i].at, 6, accent, hot ? 255 : 160);
        const float tw = text_width("Configure...", kNote);
        text(stops[i].at.x + (stops[i].at.w - tw) * 0.5f, stops[i].at.y + 8.0f, "Configure...", kNote, accent);
    }
}

void Window::draw_controller_map(const View& view, const std::vector<Stop>& stops, uint32_t accent) {
    const float px = kSidebarW + 24.0f;
    const float pw = w_ - px - 24.0f;
    text(px, 26.0f, "Controller Mapping", kHeading, kText);

    std::string scope_name = "All games (shared)";
    if (view.suite_settings && view.settings_scope > 0 && size_t(view.settings_scope - 1) < view.games.size()) {
        scope_name = view.games[size_t(view.settings_scope - 1)].title;
    } else if (!view.suite_settings) {
        scope_name = view.title;
    }
    text(px, 62.0f,
         scope_name + "  •  Click a button or binding, then press any gamepad button or key (Esc to cancel)",
         kNote, kMuted);

    const bool vehicle = view.vehicle_pages && controls_mode_ > 0;
    const ntr::VehicleSet vset = ntr::VehicleSet(std::max(0, controls_mode_ - 1));
    const ntr::VehicleBinds& vbinds = view.vehicle_binds[size_t(vset)];
    // The page chips: On foot, Train, Boat
    for (size_t i = 0; i < stops.size(); i++) {
        const auto& s = stops[i];
        if (s.control_mode < 0) continue;
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        const bool on = s.control_mode == controls_mode_;
        round_rect(s.at, 14, on ? accent : (hot ? kCardHover : kCardBg), on ? 60 : 255);
        round_border(s.at, 14, on || hot ? accent : kBorder, 255);
        const float tw = text_width(s.text, kSmall);
        text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + 7.0f, s.text, kSmall, on ? accent : (hot ? kText : kMuted));
    }

    // Back button
    for (size_t i = 0; i < stops.size(); i++) {
        if (stops[i].action != Action::CloseControllerMap) continue;
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        round_rect(stops[i].at, 8, hot ? kCardHover : kCardBg, 255);
        round_border(stops[i].at, 8, hot ? accent : kBorder, 255);
        const float tw = text_width("Back", kBody);
        text(stops[i].at.x + (stops[i].at.w - tw) * 0.5f, stops[i].at.y + 8.0f, "Back", kBody, kText);
    }

    const float card_y = 104.0f;
    const float card_h = h_ - card_y - 24.0f;
    const float left_w = std::min(500.0f, (pw - 18.0f) * 0.52f);
    const float right_x = px + left_w + 18.0f;
    const float right_w = pw - left_w - 18.0f;

    // Left card: Interactive controller diagram + presets
    round_rect({px, card_y, left_w, card_h}, 12, kCardBg, 255);
    round_border({px, card_y, left_w, card_h}, 12, kBorder, 255);
    text(px + 18.0f, card_y + 14.0f, "INTERACTIVE GAMEPAD", kSmall, kDim);

    const auto pl = ntr::pad_layout(view.buttons);
    const auto kl = ntr::key_layout(view.buttons);
    const char* badge = pl == ntr::PadLayout::Nintendo ? "Nintendo" : (pl == ntr::PadLayout::Xbox ? "Xbox" : "Custom");
    const float btw = text_width(badge, kSmall);
    text(px + left_w - 18.0f - btw, card_y + 14.0f, badge, kSmall, accent);

    // Determine highlighted DS button (listening, hovered, or focused)
    int active_ds = listening_ds_;
    if (active_ds < 0) {
        const int idx = (hover_ >= 0 && size_t(hover_) < stops.size()) ? hover_
                      : (keys_ && focus_ >= 0 && size_t(focus_) < stops.size()) ? focus_ : -1;
        if (idx >= 0 && stops[size_t(idx)].control_ds >= 0) active_ds = stops[size_t(idx)].control_ds;
    }
    if (vehicle) {  // (a vehicle's page: the action listening, hovered or focused)
        int act = listening_action_;
        const int idx = (hover_ >= 0 && size_t(hover_) < stops.size()) ? hover_
                      : (keys_ && focus_ >= 0 && size_t(focus_) < stops.size()) ? focus_ : -1;
        if (act < 0 && idx >= 0) act = stops[size_t(idx)].control_action;
        active_ds = act >= 0 ? vbinds.ds[size_t(act)] : -1;
    }

    // Draw gamepad geometry
    const float diag_x = px + 18.0f;
    const float diag_y = card_y + 46.0f;
    const float diag_w = left_w - 36.0f;
    const float diag_h = std::max(180.0f, card_h - 160.0f);
    const float gcx = diag_x + diag_w * 0.5f;
    const float gcy = diag_y + diag_h * 0.48f;
    const float sc = std::min(diag_w / 340.0f, diag_h / 210.0f);

    // Grips + main shell
    round_rect({gcx - 134 * sc, gcy - 18 * sc, 64 * sc, 108 * sc}, 26 * sc, kBg, 255);
    round_border({gcx - 134 * sc, gcy - 18 * sc, 64 * sc, 108 * sc}, 26 * sc, kBorder, 255);
    round_rect({gcx + 70 * sc, gcy - 18 * sc, 64 * sc, 108 * sc}, 26 * sc, kBg, 255);
    round_border({gcx + 70 * sc, gcy - 18 * sc, 64 * sc, 108 * sc}, 26 * sc, kBorder, 255);
    round_rect({gcx - 136 * sc, gcy - 66 * sc, 272 * sc, 118 * sc}, 46 * sc, kBg, 255);
    round_border({gcx - 136 * sc, gcy - 66 * sc, 272 * sc, 118 * sc}, 46 * sc, kBorder, 255);

    auto ds_short = [](int ds) -> const char* {
        static const char* const kShort[ntr::kDsButtons] = {"A", "B", "X", "Y", "L", "R", "St", "Se", "^", "v", "<", ">"};
        return (ds >= 0 && ds < ntr::kDsButtons) ? kShort[ds] : "";
    };

    auto draw_pad_rect = [&](int pad_b, const SDL_FRect& r, float rad, const char* fallback) {
        const int ds = ntr::ds_of_pad(view.buttons, pad_b);
        const bool hi = (ds >= 0 && ds == active_ds);
        round_rect(r, rad, hi ? accent : kCardBg, hi ? 65 : 255);
        round_border(r, rad, hi ? accent : (ds >= 0 ? kMuted : kBorder), 255);
        // (a vehicle's page: the action on the button, the rest dimmed)
        const int act = vehicle ? ntr::vehicle_action_of(vbinds, vset, ds) : -1;
        const char* lbl = vehicle ? (act >= 0 ? ntr::vehicle_action(vset, act).short_label : fallback)
                                  : ds >= 0 ? ds_short(ds) : fallback;
        const bool lit = vehicle ? act >= 0 : ds >= 0;
        const float tw = text_width(lbl, kSmall);
        text(r.x + (r.w - tw) * 0.5f, r.y + (r.h - 12.0f) * 0.5f, lbl, kSmall, hi ? accent : (lit ? kText : kDim));
    };

    // Bumpers (LB / RB)
    draw_pad_rect(ntr::kPadLeftShoulder, {gcx - 118 * sc, gcy - 86 * sc, 56 * sc, 20 * sc}, 8 * sc, "LB");
    draw_pad_rect(ntr::kPadRightShoulder, {gcx + 62 * sc, gcy - 86 * sc, 56 * sc, 20 * sc}, 8 * sc, "RB");

    // Back / Start
    draw_pad_rect(ntr::kPadBack, {gcx - 36 * sc, gcy - 28 * sc, 26 * sc, 16 * sc}, 6 * sc, "-");
    draw_pad_rect(ntr::kPadStart, {gcx + 10 * sc, gcy - 28 * sc, 26 * sc, 16 * sc}, 6 * sc, "+");

    // D-Pad cross
    const float dpx = gcx - 86 * sc, dpy = gcy - 18 * sc, dpr = 16 * sc;
    round_rect({dpx - 11 * sc, dpy - dpr - 11 * sc, 22 * sc, (dpr + 11 * sc) * 2.0f}, 5 * sc, kCardHover, 255);
    round_rect({dpx - dpr - 11 * sc, dpy - 11 * sc, (dpr + 11 * sc) * 2.0f, 22 * sc}, 5 * sc, kCardHover, 255);
    draw_pad_rect(ntr::kPadUp, {dpx - 10 * sc, dpy - dpr - 10 * sc, 20 * sc, 20 * sc}, 4 * sc, "^");
    draw_pad_rect(ntr::kPadDown, {dpx - 10 * sc, dpy + dpr - 10 * sc, 20 * sc, 20 * sc}, 4 * sc, "v");
    draw_pad_rect(ntr::kPadLeft, {dpx - dpr - 10 * sc, dpy - 10 * sc, 20 * sc, 20 * sc}, 4 * sc, "<");
    draw_pad_rect(ntr::kPadRight, {dpx + dpr - 10 * sc, dpy - 10 * sc, 20 * sc, 20 * sc}, 4 * sc, ">");

    // Left & Right Thumbsticks (L3 / R3)
    const float lsx = gcx - 42 * sc, lsy = gcy + 24 * sc, sr = 20 * sc;
    const float rsx = gcx + 42 * sc, rsy = gcy + 24 * sc;
    round_rect({lsx - sr, lsy - sr, sr * 2, sr * 2}, sr, kCardBg, 255);
    round_border({lsx - sr, lsy - sr, sr * 2, sr * 2}, sr, kBorder, 255);
    round_rect({rsx - sr, rsy - sr, sr * 2, sr * 2}, sr, kCardBg, 255);
    round_border({rsx - sr, rsy - sr, sr * 2, sr * 2}, sr, kBorder, 255);
    text(lsx - text_width("L3", kSmall) * 0.5f, lsy - 6.0f, "L3", kSmall, kDim);
    text(rsx - text_width("R3", kSmall) * 0.5f, rsy - 6.0f, "R3", kSmall, kDim);

    // Face buttons (N, S, W, E)
    const float fcx = gcx + 86 * sc, fcy = gcy - 18 * sc, fcr = 22 * sc, fbr = 12 * sc;
    draw_pad_rect(ntr::kPadNorth, {fcx - fbr, fcy - fcr - fbr, fbr * 2, fbr * 2}, fbr, "N");
    draw_pad_rect(ntr::kPadSouth, {fcx - fbr, fcy + fcr - fbr, fbr * 2, fbr * 2}, fbr, "S");
    draw_pad_rect(ntr::kPadWest, {fcx - fcr - fbr, fcy - fbr, fbr * 2, fbr * 2}, fbr, "W");
    draw_pad_rect(ntr::kPadEast, {fcx + fcr - fbr, fcy - fbr, fbr * 2, fbr * 2}, fbr, "E");

    // Legend & Presets at bottom of left card
    const char* stick_note = !vehicle ? "L3: Swap screens   •   R3: Mic blow"
                             : vset == ntr::VehicleSet::Train ? "LT / RT: Lever   •   R stick / RMB: Look   •   A: Tap"
                                                              : "L stick: Steer   •   R stick / RMB: Camera   •   A: Cannon";
    text(px + (left_w - text_width(stick_note, kSmall)) * 0.5f, card_y + card_h - 76.0f, stick_note, kSmall, kDim);

    const char* preset_lbls[4] = {"Nintendo Pad", "Xbox Pad", "Default Keys", "WASD Keys"};
    const bool preset_active[4] = {
        pl == ntr::PadLayout::Nintendo,
        pl == ntr::PadLayout::Xbox,
        kl == ntr::KeyLayout::Default,
        kl == ntr::KeyLayout::Wasd,
    };
    for (size_t i = 0; i < stops.size(); i++) {
        const auto& s = stops[i];
        if (s.control_preset < 0) continue;
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        if (s.control_preset == 4) {  // (a vehicle's page: its defaults)
            const char* rl = vset == ntr::VehicleSet::Train ? "Reset train buttons" : "Reset ship buttons";
            round_rect(s.at, 6, hot ? kCardHover : kBg, 255);
            round_border(s.at, 6, hot ? accent : kBorder, 255);
            text(s.at.x + (s.at.w - text_width(rl, kSmall)) * 0.5f, s.at.y + 8.0f, rl, kSmall, hot ? kText : kMuted);
            continue;
        }
        const bool act = preset_active[s.control_preset];
        round_rect(s.at, 6, act ? accent : (hot ? kCardHover : kBg), act ? 35 : 255);
        round_border(s.at, 6, act ? accent : kBorder, 255);
        const char* lbl = preset_lbls[s.control_preset];
        const float tw = text_width(lbl, kSmall);
        text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + 8.0f, lbl, kSmall, act ? accent : (hot ? kText : kMuted));
    }

    if (vehicle) {  // Right card: the vehicle's actions, each a DS button (its controller button and key)
        round_rect({right_x, card_y, right_w, card_h}, 12, kCardBg, 255);
        round_border({right_x, card_y, right_w, card_h}, 12, kBorder, 255);
        text(right_x + 18.0f, card_y + 14.0f, vset == ntr::VehicleSet::Train ? "ON THE TRAIN" : "ON THE SHIP (CONTROLS TO COME)",
             kSmall, kDim);
        const float row_h = std::clamp((card_h - 52.0f) / 14.0f, 26.0f, 34.0f);
        float ry = card_y + 42.0f;
        for (int a = 0; a < ntr::vehicle_action_count(vset); a++) {
            const bool listening = listening_action_ == a;
            text(right_x + 18.0f, ry + (row_h - 15.0f) * 0.5f, ntr::vehicle_action(vset, a).label, kBody,
                 listening ? accent : kText);
            for (size_t i = 0; i < stops.size(); i++) {
                const auto& s = stops[i];
                if (s.control_action != a) continue;
                const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
                round_rect(s.at, 6, listening ? accent : (hot ? kCardHover : kBg), listening ? 40 : 255);
                round_border(s.at, 6, listening ? accent : kBorder, 255);
                const int ds = vbinds.ds[size_t(a)];
                const std::string lbl =
                    listening ? (listen_note_.empty() ? std::string("Press button or key...") : listen_note_)
                    : ds < 0  ? std::string("(none)")
                              : std::string(ntr::pad_short(view.buttons.pad[size_t(ds)])) + "  /  " +
                                    key_label(view.buttons.key[size_t(ds)]);
                const std::string flbl = fit(lbl, kNote, s.at.w - 12.0f);
                const float tw = text_width(flbl, kNote);
                text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + (s.at.h - 14.0f) * 0.5f, flbl, kNote,
                     listening ? accent : kText);
            }
            ry += row_h;
        }
        ry += 8.0f;
        const char* notes[] = {"While driving these buttons are the vehicle's;", "the rest work as on foot.",
                               "Each is a DS button: its controller button and", "key are the ones On foot gives it."};
        for (const char* n : notes) {
            text(right_x + 18.0f, ry, fit(n, kSmall, right_w - 36.0f), kSmall, kMuted);
            ry += 18.0f;
        }
        return;
    }

    // Right card: 12 DS button rows + 2 extra key rows
    round_rect({right_x, card_y, right_w, card_h}, 12, kCardBg, 255);
    round_border({right_x, card_y, right_w, card_h}, 12, kBorder, 255);
    text(right_x + 18.0f, card_y + 14.0f, "BUTTON & KEY BINDINGS", kSmall, kDim);

    const float row_h = std::clamp((card_h - 52.0f) / 14.0f, 26.0f, 34.0f);
    float ry = card_y + 42.0f;
    for (int ds = 0; ds < ntr::kDsButtons; ds++) {
        const bool listening = (listening_ds_ == ds);
        text(right_x + 18.0f, ry + (row_h - 15.0f) * 0.5f, ntr::kDsButtonNames[ds], kBody, listening ? accent : kText);
        for (size_t i = 0; i < stops.size(); i++) {
            const auto& s = stops[i];
            if (s.control_ds != ds || s.at.x < right_x) continue;
            const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
            round_rect(s.at, 6, listening ? accent : (hot ? kCardHover : kBg), listening ? 40 : 255);
            round_border(s.at, 6, listening ? accent : kBorder, 255);
            const std::string lbl = listening
                                        ? "Press button or key..."
                                        : (std::string(ntr::pad_short(view.buttons.pad[size_t(ds)])) + "  /  " +
                                           key_label(view.buttons.key[size_t(ds)]));
            const std::string flbl = fit(lbl, kNote, s.at.w - 12.0f);
            const float tw = text_width(flbl, kNote);
            text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + (s.at.h - 14.0f) * 0.5f, flbl, kNote,
                 listening ? accent : kText);
        }
        ry += row_h;
    }

    const char* extra_names[2] = {"Mic blow key", "Lid close key"};
    const int extra_vals[2] = {view.buttons.blow_key, view.buttons.lid_key};
    for (int ex = 0; ex < 2; ex++) {
        const bool listening = (listening_extra_ == ex);
        text(right_x + 18.0f, ry + (row_h - 15.0f) * 0.5f, extra_names[ex], kBody, listening ? accent : kText);
        for (size_t i = 0; i < stops.size(); i++) {
            const auto& s = stops[i];
            if (s.control_extra != ex) continue;
            const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
            round_rect(s.at, 6, listening ? accent : (hot ? kCardHover : kBg), listening ? 40 : 255);
            round_border(s.at, 6, listening ? accent : kBorder, 255);
            const std::string lbl = listening ? "Press key..." : key_label(extra_vals[ex]);
            const float tw = text_width(lbl, kNote);
            text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + (s.at.h - 14.0f) * 0.5f, lbl, kNote,
                 listening ? accent : kText);
        }
        ry += row_h;
    }
}

void Window::draw_settings(const View& view, const std::vector<Stop>& stops, uint32_t accent) {
    const float cx = kSidebarW + 24.0f;
    text(cx, 26.0f, "Settings", kHeading, kText);

    std::string scope_name = "All games (shared)";
    if (view.suite_settings && category_ <= int(Category::Game) && view.settings_scope > 0 &&
        size_t(view.settings_scope - 1) < view.games.size()) {
        scope_name = view.games[size_t(view.settings_scope - 1)].title;
    } else if (!view.suite_settings || category_ > int(Category::Game)) {
        scope_name = (category_ == int(Category::Launcher)) ? "Launcher preferences"
                   : (category_ == int(Category::Games) || category_ == int(Category::Advanced))
                       ? view.title
                       : "All games (shared)";
    }
    text(cx, 62.0f, "Applies to " + scope_name + ". Changes are saved automatically.", kNote, kMuted);

    // Left category rail
    const int num_cats = view.suite_settings ? int(Category::Count) : 2;
    for (size_t i = 0; i < stops.size(); i++) {
        const auto& s = stops[i];
        if (s.category < 0 || s.category >= num_cats) continue;
        const bool active = (s.category == category_);
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        if (active) {
            round_rect(s.at, 8, kCardBg, 255);
            round_rect({s.at.x + 2, s.at.y + 8, 3, s.at.h - 16}, 2, accent, 255);
        } else if (hot) {
            round_rect(s.at, 8, kCardHover, 200);
        }
        const char* cname = view.suite_settings ? kCatNames[s.category] : (s.category == 0 ? "Display" : "Game files");
        text(s.at.x + 14.0f, s.at.y + 10.0f, cname, kBody, active ? kText : kMuted);
    }

    // Right rounded settings card
    const float card_x = cx + kCatW + 20.0f;
    const float card_y = 104.0f;
    const float card_w = w_ - card_x - 24.0f;
    const float card_h = h_ - card_y - 24.0f;
    const SDL_FRect card{card_x, card_y, card_w, card_h};
    round_rect(card, 12, kCardBg, 255);
    round_border(card, 12, kBorder, 255);

    const char* hdr_name = view.suite_settings ? kCatNames[category_] : (category_ == 0 ? "Display" : "Game files");
    const char* hdr_desc = view.suite_settings ? kCatDescs[category_] : "Game settings and ROM management.";
    text(card_x + 20.0f, card_y + 14.0f, hdr_name, kButton, kText);
    text(card_x + 20.0f, card_y + 38.0f, fit(hdr_desc, kSmall, card_w - 40.0f), kSmall, kMuted);

    const float body_top = card_y + 62.0f;
    const float body_bot = card_y + card_h - kFooterH;
    SDL_SetRenderDrawColor(renderer_, R(kBorder), G(kBorder), B(kBorder), 255);
    SDL_RenderLine(renderer_, card_x, body_top, card_x + card_w, body_top);
    SDL_RenderLine(renderer_, card_x, body_bot, card_x + card_w, body_bot);

    // Clip scrollable body
    const SDL_Rect clip{int(card_x + 1), int(body_top + 1), int(card_w - 2), int(body_bot - body_top - 2)};
    SDL_SetRenderClipRect(renderer_, &clip);

    float ry = body_top + 8.0f - scroll_y_;
    const float ctrl_x = card_x + card_w - 224.0f;

    auto draw_stepper = [&](const std::string& val, int dots, int active_dot, int opt_idx, int scope_mode) {
        for (size_t i = 0; i < stops.size(); i++) {
            const auto& s = stops[i];
            const bool match = scope_mode ? (s.action == Action::ChangeScope) : (s.option == opt_idx);
            if (!match) continue;
            const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
            if (hot) round_rect(s.at, 6, kCardHover, 255);
            const char* arrow = (s.scope_delta < 0 || s.option_delta < 0) ? "<" : ">";
            const float aw = text_width(arrow, kButton);
            text(s.at.x + (s.at.w - aw) * 0.5f, s.at.y + 6.0f, arrow, kButton, hot ? accent : kMuted);
        }
        const std::string fval = fit(val, kBody, 128.0f);
        const float vw = text_width(fval, kBody);
        text(ctrl_x + 36.0f + (132.0f - vw) * 0.5f, ry + 8.0f, fval, kBody, kText);
        if (dots > 1 && dots <= 8) {
            const float total_w = dots * 8.0f - 3.0f;
            const float dx0 = ctrl_x + 36.0f + (132.0f - total_w) * 0.5f;
            for (int d = 0; d < dots; d++) {
                round_rect({dx0 + d * 8.0f, ry + 32.0f, 5.0f, 5.0f}, 3, d == active_dot ? accent : kDim, 255);
            }
        }
    };

    if (view.suite_settings && category_ <= int(Category::Game)) {
        text(card_x + 20.0f, ry + 11.0f, "Game", kBody, kText);
        draw_stepper(scope_name, int(view.games.size()) + 1, view.settings_scope, -1, 1);
        ry += kRowH + 4.0f;
    }

    for (size_t i = 0; i < view.options.size(); i++) {
        const auto& opt = view.options[i];
        if (view.suite_settings && opt.category != category_) continue;
        if (!view.suite_settings && category_ == 1) continue;

        text(card_x + 20.0f, ry + (opt.sublabel.empty() ? 11.0f : 5.0f), opt.label, kBody, kText);
        if (!opt.sublabel.empty()) {
            text(card_x + 20.0f, ry + 24.0f, fit(opt.sublabel, kSmall, ctrl_x - card_x - 32.0f), kSmall, kMuted);
        }

        if (opt.kind == Option::Kind::Toggle) {
            const bool on = (opt.chosen != 0);
            for (size_t si = 0; si < stops.size(); si++) {
                if (stops[si].option != int(i)) continue;
                const bool hot = int(si) == hover_ || (keys_ && int(si) == focus_);
                round_rect(stops[si].at, 13, on ? accent : kBorder, hot ? 255 : 220);
                const float kx = on ? (stops[si].at.x + stops[si].at.w - 22.0f) : (stops[si].at.x + 4.0f);
                round_rect({kx, stops[si].at.y + 4.0f, 18.0f, 18.0f}, 9, kText, 255);
            }
        } else if (opt.kind == Option::Kind::Action) {
            for (size_t si = 0; si < stops.size(); si++) {
                if (stops[si].option != int(i)) continue;
                const bool hot = int(si) == hover_ || (keys_ && int(si) == focus_);
                round_rect(stops[si].at, 6, hot ? kCardHover : kBg, 255);
                round_border(stops[si].at, 6, accent, hot ? 255 : 160);
                const std::string lbl = opt.choices.empty() ? "Run" : opt.choices[0];
                const float tw = text_width(lbl, kNote);
                text(stops[si].at.x + (stops[si].at.w - tw) * 0.5f, stops[si].at.y + 8.0f, lbl, kNote, accent);
            }
        } else {
            const std::string val = (opt.chosen >= 0 && size_t(opt.chosen) < opt.choices.size())
                                        ? opt.choices[size_t(opt.chosen)]
                                        : "";
            draw_stepper(val, int(opt.choices.size()), opt.chosen, int(i), 0);
        }
        ry += kRowH;
    }

    if (view.has_controls && ((view.suite_settings && category_ == int(Category::Controls)) ||
                              (!view.suite_settings && category_ == 0))) {
        draw_controls_extra(view, stops, card, ry, accent);
        ry += kRowH;
    }

    if ((view.suite_settings && category_ == int(Category::Games)) ||
        (!view.suite_settings && category_ == 1)) {
        auto draw_action_row = [&](const char* lbl, const std::string& sub, Action act, const char* btn_txt) {
            text(card_x + 20.0f, ry + (sub.empty() ? 11.0f : 5.0f), lbl, kBody, kText);
            if (!sub.empty()) text(card_x + 20.0f, ry + 24.0f, fit(sub, kSmall, ctrl_x - card_x - 32.0f), kSmall, kMuted);
            for (size_t si = 0; si < stops.size(); si++) {
                if (stops[si].action != act) continue;
                const bool hot = int(si) == hover_ || (keys_ && int(si) == focus_);
                round_rect(stops[si].at, 6, hot ? kCardHover : kBg, 255);
                round_border(stops[si].at, 6, stops[si].enabled ? kBorder : kDim, 255);
                const float tw = text_width(btn_txt, kNote);
                text(stops[si].at.x + (stops[si].at.w - tw) * 0.5f, stops[si].at.y + 8.0f, btn_txt, kNote,
                     stops[si].enabled ? kText : kDim);
            }
            ry += kRowH;
        };
        const bool has_rom = !view.rom_line.empty();
        draw_action_row("Game ROM", has_rom ? view.rom_line : "No ROM installed yet", Action::ChangeRom,
                        has_rom ? "Change ROM..." : "Choose ROM...");
        draw_action_row("Built game", view.game_line, Action::Rebuild, "Rebuild");
        draw_action_row("Data folder", view.data_dir, Action::OpenFolder, "Open folder");
        draw_action_row("Uninstall game", "Removes ROM and compiled binary; keeps saves", Action::Uninstall, "Uninstall");
        if (!view.games.empty() &&
            view.games[size_t(std::clamp(view.selected_game, 0, int(view.games.size()) - 1))].can_import_legacy) {
            draw_action_row("Import legacy saves",
                            view.games[size_t(std::clamp(view.selected_game, 0, int(view.games.size()) - 1))].legacy_import_line,
                            Action::ImportLegacy, "Import");
        }
        if (view.can_migrate) {
            draw_action_row("Migrate old save states", view.migrate_line, Action::Migrate, "Migrate");
        }
    }

    if (view.suite_settings && category_ == int(Category::Advanced)) {
        auto draw_adv_btn = [&](const char* lbl, const std::string& sub, Action act, const char* btn_txt) {
            text(card_x + 20.0f, ry + 5.0f, lbl, kBody, kText);
            text(card_x + 20.0f, ry + 24.0f, fit(sub, kSmall, ctrl_x - card_x - 32.0f), kSmall, kMuted);
            for (size_t si = 0; si < stops.size(); si++) {
                if (stops[si].action != act) continue;
                const bool hot = int(si) == hover_ || (keys_ && int(si) == focus_);
                round_rect(stops[si].at, 6, hot ? kCardHover : kBg, 255);
                round_border(stops[si].at, 6, kBorder, 255);
                const float tw = text_width(btn_txt, kNote);
                text(stops[si].at.x + (stops[si].at.w - tw) * 0.5f, stops[si].at.y + 8.0f, btn_txt, kNote, kText);
            }
            ry += kRowH;
        };
        draw_adv_btn("Data & logs folder", view.data_dir, Action::OpenFolder, "Open folder");
        draw_adv_btn("Report a bug", "Collect log & system info for GitHub Issues", Action::ReportBug, "Report Bug");

        if (view.dev_enabled && !view.test_states.empty()) {
            text(card_x + 20.0f, ry + 6.0f, "TEST STATES (LAUNCH WITH --DEV --LOAD-STATE)", kSmall, kDim);
            ry += 28.0f;
            for (size_t t = 0; t < view.test_states.size(); t++) {
                text(card_x + 20.0f, ry + 8.0f, fit(view.test_states[t], kNote, ctrl_x - card_x - 32.0f), kNote, kText);
                for (size_t si = 0; si < stops.size(); si++) {
                    if (stops[si].action == Action::LaunchTestState && stops[si].test_state == int(t)) {
                        const bool hot = int(si) == hover_ || (keys_ && int(si) == focus_);
                        round_rect(stops[si].at, 6, hot ? kCardHover : kBg, 255);
                        round_border(stops[si].at, 6, accent, hot ? 255 : 160);
                        const float tw = text_width("Launch", kNote);
                        text(stops[si].at.x + (stops[si].at.w - tw) * 0.5f, stops[si].at.y + 7.0f, "Launch", kNote, accent);
                    }
                }
                ry += 38.0f;
            }
        }
    }

    const float content_h = (ry + scroll_y_) - (body_top + 8.0f);
    const float view_h = body_bot - body_top - 12.0f;
    const_cast<Window*>(this)->max_scroll_ = std::max(0.0f, content_h - view_h);

    SDL_SetRenderClipRect(renderer_, nullptr);

    // Scrollbar indicator
    if (max_scroll_ > 1.0f) {
        const float bar_h = std::max(24.0f, view_h * (view_h / content_h));
        const float bar_y = body_top + 6.0f + (view_h - bar_h) * (scroll_y_ / max_scroll_);
        round_rect({card_x + card_w - 8.0f, bar_y, 4.0f, bar_h}, 2, kDim, 180);
    }

    // Pinned footer: Restore defaults
    if (view.suite_settings) {
        if (!view.launcher_update_status.empty() && category_ == int(Category::Launcher)) {
            text(card_x + 20.0f, body_bot + 17.0f, fit(view.launcher_update_status, kSmall, card_w - 210.0f), kSmall, kMuted);
        }
        for (size_t i = 0; i < stops.size(); i++) {
            if (stops[i].action != Action::RestoreDefaults) continue;
            const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
            round_rect(stops[i].at, 6, hot ? kCardHover : kBg, 255);
            round_border(stops[i].at, 6, kBorder, 255);
            const char* lbl = "Restore defaults";
            const float tw = text_width(lbl, kNote);
            text(stops[i].at.x + (stops[i].at.w - tw) * 0.5f, stops[i].at.y + 8.0f, lbl, kNote, hot ? kText : kMuted);
        }
    }
}

void Window::draw_about(const View& view, const std::vector<Stop>& stops, uint32_t accent) {
    const float cx = kSidebarW + 28.0f;
    const float cw = w_ - kSidebarW - 56.0f;
    text(cx, 26.0f, "About", kHeading, kText);
    text(cx, 60.0f, "Phantom Tracks unified DS static recompilation suite.", kNote, kMuted);

    const float col_w = (cw - 20.0f) * 0.5f;
    const float card_y = 104.0f;
    const float card_h = h_ - card_y - 28.0f;
    const SDL_FRect left{cx, card_y, col_w, card_h};
    const SDL_FRect right{cx + col_w + 20.0f, card_y, col_w, card_h};

    round_rect(left, 12, kCardBg, 255);
    round_border(left, 12, kBorder, 255);
    round_rect(right, 12, kCardBg, 255);
    round_border(right, 12, kBorder, 255);

    // Left card: Brand & ROM-free notice & Links
    float lx = left.x + 24.0f;
    float ly = left.y + 24.0f;
    if (SDL_Texture* ico = ensure_png_texture(view.suite_icon_png, view.suite_icon_png_size)) {
        const SDL_FRect dst{lx, ly, 48.0f, 48.0f};
        SDL_RenderTexture(renderer_, ico, nullptr, &dst);
        text(lx + 62.0f, ly + 4.0f, "Phantom Tracks", kHeading, kText);
        text(lx + 62.0f, ly + 32.0f, "Build " + view.version, kNote, accent);
    } else {
        text(lx, ly + 4.0f, "Phantom Tracks", kHeading, kText);
        text(lx, ly + 34.0f, "Build " + view.version, kNote, accent);
    }
    ly += 74.0f;
    text(lx, ly, "Native PC and Android port suite for Phantom", kNote, kMuted);
    text(lx, ly + 20.0f, "Hourglass and Spirit Tracks.", kNote, kMuted);
    text(lx, ly + 48.0f, "Includes no original Nintendo game data.", kNote, kText);
    text(lx, ly + 68.0f, "Plays exclusively from your own dumped .nds ROMs.", kNote, kMuted);

    for (size_t i = 0; i < stops.size(); i++) {
        const auto& s = stops[i];
        if (s.at.x < cx) continue;
        const bool hot = int(i) == hover_ || (keys_ && int(i) == focus_);
        round_rect(s.at, 8, hot ? kCardHover : kBg, 255);
        round_border(s.at, 8, kBorder, 255);
        const char* lbl = s.action == Action::OpenGitHub ? "Open GitHub Repository" : "Report a Bug / Issue";
        const float tw = text_width(lbl, kBody);
        text(s.at.x + (s.at.w - tw) * 0.5f, s.at.y + 10.0f, lbl, kBody, hot ? accent : kText);
    }

    // Right card: Credits & Open Source
    const float rx = right.x + 24.0f;
    float ry = right.y + 24.0f;
    text(rx, ry, "Credits & Open Source", kButton, kText);
    ry += 38.0f;
    const struct {
        const char* name;
        const char* desc;
    } credits[] = {
        {"melonDS (GPLv3)", "ARM7, GPU, and audio core emulation"},
        {"SDL3", "Cross-platform windowing, rendering, and input"},
        {"TinyCC", "Embedded runtime C compiler for ROM modules"},
        {"Inter Font", "UI and HD dialogue typography"},
        {"stb_truetype", "Single-header TrueType font rasterizer"},
    };
    for (const auto& c : credits) {
        round_rect({rx, ry, right.w - 48.0f, 52.0f}, 8, kBg, 200);
        text(rx + 14.0f, ry + 8.0f, c.name, kBody, kText);
        text(rx + 14.0f, ry + 29.0f, fit(c.desc, kSmall, right.w - 76.0f), kSmall, kMuted);
        ry += 60.0f;
    }
}

void Window::draw(const View& view, const std::vector<Stop>& stops) {
    const uint32_t accent = active_accent(view);
    draw_background(view);
    draw_sidebar(view, stops, accent);
    if (page_ == 0) draw_hero(view, stops, accent);
    else if (page_ == 1) draw_settings(view, stops, accent);
    else if (page_ == 2) draw_about(view, stops, accent);
    else draw_controller_map(view, stops, accent);

    if (!view.toast.empty()) {
        const float tw = std::min(w_ - kSidebarW - 80.0f, text_width(view.toast, kNote) + 32.0f);
        const SDL_FRect tr{kSidebarW + (w_ - kSidebarW - tw) * 0.5f, 18.0f, tw, 32.0f};
        round_rect(tr, 8, kCardBg, 245);
        round_border(tr, 8, accent, 255);
        text(tr.x + 16.0f, tr.y + 8.0f, fit(view.toast, kNote, tw - 32.0f), kNote, kText);
    }
    SDL_RenderPresent(renderer_);
}

void Window::render_build_progress(const View& view, const BuildProgress& bp) {
    if (!renderer_) return;
    const uint32_t acc = bp.accent ? bp.accent : active_accent(view);

    // Background + dark modal scrim + soft accent glow
    draw_background(view);
    round_rect({0, 0, w_, h_}, 0, 0x05080F, 190);
    glow(w_ * 0.5f, h_ * 0.48f, 320.0f, acc, 42);

    const float cw = std::min(560.0f, w_ - 64.0f);
    const float ch = 286.0f;
    const float cx = (w_ - cw) * 0.5f;
    const float cy = (h_ - ch) * 0.5f;

    // Subtle drop shadow + rounded modal card
    round_rect({cx - 2.0f, cy + 8.0f, cw + 4.0f, ch + 4.0f}, 18, 0x000000, 120);
    round_rect({cx, cy, cw, ch}, 16, kCardBg, 255);
    round_border({cx, cy, cw, ch}, 16, kBorder, 255);

    const float pad = 26.0f;
    const float inner_w = cw - pad * 2.0f;
    float y = cy + pad;

    // Header: optional cover thumbnail + title + right-aligned compiler pill
    float title_x = cx + pad;
    int img_w = 0, img_h = 0;
    if (SDL_Texture* cov = ensure_png_texture(bp.cover_png, bp.cover_png_size, &img_w, &img_h);
        cov && img_w > 0 && img_h > 0) {
        const float thumb = 44.0f;
        const float sc = std::min(thumb / float(img_w), thumb / float(img_h));
        const float dw = img_w * sc, dh = img_h * sc;
        const SDL_FRect dst{title_x + (thumb - dw) * 0.5f, y + (thumb - dh) * 0.5f, dw, dh};
        round_rect({title_x, y, thumb, thumb}, 10, kRailBg, 255);
        SDL_RenderTexture(renderer_, cov, nullptr, &dst);
        title_x += thumb + 14.0f;
    } else {
        round_rect({title_x, y + 6.0f, 32.0f, 32.0f}, 9, acc, 40);
        round_border({title_x, y + 6.0f, 32.0f, 32.0f}, 9, acc, 160);
        round_rect({title_x + 11.0f, y + 17.0f, 10.0f, 10.0f}, 5, acc, 255);
        title_x += 46.0f;
    }

    float tag_w = 0.0f;
    if (!bp.compiler_tag.empty()) {
        tag_w = text_width(bp.compiler_tag, kSmall) + 22.0f;
        const SDL_FRect tag_r{cx + cw - pad - tag_w, y + 8.0f, tag_w, 26.0f};
        round_rect(tag_r, 13, kRailBg, 255);
        round_border(tag_r, 13, acc, 120);
        text(tag_r.x + 11.0f, tag_r.y + 6.0f, bp.compiler_tag, kSmall, acc);
    }

    const float title_max_w = (cx + cw - pad - (tag_w > 0 ? tag_w + 12.0f : 0.0f)) - title_x;
    text(title_x, y + 8.0f, fit(bp.title, kHeading, title_max_w), kHeading, kText);
    y += 64.0f;

    // 4-stage pill stepper: Unpack -> Recompile -> Compile -> Link
    static constexpr const char* kStages[] = {"Unpack", "Recompile", "Compile", "Link"};
    const float gap = 8.0f;
    const float pill_w = (inner_w - gap * 3.0f) / 4.0f;
    const uint64_t ticks = SDL_GetTicks();
    const float pulse = 0.55f + 0.45f * std::sin(float(ticks) * 0.006f);

    for (int i = 0; i < 4; i++) {
        const SDL_FRect pr{cx + pad + float(i) * (pill_w + gap), y, pill_w, 30.0f};
        const bool is_done = i < bp.stage_index;
        const bool is_active = i == bp.stage_index;
        if (is_active) {
            round_rect(pr, 8, acc, 34);
            round_border(pr, 8, acc, 140);
        } else {
            round_rect(pr, 8, kRailBg, 220);
            round_border(pr, 8, kBorder, 255);
        }
        const uint32_t dot_c = is_done ? kGood : is_active ? acc : kDim;
        const int dot_a = is_active ? int(150 + 105 * pulse) : 255;
        round_rect({pr.x + 10.0f, pr.y + 11.0f, 8.0f, 8.0f}, 4, dot_c, dot_a);
        const uint32_t lbl_c = (is_done || is_active) ? kText : kDim;
        text(pr.x + 23.0f, pr.y + 8.0f, fit(kStages[i], kSmall, pill_w - 30.0f), kSmall, lbl_c);
    }
    y += 50.0f;

    // Stage label + percentage & elapsed timer row
    const int pct = std::clamp(bp.percent, 0, 100);
    if (bp.percent == 0 && bp.elapsed_sec == 0) smooth_build_pct_ = 0.0f;
    const float target = float(pct);
    if (target < smooth_build_pct_ - 5.0f) {
        smooth_build_pct_ = target;
    } else if (std::abs(target - smooth_build_pct_) <= 0.15f) {
        smooth_build_pct_ = target;
    } else {
        smooth_build_pct_ += (target - smooth_build_pct_) * 0.14f;
    }

    char pct_buf[16];
    std::snprintf(pct_buf, sizeof(pct_buf), "%d%%", pct);
    char time_buf[24];
    std::snprintf(time_buf, sizeof(time_buf), "%llu:%02llu",
                  static_cast<unsigned long long>(bp.elapsed_sec / 60),
                  static_cast<unsigned long long>(bp.elapsed_sec % 60));

    const float time_w = text_width(time_buf, kNote);
    const float pct_w = text_width(pct_buf, kButton);
    const float right_x = cx + cw - pad;
    text(right_x - time_w, y + 3.0f, time_buf, kNote, kMuted);
    text(right_x - time_w - 10.0f - pct_w, y - 1.0f, pct_buf, kButton, acc);
    const float lbl_max_w = (right_x - time_w - 10.0f - pct_w - 14.0f) - (cx + pad);
    text(cx + pad, y + 1.0f, fit(bp.stage_label, kBody, lbl_max_w), kBody, kText);
    y += 32.0f;

    // Sleek pill progress bar with animated shimmer & leading-edge glow
    const SDL_FRect track{cx + pad, y, inner_w, 14.0f};
    round_rect(track, 7, kBg, 255);
    round_border(track, 7, kBorder, 255);

    if (smooth_build_pct_ < 1.5f) {
        // Indeterminate startup pill
        const float seg_w = track.w * 0.26f;
        const float t = 0.5f - 0.5f * std::cos(float(ticks) * 0.0042f);
        const float sx = track.x + t * (track.w - seg_w);
        round_rect({sx, track.y + 1.0f, seg_w, track.h - 2.0f}, 6, acc, 235);
    } else {
        const float fill_w = std::min(track.w, std::max(14.0f, track.w * smooth_build_pct_ / 100.0f));
        const SDL_FRect fill{track.x, track.y, fill_w, track.h};
        round_rect(fill, 7, acc, 255);

        // Animated shimmer sweep clipped to filled bar
        const SDL_Rect clip{int(fill.x), int(fill.y), int(std::ceil(fill.w)), int(std::ceil(fill.h))};
        SDL_SetRenderClipRect(renderer_, &clip);
        const float phase = std::fmod(float(ticks) / 1600.0f, 1.0f);
        const float sheen_w = 72.0f;
        const float sheen_x = track.x - sheen_w + phase * (fill_w + sheen_w * 2.0f);
        round_rect({sheen_x, track.y, sheen_w, track.h}, 6, 0xFFFFFF, 55);
        SDL_SetRenderClipRect(renderer_, nullptr);

        // Subtle glow at leading edge
        if (fill_w < track.w - 4.0f) {
            glow(track.x + fill_w, track.y + track.h * 0.5f, 18.0f, acc, 70);
        }
    }

    // Footer note
    if (!bp.footer_note.empty()) {
        text(cx + pad, cy + ch - pad - 14.0f, fit(bp.footer_note, kSmall, inner_w), kSmall, kMuted);
    }

    SDL_RenderPresent(renderer_);
}

// ---- Interaction ------------------------------------------------------------------------------------------------

bool Window::bind_action_pad(View& view, int pad) {
    const int ds = ntr::ds_of_pad(view.buttons, pad);
    if (ds < 0 || controls_mode_ <= 0) {
        listen_note_ = "Not a DS button: set it On foot";
        return false;
    }
    const ntr::VehicleSet set = ntr::VehicleSet(controls_mode_ - 1);
    return ntr::bind_vehicle(view.vehicle_binds[size_t(set)], set, listening_action_, ds);
}

bool Window::bind_action_key(View& view, int scancode) {
    const uint32_t bits = ntr::key_bits(view.buttons, scancode);
    int ds = -1;
    for (int d = 0; d < ntr::kDsButtons && ds < 0; d++)
        if (bits & ntr::ds_bit(d)) ds = d;
    if (ds < 0 || controls_mode_ <= 0) {
        listen_note_ = "Not a DS button: set it On foot";
        return false;
    }
    const ntr::VehicleSet set = ntr::VehicleSet(controls_mode_ - 1);
    return ntr::bind_vehicle(view.vehicle_binds[size_t(set)], set, listening_action_, ds);
}

Action Window::activate(View& view, const std::vector<Stop>& stops, int index) {
    if (index < 0 || size_t(index) >= stops.size()) return Action::None;
    const auto& s = stops[size_t(index)];
    if (!s.enabled) return Action::None;

    if (s.rail_game >= 0) {
        view.selected_game = s.rail_game;
        page_ = 0;
        return Action::SelectGame;
    }
    if (s.rail_page >= 0) {
        page_ = s.rail_page;
        scroll_y_ = 0;
        listening_ds_ = -1;
        listening_extra_ = -1;
        listening_action_ = -1;
        return Action::None;
    }
    if (s.category >= 0) {
        category_ = s.category;
        scroll_y_ = 0;
        listening_ds_ = -1;
        listening_extra_ = -1;
        listening_action_ = -1;
        return Action::None;
    }
    if (s.action == Action::ChangeScope) {
        const int count = int(view.games.size()) + 1;
        view.settings_scope = (view.settings_scope + s.scope_delta + count) % count;
        return Action::ChangeScope;
    }
    if (s.option >= 0 && size_t(s.option) < view.options.size()) {
        auto& opt = view.options[size_t(s.option)];
        if (opt.kind == Option::Kind::Toggle) {
            opt.chosen = opt.chosen ? 0 : 1;
            changed_option = s.option;
            return Action::Changed;
        }
        if (opt.kind == Option::Kind::Action) {
            changed_option = s.option;
            return Action::Changed;
        }
        const int n = int(opt.choices.size());
        if (n > 0) {
            for (int step = 1; step <= n; step++) {
                const int cand = ((opt.chosen + s.option_delta * step) % n + n) % n;
                if (opt.enabled.empty() || size_t(cand) >= opt.enabled.size() || opt.enabled[size_t(cand)]) {
                    opt.chosen = cand;
                    changed_option = s.option;
                    return Action::Changed;
                }
            }
        }
        return Action::None;
    }
    if (s.control_mode >= 0) {
        controls_mode_ = s.control_mode;
        listening_ds_ = listening_extra_ = listening_action_ = -1;
        return Action::None;
    }
    if (s.control_preset == 4) {
        if (controls_mode_ > 0)
            view.vehicle_binds[size_t(controls_mode_ - 1)] = ntr::default_vehicle_binds(ntr::VehicleSet(controls_mode_ - 1));
        listening_action_ = -1;
        return Action::ControlsChanged;
    }
    if (s.control_action >= 0) {
        listening_action_ = s.control_action;
        listen_note_.clear();
        listening_ds_ = listening_extra_ = -1;
        return Action::None;
    }
    if (s.control_preset >= 0) {
        if (s.control_preset == 0) {
            auto nb = ntr::nintendo_button_map();
            view.buttons.pad = nb.pad;
        } else if (s.control_preset == 1) {
            auto xb = ntr::xbox_button_map();
            view.buttons.pad = xb.pad;
        } else if (s.control_preset == 2) {
            ntr::apply_default_keys(view.buttons);
        } else if (s.control_preset == 3) {
            ntr::apply_wasd_keys(view.buttons);
        }
        return Action::ControlsChanged;
    }
    if (s.control_ds >= 0) {
        listening_ds_ = s.control_ds;
        listening_extra_ = -1;
        listening_action_ = -1;
        return Action::None;
    }
    if (s.control_extra >= 0) {
        listening_extra_ = s.control_extra;
        listening_ds_ = -1;
        return Action::None;
    }
    if (s.action == Action::OpenControllerMap) {
        page_ = 3;
        listening_ds_ = -1;
        listening_extra_ = -1;
        listening_action_ = -1;
        focus_ = 0;
        return Action::None;
    }
    if (s.action == Action::CloseControllerMap) {
        page_ = 1;
        listening_ds_ = -1;
        listening_extra_ = -1;
        listening_action_ = -1;
        focus_ = 0;
        return Action::None;
    }
    if (s.action == Action::LaunchTestState) {
        view.selected_test_state = s.test_state;
        return Action::LaunchTestState;
    }
    return s.action;
}

Action Window::move(View& view, const std::vector<Stop>& stops, int dy, int dx) {
    if (stops.empty()) return Action::None;
    if (focus_ < 0 || size_t(focus_) >= stops.size()) {
        focus_ = 0;
        return Action::None;
    }
    const auto& cur = stops[size_t(focus_)];
    if (dx != 0 && cur.option >= 0 && size_t(cur.option) < view.options.size()) {
        // Left/Right on a stepper changes its value directly
        for (size_t i = 0; i < stops.size(); i++) {
            if (stops[i].option == cur.option && stops[i].option_delta == (dx > 0 ? 1 : -1)) {
                return activate(view, stops, int(i));
            }
        }
    }
    const int delta = (dy != 0) ? dy : dx;
    focus_ = (focus_ + delta + int(stops.size())) % int(stops.size());
    return Action::None;
}

void Window::focus_default(const std::vector<Stop>& stops) {
    focus_ = 0;
    for (size_t i = 0; i < stops.size(); i++) {
        if (stops[i].primary) {
            focus_ = int(i);
            return;
        }
    }
}

Action Window::run(View& view) {
    if (!renderer_) return Action::Quit;
    changed_option = -1;
    view.dropped_rom_path.clear();

    auto stops = layout(view);
    if (focus_ < 0 || size_t(focus_) >= stops.size()) focus_default(stops);

    for (;;) {
        stops = layout(view);
        draw(view, stops);

        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, 50)) continue;
        do {
            if (e.type == SDL_EVENT_QUIT) return Action::Quit;
            if (e.type == SDL_EVENT_WINDOW_RESIZED || e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                fit_window();
                continue;
            }
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) {
                view.dropped_rom_path = e.drop.data;
                return Action::Install;
            }
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
                if (SDL_Gamepad* p = SDL_OpenGamepad(e.gdevice.which)) pads_.push_back(p);
                continue;
            }
            if (e.type == SDL_EVENT_MOUSE_WHEEL && page_ == 1) {
                scroll_y_ = std::clamp(scroll_y_ - e.wheel.y * 34.0f, 0.0f, max_scroll_);
                continue;
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION) {
                keys_ = false;
                float lx = e.motion.x, ly = e.motion.y;
                SDL_RenderCoordinatesFromWindow(renderer_, e.motion.x, e.motion.y, &lx, &ly);
                hover_ = -1;
                for (size_t i = 0; i < stops.size(); i++) {
                    if (inside(stops[i].at, lx, ly)) {
                        hover_ = int(i);
                        break;
                    }
                }
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
                keys_ = false;
                float lx = e.button.x, ly = e.button.y;
                SDL_RenderCoordinatesFromWindow(renderer_, e.button.x, e.button.y, &lx, &ly);
                if (listening_ds_ >= 0 || listening_extra_ >= 0 || listening_action_ >= 0) {
                    listening_ds_ = -1;
                    listening_extra_ = -1;
                    listening_action_ = -1;
                    continue;
                }
                for (size_t i = 0; i < stops.size(); i++) {
                    if (inside(stops[i].at, lx, ly)) {
                        const Action a = activate(view, stops, int(i));
                        if (a != Action::None) return a;
                        break;
                    }
                }
            } else if (e.type == SDL_EVENT_KEY_DOWN) {
                keys_ = true;
                const SDL_Scancode sc = e.key.scancode;
                if (listening_action_ >= 0) {
                    if (sc == SDL_SCANCODE_ESCAPE) {
                        listening_action_ = -1;
                    } else if (bind_action_key(view, int(sc))) {
                        listening_action_ = -1;
                        return Action::ControlsChanged;
                    }
                    continue;
                }
                if (listening_ds_ >= 0) {
                    if (sc != SDL_SCANCODE_ESCAPE) {
                        ntr::bind_key(view.buttons, listening_ds_, int(sc));
                        listening_ds_ = -1;
                        return Action::ControlsChanged;
                    }
                    listening_ds_ = -1;
                    continue;
                }
                if (listening_extra_ >= 0) {
                    if (sc != SDL_SCANCODE_ESCAPE) {
                        int& slot = (listening_extra_ == 0) ? view.buttons.blow_key : view.buttons.lid_key;
                        ntr::bind_extra_key(slot, view.buttons, int(sc));
                        listening_extra_ = -1;
                        listening_action_ = -1;
                        return Action::ControlsChanged;
                    }
                    listening_extra_ = -1;
                    listening_action_ = -1;
                    continue;
                }
                if (sc == SDL_SCANCODE_ESCAPE && page_ != 0) {
                    page_ = (page_ == 3) ? 1 : 0;
                    continue;
                }
                if (sc == SDL_SCANCODE_UP) move(view, stops, -1, 0);
                else if (sc == SDL_SCANCODE_DOWN) move(view, stops, 1, 0);
                else if (sc == SDL_SCANCODE_LEFT) {
                    const Action a = move(view, stops, 0, -1);
                    if (a != Action::None) return a;
                } else if (sc == SDL_SCANCODE_RIGHT) {
                    const Action a = move(view, stops, 0, 1);
                    if (a != Action::None) return a;
                } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_SPACE) {
                    const Action a = activate(view, stops, focus_);
                    if (a != Action::None) return a;
                }
            } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                keys_ = true;
                const int pad_b = map_sdl_pad(static_cast<SDL_GamepadButton>(e.gbutton.button));
                if (listening_action_ >= 0 && pad_b != ntr::kPadNone) {
                    if (bind_action_pad(view, pad_b)) {
                        listening_action_ = -1;
                        return Action::ControlsChanged;
                    }
                    continue;
                }
                if (listening_ds_ >= 0 && pad_b != ntr::kPadNone) {
                    if (ntr::bind_pad(view.buttons, listening_ds_, pad_b)) {
                        listening_ds_ = -1;
                        return Action::ControlsChanged;
                    }
                    listening_ds_ = -1;
                    continue;
                }
                if (pad_b == ntr::kPadUp) move(view, stops, -1, 0);
                else if (pad_b == ntr::kPadDown) move(view, stops, 1, 0);
                else if (pad_b == ntr::kPadLeft) {
                    const Action a = move(view, stops, 0, -1);
                    if (a != Action::None) return a;
                } else if (pad_b == ntr::kPadRight) {
                    const Action a = move(view, stops, 0, 1);
                    if (a != Action::None) return a;
                } else if (pad_b == ntr::kPadSouth || pad_b == ntr::kPadEast) {
                    const Action a = activate(view, stops, focus_);
                    if (a != Action::None) return a;
                } else if (pad_b == ntr::kPadWest && page_ != 0) {
                    page_ = (page_ == 3) ? 1 : 0;
                }
            }
        } while (SDL_PollEvent(&e));
    }
}

}  // namespace ntr::launcher
