// ItemAim (frontend/src/item_aim.hpp): the item-aware aiming's profiles, and the mouse's place on the touch screen
// (layout.hpp, to_ds_aim) whatever the window's shape, layout and widescreen width.
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

#include "item_aim.hpp"
#include "layout.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

using ntr::AimCtx;
using ntr::AimOut;
using ntr::AimProfile;
using ntr::AimRaw;
using ntr::AimTuning;
using ntr::ItemAim;
using ntr::TouchPoint;

void test_names_and_speeds() {
    CHECK(std::string(ntr::aim_profile_name(AimProfile::None)) == "none");
    CHECK(std::string(ntr::aim_profile_name(AimProfile::Brush)) == "brush");
    for (int i = 1; i < 5; i++) CHECK(ntr::aim_speed_px(i) > ntr::aim_speed_px(i - 1));
    CHECK(ntr::aim_speed_px(-3) == ntr::aim_speed_px(0) && ntr::aim_speed_px(9) == ntr::aim_speed_px(4));
}

// No item (profile None): nothing at all - the Host keeps the Classic pointer.
void test_none_passes_through() {
    CHECK(!ItemAim::supports(AimProfile::None));
    ItemAim aim;
    AimCtx ctx;  // (None)
    AimRaw raw;
    raw.rt = 1.0f, raw.rx = 1.0f, raw.mouse_valid = true, raw.mouse_left = true, raw.mouse_x = 30, raw.mouse_y = 40;
    for (int i = 0; i < 10; i++) {
        const AimOut out = aim.step(ctx, raw, AimTuning{});
        CHECK(!out.touch.on);
        CHECK(!out.hud.shown);
        CHECK(!out.blow && !out.suppress_move);
    }
    CHECK(aim.profile() == AimProfile::None);
}

// The mouse over the touch screen -> DS pixels, and back (aim_hud.hpp draws with from_ds): exact for any window shape
// (4:3, 16:9, 21:9, a phone held upright), layout (the touch screen alone, both), stretched or not, any widescreen
// width; in a widescreen margin x goes beyond 0..255 so a direction from it is still right.
void test_mouse_mapping_every_aspect() {
    struct Win { float w, h; };
    const Win wins[] = {{1024, 768}, {1280, 720}, {1920, 1080}, {2560, 1080}, {3440, 1440}, {1280, 800},
                        {1080, 2400}, {2400, 1080}, {800, 600}, {500, 1000}};
    const int extras[] = {0, 21, 43, 64, 96};
    const ntr::Layout layouts[] = {ntr::Layout::Bottom, ntr::Layout::Both};
    for (const Win& win : wins)
        for (int extra : extras)
            for (ntr::Layout layout : layouts)
                for (int stretch = 0; stretch < 2; stretch++) {
                    const ntr::Views v = ntr::compute_views(win.w, win.h, layout, stretch != 0, extra, 1);
                    CHECK(v.bottom_shown && v.bottom.w > 0 && v.bottom.h > 0);
                    const float pts[][2] = {{128, 96}, {0, 0}, {255, 191}, {37.5f, 150.25f}, {-float(extra), 10},
                                            {255.0f + float(extra), 180}};
                    for (const auto& p : pts) {
                        float wx = 0, wy = 0, dx = 0, dy = 0;
                        ntr::from_ds(v.bottom, extra, p[0], p[1], wx, wy);
                        ntr::to_ds_aim(v.bottom, extra, wx, wy, dx, dy);
                        CHECK(std::fabs(dx - p[0]) < 0.01f && std::fabs(dy - p[1]) < 0.01f);
                        // (inside the DS's own 256: the same pixel the stylus mapping gives)
                        if (p[0] >= 0 && p[0] < 255 && p[1] < 191) {
                            int sx = 0, sy = 0;
                            ntr::to_ds(v.bottom, extra, wx + 0.01f, wy + 0.01f, sx, sy);
                            CHECK(std::abs(sx - int(std::floor(p[0] + 0.001f))) <= 1);
                            CHECK(std::abs(sy - int(std::floor(p[1] + 0.001f))) <= 1);
                        }
                    }
                    // the screen's middle is the DS's middle whatever the margins
                    float dx = 0, dy = 0;
                    ntr::to_ds_aim(v.bottom, extra, v.bottom.x + v.bottom.w / 2, v.bottom.y + v.bottom.h / 2, dx, dy);
                    CHECK(std::fabs(dx - 128.0f) < 0.01f && std::fabs(dy - 96.0f) < 0.01f);
                }
}

}  // namespace

int main() {
    test_names_and_speeds();
    test_none_passes_through();
    test_mouse_mapping_every_aspect();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("item_aim: all tests passed");
    return 0;
}
