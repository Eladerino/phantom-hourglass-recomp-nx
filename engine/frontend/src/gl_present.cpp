#include "gl_present.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "font8x8_basic.h"
#include "frontend/glad/glad.h"  // (melonDS's GL loader, which the runtime's GPU renderer uses too)
#include "stb_truetype.h"
#include "ui_text.hpp"
#if defined(__ANDROID__) || defined(NTR_GLES_TEST)
#include "gles_compat.hpp"
#endif

namespace ntr {
namespace {

// The shaders' first lines: desktop GLSL 3.30, or GLSL ES 3.00 on the phone.
#ifdef __ANDROID__
constexpr bool kEs = true;
const char* kHeader = "#version 300 es\nprecision highp float;\nprecision highp sampler2D;\nprecision highp sampler2DArray;\n";
#else
constexpr bool kEs = false;
const char* kHeader = "#version 330 core\n";
#endif

const char* kVertex = R"(
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
uniform vec2 uView;
uniform float uShift;
out vec2 vUV;
out vec2 vPos;
void main() {
    vUV = aUV;
    vPos = aPos;
    gl_Position = vec4(aPos.x / uView.x * 2.0 - 1.0, 1.0 - (aPos.y + uShift) / uView.y * 2.0, 0.0, 1.0);
}
)";

// uMode 0: a DS screen (a layer of the screens' array texture); 1: a filled box; 2: text (the font's coverage);
// 3: a box with rounded corners (uRect x, y, w, h in window pixels, uRadius; uBorder > 0: its outline only), its edge
// smoothed; 4: a picture (uImage, RGBA), uColor.a over its own alpha.
// uSwap: the texture holds the software renderer's BGRA bytes uploaded as RGBA (ES has no GL_BGRA uploads).
const char* kFragment = R"(
in vec2 vUV;
in vec2 vPos;
out vec4 oColor;
uniform int uMode;
uniform sampler2DArray uTex;
uniform sampler2D uFont;
uniform sampler2D uImage;
uniform float uLayer;
uniform vec4 uColor;
uniform int uSwap;
uniform vec4 uRect;
uniform float uRadius;
uniform float uBorder;
uniform float uFade;
void main() {
    if (uMode == 0) {
        vec3 c = texture(uTex, vec3(vUV, uLayer)).rgb;
        oColor = vec4(uSwap == 1 ? c.bgr : c, 1.0);
    }
    else if (uMode == 1) oColor = uColor;
    else if (uMode == 3) {
        vec2 h = uRect.zw * 0.5;
        vec2 q = abs(vPos - uRect.xy - h) - (h - vec2(uRadius));
        float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - uRadius;
        float a = clamp(0.5 - d, 0.0, 1.0);
        if (uBorder > 0.0) a *= clamp(0.5 + d + uBorder, 0.0, 1.0);
        oColor = vec4(uColor.rgb, uColor.a * a);
    }
    else if (uMode == 4) {
        vec4 c = texture(uImage, vUV);
        oColor = vec4(c.rgb, c.a * uColor.a);
    }
    else oColor = vec4(uColor.rgb, uColor.a * texture(uFont, vUV).r);
    oColor.a *= uFade;
}
)";

unsigned compile(unsigned type, const char* body, std::string& error) {
    const unsigned s = glCreateShader(type);
    const char* src[2] = {kHeader, body};
    glShaderSource(s, 2, src, nullptr);
    glCompileShader(s);
    int ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        error = std::string("shader: ") + log;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

void set_color(int location, uint32_t argb) {
    glUniform4f(location, float((argb >> 16) & 0xFF) / 255.0f, float((argb >> 8) & 0xFF) / 255.0f,
                float(argb & 0xFF) / 255.0f, float(argb >> 24) / 255.0f);
}

}  // namespace

bool GlPresenter::init(SDL_Window* window, std::string& error) {
    window_ = window;
#ifdef __ANDROID__
    // OpenGL ES (the attributes were set before the window was made, see set_gl_attributes): 3.2 for the GPU
    // renderer, else 3.0 for the software renderer's picture.
    const int versions[][2] = {{3, 2}, {3, 0}};
#else
    set_gl_attributes();
    const int versions[][2] = {{4, 3}, {3, 3}};
#endif
    for (const auto& v : versions) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, v[0]);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, v[1]);
        if ((context_ = SDL_GL_CreateContext(window))) break;
    }
    if (!context_) {
        error = std::string(kEs ? "OpenGL ES 3.0" : "OpenGL 3.3") + " is not available: " + SDL_GetError();
        return false;
    }
    SDL_GL_MakeCurrent(window, context_);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress))) {
        error = "cannot load the OpenGL functions";
        return false;
    }
    SDL_GL_SetSwapInterval(0);  // (the game paces itself to the DS's 59.83 Hz)
    if (const char* v = reinterpret_cast<const char*>(glGetString(GL_VERSION))) version_ = v;
    if (const char* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER))) version_ += std::string(" (") + r + ")";
#if defined(__ANDROID__)
    gpu_ok_ = GLAD_GL_VERSION_3_2 && ntr::install_gles_compat();
#elif defined(NTR_GLES_TEST)
    gpu_ok_ = ntr::install_gles_compat();  // (the phone's shims, on desktop GL: the gles-test build)
    std::fprintf(stderr, "video: gles-test build: the phone's ES shaders and shims\n");
#else
    gpu_ok_ = true;
#endif

    const unsigned vs = compile(GL_VERTEX_SHADER, kVertex, error);
    const unsigned fs = vs ? compile(GL_FRAGMENT_SHADER, kFragment, error) : 0;
    if (!vs || !fs) return false;
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    int ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        error = "cannot link the display shader";
        return false;
    }
    u_view_ = glGetUniformLocation(program_, "uView");
    u_mode_ = glGetUniformLocation(program_, "uMode");
    u_layer_ = glGetUniformLocation(program_, "uLayer");
    u_color_ = glGetUniformLocation(program_, "uColor");
    u_tex_ = glGetUniformLocation(program_, "uTex");
    u_font_ = glGetUniformLocation(program_, "uFont");
    u_swap_ = glGetUniformLocation(program_, "uSwap");
    u_fade_ = glGetUniformLocation(program_, "uFade");
    u_shift_ = glGetUniformLocation(program_, "uShift");
    u_rect_ = glGetUniformLocation(program_, "uRect");
    u_radius_ = glGetUniformLocation(program_, "uRadius");
    u_border_ = glGetUniformLocation(program_, "uBorder");
    u_image_ = glGetUniformLocation(program_, "uImage");

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 24, nullptr, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 4, reinterpret_cast<void*>(0));
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 4, reinterpret_cast<void*>(sizeof(float) * 2));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);

    // The software renderer's two screens.
    glGenTextures(1, &soft_tex_);
    glBindTexture(GL_TEXTURE_2D_ARRAY, soft_tex_);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 256, 192, 2, 0, kEs ? GL_RGBA : GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // The font: 128 characters of 8x8 in a 16 x 8 grid.
    std::vector<uint8_t> atlas(128 * 64, 0);
    for (int c = 0; c < 128; c++)
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
                if (font8x8_basic[c][y] & (1u << x)) atlas[size_t((c / 16) * 8 + y) * 128 + size_t((c % 16) * 8 + x)] = 255;
    glGenTextures(1, &font_tex_);
    glBindTexture(GL_TEXTURE_2D, font_tex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 128, 64, 0, GL_RED, GL_UNSIGNED_BYTE, atlas.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // The save state slots' pictures: both screens of each, two layers a slot.
    glGenTextures(1, &thumb_tex_);
    glBindTexture(GL_TEXTURE_2D_ARRAY, thumb_tex_);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 256, 192, kThumbLayers, 0, kEs ? GL_RGBA : GL_BGRA, GL_UNSIGNED_BYTE,
                 nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &read_fbo_);
    return true;
}

void GlPresenter::shutdown() {
    if (!context_) return;
    glDeleteFramebuffers(1, &read_fbo_);
    if (held_fbo_) glDeleteFramebuffers(1, &held_fbo_);
    for (unsigned& t : held_tex_)
        if (t) glDeleteTextures(1, &t), t = 0;
    held_fbo_ = 0;
    held_w_ = held_h_ = 0;
    glDeleteTextures(1, &soft_tex_);
    glDeleteTextures(1, &thumb_tex_);
    glDeleteTextures(1, &font_tex_);
    if (hd_font_tex_) glDeleteTextures(1, &hd_font_tex_);
    hd_font_tex_ = 0;
    if (ui_font_tex_) glDeleteTextures(1, &ui_font_tex_);
    ui_font_tex_ = 0;
    ui_glyphs_.clear();
    for (unsigned& t : ui_image_tex_)
        if (t) glDeleteTextures(1, &t), t = 0;
    hd_atlas_px_ = 0.0f;
    hd_glyphs_.clear();
    glDeleteBuffers(1, &vbo_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
    SDL_GL_MakeCurrent(window_, nullptr);
    SDL_GL_DestroyContext(context_);
    context_ = nullptr;
}


void GlPresenter::begin(int width, int height) {
    width_ = width > 0 ? width : 1;
    height_ = height > 0 ? height : 1;
    // The runtime's GPU renderer leaves its own state behind: set everything this draw relies on.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width_, height_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glUniform2f(u_view_, float(width_), float(height_));
    glUniform1i(u_tex_, 0);
    glUniform1i(u_font_, 1);
    glUniform1i(u_image_, 2);
    glUniform1i(u_swap_, 0);
    ui_layer(1, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void GlPresenter::ui_layer(float alpha, float dy) {
    shift_ = dy;
    glUniform1f(u_fade_, std::clamp(alpha, 0.0f, 1.0f));
    glUniform1f(u_shift_, dy);
}

void GlPresenter::quad(const Rect& r, float u0, float v0, float u1, float v1) {
    const float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    const float v[24] = {x0, y0, u0, v0, x1, y0, u1, v0, x1, y1, u1, v1,
                         x0, y0, u0, v0, x1, y1, u1, v1, x0, y1, u0, v1};
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, v);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

void GlPresenter::hold_wide(const ntr::Frame& frame) {
    if (!frame.gl_texture || frame.wide_extra <= 0 || frame.wide_layer < 0 || frame.wide_layer > 1) return;
    int w = 0, h = 0;
    glBindTexture(GL_TEXTURE_2D_ARRAY, frame.gl_texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_HEIGHT, &h);
    if (w <= 0 || h <= 0) return;
    if (!held_tex_[0] || w != held_w_ || h != held_h_) {
        if (!held_fbo_) glGenFramebuffers(1, &held_fbo_);
        for (unsigned& t : held_tex_) {
            if (!t) glGenTextures(1, &t);
            glBindTexture(GL_TEXTURE_2D_ARRAY, t);
            glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        held_w_ = w, held_h_ = h;
    }
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo_);
    glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, frame.gl_texture, 0, frame.wide_layer);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, held_fbo_);
    glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, held_tex_[frame.wide_layer], 0, 0);
    const GLenum attachment = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &attachment);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
}

void GlPresenter::screen(const ntr::Frame& frame, int layer, const Rect& where, bool smooth, bool wide, bool held,
                         float v0, float v1) {
    glActiveTexture(GL_TEXTURE0);
    const bool from_held = held && layer >= 0 && layer <= 1 && held_tex_[layer];
    if (from_held) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, held_tex_[layer]);
    } else if (frame.top && frame.bottom) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, soft_tex_);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, 256, 192, 1, kEs ? GL_RGBA : GL_BGRA, GL_UNSIGNED_BYTE,
                        layer == 0 ? frame.top : frame.bottom);
    } else if (frame.gl_texture) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, frame.gl_texture);
    } else {
        return;
    }
    const int f = smooth ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, f);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, f);
    // A widened picture (the GPU renderer's wide_extra) has the screen's 256 pixels in the middle; the wide screen
    // itself is shown whole when asked for (widescreen).
    float u0 = 0, u1 = 1;
    if (frame.wide_extra > 0 && !(wide && (layer == frame.wide_layer || from_held))) {
        const float total = 256.0f + 2.0f * float(frame.wide_extra);
        u0 = float(frame.wide_extra) / total;
        u1 = 1 - u0;
    }
    glUniform1i(u_mode_, 0);
    glUniform1f(u_layer_, from_held ? 0.0f : float(layer));
    glUniform1i(u_swap_, kEs && frame.top && frame.bottom ? 1 : 0);
    glDisable(GL_BLEND);
    quad(where, u0, v0, u1, v1);
    glEnable(GL_BLEND);
    glUniform1i(u_swap_, 0);
}

void GlPresenter::reset_hd_atlas(float px_height) {
    if (!hd_font_tex_) glGenTextures(1, &hd_font_tex_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hd_font_tex_);
    std::vector<uint8_t> zeros(size_t(kHdAtlasSize) * size_t(kHdAtlasSize), 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, kHdAtlasSize, kHdAtlasSize, 0, GL_RED, GL_UNSIGNED_BYTE, zeros.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE0);
    hd_atlas_px_ = px_height;
    hd_pen_x_ = 1;
    hd_pen_y_ = 1;
    hd_row_h_ = 0;
    hd_glyphs_.clear();
}

const GlPresenter::HdAtlasGlyph* GlPresenter::get_hd_glyph(uint16_t codepoint) {
    if (auto it = hd_glyphs_.find(codepoint); it != hd_glyphs_.end()) return &it->second;
    const stbtt_fontinfo* font = game::hd_font_info();
    if (!font || !hd_font_tex_ || hd_atlas_px_ <= 0.0f) return nullptr;

    // Calibrate scale on capital 'H' height so Inter Bold matches the DS dialogue box proportions cleanly.
    int hx0 = 0, hy0 = 0, hx1 = 0, hy1 = 0;
    stbtt_GetCodepointBox(font, 'H', &hx0, &hy0, &hx1, &hy1);
    const float cap_units = float(hy1 - hy0);
    const float scale = (cap_units > 10.0f) ? (hd_atlas_px_ / cap_units) : stbtt_ScaleForPixelHeight(font, hd_atlas_px_ * 1.5f);
    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char* bmp = stbtt_GetCodepointBitmap(font, scale, scale, int(codepoint), &w, &h, &xoff, &yoff);

    HdAtlasGlyph g;
    g.w = w;
    g.h = h;
    g.xoff = xoff;
    g.yoff = yoff;
    if (bmp && w > 0 && h > 0) {
        if (hd_pen_x_ + w + 1 > kHdAtlasSize) {
            hd_pen_x_ = 1;
            hd_pen_y_ += hd_row_h_ + 1;
            hd_row_h_ = 0;
        }
        if (hd_pen_y_ + h + 1 <= kHdAtlasSize) {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, hd_font_tex_);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexSubImage2D(GL_TEXTURE_2D, 0, hd_pen_x_, hd_pen_y_, w, h, GL_RED, GL_UNSIGNED_BYTE, bmp);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glActiveTexture(GL_TEXTURE0);
            const float inv = 1.0f / float(kHdAtlasSize);
            g.u0 = float(hd_pen_x_) * inv;
            g.v0 = float(hd_pen_y_) * inv;
            g.u1 = float(hd_pen_x_ + w) * inv;
            g.v1 = float(hd_pen_y_ + h) * inv;
            g.empty = false;
            hd_pen_x_ += w + 1;
            hd_row_h_ = std::max(hd_row_h_, h);
        }
    }
    if (bmp) stbtt_FreeBitmap(bmp, nullptr);
    auto [it, _] = hd_glyphs_.emplace(codepoint, g);
    return &it->second;
}

void GlPresenter::draw_hd_text(int layer, const Rect& where, int wide_extra, const HudMove* hud, int hud_count,
                               const Rect* clip) {
    game::hd_text_draw_list(layer, hd_scratch_);
    if (hd_scratch_.empty() || where.w <= 0.0f || where.h <= 0.0f) return;
    if (!game::hd_font_info()) return;

    const float sx = where.w / (256.0f + 2.0f * float(wide_extra));
    const float sy = where.h / 192.0f;
    // Calibrate capital height to 9.2 DS pixels (for a 16-DS-px cell).
    constexpr float kCapDsPx = 9.2f;
    const float target_cap_px = std::clamp(std::round(kCapDsPx * sy), 16.0f, 96.0f);
    if (!hd_font_tex_ || std::fabs(target_cap_px - hd_atlas_px_) > std::max(3.0f, hd_atlas_px_ * 0.15f)) {
        reset_hd_atlas(target_cap_px);
    }

    // Clip HD text strictly to the DS screen rectangle, or the part of it shown (OpenGL scissor Y originates at window
    // bottom).
    const Rect& cr = clip ? *clip : where;
    const int sc_x = std::clamp(int(std::floor(cr.x)), 0, width_);
    const int sc_y = std::clamp(int(std::floor(float(height_) - (cr.y + cr.h))), 0, height_);
    const int sc_w = std::clamp(int(std::ceil(cr.w)), 0, width_ - sc_x);
    const int sc_h = std::clamp(int(std::ceil(cr.h)), 0, height_ - sc_y);
    glEnable(GL_SCISSOR_TEST);
    glScissor(sc_x, sc_y, sc_w, sc_h);

    glUniform1i(u_mode_, 2);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hd_font_tex_);
    glActiveTexture(GL_TEXTURE0);

    for (const HdGlyph& g : hd_scratch_) {
        const HdAtlasGlyph* ag = get_hd_glyph(g.codepoint);
        if (!ag || ag->empty) continue;

        float ds_x = g.ds_x;
        const float ds_y = g.ds_y;
        for (int i = 0; i < hud_count; ++i) {
            const HudMove& m = hud[i];
            // (The whole box inside the moved piece, not just this letter: hd_text.hpp.)
            if (g.box_x0 >= float(m.x0) - 1.0f && g.box_x1 <= float(m.x1) + 1.0f && g.box_y0 >= float(m.y0) - 1.0f &&
                g.box_y1 <= float(m.y1) + 1.0f) {
                ds_x += float(m.dx);
                break;
            }
        }

        const float cell_ratio = g.cell_h / 16.0f;
        const float scale_y = (kCapDsPx * cell_ratio * sy) / hd_atlas_px_;
        const float scale_x = (kCapDsPx * cell_ratio * sx) / hd_atlas_px_;
        const float slot_left = where.x + (ds_x + float(wide_extra)) * sx;
        const float slot_w = std::max(1.0f, g.slot_w) * sx;
        const float max_w = std::max(slot_w, std::max(1.0f, g.char_w) * sx) * 1.08f;

        float draw_w = float(ag->w) * scale_x;
        if (draw_w > max_w) draw_w = max_w;
        const float draw_h = float(ag->h) * scale_y;
        const float draw_x = slot_left + (slot_w - draw_w) * 0.5f;
        const float base_y = where.y + (ds_y + g.baseline - 1.5f) * sy;
        const float draw_y = base_y + float(ag->yoff) * scale_y;

        // Add a subtle dark shadow behind light text (white/colored on dark boxes); keep dark ink crisp on parchment.
        const float r = float((g.argb >> 16) & 0xFFu) / 255.0f;
        const float gr = float((g.argb >> 8) & 0xFFu) / 255.0f;
        const float b = float(g.argb & 0xFFu) / 255.0f;
        const float luma = 0.299f * r + 0.587f * gr + 0.114f * b;
        if (luma > 0.45f) {
            set_color(u_color_, 0x80000000u);
            quad({draw_x + 0.45f * sx, draw_y + 0.65f * sy, draw_w, draw_h}, ag->u0, ag->v0, ag->u1, ag->v1);
        }

        set_color(u_color_, g.argb);
        quad({draw_x, draw_y, draw_w, draw_h}, ag->u0, ag->v0, ag->u1, ag->v1);
    }

    glDisable(GL_SCISSOR_TEST);
}

void GlPresenter::draw_top_subtitles_on_bottom(const Rect& where, int wide_extra, float ui) {
    game::hd_text_draw_list(0, hd_scratch_);
    if (hd_scratch_.empty() || where.w <= 0.0f || where.h <= 0.0f || !game::hd_font_info()) return;

    // Layout & styling constants (in DS screen coordinates: 256x192)
    constexpr float kDsW = 256.0f;
    constexpr float kDsH = 192.0f;
    constexpr float kBoxY0 = 139.0f;
    constexpr float kLineTopPad = 5.0f;
    constexpr float kLineSpacing = 13.5f;
    constexpr float kLineMergeTol = 3.5f;
    constexpr float kCapDsPx = 7.4f;
    constexpr uint32_t kOutlineColor = 0xF0000000u;

    const float sx = where.w / (kDsW + 2.0f * float(wide_extra));
    const float sy = where.h / kDsH;

    // Ensure the HD font atlas is sized for the current window scale before measuring glyphs
    const float target_cap_px = std::clamp(std::round(kCapDsPx * sy), 14.0f, 76.0f);
    if (!hd_font_tex_ || std::fabs(target_cap_px - hd_atlas_px_) > std::max(3.0f, hd_atlas_px_ * 0.15f)) {
        reset_hd_atlas(target_cap_px);
    }

    // 1. Group glyphs into horizontal lines by ds_y
    struct SubLine {
        float y = 0.0f;
        float min_x = 9999.0f;
        float max_x = -9999.0f;
        float shift_x = 0.0f;
        std::vector<size_t> indices;
    };
    std::vector<SubLine> lines;
    lines.reserve(4);

    for (size_t i = 0; i < hd_scratch_.size(); ++i) {
        const HdGlyph& g = hd_scratch_[i];
        auto it = std::find_if(lines.begin(), lines.end(),
                               [&](const SubLine& l) { return std::fabs(g.ds_y - l.y) <= kLineMergeTol; });
        if (it != lines.end()) {
            it->indices.push_back(i);
        } else {
            SubLine nl;
            nl.y = g.ds_y;
            nl.indices.reserve(32);
            nl.indices.push_back(i);
            lines.push_back(std::move(nl));
        }
    }
    if (lines.empty()) return;
    std::sort(lines.begin(), lines.end(), [](const SubLine& a, const SubLine& b) { return a.y < b.y; });

    // 2. Measure visible width per line and compute horizontal centering offset
    bool has_visible_text = false;
    for (SubLine& line : lines) {
        for (size_t idx : line.indices) {
            const HdGlyph& g = hd_scratch_[idx];
            const HdAtlasGlyph* ag = get_hd_glyph(g.codepoint);
            if (!ag || ag->empty) continue;
            line.min_x = std::min(line.min_x, g.ds_x);
            line.max_x = std::max(line.max_x, g.ds_x + std::max(g.slot_w, float(g.char_w)));
        }
        if (line.max_x > line.min_x) {
            has_visible_text = true;
            const float lw = line.max_x - line.min_x;
            line.shift_x = (kDsW - lw) * 0.5f - line.min_x;
        }
    }
    if (!has_visible_text) return;

    // 3. Render centered HD glyphs with multi-directional outline + drop shadow
    const int sc_x = std::clamp(int(std::floor(where.x)), 0, width_);
    const int sc_y = std::clamp(int(std::floor(float(height_) - (where.y + where.h))), 0, height_);
    const int sc_w = std::clamp(int(std::ceil(where.w)), 0, width_ - sc_x);
    const int sc_h = std::clamp(int(std::ceil(where.h)), 0, height_ - sc_y);
    glEnable(GL_SCISSOR_TEST);
    glScissor(sc_x, sc_y, sc_w, sc_h);

    glUniform1i(u_mode_, 2);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hd_font_tex_);
    glActiveTexture(GL_TEXTURE0);

    static constexpr float kOutlineOffsets[][2] = {
        {-1.0f, 0.0f},  {1.0f, 0.0f},  {0.0f, -1.0f}, {0.0f, 1.0f},
        {-0.7f, -0.7f}, {0.7f, -0.7f}, {-0.7f, 0.7f}, {0.7f, 0.7f},
        {1.4f, 1.6f},  // drop shadow
    };
    const float inv_atlas_px = 1.0f / hd_atlas_px_;
    const float baseline_scale = kCapDsPx / 9.2f;

    for (size_t l = 0; l < lines.size(); ++l) {
        const SubLine& line = lines[l];
        const float line_ds_y = kBoxY0 + kLineTopPad + float(l) * kLineSpacing;
        for (size_t idx : line.indices) {
            const HdGlyph& g = hd_scratch_[idx];
            const HdAtlasGlyph* ag = get_hd_glyph(g.codepoint);
            if (!ag || ag->empty) continue;

            const float cell_ratio = g.cell_h / 16.0f;
            const float scale_x = kCapDsPx * cell_ratio * sx * inv_atlas_px;
            const float scale_y = kCapDsPx * cell_ratio * sy * inv_atlas_px;
            const float slot_left = where.x + (g.ds_x + line.shift_x + float(wide_extra)) * sx;
            const float slot_w = std::max(1.0f, g.slot_w) * sx;
            const float max_w = std::max(slot_w, std::max(1.0f, g.char_w) * sx) * 1.08f;

            const float draw_w = std::min(float(ag->w) * scale_x, max_w);
            const float draw_h = float(ag->h) * scale_y;
            const float draw_x = slot_left + (slot_w - draw_w) * 0.5f;
            const float base_y = where.y + (line_ds_y + g.baseline * baseline_scale - 1.0f) * sy;
            const float draw_y = base_y + float(ag->yoff) * scale_y;

            set_color(u_color_, kOutlineColor);
            for (const auto& [ox, oy] : kOutlineOffsets) {
                quad({draw_x + ox * ui, draw_y + oy * ui, draw_w, draw_h}, ag->u0, ag->v0, ag->u1, ag->v1);
            }

            const uint32_t color = (g.argb & 0x00FFFFFFu) == 0 ? 0xFFFFFFFFu : g.argb;
            set_color(u_color_, color);
            quad({draw_x, draw_y, draw_w, draw_h}, ag->u0, ag->v0, ag->u1, ag->v1);
        }
    }

    glDisable(GL_SCISSOR_TEST);
}

void GlPresenter::fill(const Rect& where, uint32_t argb) {
    glUniform1i(u_mode_, 1);
    set_color(u_color_, argb);
    quad(where, 0, 0, 0, 0);
}

float GlPresenter::text(float x, float y, float size, const std::string& s, uint32_t argb) {
    glUniform1i(u_mode_, 2);
    set_color(u_color_, argb);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, font_tex_);
    glActiveTexture(GL_TEXTURE0);
    float cx = x;
    for (unsigned char c : s) {
        if (c >= 128) c = '?';
        const float u0 = float(c % 16) * 8.0f / 128.0f, v0 = float(c / 16) * 8.0f / 64.0f;
        quad({cx, y, size, size}, u0, v0, u0 + 8.0f / 128.0f, v0 + 8.0f / 64.0f);
        cx += size;
    }
    return cx - x;
}

void GlPresenter::round_rect(const Rect& where, float radius, uint32_t argb, float border) {
    if (where.w <= 0 || where.h <= 0) return;
    glUniform1i(u_mode_, 3);
    set_color(u_color_, argb);
    glUniform4f(u_rect_, where.x, where.y, where.w, where.h);
    glUniform1f(u_radius_, std::clamp(radius, 0.0f, std::min(where.w, where.h) / 2));
    glUniform1f(u_border_, border);
    quad(where, 0, 0, 0, 0);
}

void GlPresenter::triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t argb) {
    glUniform1i(u_mode_, 1);
    set_color(u_color_, argb);
    const float v[12] = {x0, y0, 0, 0, x1, y1, 0, 0, x2, y2, 0, 0};
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, v);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void GlPresenter::clip(const Rect* where) {
    if (!where) {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    // (window pixels, top down; the scissor counts from the bottom)
    const int x0 = std::max(0, int(std::floor(where->x))), x1 = std::min(width_, int(std::ceil(where->x + where->w)));
    const int y0 = std::max(0, int(std::floor(where->y + shift_)));
    const int y1 = std::min(height_, int(std::ceil(where->y + shift_ + where->h)));
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, height_ - y1, std::max(0, x1 - x0), std::max(0, y1 - y0));
}

const GlPresenter::HdAtlasGlyph* GlPresenter::ui_glyph(uint32_t codepoint, int px) {
    const uint64_t key = uint64_t(px) << 32 | codepoint;
    if (auto it = ui_glyphs_.find(key); it != ui_glyphs_.end()) return &it->second;
    const stbtt_fontinfo* font = game::hd_font_info();
    if (!font) return nullptr;
    if (!ui_font_tex_) {
        glGenTextures(1, &ui_font_tex_);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, ui_font_tex_);
        std::vector<uint8_t> zeros(size_t(kUiAtlasSize) * size_t(kUiAtlasSize), 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, kUiAtlasSize, kUiAtlasSize, 0, GL_RED, GL_UNSIGNED_BYTE, zeros.data());
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glActiveTexture(GL_TEXTURE0);
    }
    const float scale = ui_font_scale(font, float(px));
    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char* bmp = stbtt_GetCodepointBitmap(font, scale, scale, int(codepoint), &w, &h, &xoff, &yoff);
    HdAtlasGlyph g;
    g.w = w, g.h = h, g.xoff = xoff, g.yoff = yoff;
    if (bmp && w > 0 && h > 0) {
        if (ui_pen_x_ + w + 1 > kUiAtlasSize) ui_pen_x_ = 1, ui_pen_y_ += ui_row_h_ + 1, ui_row_h_ = 0;
        if (ui_pen_y_ + h + 1 > kUiAtlasSize) {  // full: start again (what is drawn this frame is drawn already)
            ui_glyphs_.clear();
            ui_pen_x_ = ui_pen_y_ = 1, ui_row_h_ = 0;
        }
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, ui_font_tex_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, ui_pen_x_, ui_pen_y_, w, h, GL_RED, GL_UNSIGNED_BYTE, bmp);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glActiveTexture(GL_TEXTURE0);
        const float inv = 1.0f / float(kUiAtlasSize);
        g.u0 = float(ui_pen_x_) * inv, g.v0 = float(ui_pen_y_) * inv;
        g.u1 = float(ui_pen_x_ + w) * inv, g.v1 = float(ui_pen_y_ + h) * inv;
        g.empty = false;
        ui_pen_x_ += w + 1;
        ui_row_h_ = std::max(ui_row_h_, h);
    }
    if (bmp) stbtt_FreeBitmap(bmp, nullptr);
    return &ui_glyphs_.emplace(key, g).first->second;
}

float GlPresenter::ui_text(float x, float cy, float px, const std::string& s, uint32_t argb, int align) {
    const float width = ui_text_width(px, s);
    if (align == 1) x -= width / 2;
    else if (align == 2) x -= width;
    const stbtt_fontinfo* font = game::hd_font_info();
    if (!font) {  // (the 8x8 font: its letters as wide as tall)
        const float size = px * kUiFallbackScale;
        std::string ascii;
        for (uint32_t c : utf8_codepoints(s)) ascii += c < 128 ? char(c) : '?';
        text(std::round(x), std::round(cy - size / 2), size, ascii, argb);
        return width;
    }
    const int ipx = ui_font_px(px);
    const float scale = ui_font_scale(font, float(ipx));
    const float baseline = std::round(cy + ui_cap_height(font, float(ipx)) / 2);
    float pen = x;
    uint32_t prev = 0;
    for (uint32_t c : utf8_codepoints(s)) {
        if (prev) pen += float(stbtt_GetCodepointKernAdvance(font, int(prev), int(c))) * scale;
        const HdAtlasGlyph* g = ui_glyph(c, ipx);
        if (g && !g->empty) {
            glUniform1i(u_mode_, 2);
            set_color(u_color_, argb);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, ui_font_tex_);
            glActiveTexture(GL_TEXTURE0);
            quad({std::round(pen) + float(g->xoff), baseline + float(g->yoff), float(g->w), float(g->h)}, g->u0, g->v0,
                 g->u1, g->v1);
        }
        int advance = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(font, int(c), &advance, &bearing);
        pen += float(advance) * scale;
        prev = c;
    }
    return width;
}

void GlPresenter::set_ui_image(int slot, int w, int h, const uint32_t* argb) {
    if (slot < 0 || slot >= kUiImages) return;
    unsigned& t = ui_image_tex_[slot];
    ui_image_w_[slot] = w > 0 && h > 0 && argb ? w : 0;
    if (w <= 0 || h <= 0 || !argb) {
        if (t) glDeleteTextures(1, &t), t = 0;
        return;
    }
    std::vector<uint8_t> rgba(size_t(w) * size_t(h) * 4);
    for (size_t i = 0; i < size_t(w) * size_t(h); i++) {
        const uint32_t p = argb[i];
        rgba[i * 4 + 0] = uint8_t(p >> 16), rgba[i * 4 + 1] = uint8_t(p >> 8), rgba[i * 4 + 2] = uint8_t(p);
        rgba[i * 4 + 3] = uint8_t(p >> 24);
    }
    if (!t) glGenTextures(1, &t);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE0);
}

void GlPresenter::ui_image(int slot, const Rect& where, float alpha) {
    if (slot < 0 || slot >= kUiImages || !ui_image_tex_[slot]) return;
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, ui_image_tex_[slot]);
    // (drawn smaller than it is: smooth, else its pixels stay sharp)
    const GLint filter = where.w < float(ui_image_w_[slot]) - 0.5f ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(u_mode_, 4);
    set_color(u_color_, (uint32_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f) << 24) | 0xFFFFFF);
    quad(where, 0, 0, 1, 1);
}

void GlPresenter::ui_image_part(int slot, const Rect& where, float u0, float v0, float u1, float v1, float alpha) {
    if (slot < 0 || slot >= kUiImages || !ui_image_tex_[slot]) return;
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, ui_image_tex_[slot]);
    // (at its own size or a whole number of times larger, its pixels stay sharp; else smooth)
    const float times = where.w / std::max(1.0f, (u1 - u0) * float(ui_image_w_[slot]));
    const GLint filter = times > 0.99f && std::abs(times - std::round(times)) < 0.01f ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(u_mode_, 4);
    set_color(u_color_, (uint32_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f) << 24) | 0xFFFFFF);
    quad(where, u0, v0, u1, v1);
}

void GlPresenter::set_thumbnail(int slot, const uint32_t* pixels) {
    if (slot < 0 || slot * 2 + 1 >= kThumbLayers || !pixels) return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, thumb_tex_);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, slot * 2, 256, 192, 2, kEs ? GL_RGBA : GL_BGRA, GL_UNSIGNED_BYTE, pixels);
}

void GlPresenter::thumbnail(int slot, int layer, const Rect& where) {
    if (slot < 0 || slot * 2 + 1 >= kThumbLayers) return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, thumb_tex_);
    glUniform1i(u_mode_, 0);
    glUniform1f(u_layer_, float(slot * 2 + layer));
    glUniform1i(u_swap_, kEs ? 1 : 0);
    quad(where, 0, 0, 1, 1);
    glUniform1i(u_swap_, 0);
}

void GlPresenter::end() {
#if defined(NTR_GL_DIAGNOSTICS)
    // OpenGL error polling can force driver work on some phones; enable only for diagnosis.
    for (GLenum e; errors_logged_ < 40 && (e = glGetError()) != GL_NO_ERROR;)
        std::fprintf(stderr, "video: OpenGL error 0x%04x (%d logged)\n", unsigned(e), ++errors_logged_);
#endif
    glBindVertexArray(0);
    glUseProgram(0);
    const uint64_t swap_start = SDL_GetTicksNS();
    const bool swapped = SDL_GL_SwapWindow(window_);
    swap_ms_ = double(SDL_GetTicksNS() - swap_start) / 1e6;
    if (!swapped) {
        if (errors_logged_ < 40) {
            std::fprintf(stderr, "video: SDL_GL_SwapWindow failed: %s\n", SDL_GetError());
            ++errors_logged_;
        }
    }
}

bool GlPresenter::read_screens(const ntr::Frame& frame, std::vector<uint32_t>& out, int& width, int& height) {
    if (frame.top && frame.bottom) {
        width = 256;
        height = 384;
        out.resize(size_t(width) * height);
        std::memcpy(out.data(), frame.top, sizeof(uint32_t) * 256 * 192);
        std::memcpy(out.data() + 256 * 192, frame.bottom, sizeof(uint32_t) * 256 * 192);
        return true;
    }
    if (!frame.gl_texture) return false;
    int w = 0, h = 0;
    glBindTexture(GL_TEXTURE_2D_ARRAY, frame.gl_texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0, GL_TEXTURE_HEIGHT, &h);
    if (w <= 0 || h <= 0) return false;
    width = w;
    height = h * 2;
    out.resize(size_t(w) * h * 2);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    for (int layer = 0; layer < 2; layer++) {
        glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, frame.gl_texture, 0, layer);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glReadPixels(0, 0, w, h, kEs ? GL_RGBA : GL_BGRA, GL_UNSIGNED_BYTE, out.data() + size_t(layer) * w * h);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    if (kEs)  // (RGBA bytes: to 0xAARRGGBB)
        for (uint32_t& p : out) p = (p & 0xFF00FF00u) | (p & 0xFFu) << 16 | (p >> 16 & 0xFFu);
    return true;
}

void set_gl_attributes() {
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
#ifdef __ANDROID__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
}

void GlPresenter::release() { SDL_GL_MakeCurrent(window_, nullptr); }

bool GlPresenter::acquire() {
    if (!SDL_GL_MakeCurrent(window_, context_)) return false;
    return SDL_GL_GetCurrentContext() == context_ && program_ && glIsProgram(program_) && vao_ && glIsVertexArray(vao_);
}

bool GlPresenter::recover(std::string& error) {
    // A context lost by Android invalidates all GL names. Abandon those names instead of
    // deleting them in the replacement context, then create a fresh presenter context.
    SDL_GL_MakeCurrent(window_, nullptr);
    context_ = nullptr;
    program_ = vao_ = vbo_ = soft_tex_ = font_tex_ = hd_font_tex_ = read_fbo_ = thumb_tex_ = 0;
    ui_font_tex_ = 0;
    ui_glyphs_.clear();
    for (unsigned& t : ui_image_tex_) t = 0;
    for (int& w : ui_image_w_) w = 0;
    held_tex_[0] = held_tex_[1] = held_fbo_ = 0;
    held_w_ = held_h_ = 0;
    hd_atlas_px_ = 0.0f;
    hd_glyphs_.clear();
    checked_frame_texture_ = 0;
    checked_frame_texture_valid_ = true;
    u_view_ = u_mode_ = u_layer_ = u_color_ = u_tex_ = u_font_ = u_swap_ = -1;
    u_rect_ = u_radius_ = u_border_ = u_image_ = -1;
    gpu_ok_ = false;
    errors_logged_ = 0;
    version_.clear();
    return init(window_, error);
}

bool GlPresenter::can_display(const ntr::Frame& frame) const {
    if (SDL_GL_GetCurrentContext() != context_ || !program_ || !vao_)
        return false;
    // Frame texture names are stable during normal rendering. Checking GL object validity every frame
    // can serialize the CPU with the driver, so only validate when the runtime changes the texture.
    if (frame.gl_texture != checked_frame_texture_) {
        checked_frame_texture_ = frame.gl_texture;
        checked_frame_texture_valid_ = !frame.gl_texture || glIsTexture(frame.gl_texture);
    }
    return checked_frame_texture_valid_;
}

}  // namespace ntr
