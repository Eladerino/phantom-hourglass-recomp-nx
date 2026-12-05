// Switch-only. The deko3d 2D shader set for Phase 1 Slice 1, plus the
// staged-compile list (design §1.1, §11).
//
// Eight shader objects forming five programs (the fullscreen VS is shared):
//   FullscreenVS  — fullscreen triangle from gl_VertexID, v_uv top-down
//   LayerPreFS    — VRAM + palette -> decoded BG layer (integer)
//   SpritePreVS/FS — OAM + VRAM + palette -> 1024x512 sprite atlas
//   SpriteVS/FS   — atlas -> OBJ colour/flags targets + depth (3 passes)
//   CompositorFS  — layers + OBJ -> 6-bit composited output (integer)
//   FinalFS       — both engines' outputs + display modes + master
//                   brightness + screen swap -> the two physical screens
//
// All shaders are GLSL ES 3.20, integer throughout where exactness demands
// it (see SLICE1-GL2D-SPEC.md §3.6): palette unpack is integer from R16_Uint
// textures, layer/sprite sampling is texelFetch, affine math is integer
// (ref + x*A) >> 8, colours stay 6-bit until the final ExpandColor
// (v<<2)|(v>>4) in FinalFS. The only floats are the fullscreen-triangle
// v_uv varying, the sprite vertex flip/position varyings (exact integers
// at fragment centres), and the final 8-bit outputs.
//
// Compile order (design §11): final composite + 2D layer first, then
// sprite pre/sprite/compositor. Each ShaderCompileStep compiles exactly one
// shader, DKSH cache first, uam on a worker thread (8 MB stack) on a miss.
// A failed shader is logged loudly and renders nothing for its pass (the
// draw callers check compiled(id) before binding).
#pragma once

#include <cstdint>

#include <deko3d.h>

enum class DekoShaderId : uint8_t {
    FullscreenVS = 0,
    FinalFS,
    LayerPreFS,
    SpritePreVS,
    SpritePreFS,
    SpriteVS,
    SpriteFS,
    CompositorFS,
    CaptureFS,  // display capture (Slice 3)
    // The 3D renderer's (Slice 2). Z/W: depth-buffering mode. Keep Render3DVS first and these last.
    Render3DVS,
    Opaque3DZFS,
    Translucent3DZFS,
    ShadowMask3DZFS,
    Opaque3DWFS,
    Translucent3DWFS,
    ShadowMask3DWFS,
    ClearBitmap3DFS,
    Edge3DFS,
    Fog3DFS,
    kCount,
};

// UBO binding points, per program (each program has its own namespace).
// LayerPre: 0 = LayerConfig, 1 = LayerPreParams (uCurBG).
// SpritePre: 0 = SpriteConfig.
// Sprite: 0 = SpriteConfig, 1 = SpriteScanlineConfig, 2 = SpriteParams.
// Compositor: 0 = LayerConfig, 1 = ScanlineConfig, 2 = CompositorConfig.
// Final: 0 = FinalPassConfig.
namespace deko_ub {
constexpr uint32_t kLayerConfig = 0;
constexpr uint32_t kLayerPreParams = 1;
constexpr uint32_t kSpriteConfig = 0;
constexpr uint32_t kSpriteScanlineConfig = 1;
constexpr uint32_t kSpriteParams = 2;
constexpr uint32_t kScanlineConfig = 1;
constexpr uint32_t kCompositorConfig = 2;
constexpr uint32_t kFinalPassConfig = 0;
constexpr uint32_t kCaptureConfig = 0;
}  // namespace deko_ub

// Texture binding points, per program (each program has its own namespace).
// LayerPre: 0 = VRAM_BG, 1 = Pal_BG.
// SpritePre: 0 = VRAM_OBJ, 1 = Pal_OBJ.
// Sprite: 0 = SpriteTex (atlas).
// Compositor: 0..3 = BGLayerTex[0..3], 4 = OBJColor, 5 = OBJFlags,
//             6 = MosaicTex.
// Final: 0 = OutputTex_A, 1 = OutputTex_B, 2 = AuxVRAM, 3 = AuxFIFO.
namespace deko_tex {
constexpr uint32_t kLayerPreVRAM = 0;
constexpr uint32_t kLayerPrePal = 1;
constexpr uint32_t kSpritePreVRAM = 0;
constexpr uint32_t kSpritePrePal = 1;
constexpr uint32_t kSpriteAtlas = 0;
constexpr uint32_t kSpriteCap128 = 1;  // display captures (Slice 3)
constexpr uint32_t kSpriteCap256 = 2;
constexpr uint32_t kCompBG0 = 0;
constexpr uint32_t kCompBG1 = 1;
constexpr uint32_t kCompBG2 = 2;
constexpr uint32_t kCompBG3 = 3;
constexpr uint32_t kCompOBJColor = 4;
constexpr uint32_t kCompOBJFlags = 5;
constexpr uint32_t kCompMosaic = 6;
constexpr uint32_t kCompCap128 = 7;
constexpr uint32_t kCompCap256 = 8;
constexpr uint32_t kCaptureSrcA = 0;     // engine A output or the 3D picture
constexpr uint32_t kCaptureSrcB = 1;     // aux VRAM or FIFO (R16, 1555)
constexpr uint32_t kCaptureSrcBCap = 2;  // a capture used as source B
constexpr uint32_t kFinalMainA = 0;
constexpr uint32_t kFinalMainB = 1;
constexpr uint32_t kFinalAuxVRAM = 2;
constexpr uint32_t kFinalAuxFIFO = 3;
}  // namespace deko_tex

class DekoShaders {
public:
    // device/code_mem are owned by the parent DekoRenderer (code_mem is
    // allocated by the parent with kCodeSize); this class manages
    // code_used_ and the shader objects inside it.
    DekoShaders(DkDevice device, DkMemBlock code_mem, uint32_t code_size);
    ~DekoShaders();

    // Register the eight shaders (no compilation). Called from
    // DekoRenderer::Init; apply_video's tight loop drains the list.
    void RegisterAll();

    bool NeedsShaderCompile() const;
    // Compile the next uncompiled shader. current = index of the shader
    // being compiled (0-based), count = total shader count.
    void ShaderCompileStep(int& current, int& count);

    bool Compiled(DekoShaderId id) const;
    bool Failed(DekoShaderId id) const;
    // Valid only if Compiled(id). Returns nullptr otherwise.
    const DkShader* Shader(DekoShaderId id) const;
    uint32_t TotalCount() const { return kNumShaders; }

    // Bind a VS+FS pair (both must be Compiled; returns false otherwise
    // and logs once per program).
    bool BindProgram(DkCmdBuf cmd, DekoShaderId vs, DekoShaderId fs);

private:
    static constexpr uint32_t kNumShaders = (uint32_t)DekoShaderId::kCount;

    struct Entry {
        const char* name = nullptr;
        bool frag = false;
        const char* src = nullptr;
        DkShader shader = {};
        bool compiled = false;
        bool failed = false;
    };

    bool load_dksh(const uint8_t* dksh, size_t size, DkShader* out);
    bool shader_from_cache(bool frag, const char* src, DkShader* out);
    void cache_store(uint64_t key, const uint8_t* dksh, size_t size);
    bool compile_one(Entry& e);  // DKSH cache, else uam on a worker thread

    DkDevice device_ = nullptr;
    DkMemBlock code_mem_ = nullptr;
    uint32_t code_size_ = 0;
    uint32_t code_used_ = 0;
    Entry entries_[kNumShaders] = {};
    bool bind_logged_ = false;
};
