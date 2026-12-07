// Switch-only. DekoRenderer2D: one DS 2D engine (A or B) on deko3d.
// Phase 1 Slice 1 (DEKO3D-PHASE1-DESIGN-20261201.md §9).
//
// Modelled on melonDS's GLRenderer2D (third_party/melonDS/src/GPU2D_OpenGL.*):
// BG layers are pre-rendered WHOLE into a pool of 22 RGBA8_Uint textures
// (AllBGLayerTex + BGBaseIndex), sprites go through a 1024x512 atlas
// (SpritePre) into two OBJ targets (colour + flags) + depth (Sprite,
// 3 passes), and the compositor runs per-scanline spans (scissor-confined)
// into OutputTex. The parent DekoRenderer's final pass merges both
// engines' OutputTex.
//
// Bit-exactness vs the software renderer is the gate (0 differing pixels on
// 2D scenes). The GL shaders' FLOAT hazards are fixed here with integer math
// (see SLICE1-GL2D-SPEC.md §3.6 and SLICE1-SOFT2D-SPEC.md): affine
// coordinates are integer (ref + x*A) >> 8 with the exact soft overflow
// test, layer/sprite sampling is integer texelFetch, palette colours stay
// integer (R16_Uint + in-shader unpack, never a float 555->666 round-trip),
// the compositor works on 6-bit values stored pre-shifted (v<<2) in
// RGBA8_Uint targets, and the final pass expands with the soft ExpandColor
// (v<<2)|(v>>4).
//
// Top-down convention throughout: NDC y=+1 is image row 0 (deko3d
// OriginUpperLeft), texture row 0 is the top of every target, and the
// fullscreen vertex shader passes v_uv in [0,1] top-down; fragment shaders
// recover integer pixel coordinates with ivec2(v_uv * size). No
// gl_FragCoord anywhere, so no orientation bet.
//
// CPU-written GPU memory is versioned per frame, because a whole frame's
// commands are recorded into one command buffer and execute after all
// recording: each engine owns a per-slot bump staging buffer (2 MiB) from
// which VRAM/palette uploads, per-update UBO versions, small param UBOs
// (uCurBG, uRenderTransparent — plain uniforms have no deko3d setter) and
// sprite vertex data are bump-allocated. The Scanline/ SpriteScanline UBOs
// are the exception: they are persistent per-slot memblocks written
// incrementally per line (a line's data is final once written, and the
// slot is only reused after its fence passes). The parent switches slots
// in VBlank after the fence wait; the engine lazily resets its bump offset
// when it observes the slot change.
//
// Built always on Switch (runtime/CMakeLists.txt); never included on host.
// The only files in the runtime that include <deko3d.h> are deko_renderer.*
// and this file.
#pragma once

#include <cstdint>

#include <deko3d.h>

#include "GPU2D.h"  // melonDS::Renderer2D, melonDS::GPU2D

namespace melonDS {
class NDS;
}

class DekoRenderer;
class DekoShaders;

// ---------------------------------------------------------------------------
// UBO structs — copied verbatim from melonDS's GLRenderer2D
// (third_party/melonDS/src/GPU2D_OpenGL.h:115-186). std140 layout, directly
// reusable as deko3d uniform-buffer layouts. The static_asserts enforce the
// 16-byte alignment discipline the GL code keeps at allocation.
// ---------------------------------------------------------------------------

struct DekoLayerConfig {
    uint32_t uVRAMMask;
    uint32_t __pad0[3];
    struct BGConfig {
        uint32_t Size[2];
        uint32_t Type;      // 0 text 16c, 1 text 256c, 2 affine, 3 ext tile,
                            // 4 ext bitmap 256c, 5 ext bitmap direct,
                            // 6 3D layer (never pre-rendered),
                            // 7/8 display-capture source (Slice 3)
        uint32_t PalOffset; // row index into PalTex_BG (0 = base palette)
        uint32_t TileOffset;
        uint32_t MapOffset;
        uint32_t Clamp;
        uint32_t __pad0[1];
    } uBGConfig[4];
};
static_assert(sizeof(DekoLayerConfig) == 144, "sLayerConfig size");
static_assert((sizeof(DekoLayerConfig) & 15) == 0, "sLayerConfig alignment");

struct DekoSpriteConfig {
    uint32_t uVRAMMask;
    uint32_t __pad0[3];
    int32_t uRotscale[32][4];
    struct OAM {
        int32_t Position[2];
        int32_t Flip[2];
        int32_t Size[2];
        int32_t BoundSize[2];
        uint32_t OBJMode;   // 0 normal, 1 semi-transparent, 2 OBJ window, 3 bitmap
        uint32_t Type;      // 0 16c, 1 256c, 2 direct bitmap, 3/4 capture (Slice 3)
        uint32_t PalOffset;
        uint32_t TileOffset;
        uint32_t TileStride;
        uint32_t Rotscale;  // (u32)-1 = not a rotscale sprite
        uint32_t BGPrio;
        uint32_t Mosaic;
    } uOAM[128];
};
static_assert(sizeof(DekoSpriteConfig) == 8720, "sSpriteConfig size");
static_assert((sizeof(DekoSpriteConfig) & 15) == 0, "sSpriteConfig alignment");

struct DekoScanlineConfig {
    struct Scanline {
        int32_t BGOffset[4][4];  // really [4][2]; .xy are the offsets
        int32_t BGRotscale[2][4];
        uint32_t BackColor;
        uint32_t WinRegs;
        uint32_t WinMask;
        uint32_t __pad0[1];
        int32_t WinPos[4];
        uint32_t BGMosaicEnable[4];
        int32_t MosaicSize[4];   // {BG mosaic X, BG mosaic Y, OBJ mosaic X, OBJ mosaic Y}
    } uScanline[192];
};
static_assert(sizeof(DekoScanlineConfig) == 30720, "sScanlineConfig size");
static_assert((sizeof(DekoScanlineConfig) & 15) == 0, "sScanlineConfig alignment");

struct DekoSpriteScanlineConfig {
    int32_t uMosaicLine[192];
};
static_assert(sizeof(DekoSpriteScanlineConfig) == 768, "sSpriteScanlineConfig size");
static_assert((sizeof(DekoSpriteScanlineConfig) & 15) == 0, "sSpriteScanlineConfig alignment");

struct DekoCompositorConfig {
    uint32_t uBGPrio[4];  // priority per layer, (u32)-1 = disabled
    uint32_t uEnableOBJ;
    uint32_t uEnable3D;   // BG0 is the 3D layer (Slice 2; 0 in Slice 1)
    uint32_t uBlendCnt;
    uint32_t uBlendEffect;  // (BlendCnt>>6) & 3
    uint32_t uBlendCoef[4]; // {EVA, EVB, EVY}
    uint32_t uScaleFactor;  // the OBJ layer and the 3D picture are (256 x 192) * this
    uint32_t _pad0[3];
};
static_assert(sizeof(DekoCompositorConfig) == 64, "sCompositorConfig size");
static_assert((sizeof(DekoCompositorConfig) & 15) == 0, "sCompositorConfig alignment");

// Parent final-pass config (melonDS GLRenderer::sFinalPassConfig,
// GPU_OpenGL.h:75-90). Defined here with the rest of the 2D UBO set; the
// parent DekoRenderer owns the final-pass UBO and the final composite.
// The shader declares uScreenSwap as uvec4[48] and reads
// uScreenSwap[line >> 2][line & 3]: std140 gives a uint[192] array a
// 16-byte stride, so it would NOT match this packed u32[192] layout —
// the uvec4[48] form is the one that matches (same trap as uMosaicLine).
struct DekoFinalPassConfig {
    uint32_t uScreenSwap[192];  // per scanline; 0 = A bottom / B top, 1 = swapped
    uint32_t uScaleFactor;
    uint32_t uAuxLayer;
    uint32_t uDispModeA;
    uint32_t uDispModeB;
    uint32_t uBrightModeA;
    uint32_t uBrightModeB;
    uint32_t uBrightFactorA;
    uint32_t uBrightFactorB;
    float uAuxColorFactor;
    uint32_t __pad0[3];
};
static_assert(sizeof(DekoFinalPassConfig) == 816, "sFinalPassConfig size");
static_assert((sizeof(DekoFinalPassConfig) & 15) == 0, "sFinalPassConfig alignment");

// ---------------------------------------------------------------------------
// DekoRenderer2D
// ---------------------------------------------------------------------------

class DekoRenderer2D : public melonDS::Renderer2D {
public:
    // gpu2D is GPU.GPU2D_A (Num==0) or GPU.GPU2D_B (Num==1). parent is the
    // owning DekoRenderer; it outlives this object (destroyed after us in
    // DekoRenderer::cleanup). The parent pointer is stored only — never
    // dereferenced in this constructor.
    DekoRenderer2D(melonDS::GPU2D& gpu2D, DekoRenderer& parent);
    ~DekoRenderer2D() override;

    bool Init() override;
    void Reset() override;
    void DrawScanline(uint32_t line) override;
    void DrawSprites(uint32_t line) override;
    void VBlank() override;
    void VBlankEnd() override {}  // never called by the core (CORE-SPEC §1.4)

    // The 2D shaders stage through the parent's NeedsShaderCompile /
    // ShaderCompileStep (design §1.1). These forward to the parent so the
    // parent aggregates both engines' counts. (The GL path compiles 2D
    // shaders eagerly and stages nothing — the design deliberately stages
    // them here for the first-boot hitch; see SLICE1-PROGRESS-20261201.md.)
    bool NeedsShaderCompile() override;
    void ShaderCompileStep(int& current, int& count) override;

    // The parent's final pass reads this engine's composited output.
    DkImage output_image() const { return output_; }
    bool ready() const { return ready_; }

    // Staging used so far in the parent's current gpu_epoch() (bytes), and
    // the bump's size, for the parent's per-frame staging diag line.
    uint32_t bump_used() const;
    static uint32_t bump_capacity();

    // PostSavestate support (core spec §6.4): drop cached register
    // snapshots and mark all textures dirty. Called by DekoRenderer::
    // PostSavestate. Not part of the Renderer2D interface.
    void PostSavestate();

    // Black-screen instrument (dump frames only): record readbacks of this
    // engine's BG VRAM texture, BG palette texture and the pool textures of
    // layers 0-3 into a CPU-visible buffer (before the parent's fence), then
    // write them to sdmc after the fence wait.
    void dump_record();
    void dump_write(unsigned long long frame);

    // A capture block was allocated: layers and sprites may now read one
    // (GLRenderer::AllocCapture sets the same two flags).
    void MarkCaptureDirty() { layer_config_dirty_ = sprite_config_dirty_ = true; }

private:
    static constexpr uint32_t kWidth = 256;
    static constexpr uint32_t kHeight = 192;

    // BG layer pool — the GL AllBGLayerTex[22] (GPU2D_OpenGL.h:98-102),
    // same sizes and the same BGBaseIndex selection. Each entry is one
    // RGBA8_Uint image; a layer's BGLayerTex[layer] is
    // layer_pool_[bg_layer_pool_idx_[layer]] (re-pointed on config change,
    // never a fixed image).
    static constexpr uint32_t kLayerPoolCount = 22;
    static const uint32_t kLayerPoolSize[kLayerPoolCount][2];
    static const uint8_t kBGBaseIndex[4][4];  // [BG class][size selector]

    // Image-descriptor indices in this engine's descriptor block.
    // Sampler 0 is nearest + clamp-to-edge (the only sampler; every shader
    // samples with integer texelFetch, so wrap/filter never apply).
    static constexpr uint32_t kDescVRAM_BG = 0;
    static constexpr uint32_t kDescPal_BG = 1;
    static constexpr uint32_t kDescVRAM_OBJ = 2;
    static constexpr uint32_t kDescPal_OBJ = 3;
    static constexpr uint32_t kDescPoolBase = 4;  // pool[i] at 4+i
    static constexpr uint32_t kDescSpriteTex = 26;
    static constexpr uint32_t kDescOBJColor = 27;
    static constexpr uint32_t kDescOBJFlags = 28;
    static constexpr uint32_t kDescMosaicTex = 29;
    static constexpr uint32_t kDescBlack3D = 30;
    static constexpr uint32_t kDescCap128 = 31;  // the parent's display captures
    static constexpr uint32_t kDescCap256 = 32;
    static constexpr uint32_t kDescImageCount = 33;

    // Per-slot bump staging (2 MiB per slot): VRAM/palette uploads, UBO
    // versions, param UBOs and sprite vertex data for one frame. Reset
    // lazily on the first allocation after the parent's gpu_epoch() moves
    // (VBlank bumps it right after the frame's fence wait), or on a slot
    // change.
    static constexpr uint32_t kBumpSize = 2u << 20;

    // Per-layer VRAM ranges (tile range + map range, in 512-byte units),
    // or 0xFFFFFFFF = not VRAM-tracked. Filled by UpdateLayerConfig.
    uint32_t bg_vram_range_[4][4] = {};

    // --- CPU-side state (mirrors GLRenderer2D's members) ---
    DekoLayerConfig layer_config_ = {};
    DekoSpriteConfig sprite_config_ = {};
    DekoScanlineConfig scanline_config_ = {};
    DekoSpriteScanlineConfig sprite_scanline_config_ = {};
    DekoCompositorConfig compositor_config_ = {};
    int last_line_ = 0;
    int last_sprite_line_ = 0;
    bool unit_enabled_ = false;
    uint32_t dispcnt_ = 0;
    uint8_t layer_enable_ = 0;
    uint8_t obj_enable_ = 0;
    uint8_t forced_blank_ = 0;
    uint16_t bgcnt_[4] = {};
    uint16_t blend_cnt_ = 0;
    uint8_t eva_ = 0, evb_ = 0, evy_ = 0;
    bool layer_config_dirty_ = true;
    uint16_t oam_[512] = {};
    uint32_t sprite_dispcnt_ = 0;
    bool sprite_config_dirty_ = true;
    bool sprite_dirty_ = true;
    int num_sprites_ = 0;
    bool sprite_use_mosaic_ = false;
    uint16_t temp_pal_buffer_[256 * (1 + 4 * 16)] = {};  // 256x65 u16
    uint16_t sprite_pre_vtx_data_[(3 * 6) * 128] = {};
    uint16_t sprite_vtx_data_[(5 * 6) * 256] = {};

    // Bump GPU addresses of the latest per-frame UBO versions (current
    // slot). Re-allocated once per frame by ensure_frame_ubos() and again
    // by UpdateLayerConfig/UpdateOAM when they run mid-frame; every address
    // a draw binds was allocated in the current frame's slot — versions are
    // never carried across a slot switch, because the previous slot's bump
    // is being overwritten while this frame executes.
    DkGpuAddr layer_cfg_gpu_ = 0;
    DkGpuAddr sprite_cfg_gpu_ = 0;
    uint32_t sprite_cfg_size_ = 0;  // allocated size of the sprite version
    DkGpuAddr comp_cfg_gpu_ = 0;
    uint64_t frame_ubos_epoch_ = ~0ull;  // parent gpu_epoch() ensure_frame_ubos() ran in
    bool static_uploaded_ = false;  // mosaic LUT + black3d one-time uploads

    // --- deko3d resources (per engine) ---
    DkImage vram_tex_bg_ = {};       // R8_Uint, 1024 x (512 A / 128 B)
    DkMemBlock vram_tex_bg_mem_ = {};
    DkImage vram_tex_obj_ = {};      // R8_Uint, 1024 x (256 A / 128 B)
    DkMemBlock vram_tex_obj_mem_ = {};
    DkImage pal_tex_bg_ = {};        // R16_Uint (raw RGB555 words), 256x65
    DkMemBlock pal_tex_bg_mem_ = {};
    DkImage pal_tex_obj_ = {};       // R16_Uint, 256x17
    DkMemBlock pal_tex_obj_mem_ = {};
    DkImage mosaic_tex_ = {};        // R8_Uint LUT, mosaic_tex[(m*256)+x]
    DkMemBlock mosaic_tex_mem_ = {};
    DkImage layer_pool_[kLayerPoolCount] = {};  // RGBA8_Uint, AllBGLayerTex
    DkMemBlock layer_pool_mem_[kLayerPoolCount] = {};
    // Per-layer pool index (BGLayerTex[layer] = layer_pool_[idx]); the
    // DkImage itself is layer_pool_[bg_layer_pool_idx_[layer]].
    uint32_t bg_layer_pool_idx_[4] = {};
    DkImage sprite_tex_ = {};        // RGBA8 atlas, 1024x512
    DkMemBlock sprite_tex_mem_ = {};
    // OBJ layer: two separate RGBA8_Uint targets (the GL code uses one
    // 2-layer array texture; deko3d binds two colour targets just as
    // easily and it avoids the array-texture view API). Target 0 = colour
    // (6-bit rgb pre-shifted <<2, alpha = 0 / 255, or PalOffset<<3 for
    // bitmap sprites so the compositor's >>3 recovers PalOffset), target 1
    // = flags (r blend 1/2, g mosaic 255, b OBJ-window 255, a BGPrio).
    DkImage obj_color_ = {};         // RGBA8_Uint, 256x192
    DkMemBlock obj_color_mem_ = {};
    DkImage obj_flags_ = {};         // RGBA8_Uint, 256x192
    DkMemBlock obj_flags_mem_ = {};
    DkImage obj_depth_ = {};         // ZF32 depth, 256x192 (priority key)
    DkMemBlock obj_depth_mem_ = {};
    DkImage output_ = {};            // RGBA8, 256x192 — the compositor output
    DkMemBlock output_mem_ = {};     // (6-bit rgb <<2, alpha 255)
    DkImage black3d_ = {};           // RGBA8, 256x192, opaque black — the
    DkMemBlock black3d_mem_ = {};    // Slice 1 stand-in for the 3D layer
                                     // (Type 6, bound as BGLayerTex[0])

    // Descriptors: one block per engine (31 images + 1 sampler).
    DkMemBlock desc_mem_ = {};
    DkGpuAddr img_desc_ = 0;
    DkGpuAddr smp_desc_ = 0;

    // Scanline UBOs: persistent per-slot memblocks, written incrementally
    // per line by UpdateScanlineConfig / DrawSprites.
    DkMemBlock ubo_scanline_[2] = {};
    DkMemBlock ubo_sprite_scanline_[2] = {};

    // Bump staging, one per frame slot.
    DkMemBlock bump_[2] = {};
    uint32_t bump_off_ = 0;
    uint32_t bump_slot_ = 0;
    uint64_t bump_epoch_ = ~0ull;  // parent gpu_epoch() the offset belongs to
    uint32_t overflow_logged_ = 0; // overflow lines printed this epoch (capped)
    uint32_t overflow_count_ = 0;  // overflows this epoch

    // Black-screen instrument: per-60-frame activity counters and the dump.
    uint32_t diag_rows_ = 0;       // VRAM rows uploaded (BG + OBJ)
    uint32_t diag_bgpal_ = 0;      // BG palette uploads
    uint32_t diag_pre_[4] = {};    // prerender_layer calls per layer
    uint32_t diag_comp_ = 0;       // compositor draws
    DkMemBlock dump_mem_ = nullptr;
    struct DumpItem { char name[24]; uint32_t off, w, h, bpp; };
    DumpItem dump_items_[6] = {};
    int dump_count_ = 0;

    // Slice 1 crash instrument (frames 1-120 [diag] log + zero-size guard).
    // diag_frame_ counts frames (incremented at update_and_render line 0).
    // diag_layer_log_frame_ gates the update_layer_config block to once
    // per frame. diag_layer_skipped_ records whether update_layer_config
    // skipped each layer (layertype 0) on its last run. pool_zeroed_
    // tracks the one-time layer-pool clear (a GPU resource, NOT reset by
    // Reset() — like static_uploaded_). vram_zeroed_ tracks the one-time
    // VRAM-texture clear (Slice 1 discriminator: the static is stale GPU
    // heap memory in the never-uploaded VRAM textures; same treatment).
    uint64_t diag_frame_ = 0;
    uint64_t diag_layer_log_frame_ = 0;
    bool diag_layer_skipped_[4] = {};
    bool pool_zeroed_ = false;
    bool vram_zeroed_ = false;

    bool ready_ = false;
    DekoRenderer& parent_;

    void cleanup();  // idempotent
    bool make_targets();   // all images + memblocks above
    bool make_scanline_ubos();  // per-slot scanline UBO memblocks
    void write_descriptors();  // image + sampler descriptors into desc mem

    // Bump allocator for the current frame slot. Returns the GPU address
    // of a fresh region (or 0 on overflow, logged loudly). The CPU address
    // is bump_cpu() + (gpu - bump_gpu()).
    DkGpuAddr bump_alloc(uint32_t size, uint32_t align = 16);
    DkGpuAddr bump_alloc_ubo(uint32_t size);  // uniform buffers (DK_UNIFORM_BUF_ALIGNMENT)
    DkGpuAddr bump_gpu_base() const;
    void* bump_cpu(DkGpuAddr gpu) const;
    // Upload a CPU buffer into the bump staging and return a DkCopyBuf
    // describing it (for CopyBufferToImage).
    DkCopyBuf bump_upload(const void* data, uint32_t size);
    // Copy a rectangular region of a flat VRAM window into a texture.
    void upload_vram_rows(DkImage tex, const uint8_t* vram, uint32_t start_row,
                          uint32_t row_count);

    // GPU-side helpers (record into the parent's command buffer).
    void bind_pass_state(bool depth_test_less);  // rasterizer/color/depth
    void bind_color_write(uint32_t mask0, uint32_t mask1);  // per-target masks
    void bind_fullscreen();  // viewport+scissor for a full-target draw
    void bind_span_scissor(int ystart, int yend);  // scissor for a row span
    void bind_layer_pre_state(uint32_t layer, DkGpuAddr layer_cfg);
    void bind_sprite_pre_state(DkGpuAddr sprite_cfg);
    void bind_sprite_state(DkGpuAddr sprite_cfg, DkGpuAddr mosaic_cfg,
                           uint32_t render_transparent);
    void bind_compositor_state(DkGpuAddr layer_cfg, DkGpuAddr scanline_cfg,
                               DkGpuAddr comp_cfg);
    void draw_fullscreen_triangle(uint32_t vertex_count);
    // Record a copy of a bump region into a texture rect.
    void copy_bump_to_image(DkGpuAddr bump_gpu, uint32_t bump_size,
                            DkImageView& view, uint32_t x, uint32_t y,
                            uint32_t w, uint32_t h);

    // CPU-side per-frame work (mirrors GLRenderer2D; see GL2D-SPEC §1.2).
    bool is_screen_on() const;
    void ensure_frame_ubos();  // fresh Layer/Sprite config versions + desc barrier
    void upload_static_textures();  // mosaic LUT + black3d, once, first frame
    void update_and_render(int line);
    void update_layer_config();
    void update_scanline_config(int line);
    void update_oam(int ystart, int yend);
    void update_compositor_config();
    void zero_layer_pool();  // one-time clear of the pool textures (Slice 1 instrument)
    void zero_vram_textures();  // one-time clear of vram_tex_bg_/vram_tex_obj_ (Slice 1 discriminator)
    void prerender_layer(int layer);
    void prerender_sprites();
    void do_render_sprites(int line);
    void render_sprites(bool window, int ystart, int yend);
    void render_screen(int ystart, int yend);
};
