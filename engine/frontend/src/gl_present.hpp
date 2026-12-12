// The display: OpenGL on the game's thread (OpenGL ES on the phone). Shows the DS screens from either renderer (the software one's pictures,
// uploaded, or the GPU renderer's texture at 2x-8x), plus filled boxes and 8x8 text for the menu and the FPS counter.
// Every call is made on the thread that called init() (the game thread: the runtime's GPU renderer needs the context
// current there).
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "hd_text.hpp"
#include "layout.hpp"
#include "ntr/runtime.hpp"

namespace ntr {

class GlPresenter {
public:
    // Creates the window's OpenGL context (4.3 core, else 3.3 core) on the calling thread and loads its functions.
    bool init(SDL_Window* window, std::string& error);
    void shutdown();
    // The OpenGL version in use, e.g. "4.6.0 NVIDIA ...".
    std::string version() const { return version_; }
    // The runtime's GPU renderer can run on this context (on a phone: OpenGL ES 3.2, see gles_compat.hpp).
    bool gpu_ok() const { return gpu_ok_; }
    // The phone in the background: its window's surface goes, so the context is let go meanwhile.
    void release();
    bool acquire();
    // Rebuild the presenter after Android replaces or loses its EGL context.
    bool recover(std::string& error);
    bool can_display(const ntr::Frame& frame) const;

    // One displayed frame: begin, draw, end (shows it).
    void begin(int width, int height);  // window pixels
    // Layer 0 top, 1 bottom. `wide`: a widescreen picture's wide screen is shown whole (else its middle 256 pixels).
    // `held`: that screen's picture kept by hold_wide() instead (whole), not this frame's.
    // `v0`, `v1`: vertical UV crop bounds (0..1).
    void screen(const ntr::Frame& frame, int layer, const Rect& where, bool smooth, bool wide = false, bool held = false,
                float v0 = 0.0f, float v1 = 1.0f);
    // Widescreen, the GPU renderer: keeps a copy of this frame's wide screen (layer frame.wide_layer, engine A's
    // picture), for screen(..., held) on later frames. Call before begin().
    void hold_wide(const ntr::Frame& frame);
    // Optional HD vector text overlay for layer (0 top, 1 bottom), aligned to `where` (and any widescreen HUD moves).
    // `clip`: drawn only there (a screen shown in part, e.g. ST's flute view); else the whole of `where`.
    void draw_hd_text(int layer, const Rect& where, int wide_extra, const HudMove* hud = nullptr, int hud_count = 0,
                      const Rect* clip = nullptr);
    // The top screen hidden: its HD dialogue drawn as subtitles over the bottom screen.
    void draw_top_subtitles_on_bottom(const Rect& where, int wide_extra, float ui);
    void fill(const Rect& where, uint32_t argb);
    // 8x8 characters at `size` pixels each; returns the width drawn.
    float text(float x, float y, float size, const std::string& s, uint32_t argb);

    // The menu's drawing (menu.cpp). A box with rounded corners (`border` > 0: only its outline, that thick); a
    // triangle (corners in window pixels).
    void round_rect(const Rect& where, float radius, uint32_t argb, float border = 0);
    void triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t argb);
    // UTF-8 text in the game's HD font (Inter Bold; the 8x8 font without it), `px` its size (ui_text.hpp): `x` is its
    // left (align 0), middle (1) or right (2); `cy` the middle of its capitals. Returns the width drawn.
    float ui_text(float x, float cy, float px, const std::string& s, uint32_t argb, int align = 0);
    // Drawing only inside `where` until clip(nullptr).
    void clip(const Rect* where);
    // The menu's pictures (the ROM's art, rom_art.hpp): `slot` 0-7, 0xAARRGGBB rows (w = 0: none). Drawn with sharp
    // pixels, `alpha` over the picture's own.
    void set_ui_image(int slot, int w, int h, const uint32_t* argb);
    void ui_image(int slot, const Rect& where, float alpha = 1.0f);
    // A part of one (u0, v0)-(u1, v1), 0-1 across it: a cell of a picture of many (the trophy icons).
    void ui_image_part(int slot, const Rect& where, float u0, float v0, float u1, float v1, float alpha = 1.0f);
    // All that is drawn from here on `alpha` as strong and `dy` pixels lower, until it is called again (1, 0: as it is;
    // begin() sets that). The menu fading in.
    void ui_layer(float alpha, float dy);
    void end();
    // How long the last end()'s swap took (ms): long when the GPU is behind (the frame timing log, perf_log.hpp).
    double last_swap_ms() const { return swap_ms_; }

    // Save state pictures: both screens (256 x 384, 0xAARRGGBB, top then bottom) of slot 0-11, kept in a texture;
    // thumbnail() draws one screen of one (layer 0 top, 1 bottom).
    void set_thumbnail(int slot, const uint32_t* pixels);
    void thumbnail(int slot, int layer, const Rect& where);

    // Both screens of `frame`, stacked (top then bottom), at the renderer's resolution, as 0xAARRGGBB rows.
    bool read_screens(const ntr::Frame& frame, std::vector<uint32_t>& out, int& width, int& height);

private:
    struct HdAtlasGlyph {
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
        int w = 0, h = 0, xoff = 0, yoff = 0;
        bool empty = true;
    };
    void quad(const Rect& r, float u0, float v0, float u1, float v1);
    void reset_hd_atlas(float px_height);
    const HdAtlasGlyph* get_hd_glyph(uint16_t codepoint);
    const HdAtlasGlyph* ui_glyph(uint32_t codepoint, int px);  // (the menu's atlas: each size its own glyphs)

    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    std::string version_;
    static constexpr int kThumbLayers = 24;
    static constexpr int kHdAtlasSize = 1024;
    unsigned program_ = 0, vao_ = 0, vbo_ = 0, soft_tex_ = 0, font_tex_ = 0, hd_font_tex_ = 0, read_fbo_ = 0, thumb_tex_ = 0;
    // hold_wide(): each screen's last wide picture, a one-layer texture each (an Adreno 710 driver copies nothing into
    // a second layer), and a framebuffer to copy with
    unsigned held_tex_[2] = {0, 0}, held_fbo_ = 0;
    int held_w_ = 0, held_h_ = 0;
    float hd_atlas_px_ = 0.0f;
    int hd_pen_x_ = 1, hd_pen_y_ = 1, hd_row_h_ = 0;
    std::unordered_map<uint16_t, HdAtlasGlyph> hd_glyphs_;
    // The menu's text atlas (ui_text): glyphs by (size, codepoint), packed as they are first drawn; full, it starts
    // again. Its pictures: a texture each.
    static constexpr int kUiAtlasSize = 1024, kUiImages = 8;
    unsigned ui_font_tex_ = 0;
    int ui_pen_x_ = 1, ui_pen_y_ = 1, ui_row_h_ = 0;
    std::unordered_map<uint64_t, HdAtlasGlyph> ui_glyphs_;
    unsigned ui_image_tex_[kUiImages] = {};
    int ui_image_w_[kUiImages] = {};
    int u_rect_ = -1, u_radius_ = -1, u_border_ = -1, u_image_ = -1;
    std::vector<HdGlyph> hd_scratch_;
    mutable unsigned checked_frame_texture_ = 0;
    mutable bool checked_frame_texture_valid_ = true;
    int u_view_ = -1, u_mode_ = -1, u_layer_ = -1, u_color_ = -1, u_tex_ = -1, u_font_ = -1;
    int u_swap_ = -1, u_fade_ = -1, u_shift_ = -1;
    float shift_ = 0;  // (ui_layer's dy)
    int width_ = 1, height_ = 1;
    bool gpu_ok_ = false;
    int errors_logged_ = 0;
    double swap_ms_ = 0;  // the last SDL_GL_SwapWindow (the frame timing log)
};

// The GL context attributes, set before the window is made (Android picks the surface's format then).
void set_gl_attributes();

}  // namespace ntr
