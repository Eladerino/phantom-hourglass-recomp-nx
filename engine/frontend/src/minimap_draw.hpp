// The PC minimap's frame (minimap.hpp), drawn by the game thread over the minimap's picture: a white edge, brighter
// with the mouse on it, and in the edit mode the menu's accent colour, its corner grips and a line saying the controls.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

#include "gl_present.hpp"
#include "minimap.hpp"

namespace ntr {

// `r`: where the minimap is drawn; `hot`: ntr::pad::map_hot (0 idle, 1 the mouse on it, 2 the edit mode).
inline void minimap_frame(GlPresenter& gl, const Rect& r, int hot, float win_w, float win_h, float ui) {
    const float t = std::max(2.0f, win_h * 0.004f);  // (the phone's edge)
    const uint32_t argb = hot == 2 ? 0xFF8AB4FFu : hot == 1 ? 0xFFFFFFFFu : 0x90FFFFFFu;
    gl.fill({r.x, r.y, r.w, t}, argb);
    gl.fill({r.x, r.y + r.h - t, r.w, t}, argb);
    gl.fill({r.x, r.y + t, t, r.h - 2 * t}, argb);
    gl.fill({r.x + r.w - t, r.y + t, t, r.h - 2 * t}, argb);
    if (hot != 2) return;
    const float g = std::max(3 * t, r.h * minimap::kCorner);  // the corner grips (a drag there sizes it)
    const float gt = 2 * t;
    for (int c = 0; c < 4; c++) {
        const float x = (c & 1) ? r.x + r.w - g : r.x, y = (c & 2) ? r.y + r.h - g : r.y;
        gl.fill({x, (c & 2) ? y + g - gt : y, g, gt}, argb);
        gl.fill({(c & 1) ? x + g - gt : x, y, gt, g}, argb);
    }
    const std::string hint = "Stick: move  L/R: size  A: done  B: cancel  Y: reset";
    const float size = std::min(12 * ui, (win_w - 16 * ui) / float(hint.size()));
    const float tw = size * float(hint.size()), bh = size + 8 * ui;
    const float x = std::clamp(r.x, 4 * ui, std::max(4 * ui, win_w - tw - 12 * ui));
    const float y = r.y + r.h + 6 * ui + bh <= win_h ? r.y + r.h + 6 * ui : std::max(0.0f, r.y - 6 * ui - bh);
    gl.fill({x - 4 * ui, y, tw + 8 * ui, bh}, 0xC0000000u);
    gl.text(x, y + 4 * ui, size, hint, 0xFFFFFFFFu);
}

}  // namespace ntr
