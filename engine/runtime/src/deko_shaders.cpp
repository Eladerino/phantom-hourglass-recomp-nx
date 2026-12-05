// Switch-only. The deko3d 2D shader set (Slice 1) + staged compilation.
// See deko_shaders.hpp for the program map and the integer-math rationale.
//
// DKSH cache + uam worker-thread machinery is the spike's, moved here
// verbatim in shape (one shader per CompileWork now, not a VS+FS pair):
// the cache file is sdmc:/switch/ph-recomp/dksh.bin, magic "PHDK", version 1,
// keyed by FNV-1a over (version, frag-flag, GLSL source).
#include "deko_shaders.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <switch.h>

#include "uam_c.h"

namespace {

void shaders_log(const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "[dekoshaders] ");
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    va_end(ap);
    std::fflush(stderr);
}

uint32_t sh_align(uint32_t x, uint32_t a) { return (x + (a - 1)) & ~(a - 1); }

uint64_t fnv_hash(const void* p, size_t n, uint64_t h) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

constexpr uint32_t kCacheMagic = 0x5048444Bu;  // "PHDK"
constexpr uint32_t kCacheVersion = 1;          // bump with the uam patch level or the GLSL
constexpr const char* kCachePath = "sdmc:/switch/ph-recomp/dksh.bin";

uint64_t shader_key(bool frag, const char* src) {
    uint32_t v = kCacheVersion;
    uint64_t h = fnv_hash(&v, 4, 0xCBF29CE484222325ull);
    h = fnv_hash(&frag, 1, h);
    return fnv_hash(src, std::strlen(src), h) | 1;
}

// ---------------------------------------------------------------------------
// GLSL sources. All #version 320 es. Integer throughout where exactness
// demands it; see the header. UBO declarations mirror the C++ structs in
// deko_renderer2d.hpp (std140). Note the std140 array rule: arrays of
// scalars/vec2/vec4 stride 16 bytes, so uScreenSwap is uvec4[48] and
// uMosaicLine is ivec4[48], matching the GL shaders' declarations.
// Same trap for padding: "uint _pad0[3]" is 48 bytes in std140, not 12, so
// no padding array may sit in front of another member (std140 already aligns
// the array of structs after uVRAMMask to 16).
// ---------------------------------------------------------------------------

constexpr const char* kFullscreenVsSrc =
    "#version 320 es\n"
    "layout(location = 0) out vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "    v_uv = vec2(p.x, 1.0 - p.y);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

// Shared UBO declarations (verbatim in each FS that uses them).
constexpr const char* kUBOLayerConfig =
    "struct DekoBGConfig {\n"
    "    ivec2 Size;\n"
    "    int Type;\n"
    "    int PalOffset;\n"
    "    int TileOffset;\n"
    "    int MapOffset;\n"
    "    int Clamp;\n"
    "    int _pad0;\n"
    "};\n"
    "layout(std140, binding = 0) uniform ubLayerConfig {\n"
    "    uint uVRAMMask;\n"
    "    DekoBGConfig uBGConfig[4];\n"
    "};\n";

constexpr const char* kUBOSpriteConfig =
    "struct DekoOAM {\n"
    "    ivec2 Position;\n"
    "    ivec2 Flip;\n"
    "    ivec2 Size;\n"
    "    ivec2 BoundSize;\n"
    "    int OBJMode;\n"
    "    int Type;\n"
    "    int PalOffset;\n"
    "    int TileOffset;\n"
    "    int TileStride;\n"
    "    int Rotscale;\n"
    "    int BGPrio;\n"
    "    int Mosaic;\n"
    "};\n"
    "layout(std140, binding = 0) uniform ubSpriteConfig {\n"
    "    uint uVRAMMask;\n"
    "    ivec4 uRotscale[32];\n"
    "    DekoOAM uOAM[128];\n"
    "};\n";

constexpr const char* kUBOScanlineConfig =
    "struct DekoScanline {\n"
    "    ivec2 BGOffset[4];\n"
    "    ivec4 BGRotscale[2];\n"
    "    int BackColor;\n"
    "    uint WinRegs;\n"
    "    int WinMask;\n"
    "    int _pad0;\n"
    "    ivec4 WinPos;\n"
    "    ivec4 BGMosaicEnable;\n"
    "    ivec4 MosaicSize;\n"
    "};\n"
    "layout(std140, binding = 1) uniform ubScanlineConfig {\n"
    "    DekoScanline uScanline[192];\n"
    "};\n";

constexpr const char* kUBOCompositorConfig =
    "layout(std140, binding = 2) uniform ubCompositorConfig {\n"
    "    ivec4 uBGPrio;\n"
    "    int uEnableOBJ;\n"
    "    int uEnable3D;\n"
    "    int uBlendCnt;\n"
    "    int uBlendEffect;\n"
    "    ivec4 uBlendCoef;\n"
    "    int uScaleFactor;\n"
    "};\n";

// Palette unpack: raw RGB555 word -> 6-bit channels. Bit 15 is the green
// LSB for paletted pixels (soft spec §0); direct-colour bitmap pixels use
// UnpackDirect, which omits it (soft spec §4.2, §10.2).
constexpr const char* kPalUnpack =
    "ivec3 UnpackPal(uint c) {\n"
    "    ivec3 ret;\n"
    "    ret.r = int((c & 0x1Fu) << 1u);\n"
    "    ret.g = int(((c & 0x3E0u) >> 4u) | ((c & 0x8000u) >> 15u));\n"
    "    ret.b = int((c & 0x7C00u) >> 9u);\n"
    "    return ret;\n"
    "}\n"
    "ivec3 UnpackDirect(uint c) {\n"
    "    ivec3 ret;\n"
    "    ret.r = int((c & 0x1Fu) << 1u);\n"
    "    ret.g = int((c & 0x3E0u) >> 4u);\n"
    "    ret.b = int((c & 0x7C00u) >> 9u);\n"
    "    return ret;\n"
    "}\n";

constexpr const char* kVRAMReads =
    "int VRAMRead8(int addr) {\n"
    "    ivec2 coord = ivec2(addr & 0x3FF, (addr >> 10) & int(uVRAMMask));\n"
    "    return int(texelFetch(u_vram, coord, 0).r);\n"
    "}\n"
    "int VRAMRead16(int addr) {\n"
    "    ivec2 coord = ivec2(addr & 0x3FF, (addr >> 10) & int(uVRAMMask));\n"
    "    int lo = int(texelFetch(u_vram, coord, 0).r);\n"
    "    int hi = int(texelFetch(u_vram, coord + ivec2(1, 0), 0).r);\n"
    "    return lo | (hi << 8);\n"
    "}\n";

// --- LayerPre FS -----------------------------------------------------------
// Integer port of melonDS 2DLayerPreFS.glsl. Output is uvec4 to an
// RGBA8_Uint target: rgb = 6-bit colour << 2, a = 0 (transparent) or 255.
constexpr const char* kLayerPreFsSrc =
    "#version 320 es\n"
    "precision highp int;\n"
    "precision highp float;\n"
    "precision highp usampler2D;\n"
    "layout(binding = 0) uniform usampler2D u_vram;\n"
    "layout(binding = 1) uniform usampler2D u_pal;\n"
    "layout(std140, binding = 1) uniform ubLayerPreParams {\n"
    "    int uCurBG;\n"
    "    int _pad1[3];\n"
    "};\n"
    "layout(location = 0) in vec2 v_uv;\n"
    "layout(location = 0) out uvec4 oColor;\n"
    "PLACEHOLDER_UBO_LAYER\n"
    "PLACEHOLDER_PAL\n"
    "PLACEHOLDER_VRAMREADS\n"
    "ivec3 GetBGPalEntry(int layer, int pal, int id) {\n"
    "    ivec2 coord = ivec2(id, uBGConfig[layer].PalOffset + pal);\n"
    "    return UnpackPal(texelFetch(u_pal, coord, 0).r);\n"
    "}\n"
    "ivec4 GetBGLayerPixel(int layer, ivec2 coord) {\n"
    "    ivec4 ret;\n"
    "    if (uBGConfig[layer].Type == 0) {\n"
    "        int mapoffset = uBGConfig[layer].MapOffset +\n"
    "            (((coord.x >> 3) & 0x1F) << 1) +\n"
    "            (((coord.y >> 3) & 0x1F) << 6);\n"
    "        if (uBGConfig[layer].Size.y == 512) {\n"
    "            if (uBGConfig[layer].Size.x == 512) {\n"
    "                mapoffset += (((coord.x >> 8) & 0x1) << 11) +\n"
    "                             (((coord.y >> 8) & 0x1) << 12);\n"
    "            } else {\n"
    "                mapoffset += (((coord.y >> 8) & 0x1) << 11);\n"
    "            }\n"
    "        } else if (uBGConfig[layer].Size.x == 512) {\n"
    "            mapoffset += (((coord.x >> 8) & 0x1) << 11);\n"
    "        }\n"
    "        int mapval = VRAMRead16(mapoffset);\n"
    "        int tileoffset = (uBGConfig[layer].TileOffset << 1) + ((mapval & 0x3FF) << 6);\n"
    "        if ((mapval & (1 << 10)) != 0) tileoffset += (7 - (coord.x & 0x7));\n"
    "        else tileoffset += (coord.x & 0x7);\n"
    "        if ((mapval & (1 << 11)) != 0) tileoffset += ((7 - (coord.y & 0x7)) << 3);\n"
    "        else tileoffset += ((coord.y & 0x7) << 3);\n"
    "        int col = VRAMRead8(tileoffset >> 1);\n"
    "        if ((tileoffset & 0x1) != 0) col >>= 4;\n"
    "        else col &= 0xF;\n"
    "        col += ((mapval >> 12) << 4);\n"
    "        ret = ivec4(GetBGPalEntry(layer, 0, col), ((col & 0xF) == 0) ? 0 : 1);\n"
    "    } else if (uBGConfig[layer].Type == 1) {\n"
    "        int mapoffset = uBGConfig[layer].MapOffset +\n"
    "            (((coord.x >> 3) & 0x1F) << 1) +\n"
    "            (((coord.y >> 3) & 0x1F) << 6);\n"
    "        if (uBGConfig[layer].Size.y == 512) {\n"
    "            if (uBGConfig[layer].Size.x == 512) {\n"
    "                mapoffset += (((coord.x >> 8) & 0x1) << 11) +\n"
    "                             (((coord.y >> 8) & 0x1) << 12);\n"
    "            } else {\n"
    "                mapoffset += (((coord.y >> 8) & 0x1) << 11);\n"
    "            }\n"
    "        } else if (uBGConfig[layer].Size.x == 512) {\n"
    "            mapoffset += (((coord.x >> 8) & 0x1) << 11);\n"
    "        }\n"
    "        int mapval = VRAMRead16(mapoffset);\n"
    "        int tileoffset = uBGConfig[layer].TileOffset + ((mapval & 0x3FF) << 6);\n"
    "        if ((mapval & (1 << 10)) != 0) tileoffset += (7 - (coord.x & 0x7));\n"
    "        else tileoffset += (coord.x & 0x7);\n"
    "        if ((mapval & (1 << 11)) != 0) tileoffset += ((7 - (coord.y & 0x7)) << 3);\n"
    "        else tileoffset += ((coord.y & 0x7) << 3);\n"
    "        int col = VRAMRead8(tileoffset);\n"
    "        int pal = (uBGConfig[layer].PalOffset != 0) ? (mapval >> 12) : 0;\n"
    "        ret = ivec4(GetBGPalEntry(layer, pal, col), (col == 0) ? 0 : 1);\n"
    "    } else if (uBGConfig[layer].Type == 2) {\n"
    "        int mapoffset = uBGConfig[layer].MapOffset +\n"
    "            (coord.x >> 3) +\n"
    "            ((coord.y >> 3) * (uBGConfig[layer].Size.x >> 3));\n"
    "        int mapval = VRAMRead8(mapoffset);\n"
    "        int tileoffset = uBGConfig[layer].TileOffset + (mapval << 6);\n"
    "        tileoffset += ((coord.y & 0x7) << 3);\n"
    "        tileoffset += (coord.x & 0x7);\n"
    "        int col = VRAMRead8(tileoffset);\n"
    "        ret = ivec4(GetBGPalEntry(layer, 0, col), (col == 0) ? 0 : 1);\n"
    "    } else if (uBGConfig[layer].Type == 3) {\n"
    "        int mapoffset = uBGConfig[layer].MapOffset +\n"
    "            (((coord.x >> 3) +\n"
    "            ((coord.y >> 3) * (uBGConfig[layer].Size.x >> 3))) << 1);\n"
    "        int mapval = VRAMRead16(mapoffset);\n"
    "        int tileoffset = uBGConfig[layer].TileOffset + ((mapval & 0x3FF) << 6);\n"
    "        if ((mapval & (1 << 10)) != 0) tileoffset += (7 - (coord.x & 0x7));\n"
    "        else tileoffset += (coord.x & 0x7);\n"
    "        if ((mapval & (1 << 11)) != 0) tileoffset += ((7 - (coord.y & 0x7)) << 3);\n"
    "        else tileoffset += ((coord.y & 0x7) << 3);\n"
    "        int col = VRAMRead8(tileoffset);\n"
    "        int pal = (uBGConfig[layer].PalOffset != 0) ? (mapval >> 12) : 0;\n"
    "        ret = ivec4(GetBGPalEntry(layer, pal, col), (col == 0) ? 0 : 1);\n"
    "    } else if (uBGConfig[layer].Type == 4) {\n"
    "        int mapoffset = uBGConfig[layer].MapOffset +\n"
    "            coord.x +\n"
    "            (coord.y * uBGConfig[layer].Size.x);\n"
    "        int col = VRAMRead8(mapoffset);\n"
    "        ret = ivec4(GetBGPalEntry(layer, 0, col), (col == 0) ? 0 : 1);\n"
    "    } else {\n"
    "        int mapoffset = uBGConfig[layer].MapOffset +\n"
    "            ((coord.x + (coord.y * uBGConfig[layer].Size.x)) << 1);\n"
    "        int col = VRAMRead16(mapoffset);\n"
    "        ret = ivec4(UnpackDirect(uint(col)), (col >> 15) & 0x1);\n"
    "    }\n"
    "    return ret;\n"
    "}\n"
    "void main() {\n"
    "    ivec2 coord = ivec2(v_uv * vec2(uBGConfig[uCurBG].Size));\n"
    "    ivec4 px = GetBGLayerPixel(uCurBG, coord);\n"
    "    oColor = uvec4(uvec3(px.rgb << 2), (px.a == 0) ? 0u : 255u);\n"
    "}\n";

// --- SpritePre VS/FS -------------------------------------------------------
// SpritePreVS: per-vertex atlas cell position; fTexcoord is the sprite-local
// pixel coordinate (integer-valued at vertices, +0.5 at fragment centres).
constexpr const char* kSpritePreVsSrc =
    "#version 320 es\n"
    "PLACEHOLDER_UBO_SPRITE\n"
    "layout(location = 0) in ivec2 vPosition;\n"
    "layout(location = 1) in int vSpriteIndex;\n"
    "flat out int fSpriteIndex;\n"
    "out vec2 fTexcoord;\n"
    "void main() {\n"
    "    ivec2 sprpos = ivec2((vSpriteIndex & 0xF) * 64, (vSpriteIndex >> 4) * 64);\n"
    "    ivec2 sprsize = uOAM[vSpriteIndex].Size;\n"
    "    vec2 vtxpos = vec2(sprpos) + (vec2(vPosition) * vec2(sprsize));\n"
    "    vec2 fbsize = vec2(1024, 512);\n"
    "    gl_Position = vec4(vtxpos.x * 2.0 / fbsize.x - 1.0,\n"
    "                       1.0 - vtxpos.y * 2.0 / fbsize.y, 0.0, 1.0);\n"
    "    fSpriteIndex = vSpriteIndex;\n"
    "    fTexcoord = vec2(vPosition) * vec2(sprsize);\n"
    "}\n";

// SpritePreFS: integer port of melonDS 2DSpritePreFS.glsl.
constexpr const char* kSpritePreFsSrc =
    "#version 320 es\n"
    "precision highp int;\n"
    "precision highp float;\n"
    "precision highp usampler2D;\n"
    "layout(binding = 0) uniform usampler2D u_vram;\n"
    "layout(binding = 1) uniform usampler2D u_pal;\n"
    "flat in int fSpriteIndex;\n"
    "in vec2 fTexcoord;\n"
    "layout(location = 0) out uvec4 oColor;\n"
    "PLACEHOLDER_UBO_SPRITE\n"
    "PLACEHOLDER_PAL\n"
    "PLACEHOLDER_VRAMREADS\n"
    "ivec3 GetOBJPalEntry(int pal, int id) {\n"
    "    ivec2 coord = ivec2(id, pal);\n"
    "    return UnpackPal(texelFetch(u_pal, coord, 0).r);\n"
    "}\n"
    "ivec4 GetSpritePixel(int sprite, ivec2 coord) {\n"
    "    ivec4 ret;\n"
    "    if (uOAM[sprite].Type == 0) {\n"
    "        int tileoffset = uOAM[sprite].TileOffset +\n"
    "            ((coord.x >> 3) * 32) +\n"
    "            ((coord.y >> 3) * uOAM[sprite].TileStride) +\n"
    "            ((coord.x & 0x7) >> 1) +\n"
    "            ((coord.y & 0x7) << 2);\n"
    "        int col = VRAMRead8(tileoffset);\n"
    "        if ((coord.x & 1) != 0) col >>= 4;\n"
    "        else col &= 0xF;\n"
    "        col += uOAM[sprite].PalOffset;\n"
    "        ret = ivec4(GetOBJPalEntry(0, col), ((col & 0xF) == 0) ? 0 : 1);\n"
    "    } else if (uOAM[sprite].Type == 1) {\n"
    "        int tileoffset = uOAM[sprite].TileOffset +\n"
    "            ((coord.x >> 3) * 64) +\n"
    "            ((coord.y >> 3) * uOAM[sprite].TileStride) +\n"
    "             (coord.x & 0x7) +\n"
    "            ((coord.y & 0x7) << 3);\n"
    "        int col = VRAMRead8(tileoffset);\n"
    "        ret = ivec4(GetOBJPalEntry(uOAM[sprite].PalOffset, col), (col == 0) ? 0 : 1);\n"
    "    } else {\n"
    "        int tileoffset = uOAM[sprite].TileOffset +\n"
    "            (coord.x * 2) +\n"
    "            (coord.y * uOAM[sprite].TileStride);\n"
    "        int col = VRAMRead16(tileoffset);\n"
    "        ret = ivec4(UnpackDirect(uint(col)), (col >> 15) & 0x1);\n"
    "    }\n"
    "    return ret;\n"
    "}\n"
    "void main() {\n"
    "    ivec4 px = GetSpritePixel(fSpriteIndex, ivec2(fTexcoord));\n"
    "    oColor = uvec4(uvec3(px.rgb << 2), (px.a == 0) ? 0u : 255u);\n"
    "}\n";

// --- Sprite VS/FS ----------------------------------------------------------
// SpriteVS: screen quad from the CPU vertex buffer. Depth is the priority
// key (totalprio/512, exact in float32). fTexcoord is centred for rotscale
// sprites, flipped for normal sprites (integer ternary, exact).
constexpr const char* kSpriteVsSrc =
    "#version 320 es\n"
    "PLACEHOLDER_UBO_SPRITE\n"
    "layout(location = 0) in ivec2 vPosition;\n"
    "layout(location = 1) in ivec2 vTexcoord;\n"
    "layout(location = 2) in int vSpriteIndex;\n"
    "flat out int fSpriteIndex;\n"
    "out vec2 fPosition;\n"
    "out vec2 fTexcoord;\n"
    "void main() {\n"
    "    vec2 sprsize = vec2(uOAM[vSpriteIndex].BoundSize);\n"
    "    vec2 fbsize = vec2(256, 192);\n"
    "    int totalprio = (uOAM[vSpriteIndex].BGPrio * 128) + vSpriteIndex;\n"
    "    float z = float(totalprio) / 512.0;\n"
    "    gl_Position = vec4(vec2(vPosition).x * 2.0 / fbsize.x - 1.0,\n"
    "                       1.0 - vec2(vPosition).y * 2.0 / fbsize.y, z, 1.0);\n"
    "    fPosition = vec2(vPosition);\n"
    "    fSpriteIndex = vSpriteIndex;\n"
    "    if (uOAM[vSpriteIndex].Rotscale == -1) {\n"
    "        vec2 tmp = vec2(vTexcoord) * sprsize;\n"
    "        fTexcoord = vec2(uOAM[vSpriteIndex].Flip.x != 0 ? sprsize.x - tmp.x : tmp.x,\n"
    "                         uOAM[vSpriteIndex].Flip.y != 0 ? sprsize.y - tmp.y : tmp.y);\n"
    "    } else {\n"
    "        fTexcoord = (vec2(vTexcoord) * sprsize) - (sprsize / 2.0);\n"
    "    }\n"
    "}\n";

// SpriteFS: integer port of melonDS 2DSpriteFS.glsl. The rotscale transform
// is the soft renderer's integer form (soft spec §7.3):
//   rotX = c.x*A + c.y*B + (Size.x<<7), rotY = c.x*C + c.y*D + (Size.y<<7)
//   in-bounds iff (u32)rotX < (u32)(Size.x<<8) and same for Y; tex = rot>>8.
// Bitmap-sprite alpha is stored as PalOffset<<3 (the compositor's >>3
// recovers PalOffset exactly — no /31 float round-trip).
// Capture sprites (Type 3/4) are Slice 3; UpdateOAM never assigns them
// in Slice 1.
constexpr const char* kSpriteFsSrc =
    "#version 320 es\n"
    "precision highp int;\n"
    "precision highp float;\n"
    "precision highp usampler2D;\n"
    "layout(binding = 0) uniform usampler2D u_sprite;\n"
    "precision highp usampler2DArray;\n"
    "layout(binding = 1) uniform usampler2DArray u_cap128;\n"
    "layout(binding = 2) uniform usampler2DArray u_cap256;\n"
    "layout(std140, binding = 1) uniform ubSpriteScanlineConfig {\n"
    "    ivec4 uMosaicLine[48];\n"
    "};\n"
    "layout(std140, binding = 2) uniform ubSpriteParams {\n"
    "    int uRenderTransparent;\n"
    "    int _pad2[3];\n"
    "};\n"
    "flat in int fSpriteIndex;\n"
    "in vec2 fPosition;\n"
    "in vec2 fTexcoord;\n"
    "layout(location = 0) out uvec4 oColor;\n"
    "layout(location = 1) out uvec4 oFlags;\n"
    "PLACEHOLDER_UBO_SPRITE\n"
    "void main() {\n"
    "    ivec2 coord = ivec2(fTexcoord);\n"
    "    if (uOAM[fSpriteIndex].Mosaic != 0) {\n"
    "        int line = int(fPosition.y);\n"
    "        int mosline = uMosaicLine[line >> 2][line & 0x3];\n"
    "        int ymin = 0;\n"
    "        if (uOAM[fSpriteIndex].Rotscale != -1)\n"
    "            ymin = -uOAM[fSpriteIndex].Size.y / 2;\n"
    "        int mosy = coord.y - (line - mosline);\n"
    "        if (coord.y >= ymin)\n"
    "            coord.y = max(mosy, ymin);\n"
    "    }\n"
    "    if (uOAM[fSpriteIndex].Rotscale != -1) {\n"
    "        ivec2 sprsize = uOAM[fSpriteIndex].Size;\n"
    "        ivec4 rs = uRotscale[uOAM[fSpriteIndex].Rotscale];\n"
    "        int rotX = coord.x * rs.x + coord.y * rs.y + (sprsize.x << 7);\n"
    "        int rotY = coord.x * rs.z + coord.y * rs.w + (sprsize.y << 7);\n"
    "        if (uint(rotX) >= uint(sprsize.x << 8) || uint(rotY) >= uint(sprsize.y << 8))\n"
    "            discard;\n"
    "        coord = ivec2(rotX >> 8, rotY >> 8);\n"
    "    }\n"
    "    if (uRenderTransparent != 0) {\n"
    "        uvec4 flags = uvec4(0u);\n"
    "        if (uOAM[fSpriteIndex].Mosaic != 0)\n"
    "            flags.g = 255u;\n"
    "        flags.a = uint(uOAM[fSpriteIndex].BGPrio);\n"
    "        oColor = uvec4(0u);\n"
    "        oFlags = flags;\n"
    "        return;\n"
    "    }\n"
    "    uvec4 col;\n"
    "    if (uOAM[fSpriteIndex].Type == 3) {\n"
    "        ivec2 c = (coord + (ivec2(uOAM[fSpriteIndex].TileOffset) >> ivec2(1, 8))) & 127;\n"
    "        col = texelFetch(u_cap128, ivec3(c, uOAM[fSpriteIndex].TileStride), 0);\n"
    "    } else if (uOAM[fSpriteIndex].Type == 4) {\n"
    "        ivec2 c = (coord + (ivec2(uOAM[fSpriteIndex].TileOffset) >> ivec2(1, 9))) & 255;\n"
    "        col = texelFetch(u_cap256, ivec3(c, uOAM[fSpriteIndex].TileStride), 0);\n"
    "    } else {\n"
    "        ivec2 basecoord = ivec2((fSpriteIndex & 0xF) * 64, (fSpriteIndex >> 4) * 64);\n"
    "        col = texelFetch(u_sprite, basecoord + coord, 0);\n"
    "    }\n"
    "    if (col.a == 0u) discard;\n"
    "    uvec4 flags = uvec4(0u);\n"
    "    if (uOAM[fSpriteIndex].OBJMode == 2) {\n"
    "        flags.b = 255u;\n"
    "    } else {\n"
    "        if (uOAM[fSpriteIndex].OBJMode == 1) {\n"
    "            flags.r = 1u;\n"
    "        } else if (uOAM[fSpriteIndex].OBJMode == 3) {\n"
    "            col.a = uint(uOAM[fSpriteIndex].PalOffset << 3);\n"
    "            flags.r = 2u;\n"
    "        }\n"
    "        if (uOAM[fSpriteIndex].Mosaic != 0)\n"
    "            flags.g = 255u;\n"
    "        flags.a = uint(uOAM[fSpriteIndex].BGPrio);\n"
    "    }\n"
    "    oColor = col;\n"
    "    oFlags = flags;\n"
    "}\n";

// --- Compositor FS ---------------------------------------------------------
// Integer port of melonDS 2DCompositorFS.glsl. Per-layer fetch returns
// ivec4 (rgb = 6-bit colour, a = 0 transparent / 31 opaque); the priority
// loop, window selection and blend math are the GL's (already integer and
// matching the soft spec §9), with the float hazards replaced:
//  * text mosaic is a subtraction before the wrap (soft §2);
//  * affine is integer (ref + x*A) >> 8 with the exact soft overflow test
//    (soft §3/§4.2 — the coordmask test and the pixel-range test coincide
//    for square layers) and mosaic subtraction (finalX -= MosaicX*A);
//  * the 3D layer (Type 6, BG0) reads the opaque-black stand-in texture
//    with the GL's CLAMP_TO_BORDER behaviour (out of range -> transparent).
// Output is uvec4 to the RGBA8_Uint OutputTex: rgb = 6-bit << 2, a = 255
// (the 6-bit-packed form Slice 3's capture needs).
constexpr const char* kCompositorFsSrc =
    "#version 320 es\n"
    "precision highp int;\n"
    "precision highp float;\n"
    "precision highp usampler2D;\n"
    "layout(binding = 0) uniform usampler2D u_bg0;\n"
    "layout(binding = 1) uniform usampler2D u_bg1;\n"
    "layout(binding = 2) uniform usampler2D u_bg2;\n"
    "layout(binding = 3) uniform usampler2D u_bg3;\n"
    "layout(binding = 4) uniform usampler2D u_obj_color;\n"
    "layout(binding = 5) uniform usampler2D u_obj_flags;\n"
    "layout(binding = 6) uniform usampler2D u_mosaic;\n"
    "precision highp usampler2DArray;\n"
    "layout(binding = 7) uniform usampler2DArray u_cap128;\n"
    "layout(binding = 8) uniform usampler2DArray u_cap256;\n"
    "layout(location = 0) in vec2 v_uv;\n"
    "layout(location = 0) out uvec4 oColor;\n"
    "PLACEHOLDER_UBO_LAYER\n"
    "PLACEHOLDER_UBO_SCANLINE\n"
    "PLACEHOLDER_UBO_COMP\n"
    "int MosaicX = 0;\n"
    "ivec2 Hires = ivec2(0);\n"  // this pixel in the (256 x 192) * scale picture (OBJ, 3D)
    "ivec3 ConvertColor(int col) {\n"
    "    ivec3 ret;\n"
    "    ret.r = (col & 0x1F) << 1;\n"
    "    ret.g = ((col & 0x3E0) >> 4) | (col >> 15);\n"
    "    ret.b = (col & 0x7C00) >> 9;\n"
    "    return ret;\n"
    "}\n"
    "ivec4 LayerPixel(int layer, ivec2 texel) {\n"
    "    uvec4 t;\n"
    "    if (layer == 0) t = texelFetch(u_bg0, texel, 0);\n"
    "    else if (layer == 1) t = texelFetch(u_bg1, texel, 0);\n"
    "    else if (layer == 2) t = texelFetch(u_bg2, texel, 0);\n"
    "    else t = texelFetch(u_bg3, texel, 0);\n"
    "    return ivec4(ivec3(t.rgb) >> 2, int(t.a) >> 3);\n"
    "}\n"
    "ivec4 BG0CalcAndFetch(int x, int line) {\n"
    "    ivec2 bgoffset = uScanline[line].BGOffset[0];\n"
    "    if (uBGConfig[0].Type == 6) {\n"
    "        int tx = bgoffset.x + x;\n"
    "        if (tx < 0 || tx >= 256) return ivec4(0);\n"
    "        return LayerPixel(0, ivec2(bgoffset.x * uScaleFactor + Hires.x, Hires.y));\n"
    "    }\n"
    "    int mx = (uScanline[line].BGMosaicEnable[0] != 0) ? MosaicX : 0;\n"
    "    int tx = (bgoffset.x + x - mx) & (uBGConfig[0].Size.x - 1);\n"
    "    int ty = bgoffset.y & (uBGConfig[0].Size.y - 1);\n"
    "    return LayerPixel(0, ivec2(tx, ty));\n"
    "}\n"
    "ivec4 BG1CalcAndFetch(int x, int line) {\n"
    "    ivec2 bgoffset = uScanline[line].BGOffset[1];\n"
    "    int mx = (uScanline[line].BGMosaicEnable[1] != 0) ? MosaicX : 0;\n"
    "    int tx = (bgoffset.x + x - mx) & (uBGConfig[1].Size.x - 1);\n"
    "    int ty = bgoffset.y & (uBGConfig[1].Size.y - 1);\n"
    "    return LayerPixel(1, ivec2(tx, ty));\n"
    "}\n"
    "ivec4 CaptureFetch(int layer, int x, int y) {\n"
    "    y += uBGConfig[layer].MapOffset;\n"
    "    ivec2 size = uBGConfig[layer].Size;\n"
    "    if (uBGConfig[layer].Clamp != 0 && (x < 0 || x >= size.x || y < 0 || y >= size.y))\n"
    "        return ivec4(0);\n"
    "    ivec3 c = ivec3(x & (size.x - 1), y & (size.y - 1), uBGConfig[layer].TileOffset);\n"
    "    uvec4 t = (uBGConfig[layer].Type == 7) ? texelFetch(u_cap128, c, 0) : texelFetch(u_cap256, c, 0);\n"
    "    return ivec4(ivec3(t.rgb) >> 2, int(t.a) >> 3);\n"
    "}\n"
    "ivec4 BG2CalcAndFetch(int x, int line) {\n"
    "    ivec2 bgoffset = uScanline[line].BGOffset[2];\n"
    "    if (uBGConfig[2].Type >= 2) {\n"
    "        ivec4 rs = uScanline[line].BGRotscale[0];\n"
    "        int finalX = bgoffset.x + x * rs.x;\n"
    "        int finalY = bgoffset.y + x * rs.z;\n"
    "        if (uScanline[line].BGMosaicEnable[2] != 0) {\n"
    "            finalX -= MosaicX * rs.x;\n"
    "            finalY -= MosaicX * rs.z;\n"
    "        }\n"
    "        int mapX = finalX >> 8;\n"
    "        int mapY = finalY >> 8;\n"
    "        if (uBGConfig[2].Type >= 7) return CaptureFetch(2, mapX, mapY);\n"
    "        if (uBGConfig[2].Clamp != 0) {\n"
    "            if (mapX < 0 || mapX >= uBGConfig[2].Size.x ||\n"
    "                mapY < 0 || mapY >= uBGConfig[2].Size.y)\n"
    "                return ivec4(0);\n"
    "        }\n"
    "        return LayerPixel(2, ivec2(mapX & (uBGConfig[2].Size.x - 1),\n"
    "                                   mapY & (uBGConfig[2].Size.y - 1)));\n"
    "    }\n"
    "    int mx = (uScanline[line].BGMosaicEnable[2] != 0) ? MosaicX : 0;\n"
    "    int tx = (bgoffset.x + x - mx) & (uBGConfig[2].Size.x - 1);\n"
    "    int ty = bgoffset.y & (uBGConfig[2].Size.y - 1);\n"
    "    return LayerPixel(2, ivec2(tx, ty));\n"
    "}\n"
    "ivec4 BG3CalcAndFetch(int x, int line) {\n"
    "    ivec2 bgoffset = uScanline[line].BGOffset[3];\n"
    "    if (uBGConfig[3].Type >= 2) {\n"
    "        ivec4 rs = uScanline[line].BGRotscale[1];\n"
    "        int finalX = bgoffset.x + x * rs.x;\n"
    "        int finalY = bgoffset.y + x * rs.z;\n"
    "        if (uScanline[line].BGMosaicEnable[3] != 0) {\n"
    "            finalX -= MosaicX * rs.x;\n"
    "            finalY -= MosaicX * rs.z;\n"
    "        }\n"
    "        int mapX = finalX >> 8;\n"
    "        int mapY = finalY >> 8;\n"
    "        if (uBGConfig[3].Type >= 7) return CaptureFetch(3, mapX, mapY);\n"
    "        if (uBGConfig[3].Clamp != 0) {\n"
    "            if (mapX < 0 || mapX >= uBGConfig[3].Size.x ||\n"
    "                mapY < 0 || mapY >= uBGConfig[3].Size.y)\n"
    "                return ivec4(0);\n"
    "        }\n"
    "        return LayerPixel(3, ivec2(mapX & (uBGConfig[3].Size.x - 1),\n"
    "                                   mapY & (uBGConfig[3].Size.y - 1)));\n"
    "    }\n"
    "    int mx = (uScanline[line].BGMosaicEnable[3] != 0) ? MosaicX : 0;\n"
    "    int tx = (bgoffset.x + x - mx) & (uBGConfig[3].Size.x - 1);\n"
    "    int ty = bgoffset.y & (uBGConfig[3].Size.y - 1);\n"
    "    return LayerPixel(3, ivec2(tx, ty));\n"
    "}\n"
    "void CalcSpriteMosaic(int x, int line, out ivec4 objflags, out ivec4 objcolor) {\n"
    "    objflags = ivec4(0);\n"
    "    objcolor = ivec4(0);\n"
    "    for (int i = 0; i < 16; i++) {\n"
    "        int curx = x - 15 + i;\n"
    "        if (curx < 0) {\n"
    "            objflags = ivec4(0);\n"
    "            objcolor = ivec4(0);\n"
    "        } else {\n"
    "            int mosx = int(texelFetch(u_mosaic, ivec2(curx, uScanline[line].MosaicSize.z), 0).r);\n"
    "            uvec4 color = texelFetch(u_obj_color, ivec2(curx, line) * uScaleFactor, 0);\n"
    "            ivec4 flags = ivec4(texelFetch(u_obj_flags, ivec2(curx, line) * uScaleFactor, 0));\n"
    "            bool latch = false;\n"
    "            if (mosx == 0) latch = true;\n"
    "            else if (flags.g == 0) latch = true;\n"
    "            else if (objflags.g == 0) latch = true;\n"
    "            else if (flags.a < objflags.a) latch = true;\n"
    "            if (latch) {\n"
    "                objflags = flags;\n"
    "                objcolor = ivec4(ivec3(color.rgb) >> 2, int(color.a) >> 3);\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "}\n"
    "ivec4 CompositeLayers() {\n"
    "    ivec2 coord = ivec2(v_uv * vec2(256, 192));\n"
    "    Hires = ivec2(v_uv * vec2(256 * uScaleFactor, 192 * uScaleFactor));\n"
    "    int xpos = coord.x;\n"
    "    int line = coord.y;\n"
    "    if (uScanline[line].MosaicSize.x > 0)\n"
    "        MosaicX = int(texelFetch(u_mosaic, ivec2(xpos, uScanline[line].MosaicSize.x), 0).r);\n"
    "    ivec4 col1 = ivec4(ConvertColor(uScanline[line].BackColor), 0x20);\n"
    "    int mask1 = 0x20;\n"
    "    ivec4 col2 = ivec4(0);\n"
    "    int mask2 = 0;\n"
    "    bool specialcase = false;\n"
    "    ivec4 layercol[4];\n"
    "    layercol[0] = BG0CalcAndFetch(xpos, line);\n"
    "    layercol[1] = BG1CalcAndFetch(xpos, line);\n"
    "    layercol[2] = BG2CalcAndFetch(xpos, line);\n"
    "    layercol[3] = BG3CalcAndFetch(xpos, line);\n"
    "    ivec4 objflags;\n"
    "    ivec4 objcolor;\n"
    "    if (uScanline[line].MosaicSize.z > 0) {\n"
    "        CalcSpriteMosaic(xpos, line, objflags, objcolor);\n"
    "    } else {\n"
    "        uvec4 c = texelFetch(u_obj_color, Hires, 0);\n"
    "        uvec4 f = texelFetch(u_obj_flags, Hires, 0);\n"
    "        objcolor = ivec4(ivec3(c.rgb) >> 2, int(c.a) >> 3);\n"
    "        objflags = ivec4(f);\n"
    "    }\n"
    "    int winmask = uScanline[line].WinMask;\n"
    "    bool inside_win0, inside_win1;\n"
    "    if (xpos < uScanline[line].WinPos[0])\n"
    "        inside_win0 = ((winmask & (1 << 0)) != 0);\n"
    "    else if (xpos < uScanline[line].WinPos[1])\n"
    "        inside_win0 = ((winmask & (1 << 1)) != 0);\n"
    "    else\n"
    "        inside_win0 = ((winmask & (1 << 2)) != 0);\n"
    "    if (xpos < uScanline[line].WinPos[2])\n"
    "        inside_win1 = ((winmask & (1 << 3)) != 0);\n"
    "    else if (xpos < uScanline[line].WinPos[3])\n"
    "        inside_win1 = ((winmask & (1 << 4)) != 0);\n"
    "    else\n"
    "        inside_win1 = ((winmask & (1 << 5)) != 0);\n"
    "    uint winregs = uScanline[line].WinRegs;\n"
    "    uint winsel = winregs;\n"
    "    if (objflags.b > 0) winsel = winregs >> 8u;\n"
    "    if (inside_win1) winsel = winregs >> 16u;\n"
    "    if (inside_win0) winsel = winregs >> 24u;\n"
    "    for (int prio = 3; prio >= 0; prio--) {\n"
    "        for (int bg = 3; bg >= 0; bg--) {\n"
    "            if ((uBGPrio[bg] == prio) && (layercol[bg].a > 0) &&\n"
    "                ((winsel & (1u << uint(bg))) != 0u)) {\n"
    "                col2 = col1;\n"
    "                mask2 = mask1 << 8;\n"
    "                col1 = layercol[bg];\n"
    "                mask1 = (1 << bg);\n"
    "                specialcase = (bg == 0) && (uEnable3D != 0);\n"
    "            }\n"
    "        }\n"
    "        if ((uEnableOBJ != 0) && (objflags.a == prio) && (objcolor.a > 0) &&\n"
    "            ((winsel & (1u << 4u)) != 0u)) {\n"
    "            col2 = col1;\n"
    "            mask2 = mask1 << 8;\n"
    "            col1 = objcolor;\n"
    "            mask1 = (1 << 4);\n"
    "            specialcase = (objflags.r != 0);\n"
    "        }\n"
    "    }\n"
    "    int effect = 0;\n"
    "    int eva = 0, evb = 0;\n"
    "    int evy = uBlendCoef.z;\n"
    "    if (specialcase && ((uBlendCnt & mask2) != 0)) {\n"
    "        if (mask1 == (1 << 0)) {\n"
    "            effect = 4;\n"
    "            eva = (col1.a & 0x1F) + 1;\n"
    "            evb = 32 - eva;\n"
    "        } else if (objflags.r == 1) {\n"
    "            effect = 1;\n"
    "            eva = uBlendCoef.x;\n"
    "            evb = uBlendCoef.y;\n"
    "        } else {\n"
    "            effect = 1;\n"
    "            eva = col1.a;\n"
    "            evb = 16 - eva;\n"
    "        }\n"
    "    } else if (((uBlendCnt & mask1) != 0) && ((winsel & (1u << 5u)) != 0u)) {\n"
    "        effect = uBlendEffect;\n"
    "        if (effect == 1) {\n"
    "            if ((uBlendCnt & mask2) != 0) {\n"
    "                eva = uBlendCoef.x;\n"
    "                evb = uBlendCoef.y;\n"
    "            } else {\n"
    "                effect = 0;\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "    if (effect == 1) {\n"
    "        col1 = ((col1 * eva) + (col2 * evb) + 0x8) >> 4;\n"
    "        col1 = min(col1, ivec4(0x3F));\n"
    "    } else if (effect == 2) {\n"
    "        col1 = col1 + ((((0x3F - col1) * evy) + 0x8) >> 4);\n"
    "    } else if (effect == 3) {\n"
    "        col1 = col1 - (((col1 * evy) + 0x7) >> 4);\n"
    "    } else if (effect == 4) {\n"
    "        col1 = ((col1 * eva) + (col2 * evb) + 0x10) >> 5;\n"
    "    }\n"
    "    return ivec4(col1.rgb << 2, 255);\n"
    "}\n"
    "void main() {\n"
    "    oColor = uvec4(CompositeLayers());\n"
    "}\n";

// --- Final FS --------------------------------------------------------------
// Integer port of melonDS FinalPassFS.glsl. Reads the engines' 6-bit-packed
// outputs as integers (>>2 recovers the 6-bit value), applies the display
// mode and master brightness (soft spec §10.2/§10.3, biases 0x0 up / 0xF
// down), expands with the soft ExpandColor (v<<2)|(v>>4) — NOT the GL's
// (v<<2)|(v>>6) — and R/B-swaps so the staging bytes are BGRA like the
// software renderer's output. VRAM/FIFO display uses the integer
// conversion without the bit-15 green LSB. uAuxLayer/uAuxColorFactor are
// unused in Slice 1 (the mode selects the Aux texture; capture-aux is
// Slice 3).
constexpr const char* kFinalFsSrc =
    "#version 320 es\n"
    "precision highp int;\n"
    "precision highp float;\n"
    "precision highp usampler2D;\n"
    "layout(binding = 0) uniform usampler2D u_main_a;\n"
    "layout(binding = 1) uniform usampler2D u_main_b;\n"
    "layout(binding = 2) uniform usampler2D u_aux_vram;\n"
    "layout(binding = 3) uniform usampler2D u_aux_fifo;\n"
    "layout(std140, binding = 0) uniform ubFinalPassConfig {\n"
    "    uvec4 uScreenSwap[48];\n"
    "    int uScaleFactor;\n"
    "    int uAuxLayer;\n"
    "    int uDispModeA;\n"
    "    int uDispModeB;\n"
    "    int uBrightModeA;\n"
    "    int uBrightModeB;\n"
    "    int uBrightFactorA;\n"
    "    int uBrightFactorB;\n"
    "    float uAuxColorFactor;\n"
    "    int _pad0[3];\n"
    "};\n"
    "layout(location = 0) in vec2 v_uv;\n"
    "layout(location = 0) out vec4 oTopColor;\n"
    "layout(location = 1) out vec4 oBottomColor;\n"
    "ivec3 MasterBrightness(ivec3 color, int brightmode, int evy) {\n"
    "    if (brightmode == 1) {\n"
    "        color += (((0x3F - color) * evy) >> 4);\n"
    "    } else if (brightmode == 2) {\n"
    "        color -= (((color * evy) + 0xF) >> 4);\n"
    "    }\n"
    "    return color;\n"
    "}\n"
    "void main() {\n"
    "    ivec2 coord = ivec2(v_uv * vec2(256, 192));\n"
    "    ivec2 hires = ivec2(v_uv * vec2(256 * uScaleFactor, 192 * uScaleFactor));\n"
    "    int line = coord.y;\n"
    "    ivec3 col_main = ivec3(texelFetch(u_main_a, hires, 0).rgb) >> 2;\n"
    "    ivec3 col_sub = ivec3(texelFetch(u_main_b, hires, 0).rgb) >> 2;\n"
    "    ivec3 output_main, output_sub;\n"
    "    if (uDispModeA == 0) {\n"
    "        output_main = ivec3(63);\n"
    "    } else if (uDispModeA == 1) {\n"
    "        output_main = col_main;\n"
    "    } else {\n"
    "        uint w;\n"
    "        if (uDispModeA == 2) {\n"
    "            w = texelFetch(u_aux_vram, ivec2(coord.x, line), 0).r;\n"
    "        } else {\n"
    "            w = texelFetch(u_aux_fifo, coord, 0).r;\n"
    "        }\n"
    "        output_main = ivec3(int((w & 0x1Fu) << 1u), int((w & 0x3E0u) >> 4u),\n"
    "                            int((w & 0x7C00u) >> 9u));\n"
    "    }\n"
    "    if (uDispModeB == 0) {\n"
    "        output_sub = ivec3(63);\n"
    "    } else {\n"
    "        output_sub = col_sub;\n"
    "    }\n"
    "    if (uDispModeA != 0)\n"
    "        output_main = MasterBrightness(output_main, uBrightModeA, uBrightFactorA);\n"
    "    if (uDispModeB != 0)\n"
    "        output_sub = MasterBrightness(output_sub, uBrightModeB, uBrightFactorB);\n"
    "    ivec3 exp_main = (output_main << 2) | (output_main >> 4);\n"
    "    ivec3 exp_sub = (output_sub << 2) | (output_sub >> 4);\n"
    "    bool swapbit = uScreenSwap[line >> 2][line & 0x3] != 0u;\n"
    "    ivec3 top, bottom;\n"
    "    if (!swapbit) { top = exp_sub; bottom = exp_main; }\n"
    "    else { top = exp_main; bottom = exp_sub; }\n"
    "    oTopColor = vec4(vec3(float(top.b), float(top.g), float(top.r)) / 255.0, 1.0);\n"
    "    oBottomColor = vec4(vec3(float(bottom.b), float(bottom.g), float(bottom.r)) / 255.0, 1.0);\n"
    "}\n";

// --- Display capture (Slice 3) ---------------------------------------------
// Integer port of melonDS CaptureFS.glsl. Draws one capture block (128x128
// or a 256-wide bank) with FullscreenVS; rows outside [ystart, yend) of the
// capture are discarded. Inputs are 8-bit integers (6-bit << 2 colour from
// the engine and 3D pictures, 5-bit << 3 from VRAM); the output keeps that
// form with alpha 0 or 255, as every 2D layer reads it.
constexpr const char* kCaptureFsSrc =
R"(#version 320 es
precision highp int;
precision highp float;
precision highp usampler2D;
precision highp usampler2DArray;
layout(binding = 0) uniform usampler2D u_srcA;
layout(binding = 1) uniform usampler2D u_srcB;
layout(binding = 2) uniform usampler2DArray u_srcBcap;
layout(std140, binding = 0) uniform ubCaptureConfig {
    ivec4 uDst;    // width, buffer height, first row of the capture, buffer height
    ivec4 uLines;  // ystart, yend, source A is 3D, destination mode
    ivec4 uSrcB;   // 0 = VRAM/FIFO (1555), 1 = capture; layer; row offset; EVA
    ivec4 uMisc;   // EVB, scale (source A is (256 x 192) * scale; the capture is the DS's size)
    ivec4 uSrcAOffset[48];  // 3D horizontal scroll per line
};
layout(location = 0) in vec2 v_uv;
layout(location = 0) out uvec4 oColor;
void main() {
    ivec2 p = ivec2(v_uv * vec2(uDst.xy));
    int line = (p.y - uDst.z) & (uDst.w - 1);
    if (line < uLines.x || line >= uLines.y) discard;
    int mode = uLines.w;
    ivec4 a = ivec4(0);
    if (mode != 1) {
        int ax = p.x;
        if (uLines.z != 0) ax += uSrcAOffset[line >> 2][line & 3];
        if (ax >= 0 && ax < 256) a = ivec4(texelFetch(u_srcA, ivec2(ax, line) * uMisc.y, 0));
    }
    ivec4 b = ivec4(0);
    if (mode != 0) {
        int by = (line + uSrcB.z) & 255;
        if (uSrcB.x == 0) {
            uint c = texelFetch(u_srcB, ivec2(p.x, by), 0).r;
            b = ivec4(int(c & 31u) << 3, int((c >> 5u) & 31u) << 3, int((c >> 10u) & 31u) << 3,
                      (c & 0x8000u) != 0u ? 255 : 0);
        } else {
            b = ivec4(texelFetch(u_srcBcap, ivec3(p.x, by, uSrcB.y), 0));
        }
    }
    ivec4 o;
    if (mode == 0) {
        o = ivec4(a.rgb, a.a > 0 ? 255 : 0);
    } else if (mode == 1) {
        o = ivec4(b.rgb, b.a > 0 ? 255 : 0);
    } else {
        ivec4 sa = a >> 3;
        ivec4 sb = b >> 3;
        int eva = uSrcB.w;
        int evb = uMisc.x;
        int aa = sa.a > 0 ? 1 : 0;
        int ab = sb.a > 0 ? 1 : 0;
        o.rgb = min((sa.rgb * aa * eva + sb.rgb * ab * evb + 8) >> 4, ivec3(31)) << 3;
        o.a = ((eva > 0 ? aa : 0) | (evb > 0 ? ab : 0)) != 0 ? 255 : 0;
    }
    oColor = uvec4(o);
}
)";

// --- 3D (Slice 2) ----------------------------------------------------------
// Port of melonDS's 3DRender*.glsl and 3DFinalPass*.glsl. The config block is
// DekoRenderer3D::Config. Colours are 0..1; the picture is read back as
// integers by the 2D compositor (6-bit colour, 5-bit alpha).
constexpr const char* kUBO3D =
R"(layout(std140, binding = 0) uniform ub3DConfig {
    vec4 uToon[32];
    vec4 uEdge[8];
    vec4 uFogDensity[34];
    uvec4 uMisc;
    uvec4 uClear;
    uvec4 uTex;
};
)";

constexpr const char* kRender3DVsSrc =
R"(#version 320 es
layout(location = 0) in uvec2 a_pos;
layout(location = 1) in uvec2 a_zw;
layout(location = 2) in uvec4 a_color;
layout(location = 3) in ivec2 a_st;
layout(location = 4) in uvec2 a_attr;
layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_st;
layout(location = 2) out float v_z;
layout(location = 3) flat out uvec2 v_attr;
void main() {
    float w = float(a_zw.y) / 65536.0;
    float z = float(a_zw.x) / 16777216.0;
    v_color = vec4(a_color) / vec4(255.0, 255.0, 255.0, 31.0);
    v_st = vec2(a_st) / 16.0;
    v_z = z;
    v_attr = a_attr;
    // (a_pos: 1/16 pixel units, DekoRenderer3D::build_polygons)
    gl_Position = vec4((float(a_pos.x) / 2048.0 - 1.0) * w, (1.0 - float(a_pos.y) / 1536.0) * w, z * w, w);
}
)";

// MODE 0 = opaque pixels, 1 = translucent pixels, 2 = shadow mask.
constexpr const char* kRender3DFsSrc =
R"(#version 320 es
PLACEHOLDER_DEFS
precision highp int;
precision highp float;
precision highp usampler2DArray;
layout(binding = 0) uniform usampler2DArray u_tex;
PLACEHOLDER_UBO_3D
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_st;
layout(location = 2) in float v_z;
layout(location = 3) flat in uvec2 v_attr;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oAttr;
int Wrap(int c, int size, uint repeat, uint mirror) {
    if (repeat == 0u) return clamp(c, 0, size - 1);
    if (mirror != 0u && (c & size) != 0) return size - 1 - (c & (size - 1));
    return c & (size - 1);
}
// Texture smoothing (uTex.x: 1 smooth, 2 sharp, 3 xBR): third_party/ffcc_smooth_tex.glsl, the GL renderer's,
// ported to texelFetch. Each texel is fetched on its own through TexFetch (the DS's repeat, flip and clamp, as
// the GL's sampler does), so the blends see the same neighbours. p: the point in texels (v_st).
vec4 TexFetch(ivec2 c) {
    uint tex = v_attr.y;
    ivec2 size = ivec2(8 << int((tex >> 8u) & 7u), 8 << int((tex >> 11u) & 7u));
    c.x = Wrap(c.x, size.x, tex & 0x4000u, tex & 0x10000u);
    c.y = Wrap(c.y, size.y, tex & 0x8000u, tex & 0x20000u);
    return vec4(texelFetch(u_tex, ivec3(c, int(tex & 0xFFu)), 0));
}
vec4 XbrFetch(vec2 cell) { return TexFetch(ivec2(cell)) / vec4(63.0, 63.0, 63.0, 31.0); }
float XbrDiff(vec4 a, vec4 b) {
    vec3 d = a.rgb - b.rgb;
    vec3 yuv = vec3(dot(d, vec3(0.299, 0.587, 0.114)), dot(d, vec3(-0.169, -0.331, 0.5)), dot(d, vec3(0.5, -0.419, -0.081)));
    return dot(abs(yuv), vec3(1.0, 0.25, 0.25)) * min(a.a, b.a) + abs(a.a - b.a);
}
bool XbrNeq(vec4 a, vec4 b) { return XbrDiff(a, b) > 0.06; }
float XbrCorner(vec4 E, vec4 F, vec4 H, vec4 I, vec4 B, vec4 D, vec4 C, vec4 G, vec4 F4, vec4 I4, vec4 H5, vec4 I5,
                vec2 q, float px, out vec4 col) {
    col = (XbrDiff(E, F) <= XbrDiff(E, H)) ? F : H;
    bool restricted = XbrNeq(E, F) && XbrNeq(E, H) &&
        ((XbrNeq(F, B) && XbrNeq(H, D)) ||
         (!XbrNeq(E, I) && XbrNeq(F, I4) && XbrNeq(H, I5)) || !XbrNeq(E, G) || !XbrNeq(E, C));
    if (!restricted) return 0.0;
    float wd1 = XbrDiff(E, C) + XbrDiff(E, G) + XbrDiff(I, F4) + XbrDiff(I, H5) + 4.0 * XbrDiff(H, F);
    float wd2 = XbrDiff(H, D) + XbrDiff(H, I5) + XbrDiff(F, I4) + XbrDiff(F, B) + 4.0 * XbrDiff(E, I);
    if (!(wd1 < wd2)) return 0.0;
    float hf = XbrDiff(F, G), vc = XbrDiff(H, C);
    bool shallow = 2.0 * hf <= vc && XbrNeq(E, G) && XbrNeq(D, G);
    bool steep = hf >= 2.0 * vc && XbrNeq(E, C) && XbrNeq(B, C);
    float w = clamp((q.x + q.y - 1.5) / (1.41421 * px) + 0.5, 0.0, 1.0);
    if (shallow) w = max(w, clamp((q.y + 0.5 * q.x - 1.0) / (1.11803 * px) + 0.5, 0.0, 1.0));
    if (steep) w = max(w, clamp((q.x + 0.5 * q.y - 1.0) / (1.11803 * px) + 0.5, 0.0, 1.0));
    return w;
}
vec4 XbrTexel(vec2 p) {
    vec2 cell = floor(p);
    vec2 fp = p - cell;
    vec2 fw = fwidth(p);
    float px = max(max(fw.x, fw.y), 1.0 / 64.0);
    vec4 e = XbrFetch(cell);
    if (px >= 1.0) return e;  // (shown at its size or smaller: the DS's own nearest texel)
    vec4 a1 = XbrFetch(cell + vec2(-1.0, -2.0)), b1 = XbrFetch(cell + vec2(0.0, -2.0)), c1 = XbrFetch(cell + vec2(1.0, -2.0));
    vec4 a0 = XbrFetch(cell + vec2(-2.0, -1.0)), a = XbrFetch(cell + vec2(-1.0, -1.0)), b = XbrFetch(cell + vec2(0.0, -1.0)),
         c = XbrFetch(cell + vec2(1.0, -1.0)), c4 = XbrFetch(cell + vec2(2.0, -1.0));
    vec4 d0 = XbrFetch(cell + vec2(-2.0, 0.0)), d = XbrFetch(cell + vec2(-1.0, 0.0)), f = XbrFetch(cell + vec2(1.0, 0.0)),
         f4 = XbrFetch(cell + vec2(2.0, 0.0));
    vec4 g0 = XbrFetch(cell + vec2(-2.0, 1.0)), g = XbrFetch(cell + vec2(-1.0, 1.0)), h = XbrFetch(cell + vec2(0.0, 1.0)),
         i = XbrFetch(cell + vec2(1.0, 1.0)), i4 = XbrFetch(cell + vec2(2.0, 1.0));
    vec4 g5 = XbrFetch(cell + vec2(-1.0, 2.0)), h5 = XbrFetch(cell + vec2(0.0, 2.0)), i5 = XbrFetch(cell + vec2(1.0, 2.0));
    vec4 col, best = e;
    float wbest = 0.0, wk;
    wk = XbrCorner(e, f, h, i, b, d, c, g, f4, i4, h5, i5, fp, px, col);
    if (wk > wbest) { wbest = wk; best = col; }
    wk = XbrCorner(e, d, h, g, b, f, a, i, d0, g0, h5, g5, vec2(1.0 - fp.x, fp.y), px, col);
    if (wk > wbest) { wbest = wk; best = col; }
    wk = XbrCorner(e, f, b, c, h, d, i, a, f4, c4, b1, c1, vec2(fp.x, 1.0 - fp.y), px, col);
    if (wk > wbest) { wbest = wk; best = col; }
    wk = XbrCorner(e, d, b, a, h, f, g, c, d0, a0, b1, a1, vec2(1.0 - fp.x, 1.0 - fp.y), px, col);
    if (wk > wbest) { wbest = wk; best = col; }
    float we = (1.0 - wbest) * e.a, wb = wbest * best.a;
    vec3 rgb = (we + wb > 1.0 / 1024.0) ? (e.rgb * we + best.rgb * wb) / (we + wb) : e.rgb;
    float alpha = mix(e.a, best.a, wbest);
    bool solid = (e.a == 0.0 || e.a == 1.0) && (best.a == 0.0 || best.a == 1.0);
    if (solid) alpha = alpha >= 0.5 ? 1.0 : 0.0;
    return vec4(rgb, alpha);
}
vec4 SmoothTexel(vec2 st) {
    if (uTex.x == 3u) return XbrTexel(st);
    vec2 p = st - 0.5;
    vec2 base = floor(p);
    vec2 f = p - base;
    vec2 fs = f;  // sharpened blend for the colours; a cut-out's shape always follows the smooth blend
    if (uTex.x == 2u) {
        vec2 w = clamp(fwidth(st), vec2(1.0 / 256.0), vec2(1.0));
        fs = clamp((f - 0.5) / w + 0.5, 0.0, 1.0);
    }
    ivec2 o = ivec2(base);
    vec4 t00 = TexFetch(o);
    vec4 t10 = TexFetch(o + ivec2(1, 0));
    vec4 t01 = TexFetch(o + ivec2(0, 1));
    vec4 t11 = TexFetch(o + ivec2(1, 1));
    vec4 a4 = vec4(t00.a, t10.a, t01.a, t11.a) / 31.0;
    vec4 w4 = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    float cover = dot(w4, a4);
    vec4 ws = vec4((1.0 - fs.x) * (1.0 - fs.y), fs.x * (1.0 - fs.y), (1.0 - fs.x) * fs.y, fs.x * fs.y);
    if (dot(ws, a4) < 1.0 / 64.0) ws = w4;
    vec4 wa = ws * a4;
    vec3 rgb = (wa.x * t00.rgb + wa.y * t10.rgb + wa.z * t01.rgb + wa.w * t11.rgb) / max(dot(wa, vec4(1.0)), 1.0 / 1024.0) / 63.0;
    if (cover < 1.0 / 1024.0) rgb = t00.rgb / 63.0;
    bool solid = all(equal(a4 * (1.0 - a4), vec4(0.0)));
    float a = solid ? (cover >= 0.5 ? 1.0 : 0.0) : cover;
    return vec4(rgb, a);
}
vec4 FinalColor() {
    vec4 vcol = v_color;
    uint mode = (v_attr.x >> 4u) & 3u;
    bool highlight = (uMisc.x & 2u) != 0u;
    vec3 toon = vec3(0.0);
    if (mode == 2u) {
        toon = uToon[clamp(int(vcol.r * 31.0), 0, 31)].rgb;
        vcol.rgb = highlight ? vcol.rrr : toon;
    }
    vec4 col = vcol;
    uint tex = v_attr.y;
    if ((tex & 0x40000u) != 0u) {
        ivec2 size = ivec2(8 << int((tex >> 8u) & 7u), 8 << int((tex >> 11u) & 7u));
        vec4 tcol;
        if (uTex.x != 0u) {
            tcol = SmoothTexel(v_st);
        } else {
            ivec2 st = ivec2(floor(v_st));
            st.x = Wrap(st.x, size.x, tex & 0x4000u, tex & 0x10000u);
            st.y = Wrap(st.y, size.y, tex & 0x8000u, tex & 0x20000u);
            tcol = vec4(texelFetch(u_tex, ivec3(st, int(tex & 0xFFu)), 0)) / vec4(63.0, 63.0, 63.0, 31.0);
        }
        if ((mode & 1u) != 0u)
            col = vec4(mix(vcol.rgb, tcol.rgb, tcol.a), vcol.a);
        else
            col = vcol * tcol;
    }
    if (mode == 2u && highlight) col.rgb = min(col.rgb + toon, vec3(1.0));
    return col;
}
void main() {
#if MODE == 2
    oColor = vec4(0.0);
    oAttr = vec4(0.0);
#else
    vec4 col = FinalColor();
    int alpha = int(col.a * 31.0 + 0.5);
    if (alpha <= int(uMisc.w)) discard;
#if MODE == 0
    if (alpha < 31) discard;
#else
    if (alpha >= 31) discard;
#endif
    oColor = col;
    oAttr = vec4(float((v_attr.x >> 24u) & 63u) / 63.0, 0.0, float((v_attr.x >> 15u) & 1u), 1.0);
#endif
#ifdef WBUF
    gl_FragDepth = v_z;
#endif
}
)";

constexpr const char* kClearBitmap3DFsSrc =
R"(#version 320 es
precision highp int;
precision highp float;
precision highp usampler2D;
layout(binding = 0) uniform usampler2D u_color;
layout(binding = 1) uniform usampler2D u_depth;
PLACEHOLDER_UBO_3D
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oAttr;
void main() {
    ivec2 pos = (ivec2(v_uv * vec2(256.0, 192.0)) + ivec2(uClear.xy)) & 255;
    uint depth = texelFetch(u_depth, pos, 0).r;
    oColor = vec4(texelFetch(u_color, pos, 0)) / vec4(63.0, 63.0, 63.0, 31.0);
    oAttr = vec4(float(uClear.z) / 63.0, 0.0, float(depth >> 24u), 1.0);
    gl_FragDepth = float(depth & 0xFFFFFFu) / 16777216.0;
}
)";

// A pixel is an edge when a neighbour belongs to another polygon ID and is farther away.
constexpr const char* kEdge3DFsSrc =
R"(#version 320 es
precision highp int;
precision highp float;
precision highp sampler2D;
layout(binding = 0) uniform sampler2D u_depth;
layout(binding = 1) uniform sampler2D u_attr;
PLACEHOLDER_UBO_3D
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 oColor;
int PolyId(ivec2 c) { return int(texelFetch(u_attr, c, 0).r * 63.0 + 0.5); }
bool Edge(ivec2 c, int id, float depth) {
    c = clamp(c, ivec2(0), ivec2(256 * int(uClear.w) - 1, 192 * int(uClear.w) - 1));
    return PolyId(c) != id && depth < texelFetch(u_depth, c, 0).r;
}
void main() {
    ivec2 c = ivec2(v_uv * vec2(256.0, 192.0) * float(uClear.w));
    int id = PolyId(c);
    float depth = texelFetch(u_depth, c, 0).r;
    if (!(Edge(c + ivec2(-1, 0), id, depth) || Edge(c + ivec2(1, 0), id, depth) ||
          Edge(c + ivec2(0, -1), id, depth) || Edge(c + ivec2(0, 1), id, depth)))
        discard;
    // Antialiasing makes the line half transparent.
    oColor = vec4(uEdge[id >> 3].rgb, (uMisc.x & 16u) != 0u ? 0.5 : 1.0);
}
)";

constexpr const char* kFog3DFsSrc =
R"(#version 320 es
precision highp int;
precision highp float;
precision highp sampler2D;
layout(binding = 0) uniform sampler2D u_depth;
layout(binding = 1) uniform sampler2D u_attr;
PLACEHOLDER_UBO_3D
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 oColor;
void main() {
    ivec2 c = ivec2(v_uv * vec2(256.0, 192.0) * float(uClear.w));
    if (texelFetch(u_attr, c, 0).b < 0.5) discard;
    uint depth = uint(texelFetch(u_depth, c, 0).r * 16777215.0);
    int id = 0;
    float frac = 0.0;
    if (depth >= uMisc.y) {
        uint d = ((depth - uMisc.y) >> 2u) << uMisc.z;
        id = int(d >> 17u);
        if (id >= 32) id = 32;
        else frac = float(d & 0x1FFFFu) / 131072.0;
    }
    oColor = vec4(mix(uFogDensity[id].x, uFogDensity[id + 1].x, frac));
}
)";

struct CompileWork {
    const char* src = nullptr;
    bool frag = false;
    uint8_t* dksh = nullptr;
    size_t size = 0;
    char log[1024] = {};
    bool ok = false;
};

// uam is NOT reentrant (one static gl_context) and its frontend recurses
// deeply: one thread, one compile at a time, 8 MB stack (mkdd-nx uam_c.h).
void compile_worker(void* arg) {
    CompileWork* w = static_cast<CompileWork*>(arg);
    uamc_init();
    w->ok = uamc_compile(w->frag, w->src, &w->dksh, &w->size, w->log, sizeof w->log);
}

// Replace the PLACEHOLDER_* lines in a shader source with the shared
// snippet. The placeholders keep the per-shader sources readable without
// duplicating the UBO declarations (which must stay identical everywhere).
std::string expand_source(const char* src, const char* defs) {
    std::string s(src);
    auto replace = [&s](const char* placeholder, const char* snippet) {
        const std::string ph(placeholder);
        const size_t pos = s.find(ph);
        if (pos != std::string::npos) s.replace(pos, ph.size(), snippet);
    };
    replace("PLACEHOLDER_UBO_LAYER", kUBOLayerConfig);
    replace("PLACEHOLDER_UBO_SPRITE", kUBOSpriteConfig);
    replace("PLACEHOLDER_UBO_SCANLINE", kUBOScanlineConfig);
    replace("PLACEHOLDER_UBO_COMP", kUBOCompositorConfig);
    replace("PLACEHOLDER_PAL", kPalUnpack);
    replace("PLACEHOLDER_DEFS", defs ? defs : "");
    replace("PLACEHOLDER_UBO_3D", kUBO3D);
    replace("PLACEHOLDER_VRAMREADS", kVRAMReads);
    return s;
}

}  // namespace

DekoShaders::DekoShaders(DkDevice device, DkMemBlock code_mem, uint32_t code_size)
    : device_(device), code_mem_(code_mem), code_size_(code_size) {}

DekoShaders::~DekoShaders() = default;

void DekoShaders::RegisterAll() {
    // Compile order (design §11): final composite + 2D layer first, then
    // sprite pre/sprite/compositor.
    static const struct {
        DekoShaderId id;
        const char* name;
        bool frag;
        const char* src;
        const char* defs = nullptr;  // for PLACEHOLDER_DEFS
    } kShaders[] = {
        {DekoShaderId::FullscreenVS, "FullscreenVS", false, kFullscreenVsSrc},
        {DekoShaderId::FinalFS, "FinalFS", true, kFinalFsSrc},
        {DekoShaderId::LayerPreFS, "LayerPreFS", true, kLayerPreFsSrc},
        {DekoShaderId::SpritePreVS, "SpritePreVS", false, kSpritePreVsSrc},
        {DekoShaderId::SpritePreFS, "SpritePreFS", true, kSpritePreFsSrc},
        {DekoShaderId::SpriteVS, "SpriteVS", false, kSpriteVsSrc},
        {DekoShaderId::SpriteFS, "SpriteFS", true, kSpriteFsSrc},
        {DekoShaderId::CompositorFS, "CompositorFS", true, kCompositorFsSrc},
        {DekoShaderId::CaptureFS, "CaptureFS", true, kCaptureFsSrc},
        {DekoShaderId::Render3DVS, "Render3DVS", false, kRender3DVsSrc},
        {DekoShaderId::Opaque3DZFS, "Opaque3DZFS", true, kRender3DFsSrc, "#define MODE 0"},
        {DekoShaderId::Translucent3DZFS, "Translucent3DZFS", true, kRender3DFsSrc, "#define MODE 1"},
        {DekoShaderId::ShadowMask3DZFS, "ShadowMask3DZFS", true, kRender3DFsSrc, "#define MODE 2"},
        {DekoShaderId::Opaque3DWFS, "Opaque3DWFS", true, kRender3DFsSrc, "#define MODE 0\n#define WBUF"},
        {DekoShaderId::Translucent3DWFS, "Translucent3DWFS", true, kRender3DFsSrc, "#define MODE 1\n#define WBUF"},
        {DekoShaderId::ShadowMask3DWFS, "ShadowMask3DWFS", true, kRender3DFsSrc, "#define MODE 2\n#define WBUF"},
        {DekoShaderId::ClearBitmap3DFS, "ClearBitmap3DFS", true, kClearBitmap3DFsSrc},
        {DekoShaderId::Edge3DFS, "Edge3DFS", true, kEdge3DFsSrc},
        {DekoShaderId::Fog3DFS, "Fog3DFS", true, kFog3DFsSrc},
    };
    static_assert(sizeof(kShaders) / sizeof(kShaders[0]) == kNumShaders,
                  "shader list must cover every DekoShaderId");
    // The sources with placeholders are expanded once, into owned storage.
    // (Expanded strings live in a static vector so the Entry src pointers
    // stay valid for the lifetime of the process.)
    static std::vector<std::string> expanded;
    if (expanded.empty()) {
        for (const auto& s : kShaders) expanded.push_back(expand_source(s.src, s.defs));
    }
    for (uint32_t i = 0; i < kNumShaders; i++) {
        entries_[i].name = kShaders[i].name;
        entries_[i].frag = kShaders[i].frag;
        entries_[i].src = expanded[i].c_str();
        entries_[i].compiled = false;
        entries_[i].failed = false;
    }
    code_used_ = 0;
}

bool DekoShaders::NeedsShaderCompile() const {
    for (const auto& e : entries_)
        if (!e.compiled && !e.failed) return true;
    return false;
}

void DekoShaders::ShaderCompileStep(int& current, int& count) {
    count = (int)kNumShaders;
    for (uint32_t i = 0; i < kNumShaders; i++) {
        Entry& e = entries_[i];
        if (e.compiled || e.failed) continue;
        current = (int)i;
        if (compile_one(e)) {
            e.compiled = true;
            shaders_log("shader %s ok", e.name);
        } else {
            e.failed = true;
            shaders_log("shader %s FAILED (pass renders nothing)", e.name);
        }
        return;
    }
    current = count;
}

bool DekoShaders::Compiled(DekoShaderId id) const {
    return entries_[(uint32_t)id].compiled;
}

bool DekoShaders::Failed(DekoShaderId id) const {
    return entries_[(uint32_t)id].failed;
}

const DkShader* DekoShaders::Shader(DekoShaderId id) const {
    const Entry& e = entries_[(uint32_t)id];
    return e.compiled ? &e.shader : nullptr;
}

bool DekoShaders::BindProgram(DkCmdBuf cmd, DekoShaderId vs, DekoShaderId fs) {
    const DkShader* v = Shader(vs);
    const DkShader* f = Shader(fs);
    if (!v || !f) {
        if (!bind_logged_) {
            bind_logged_ = true;
            shaders_log("cannot bind program (vs %d fs %d): shader missing",
                        (int)vs, (int)fs);
        }
        return false;
    }
    const DkShader* shaders[2] = {v, f};
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
    return true;
}

// mkdd-nx render_dk.c dksh_load, verbatim in shape: the DKSH header names the
// control and code sizes; the code bytes are copied into code memory and the
// shader is initialized from them.
bool DekoShaders::load_dksh(const uint8_t* dksh, size_t size, DkShader* out) {
    struct Hdr {
        uint32_t magic, header_sz, control_sz, code_sz, programs_off, num_programs;
    };
    if (size < sizeof(Hdr)) return false;
    Hdr h;
    std::memcpy(&h, dksh, sizeof h);
    if (h.control_sz + h.code_sz > size) return false;
    const uint32_t off = sh_align(code_used_, DK_SHADER_CODE_ALIGNMENT);
    if (off + h.code_sz + DK_SHADER_CODE_UNUSABLE_SIZE > code_size_) return false;
    std::memcpy(static_cast<uint8_t*>(dkMemBlockGetCpuAddr(code_mem_)) + off,
                dksh + h.control_sz, h.code_sz);
    code_used_ = off + h.code_sz;
    DkShaderMaker m;
    dkShaderMakerDefaults(&m, code_mem_, off);
    m.control = dksh;
    m.programId = 0;
    dkShaderInitialize(out, &m);
    return dkShaderIsValid(out);
}

bool DekoShaders::shader_from_cache(bool frag, const char* src, DkShader* out) {
    const uint64_t key = shader_key(frag, src);
    FILE* f = std::fopen(kCachePath, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long fsize = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (fsize < 8) {
        std::fclose(f);
        return false;
    }
    uint8_t* data = static_cast<uint8_t*>(std::malloc((size_t)fsize));
    if (!data) {
        std::fclose(f);
        return false;
    }
    const bool read_ok = std::fread(data, 1, (size_t)fsize, f) == (size_t)fsize;
    std::fclose(f);
    if (!read_ok) {
        std::free(data);
        return false;
    }
    bool found = false;
    uint32_t hdr[2];
    std::memcpy(hdr, data, 8);
    if (hdr[0] == kCacheMagic && hdr[1] == kCacheVersion) {
        size_t p = 8;
        while (p + 12 <= (size_t)fsize) {
            uint64_t ekey;
            uint32_t esz;
            std::memcpy(&ekey, data + p, 8);
            std::memcpy(&esz, data + p + 8, 4);
            if (p + 12 + esz > (size_t)fsize) break;  // torn tail: stop, ignore it
            if (ekey == key) {
                found = load_dksh(data + p + 12, esz, out);
                break;
            }
            p += 12 + esz;
        }
    }
    std::free(data);
    return found;
}

void DekoShaders::cache_store(uint64_t key, const uint8_t* dksh, size_t size) {
    // Read the existing valid entries, then rewrite the file with the new one
    // appended. The file is tiny and stores happen at most once per shader
    // per boot, only on a cache miss — rewriting avoids ever appending after
    // a torn tail.
    struct Entry {
        uint64_t key;
        std::vector<uint8_t> bytes;
    };
    std::vector<Entry> entries;
    FILE* f = std::fopen(kCachePath, "rb");
    if (f) {
        std::fseek(f, 0, SEEK_END);
        const long fsize = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (fsize >= 8) {
            uint8_t* data = static_cast<uint8_t*>(std::malloc((size_t)fsize));
            if (data && std::fread(data, 1, (size_t)fsize, f) == (size_t)fsize) {
                uint32_t hdr[2];
                std::memcpy(hdr, data, 8);
                if (hdr[0] == kCacheMagic && hdr[1] == kCacheVersion) {
                    size_t p = 8;
                    while (p + 12 <= (size_t)fsize) {
                        uint64_t ekey;
                        uint32_t esz;
                        std::memcpy(&ekey, data + p, 8);
                        std::memcpy(&esz, data + p + 8, 4);
                        if (p + 12 + esz > (size_t)fsize) break;
                        entries.push_back(
                            {ekey, std::vector<uint8_t>(data + p + 12, data + p + 12 + esz)});
                        p += 12 + esz;
                    }
                }
            }
            std::free(data);
        }
        std::fclose(f);
    }
    for (const auto& e : entries)
        if (e.key == key) return;  // already cached
    f = std::fopen(kCachePath, "wb");
    if (!f) {
        shaders_log("cannot write DKSH cache %s", kCachePath);
        return;
    }
    const uint32_t hdr[2] = {kCacheMagic, kCacheVersion};
    std::fwrite(hdr, 4, 2, f);
    for (const auto& e : entries) {
        const uint32_t sz = (uint32_t)e.bytes.size();
        std::fwrite(&e.key, 8, 1, f);
        std::fwrite(&sz, 4, 1, f);
        std::fwrite(e.bytes.data(), 1, e.bytes.size(), f);
    }
    const uint32_t sz = (uint32_t)size;
    std::fwrite(&key, 8, 1, f);
    std::fwrite(&sz, 4, 1, f);
    std::fwrite(dksh, 1, size, f);
    std::fflush(f);
    std::fclose(f);
}

bool DekoShaders::compile_one(Entry& e) {
    if (shader_from_cache(e.frag, e.src, &e.shader)) return true;
    CompileWork w;
    w.src = e.src;
    w.frag = e.frag;
    Thread th;
    const Result rc = threadCreate(&th, &compile_worker, &w, nullptr, 8u << 20, 0x3B, -2);
    if (R_FAILED(rc)) {
        shaders_log("shader %s: compile thread failed (%#x)", e.name, rc);
        return false;
    }
    threadStart(&th);
    threadWaitForExit(&th);
    threadClose(&th);
    if (!w.ok) {
        shaders_log("shader %s compile failed: %s", e.name, w.log);
        std::free(w.dksh);
        return false;
    }
    if (!load_dksh(w.dksh, w.size, &e.shader)) {
        shaders_log("shader %s DKSH unusable", e.name);
        std::free(w.dksh);
        return false;
    }
    cache_store(shader_key(e.frag, e.src), w.dksh, w.size);
    std::free(w.dksh);
    return true;
}
