// --frame-time 2D sub-split (opt9 probe): where the "gpu2d" bucket (melonDS Event_LCD, the scanline events)
// goes in the deko3d renderer. Gated by `on` (set from RuntimeOptions::frame_time); off it is one load and
// branch per site. Ticks are the frame-time probe clock (ft_clock.hpp); the runtime prints and resets them with
// each frame-time window ("gpu2d-split:").
#pragma once

#include <cstdint>

#include "ft_clock.hpp"

namespace ntr::g2d {

enum : int {
    kVram = 0,     // engine: VRAM dirty DeriveState + MakeVRAMFlat_*Coherent (BG, BG ext pal, OBJ ext pal)
    kChecks,       // engine: register diffs + per-layer VRAM range / palette dirty checks
    kCfgUpload,    // engine: layer/scanline config writes + BG VRAM row and palette uploads
    kSprites,      // engine DrawSprites (OBJ VRAM flatten, OAM/VRAM uploads) + the sprite rebuild block
    kRedraw,       // engine sprite/section redraw + layer prerender; parent section render + capture
    kParentLine,   // parent DrawScanline's own per-line work (screen swap, capture offsets, aux copies)
    kVBlank,       // parent VBlank (submit, fence wait, readback)
    k3D,           // Start3DRendering (deko 3D frame record)
    kParentDraw,   // parent DrawScanline, whole (contains the engine scanline work)
    kParentSpr,    // parent DrawSprites, whole
    kN
};
enum : int { cBgVramLines = 0, cSpriteRebuilds, cLayerPrerenders, cSections, cParentSections, cCaptures, cN };

inline bool on = false;
inline uint64_t t[kN] = {};
inline uint64_t c[cN] = {};

inline uint64_t tick() { return on ? ntr::ftclock::now() : 0; }
// Adds the time since t0 to bucket k and restarts t0.
inline void lap(int k, uint64_t& t0) {
    if (!on) return;
    const uint64_t n = ntr::ftclock::now();
    t[k] += n - t0;
    t0 = n;
}
inline void count(int k, uint64_t v = 1) {
    if (on) c[k] += v;
}
struct Scope {
    int k;
    uint64_t t0;
    explicit Scope(int k_) : k(k_), t0(tick()) {}
    ~Scope() {
        if (on) t[k] += ntr::ftclock::now() - t0;
    }
};

}  // namespace ntr::g2d
