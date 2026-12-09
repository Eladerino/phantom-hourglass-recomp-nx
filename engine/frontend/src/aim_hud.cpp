#include "aim_hud.hpp"

#include <algorithm>

#include "gl_present.hpp"

namespace ntr {

void draw_reticle(GlPresenter& gl, const Rect& bottom, int extra, float x, float y) {
    float cx = 0, cy = 0;
    from_ds(bottom, extra, x, y, cx, cy);
    const float u = std::max(1.0f, bottom.h / 192.0f);  // one DS pixel
    auto ring = [&](float r, float t, uint32_t argb) {
        gl.fill({cx - r, cy - r, 2 * r, t}, argb);
        gl.fill({cx - r, cy + r - t, 2 * r, t}, argb);
        gl.fill({cx - r, cy - r, t, 2 * r}, argb);
        gl.fill({cx + r - t, cy - r, t, 2 * r}, argb);
    };
    ring(6.0f * u, 3.0f * u, 0xC0000000u);
    ring(5.0f * u, 1.0f * u, 0xFFFFFFFFu);
    gl.fill({cx - 1.5f * u, cy - 1.5f * u, 3.0f * u, 3.0f * u}, 0xC0000000u);
    gl.fill({cx - 0.5f * u, cy - 0.5f * u, 1.0f * u, 1.0f * u}, 0xFFFFFFFFu);
}

}  // namespace ntr
