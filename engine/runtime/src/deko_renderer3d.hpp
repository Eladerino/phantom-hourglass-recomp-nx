// Switch-only. DekoRenderer3D: the DS 3D engine's rasteriser on deko3d
// (Slice 2). A port of melonDS's OpenGL renderer (GPU3D_OpenGL.cpp) at 1x:
// the geometry engine's final polygons are drawn as triangles, with the DS's
// polygon-ID rules on the stencil buffer. Differences from the GL renderer:
//  * Texture wrap/mirror/clamp is done in the fragment shader on integer
//    texels, so there is no sampler state to switch between draws.
//  * The alpha test and edge marking work (the GL renderer skips both).
//  * "Equal" depth-test polygons are pulled forward by the DS's margin.
//  * Display captures used as textures read VRAM (capture is Slice 3).
//
// Everything is recorded into the parent's current command buffer. The core
// calls RenderFrame at scanline 215, right after VBlank switched slots, so
// the 3D picture is drawn ahead of the 2D passes of the frame that shows it.
#pragma once

#include <cstdint>
#include <vector>

#include <deko3d.h>

#include "GPU.h"
#include "GPU3D.h"
#include "GPU3D_Texcache.h"
#include "deko_shaders.hpp"

class DekoRenderer;
class DekoRenderer3D;

// melonDS's texture cache calls this for storage (one array texture per size).
// Handles are image-descriptor indices; 0 is the placeholder ("no texture").
class DekoTexLoader {
public:
    explicit DekoTexLoader(DekoRenderer3D* owner) : owner_(owner) {}
    uint32_t GenerateTexture(melonDS::u32 width, melonDS::u32 height, melonDS::u32 layers);
    void UploadTexture(uint32_t handle, melonDS::u32 width, melonDS::u32 height, melonDS::u32 layer,
                       void* data);
    void DeleteTexture(uint32_t handle);

private:
    DekoRenderer3D* owner_;
};

class DekoRenderer3D : public melonDS::Renderer3D {
public:
    DekoRenderer3D(melonDS::GPU3D& gpu3D, DekoRenderer& parent);
    ~DekoRenderer3D() override;

    bool Init() override;
    void Reset() override;
    void RenderFrame() override;
    melonDS::u32* GetLine(int) override { return nullptr; }

    // The picture: RGBA8_Unorm, 6-bit colour and 5-bit alpha in the top bits.
    const DkImage* image() const { return &color_; }

private:
    friend class DekoTexLoader;

    static constexpr uint32_t kWidth = 256;
    static constexpr uint32_t kHeight = 192;
    static constexpr uint32_t kMaxTextures = 1024;  // image descriptors for the texture cache
    static constexpr uint32_t kDescDepth = kMaxTextures;
    static constexpr uint32_t kDescAttr = kMaxTextures + 1;
    static constexpr uint32_t kDescClearColor = kMaxTextures + 2;
    static constexpr uint32_t kDescClearDepth = kMaxTextures + 3;
    static constexpr uint32_t kDescCount = kMaxTextures + 4;
    static constexpr uint32_t kStagingSize = 4u << 20;  // per slot; more blocks are added when it is full

    // std140: vec4 arrays first, no padding arrays (see deko_shaders.cpp).
    struct Config {
        float toon[32][4];
        float edge[8][4];
        float fog_density[34][4];  // .x
        uint32_t misc[4];          // DISP3DCNT, fog offset, fog shift, alpha ref
        uint32_t clear[4];         // clear bitmap x offset, y offset, clear polygon ID, scale
        uint32_t tex[4];           // texture smoothing (0 off, 1 smooth, 2 sharp, 3 xBR: FfccSmoothTex), 0, 0, 0
    };
    static_assert(sizeof(Config) == (32 + 8 + 34 + 3) * 16);

    struct Vtx {
        uint16_t x, y;
        uint32_t z, w;
        uint8_t color[4];
        int16_t s, t;
        uint32_t attr;  // POLYGON_ATTR
        uint32_t tex;   // layer | wlog2<<8 | hlog2<<11 | repeat/flip<<14 | textured<<18
    };
    static_assert(sizeof(Vtx) == 28);

    struct Poly {
        melonDS::Polygon* data;
        uint32_t first_index, num_indices;
        uint32_t key;
        uint32_t tex;  // texture handle
        bool line;
    };

    struct Texture {
        DkImage image = {};
        DkMemBlock mem = nullptr;
    };
    struct Dead {
        DkMemBlock mem;
        uint32_t handle;
    };

    // Draw state; bind_state only records what changed.
    struct State {
        DekoShaderId fs = DekoShaderId::kCount;
        bool blend = false;
        uint8_t mask_color = 0xF, mask_attr = 0;
        DkCompareOp depth = DkCompareOp_Less;
        bool depth_write = false;
        DkCompareOp stencil = DkCompareOp_Always;
        DkStencilOp stencil_zfail = DkStencilOp_Keep;
        DkStencilOp stencil_pass = DkStencilOp_Keep;
        uint8_t stencil_write = 0xFF, stencil_ref = 0, stencil_mask = 0xFF;
    };

    void cleanup();
    DkMemBlock make_memblock(uint32_t size, uint32_t flags);
    bool make_image(uint32_t w, uint32_t h, uint32_t layers, DkImageFormat format, uint32_t flags,
                    DkImage* out, DkMemBlock* mem_out);
    void write_descriptor(uint32_t index, const DkImage* image);
    void begin_epoch();  // first use in a frame: reclaim what this slot's last frame used
    DkGpuAddr alloc(uint32_t size, uint32_t align, void** cpu);
    void copy_to_image(const DkImage* image, uint32_t layer, uint32_t w, uint32_t h, const void* data,
                       uint32_t bytes);

    uint32_t poly_key(const melonDS::Polygon* p) const;
    void build_polygons();
    void update_clear_bitmap();
    void bind_frame_state();
    void bind_targets(bool with_depth_and_attr);
    void clear_buffers();
    void bind_state(const State& s);
    int draw_one(int i);
    int draw_batch(int i);
    void draw_range(int first, uint32_t indices, uint32_t tex);
    void draw_scene();
    void draw_translucent(int& i, bool background_pass);
    void draw_final_passes();
    DekoShaderId mode_fs(int mode) const;  // 0 opaque, 1 translucent, 2 shadow mask

    DekoRenderer& parent_;
    bool ready_ = false;
    bool rendered_ = false;  // the picture has been drawn at least once

    DkImage color_ = {}, attr_ = {}, depth_ = {}, clear_color_ = {}, clear_depth_ = {};
    DkMemBlock color_mem_ = nullptr, attr_mem_ = nullptr, depth_mem_ = nullptr;
    DkMemBlock clear_color_mem_ = nullptr, clear_depth_mem_ = nullptr, desc_mem_ = nullptr;
    DkGpuAddr img_desc_ = 0, smp_desc_ = 0;

    DkMemBlock staging_[2] = {};
    std::vector<DkMemBlock> extra_[2];  // staging added when staging_ is full
    DkMemBlock cur_block_ = nullptr;
    uint32_t cur_size_ = 0, cur_off_ = 0;
    std::vector<Dead> dead_[2];  // released when the slot comes round again
    uint64_t epoch_ = ~0ull;

    std::vector<Texture> textures_;  // by handle
    std::vector<uint32_t> free_handles_;
    melonDS::Texcache<DekoTexLoader, uint32_t> texcache_;
    uint8_t clear_bitmap_dirty_ = 3;

    Poly polys_[2048] = {};
    int num_polys_ = 0;
    bool any_translucent_ = false;
    DkGpuAddr vtx_gpu_ = 0, idx_gpu_ = 0, cfg_gpu_ = 0;
    uint32_t vtx_bytes_ = 0;

    State cur_;
    bool cur_valid_ = false;
    uint32_t cur_tex_ = 0;

    // Logged every 60 rendered frames.
    uint64_t stat_frames_ = 0, stat_polys_ = 0, stat_draws_ = 0, stat_uploads_ = 0, stat_upload_bytes_ = 0;
    double stat_s_ = 0;
};
