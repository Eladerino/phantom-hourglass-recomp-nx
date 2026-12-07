// Switch-only. DekoRenderer2D: one DS 2D engine (A or B) on deko3d.
// Phase 1 Slice 1. Modelled statement-for-statement on melonDS's
// GLRenderer2D (third_party/melonDS/src/GPU2D_OpenGL.cpp) with the GL calls
// replaced by deko3d calls; see SLICE1-GL2D-SPEC.md for the mapping and
// SLICE1-SOFT2D-SPEC.md for the bit-exactness rules the shaders follow.
//
// Differences from the GL code, all deliberate and noted where they occur:
//  * UBOs are versioned per frame in a bump staging buffer (a whole frame's
//    commands are recorded into one cmdbuf and execute after all recording,
//    so a persistent UBO overwritten mid-frame would corrupt earlier draws).
//    ensure_frame_ubos() allocates fresh Layer/Sprite config versions once
//    per frame slot; UpdateLayerConfig/UpdateOAM allocate a new version when
//    they run mid-frame. Scanline UBOs are persistent per-slot memblocks.
//  * The GL's per-span scissored clear in DoRenderSprites is kept verbatim:
//    sprite spans can OVERLAP within a frame (LastSpriteLine only advances
//    on a SpriteDirty rebuild), so a single full clear per frame would leave
//    stale depth values and make re-drawn sprites fail the LESS test.
//  * The GL's bgExtPalDirty.CheckRange(pal, pal+16) reads past the 64-bit
//    field when pal >= 48; the port checks exactly the layer's 16 palettes.
//  * Display-capture retyping (BG Type 7/8, sprite Type 3/4) reads the
//    parent's capture textures (Slice 3); before Slice 3 (no capture block could
//    exist); direct-colour bitmaps stay Type 5 / Type 2.
//  * The 3D layer (Type 6, BG0) samples the 3D renderer's picture.
//  * Colour-write masks are pipeline state in deko3d (DkColorWriteState),
//    not dynamic glColorMaski calls; the three sprite passes re-bind it.
#include "deko_renderer2d.hpp"

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include <switch.h>

#include "GPU.h"  // melonDS::GPU, VRAMTrackingSet, NonStupidBitField
#include "deko_renderer.hpp"  // parent accessors (cmd/slot/shaders)
#include "deko_shaders.hpp"

namespace {

void deko2d_log(int num, const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "[deko2d-%c] ", num ? 'B' : 'A');
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    va_end(ap);
    std::fflush(stderr);
}

// Slice 1 crash instrument log: "[diag] [2D-A] ..." so the lines are
// greppable as [diag] (like the parent's) and carry the engine tag.
void deko2d_diag(int num, const char* fmt, ...) {
    if (!g_deko_diag) return;  // (deko_renderer.hpp: off unless settings.ini deko_diag=1)
    std::va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "[diag] [2D-%c] ", num ? 'B' : 'A');
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    va_end(ap);
    std::fflush(stderr);
}

uint32_t align_up(uint32_t x, uint32_t a) { return (x + (a - 1)) & ~(a - 1); }

// Range check on a raw bitfield, clamped to the field size. Same mask math
// as NonStupidBitField::CheckRange(start, count); the clamp only matters
// for the 64-bit extended-palette field (see the note in update_and_render).
bool check_range_clamped(const uint64_t* data, uint32_t nwords, uint32_t start,
                         uint32_t count) {
    if (count == 0 || start >= nwords * 64) return false;
    if (start + count > nwords * 64) count = nwords * 64 - start;
    const uint32_t start_entry = start >> 6;
    const uint32_t entries = (((start + count + 0x3F) & ~0x3F) >> 6) - start_entry;
    uint64_t res = 0;
    if (entries > 1) {
        res = data[start_entry] & (0xFFFFFFFFFFFFFFFFull << (start & 0x3F));
        if ((start + count) & 0x3F)
            res |= data[start_entry + entries - 1] &
                   (~(0xFFFFFFFFFFFFFFFFull << ((start + count) & 0x3F)));
        else
            res |= data[start_entry + entries - 1];
        for (uint32_t i = start_entry + 1; i < start_entry + entries - 1; i++)
            res |= data[i];
    } else {
        res = data[start_entry] & ((0xFFFFFFFFFFFFFFFFull >> (64 - count)) << (start & 0x3F));
    }
    return res != 0;
}

DkMemBlock make_memblock(DkDevice device, uint32_t size, uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, device, align_up(size, DK_MEMBLOCK_ALIGNMENT));
    m.flags = flags;
    return dkMemBlockCreate(&m);
}

// The spike's make_image, generalised over format and flags. Render targets
// take UsageRender|HwCompression (the mkdd render-to-texture combination);
// sampled-only images take no flags (the spike's pattern textures).
bool make_image(DkDevice device, uint32_t w, uint32_t h, DkImageFormat format,
                uint32_t flags, DkImage* out, DkMemBlock* mem_out) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, device);
    m.format = format;
    m.dimensions[0] = w;
    m.dimensions[1] = h;
    m.mipLevels = 1;
    m.flags = flags;
    DkImageLayout lay;
    dkImageLayoutInitialize(&lay, &m);
    const uint32_t size = align_up((uint32_t)dkImageLayoutGetSize(&lay),
                                   (uint32_t)dkImageLayoutGetAlignment(&lay));
    DkMemBlock mem = make_memblock(device, size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!mem) return false;
    dkImageInitialize(out, &lay, mem, 0);
    *mem_out = mem;
    return true;
}

DkVtxAttribState make_attrib(uint32_t buffer_id, uint32_t offset, DkVtxAttribSize size,
                             DkVtxAttribType type) {
    DkVtxAttribState a{};
    a.bufferId = buffer_id;
    a.isFixed = 0;
    a.offset = offset;
    a.size = size;
    a.type = type;
    a.isBgra = 0;
    return a;
}

}  // namespace

// The GL AllBGLayerTex pool (GPU2D_OpenGL.cpp:264-292): 22 textures covering
// every (type, size) combination, in creation order.
const uint32_t DekoRenderer2D::kLayerPoolSize[kLayerPoolCount][2] = {
    {128, 128}, {128, 128},                                            // 0-1
    {256, 256}, {256, 256}, {256, 256}, {256, 256},                    // 2-5
    {256, 512}, {256, 512}, {256, 512}, {256, 512},                    // 6-9
    {512, 256}, {512, 256}, {512, 256}, {512, 256},                    // 10-13
    {512, 512}, {512, 512}, {512, 512}, {512, 512},                    // 14-17
    {512, 1024},                                                       // 18
    {1024, 512},                                                       // 19
    {1024, 1024}, {1024, 1024},                                        // 20-21
};

// BGBaseIndex (GPU2D_OpenGL.h:81-86): [BG class][size selector] -> pool base.
const uint8_t DekoRenderer2D::kBGBaseIndex[4][4] = {
    {2, 10, 6, 14},   // text mode
    {0, 4, 16, 20},   // rotscale
    {0, 4, 12, 16},   // bitmap
    {18, 19, 12, 16}, // large bitmap
};

DekoRenderer2D::DekoRenderer2D(melonDS::GPU2D& gpu2D, DekoRenderer& parent)
    : melonDS::Renderer2D(gpu2D), parent_(parent) {}

DekoRenderer2D::~DekoRenderer2D() { cleanup(); }

void DekoRenderer2D::cleanup() {
    ready_ = false;
    DkMemBlock* blocks[] = {
        &vram_tex_bg_mem_, &vram_tex_obj_mem_, &pal_tex_bg_mem_, &pal_tex_obj_mem_,
        &mosaic_tex_mem_, &sprite_tex_mem_, &obj_color_mem_, &obj_flags_mem_,
        &obj_depth_mem_, &output_mem_, &black3d_mem_, &desc_mem_,
        &ubo_scanline_[0], &ubo_scanline_[1], &ubo_sprite_scanline_[0],
        &ubo_sprite_scanline_[1], &bump_[0], &bump_[1],
    };
    for (DkMemBlock* b : blocks) {
        if (*b) {
            dkMemBlockDestroy(*b);
            *b = nullptr;
        }
    }
    for (int i = 0; i < (int)kLayerPoolCount; i++) {
        if (layer_pool_mem_[i]) {
            dkMemBlockDestroy(layer_pool_mem_[i]);
            layer_pool_mem_[i] = nullptr;
        }
    }
    img_desc_ = smp_desc_ = 0;
}

bool DekoRenderer2D::make_targets() {
    DkDevice device = parent_.device();
    const int num = GPU2D.Num;
    const uint32_t bgheight = (num == 0) ? 512 : 128;
    const uint32_t objheight = (num == 0) ? 256 : 128;
    const uint32_t rt_flags = DkImageFlags_UsageRender | DkImageFlags_HwCompression;

    // The VRAM textures are upload targets (CopyBufferToImage every frame)
    // that zero_vram_textures() also binds once as a render target to clear
    // them, so they need UsageRender (the debug library rejects the bind
    // without it). No HwCompression: compression buys nothing on an upload
    // target, and these are written by the copy engine far more than drawn.
    if (!make_image(device, 1024, bgheight, DkImageFormat_R8_Uint, DkImageFlags_UsageRender,
                    &vram_tex_bg_, &vram_tex_bg_mem_))
        return false;
    if (!make_image(device, 1024, objheight, DkImageFormat_R8_Uint, DkImageFlags_UsageRender,
                    &vram_tex_obj_, &vram_tex_obj_mem_))
        return false;
    if (!make_image(device, 256, 1 + 4 * 16, DkImageFormat_R16_Uint, 0, &pal_tex_bg_,
                    &pal_tex_bg_mem_))
        return false;
    if (!make_image(device, 256, 1 + 16, DkImageFormat_R16_Uint, 0, &pal_tex_obj_,
                    &pal_tex_obj_mem_))
        return false;
    if (!make_image(device, 256, 16, DkImageFormat_R8_Uint, 0, &mosaic_tex_,
                    &mosaic_tex_mem_))
        return false;
    for (uint32_t i = 0; i < kLayerPoolCount; i++) {
        if (!make_image(device, kLayerPoolSize[i][0], kLayerPoolSize[i][1],
                        DkImageFormat_RGBA8_Uint, rt_flags, &layer_pool_[i],
                        &layer_pool_mem_[i]))
            return false;
    }
    if (!make_image(device, 1024, 512, DkImageFormat_RGBA8_Uint, rt_flags, &sprite_tex_,
                    &sprite_tex_mem_))
        return false;
    // (The OBJ layer and the output are at the internal resolution, like the GL's OBJLayerTex and
    // OutputTex: sprites are drawn as quads, so they rasterise at the target's size.)
    const uint32_t sw = parent_.screen_w(), sh = parent_.screen_h();
    if (!make_image(device, sw, sh, DkImageFormat_RGBA8_Uint, rt_flags,
                    &obj_color_, &obj_color_mem_))
        return false;
    if (!make_image(device, sw, sh, DkImageFormat_RGBA8_Uint, rt_flags,
                    &obj_flags_, &obj_flags_mem_))
        return false;
    if (!make_image(device, sw, sh, DkImageFormat_ZF32,
                    DkImageFlags_UsageRender, &obj_depth_, &obj_depth_mem_))
        return false;
    if (!make_image(device, sw, sh, DkImageFormat_RGBA8_Uint, rt_flags, &output_,
                    &output_mem_))
        return false;
    if (!make_image(device, kWidth, kHeight, DkImageFormat_RGBA8_Uint, 0, &black3d_,
                    &black3d_mem_))
        return false;

    // One descriptor block: 31 image descriptors + 1 sampler descriptor.
    const uint32_t dsize = kDescImageCount * sizeof(DkImageDescriptor) + sizeof(DkSamplerDescriptor);
    desc_mem_ = make_memblock(device, dsize,
                              DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!desc_mem_) return false;
    std::memset(dkMemBlockGetCpuAddr(desc_mem_), 0, dsize);
    img_desc_ = dkMemBlockGetGpuAddr(desc_mem_);
    smp_desc_ = img_desc_ + kDescImageCount * sizeof(DkImageDescriptor);

    for (int s = 0; s < 2; s++) {
        bump_[s] = make_memblock(device, kBumpSize,
                                 DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!bump_[s]) return false;
    }

    write_descriptors();
    return true;
}

bool DekoRenderer2D::make_scanline_ubos() {
    DkDevice device = parent_.device();
    for (int s = 0; s < 2; s++) {
        ubo_scanline_[s] = make_memblock(device, sizeof(DekoScanlineConfig),
                                         DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!ubo_scanline_[s]) return false;
        ubo_sprite_scanline_[s] =
            make_memblock(device, sizeof(DekoSpriteScanlineConfig),
                          DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!ubo_sprite_scanline_[s]) return false;
        // Zeroed so any line read before its first write is defined
        // (the GL's Reset memsets these structs).
        std::memset(dkMemBlockGetCpuAddr(ubo_scanline_[s]), 0, sizeof(DekoScanlineConfig));
        std::memset(dkMemBlockGetCpuAddr(ubo_sprite_scanline_[s]), 0,
                    sizeof(DekoSpriteScanlineConfig));
    }
    return true;
}

void DekoRenderer2D::write_descriptors() {
    // Written at Init (not recording), so plain memcpy to the CPU address —
    // the desc_write pattern in render_dk.c. Image descriptors 0..30 are
    // the kDesc* indices; sampler descriptor 0 is nearest, clamp-to-edge
    // (every shader samples with integer texelFetch, so wrap/filter never
    // apply — the sampler only has to exist).
    uint8_t* cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(desc_mem_));
    const DkImage* images[kDescImageCount] = {};
    images[kDescVRAM_BG] = &vram_tex_bg_;
    images[kDescPal_BG] = &pal_tex_bg_;
    images[kDescVRAM_OBJ] = &vram_tex_obj_;
    images[kDescPal_OBJ] = &pal_tex_obj_;
    for (uint32_t i = 0; i < kLayerPoolCount; i++)
        images[kDescPoolBase + i] = &layer_pool_[i];
    images[kDescSpriteTex] = &sprite_tex_;
    images[kDescOBJColor] = &obj_color_;
    images[kDescOBJFlags] = &obj_flags_;
    images[kDescMosaicTex] = &mosaic_tex_;
    images[kDescBlack3D] = &black3d_;
    images[kDescCap128] = parent_.capture128();
    images[kDescCap256] = parent_.capture256();
    for (uint32_t i = 0; i < kDescImageCount; i++) {
        DkImageView v;
        dkImageViewDefaults(&v, images[i]);
        if (i == kDescBlack3D && GPU2D.Num == 0 && parent_.image3d()) {
            // Drawn as RGBA8_Unorm (it blends), read as integers like every other layer.
            dkImageViewDefaults(&v, parent_.image3d());
            v.format = DkImageFormat_RGBA8_Uint;
        }
        DkImageDescriptor d;
        dkImageDescriptorInitialize(&d, &v, false, false);
        std::memcpy(cpu + i * sizeof(DkImageDescriptor), &d, sizeof d);
    }
    DkSampler sm;
    dkSamplerDefaults(&sm);
    sm.wrapMode[0] = DkWrapMode_ClampToEdge;
    sm.wrapMode[1] = DkWrapMode_ClampToEdge;
    sm.minFilter = DkFilter_Nearest;
    sm.magFilter = DkFilter_Nearest;
    sm.mipFilter = DkMipFilter_None;
    DkSamplerDescriptor sd;
    dkSamplerDescriptorInitialize(&sd, &sm);
    std::memcpy(cpu + kDescImageCount * sizeof(DkImageDescriptor), &sd, sizeof sd);
}

bool DekoRenderer2D::Init() {
    if (ready_) return true;
    if (!make_targets()) {
        deko2d_log(GPU2D.Num, "target creation failed");
        cleanup();
        return false;
    }
    if (!make_scanline_ubos()) {
        deko2d_log(GPU2D.Num, "scanline UBO creation failed");
        cleanup();
        return false;
    }
    Reset();
    ready_ = true;
    deko2d_log(GPU2D.Num, "ready");
    return true;
}

void DekoRenderer2D::Reset() {
    memset(&layer_config_, 0, sizeof(layer_config_));
    memset(&sprite_config_, 0, sizeof(sprite_config_));
    memset(&scanline_config_, 0, sizeof(scanline_config_));
    memset(&sprite_scanline_config_, 0, sizeof(sprite_scanline_config_));
    memset(&compositor_config_, 0, sizeof(compositor_config_));

    const int bgheight = (GPU2D.Num == 0) ? 512 : 128;
    const int objheight = (GPU2D.Num == 0) ? 256 : 128;
    layer_config_.uVRAMMask = bgheight - 1;
    sprite_config_.uVRAMMask = objheight - 1;

    last_line_ = 0;

    unit_enabled_ = false;

    dispcnt_ = 0;
    layer_enable_ = 0;
    obj_enable_ = 0;
    forced_blank_ = 0;
    memset(bgcnt_, 0, sizeof(bgcnt_));
    blend_cnt_ = 0;
    eva_ = 0;
    evb_ = 0;
    evy_ = 0;

    memset(bg_vram_range_, 0xFF, sizeof(bg_vram_range_));
    memset(bg_layer_pool_idx_, 0, sizeof(bg_layer_pool_idx_));

    layer_config_dirty_ = true;

    last_sprite_line_ = 0;
    memset(oam_, 0, sizeof(oam_));
    num_sprites_ = 0;
    sprite_use_mosaic_ = false;

    sprite_dispcnt_ = 0;
    sprite_config_dirty_ = true;
    sprite_dirty_ = true;

    memset(temp_pal_buffer_, 0, sizeof(temp_pal_buffer_));

    layer_cfg_gpu_ = 0;
    sprite_cfg_gpu_ = 0;
    sprite_cfg_size_ = 0;
    comp_cfg_gpu_ = 0;
    frame_ubos_epoch_ = ~0ull;
    // static_uploaded_ is NOT reset: the mosaic LUT and black3d textures
    // are GPU resources, not register state, and survive a reset.
}

void DekoRenderer2D::PostSavestate() {
    // The core already re-marks everything dirty on savestate load
    // (ResetVRAMCache + OAMDirty=0x3 + PaletteDirty=0x5F, GPU.cpp:303-311);
    // the renderer must NOT re-mark dirty — it just drops its snapshots
    // like the GL engine's PostSavestate (= Reset, GPU2D_OpenGL.cpp:446).
    Reset();
}

bool DekoRenderer2D::NeedsShaderCompile() {
    return parent_.shaders().NeedsShaderCompile();
}

void DekoRenderer2D::ShaderCompileStep(int& current, int& count) {
    parent_.shaders().ShaderCompileStep(current, count);
}

// ---------------------------------------------------------------------------
// Bump staging
// ---------------------------------------------------------------------------

DkGpuAddr DekoRenderer2D::bump_alloc(uint32_t size, uint32_t align) {
    // Per-frame staging: reset when the parent's gpu_epoch() moves (after
    // VBlank's fence wait), not on a slot change. The single-slot build never
    // changes slot, so keying on it made this bump accumulate across frames
    // until it overflowed (frame 92 on the Dec 4 UBO re-fly).
    const uint32_t slot = parent_.slot();
    const uint64_t epoch = parent_.gpu_epoch();
    if (slot != bump_slot_ || epoch != bump_epoch_) {
        if (overflow_count_ > overflow_logged_)
            deko2d_log(GPU2D.Num, "bump staging overflow: %u more this frame (not logged)",
                       overflow_count_ - overflow_logged_);
        bump_off_ = 0;
        bump_slot_ = slot;
        bump_epoch_ = epoch;
        overflow_logged_ = overflow_count_ = 0;
    }
    const uint32_t off = align_up(bump_off_, align);
    if (off + size > kBumpSize) {
        // A real per-frame overflow: log the first few per frame, count the rest.
        overflow_count_++;
        if (overflow_logged_ < 4) {
            overflow_logged_++;
            deko2d_log(GPU2D.Num, "bump staging overflow (%u + %u > %u), frame data dropped",
                       off, size, kBumpSize);
        }
        return 0;
    }
    bump_off_ = off + size;
    return dkMemBlockGetGpuAddr(bump_[slot]) + off;
}

// Uniform buffers must start on DK_UNIFORM_BUF_ALIGNMENT (the debug
// library's checkBuffers rejects anything else); the size is rounded too so
// the next allocation does not start mid-block. Texture uploads keep the
// plain 16-byte bump_alloc.
DkGpuAddr DekoRenderer2D::bump_alloc_ubo(uint32_t size) {
    return bump_alloc(align_up(size, DK_UNIFORM_BUF_ALIGNMENT), DK_UNIFORM_BUF_ALIGNMENT);
}

uint32_t DekoRenderer2D::bump_used() const {
    return (bump_epoch_ == parent_.gpu_epoch()) ? bump_off_ : 0u;
}

uint32_t DekoRenderer2D::bump_capacity() { return kBumpSize; }

DkGpuAddr DekoRenderer2D::bump_gpu_base() const {
    return dkMemBlockGetGpuAddr(bump_[parent_.slot()]);
}

void* DekoRenderer2D::bump_cpu(DkGpuAddr gpu) const {
    // Derive the slot from the address (robust if the caller holds an
    // address across a slot change).
    for (int s = 0; s < 2; s++) {
        const DkGpuAddr base = dkMemBlockGetGpuAddr(bump_[s]);
        if (gpu >= base && gpu < base + kBumpSize)
            return static_cast<uint8_t*>(dkMemBlockGetCpuAddr(bump_[s])) + (gpu - base);
    }
    return nullptr;
}

DkCopyBuf DekoRenderer2D::bump_upload(const void* data, uint32_t size) {
    DkGpuAddr gpu = bump_alloc(size, 16);
    if (!gpu) return DkCopyBuf{0, 0, 0};
    std::memcpy(bump_cpu(gpu), data, size);
    // rowLength/imageHeight 0 = tightly packed (the rect width defines rows).
    return DkCopyBuf{gpu, 0, 0};
}

void DekoRenderer2D::upload_vram_rows(DkImage tex, const uint8_t* vram, uint32_t start_row,
                                      uint32_t row_count) {
    diag_rows_ += row_count;
    DkCopyBuf src = bump_upload(&vram[start_row * 1024], row_count * 1024);
    if (!src.addr) return;
    DkImageView v;
    dkImageViewDefaults(&v, &tex);
    copy_bump_to_image(src.addr, row_count * 1024, v, 0, start_row, 1024, row_count);
}

// ---------------------------------------------------------------------------
// GPU-side helpers (record into the parent's command buffer)
// ---------------------------------------------------------------------------

// mkdd-nx render_dk.c pass_state(false): no culling, no blend, no depth —
// plus the depth-test variant the sprite main pass needs.
void DekoRenderer2D::bind_pass_state(bool depth_test_less) {
    DkCmdBuf cmd = parent_.cmd();
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, false);
    dkColorStateSetBlendEnable(&cs, 1, false);
    dkCmdBufBindColorState(cmd, &cs);
    DkBlendState bs[2];
    dkBlendStateDefaults(&bs[0]);
    dkBlendStateDefaults(&bs[1]);
    dkCmdBufBindBlendStates(cmd, 0, bs, 2);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = depth_test_less;
    ds.depthWriteEnable = depth_test_less;
    ds.depthCompareOp = DkCompareOp_Less;
    dkCmdBufBindDepthStencilState(cmd, &ds);
}

void DekoRenderer2D::bind_color_write(uint32_t mask0, uint32_t mask1) {
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    cw.masks = (mask0 & 0xF) | ((mask1 & 0xF) << 4);
    dkCmdBufBindColorWriteState(parent_.cmd(), &cw);
}

void DekoRenderer2D::bind_fullscreen() {
    // (The screen-sized targets: the OBJ layer and the output, at the internal resolution.)
    DkCmdBuf cmd = parent_.cmd();
    const DkViewport vp{0, 0, (float)parent_.screen_w(), (float)parent_.screen_h(), 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    const DkScissor sc{0, 0, parent_.screen_w(), parent_.screen_h()};
    dkCmdBufSetScissors(cmd, 0, &sc, 1);
}

void DekoRenderer2D::bind_span_scissor(int ystart, int yend) {
    // Top-left origin (OriginUpperLeft): line ystart is ystart rows down.
    const uint32_t k = parent_.scale();
    const DkScissor sc{0, (uint32_t)ystart * k, parent_.screen_w(), (uint32_t)(yend - ystart) * k};
    dkCmdBufSetScissors(parent_.cmd(), 0, &sc, 1);
}

void DekoRenderer2D::bind_layer_pre_state(uint32_t layer, DkGpuAddr layer_cfg) {
    DkCmdBuf cmd = parent_.cmd();
    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, kDescImageCount);
    dkCmdBufBindSamplerDescriptorSet(cmd, smp_desc_, 1);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kLayerPreVRAM,
                        dkMakeTextureHandle(kDescVRAM_BG, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kLayerPrePal,
                        dkMakeTextureHandle(kDescPal_BG, 0));
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kLayerConfig, layer_cfg,
                              sizeof(DekoLayerConfig));
    // uCurBG is a plain uniform in the GL shader; deko3d has no plain
    // uniforms, so it rides in a 16-byte bump-allocated param UBO.
    DkGpuAddr param = bump_alloc_ubo(16);
    if (param) {
        int32_t* p = static_cast<int32_t*>(bump_cpu(param));
        p[0] = (int32_t)layer;
        p[1] = p[2] = p[3] = 0;
        dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kLayerPreParams, param, 16);
    }
    bind_pass_state(false);
    bind_color_write(0xF, 0);
    parent_.shaders().BindProgram(cmd, DekoShaderId::FullscreenVS, DekoShaderId::LayerPreFS);
}

void DekoRenderer2D::bind_sprite_pre_state(DkGpuAddr sprite_cfg) {
    DkCmdBuf cmd = parent_.cmd();
    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, kDescImageCount);
    dkCmdBufBindSamplerDescriptorSet(cmd, smp_desc_, 1);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kSpritePreVRAM,
                        dkMakeTextureHandle(kDescVRAM_OBJ, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kSpritePrePal,
                        dkMakeTextureHandle(kDescPal_OBJ, 0));
    // The bound size is the allocated live prefix, not the full struct.
    dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, deko_ub::kSpriteConfig, sprite_cfg,
                              sprite_cfg_size_);
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kSpriteConfig, sprite_cfg,
                              sprite_cfg_size_);
    bind_pass_state(false);
    bind_color_write(0xF, 0);
    parent_.shaders().BindProgram(cmd, DekoShaderId::SpritePreVS, DekoShaderId::SpritePreFS);
}

void DekoRenderer2D::bind_sprite_state(DkGpuAddr sprite_cfg, DkGpuAddr mosaic_cfg,
                                       uint32_t render_transparent) {
    DkCmdBuf cmd = parent_.cmd();
    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, kDescImageCount);
    dkCmdBufBindSamplerDescriptorSet(cmd, smp_desc_, 1);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kSpriteAtlas,
                        dkMakeTextureHandle(kDescSpriteTex, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kSpriteCap128,
                        dkMakeTextureHandle(kDescCap128, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kSpriteCap256,
                        dkMakeTextureHandle(kDescCap256, 0));
    // The bound size is the allocated live prefix, not the full struct.
    dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, deko_ub::kSpriteConfig, sprite_cfg,
                              sprite_cfg_size_);
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kSpriteConfig, sprite_cfg,
                              sprite_cfg_size_);
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kSpriteScanlineConfig,
                              mosaic_cfg, sizeof(DekoSpriteScanlineConfig));
    // uRenderTransparent is a plain uniform in the GL shader; same param-UBO
    // treatment as uCurBG.
    DkGpuAddr param = bump_alloc_ubo(16);
    if (param) {
        int32_t* p = static_cast<int32_t*>(bump_cpu(param));
        p[0] = (int32_t)render_transparent;
        p[1] = p[2] = p[3] = 0;
        dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kSpriteParams, param, 16);
    }
    parent_.shaders().BindProgram(cmd, DekoShaderId::SpriteVS, DekoShaderId::SpriteFS);
}

void DekoRenderer2D::bind_compositor_state(DkGpuAddr layer_cfg, DkGpuAddr scanline_cfg,
                                           DkGpuAddr comp_cfg) {
    DkCmdBuf cmd = parent_.cmd();
    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, kDescImageCount);
    dkCmdBufBindSamplerDescriptorSet(cmd, smp_desc_, 1);
    for (int i = 0; i < 4; i++) {
        uint32_t desc = kDescPoolBase + bg_layer_pool_idx_[i];
        if (i == 0 && (dispcnt_ & (1 << 3)))
            desc = kDescBlack3D;  // the 3D picture (engine A)
        dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCompBG0 + (uint32_t)i,
                            dkMakeTextureHandle(desc, 0));
    }
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCompOBJColor,
                        dkMakeTextureHandle(kDescOBJColor, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCompOBJFlags,
                        dkMakeTextureHandle(kDescOBJFlags, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCompMosaic,
                        dkMakeTextureHandle(kDescMosaicTex, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCompCap128,
                        dkMakeTextureHandle(kDescCap128, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCompCap256,
                        dkMakeTextureHandle(kDescCap256, 0));
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kLayerConfig, layer_cfg,
                              sizeof(DekoLayerConfig));
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kScanlineConfig, scanline_cfg,
                              sizeof(DekoScanlineConfig));
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kCompositorConfig, comp_cfg,
                              sizeof(DekoCompositorConfig));
    bind_pass_state(false);
    bind_color_write(0xF, 0);
    parent_.shaders().BindProgram(cmd, DekoShaderId::FullscreenVS, DekoShaderId::CompositorFS);
}

void DekoRenderer2D::draw_fullscreen_triangle(uint32_t vertex_count) {
    dkCmdBufDraw(parent_.cmd(), DkPrimitive_Triangles, vertex_count, 1, 0, 0);
}

void DekoRenderer2D::copy_bump_to_image(DkGpuAddr bump_gpu, uint32_t bump_size,
                                        DkImageView& view, uint32_t x, uint32_t y,
                                        uint32_t w, uint32_t h) {
    (void)bump_size;  // the rect + format define the copy size
    const DkCopyBuf src{bump_gpu, 0, 0};
    const DkImageRect rect{x, y, 0, w, h, 1};
    dkCmdBufCopyBufferToImage(parent_.cmd(), &src, &view, &rect, 0);
}

// ---------------------------------------------------------------------------
// CPU-side per-frame work (mirrors GLRenderer2D; see GL2D-SPEC §1.2)
// ---------------------------------------------------------------------------

bool DekoRenderer2D::is_screen_on() const {
    if (!GPU.ScreensEnabled) return false;
    if (!GPU2D.Enabled) return false;
    if (GPU2D.ForcedBlank) return false;

    uint16_t masterbright = GPU2D.Num ? GPU.MasterBrightnessB : GPU.MasterBrightnessA;
    uint16_t brightmode = masterbright >> 14;
    uint16_t brightness = masterbright & 0x1F;
    if ((brightmode == 1 || brightmode == 2) && brightness >= 16) return false;

    uint16_t layers = GPU2D.LayerEnable | 0x20;
    uint16_t bldeffect = (GPU2D.BlendCnt >> 6) & 0x3;
    uint16_t bldlayers = GPU2D.BlendCnt & layers & 0x3F;
    if ((bldeffect == 2 || bldeffect == 3) && bldlayers == layers && GPU2D.EVY >= 16 &&
        !(GPU2D.DispCnt & 0xE000))
        return false;

    uint32_t dispmode = (GPU2D.DispCnt >> 16) & 0x3;
    if (dispmode != 1) {
        if (GPU2D.Num) return false;
        if (!GPU.CaptureEnable) return false;
    }

    return true;
}

void DekoRenderer2D::ensure_frame_ubos() {
    // Once per frame (keyed on the parent's gpu_epoch(): the bump these
    // versions live in resets per frame, so a version from an earlier frame
    // must never be bound again).
    const uint64_t epoch = parent_.gpu_epoch();
    if (frame_ubos_epoch_ == epoch) return;
    frame_ubos_epoch_ = epoch;
    // Descriptors were written once at Init; invalidate the descriptor
    // cache before first use in this frame's cmdbuf (the spike does this
    // at the top of every draw_frame).
    dkCmdBufBarrier(parent_.cmd(), DkBarrier_None, DkInvalidateFlags_Descriptors);
    // Fresh config versions in this slot's bump (see the header note: a
    // version bound by a draw must have been allocated in this frame).
    DkGpuAddr layer = bump_alloc_ubo((uint32_t)sizeof(DekoLayerConfig));
    if (layer) {
        std::memcpy(bump_cpu(layer), &layer_config_, sizeof(layer_config_));
        layer_cfg_gpu_ = layer;
    }
    const uint32_t sprite_size = (uint32_t)offsetof(DekoSpriteConfig, uOAM) +
                                 (uint32_t)num_sprites_ * sizeof(DekoSpriteConfig::OAM);
    DkGpuAddr sprite = bump_alloc_ubo(sprite_size);
    if (sprite) {
        std::memcpy(bump_cpu(sprite), &sprite_config_, sprite_size);
        sprite_cfg_gpu_ = sprite;
        sprite_cfg_size_ = sprite_size;
    }
    if (!static_uploaded_) upload_static_textures();
}

void DekoRenderer2D::upload_static_textures() {
    static_uploaded_ = true;
    // Mosaic LUT (GL InitShaders): mosaic_tex[(m*256)+x] = x % (m+1).
    uint8_t mosaic[256 * 16];
    for (int m = 0; m < 16; m++)
        for (int x = 0; x < 256; x++) mosaic[m * 256 + x] = (uint8_t)(x % (m + 1));
    DkCopyBuf src = bump_upload(mosaic, sizeof(mosaic));
    if (src.addr) {
        DkImageView v;
        dkImageViewDefaults(&v, &mosaic_tex_);
        copy_bump_to_image(src.addr, sizeof(mosaic), v, 0, 0, 256, 16);
    }
    // Black3D: opaque black 256x192 RGBA8 (Slice 1 stand-in for the 3D
    // layer). 192 KiB via the bump staging.
    DkGpuAddr black = bump_alloc(kWidth * kHeight * 4, 16);
    if (black) {
        uint32_t* px = static_cast<uint32_t*>(bump_cpu(black));
        for (uint32_t i = 0; i < kWidth * kHeight; i++) px[i] = 0xFF000000u;
        DkImageView v;
        dkImageViewDefaults(&v, &black3d_);
        copy_bump_to_image(black, kWidth * kHeight * 4, v, 0, 0, kWidth, kHeight);
    }
}

void DekoRenderer2D::update_and_render(int line) {
    // opt17 gpu2d split: chained region timers (one read per boundary, regions sum to this call):
    // flatten (entry to the dirty checks) / spans / config / upload / prerender. The Slice 1 diag
    // header below sits inside the flatten region. No clock read when the split is off.
    const bool g2d = parent_.gpu2d_split();
    uint64_t g_t = g2d ? DekoRenderer::g2d_now() : 0;
    auto g_step = [&](DekoRenderer::G2dBucket b) {
        if (g2d) {
            const uint64_t t = DekoRenderer::g2d_now();
            parent_.g2d_add(b, t - g_t);
            g_t = t;
        }
    };
    // Slice 1 crash instrument: count frames (line 0 = frame start) and
    // zero the layer pool once per boot (see zero_layer_pool()).
    if (line == 0) {
        diag_frame_++;
        if (!pool_zeroed_) zero_layer_pool();
        // Slice 1 discriminator: zero the VRAM textures once per boot
        // (see zero_vram_textures()). A distinct change from the pool
        // zeroing, separately revertible — a crash result must not be
        // confounded by it.
        if (!vram_zeroed_) zero_vram_textures();
    }
    ensure_frame_ubos();
    const uint32_t palmask = 1 << (GPU2D.Num * 2);

    // check if any 'critical' registers were modified

    uint32_t dispcnt_diff;
    uint8_t layer_diff;
    uint16_t bgcnt_diff[4];

    dispcnt_diff = GPU2D.DispCnt ^ dispcnt_;
    layer_diff = GPU2D.LayerEnable ^ layer_enable_;
    for (int layer = 0; layer < 4; layer++)
        bgcnt_diff[layer] = GPU2D.BGCnt[layer] ^ bgcnt_[layer];

    uint8_t layer_pre_dirty = 0;
    bool comp_dirty = false;
    bool screenon = is_screen_on();

    if (dispcnt_diff & 0x8) layer_pre_dirty |= 0x1;
    if (dispcnt_diff & 0x7) layer_pre_dirty |= 0xC;
    if (dispcnt_diff & 0x7F000000) layer_pre_dirty |= 0xF;

    if (dispcnt_diff & 0x0000E008)
        comp_dirty = true;
    else if (layer_diff & 0x1F)
        comp_dirty = true;
    else if (unit_enabled_ != GPU2D.Enabled)
        comp_dirty = true;
    else if (forced_blank_ != GPU2D.ForcedBlank)
        comp_dirty = true;

    for (int layer = 0; layer < 4; layer++) {
        uint16_t mask = 0xDFBC;
        if (layer < 2) mask |= (1 << 13);
        if (bgcnt_diff[layer] & mask) layer_pre_dirty |= (1 << layer);
        if (bgcnt_diff[layer] & (~mask)) comp_dirty = true;
    }

    if ((GPU2D.BlendCnt != blend_cnt_) || (GPU2D.EVA != eva_) || (GPU2D.EVB != evb_) ||
        (GPU2D.EVY != evy_))
        comp_dirty = true;

    // check if VRAM was modified, and flatten it as needed

    static_assert(melonDS::VRAMDirtyGranularity == 512);
    melonDS::NonStupidBitField<1024> bgDirty;
    melonDS::NonStupidBitField<64> bgExtPalDirty;
    melonDS::NonStupidBitField<16> objExtPalDirty;

    if (screenon) {
        if (GPU2D.Num == 0) {
            bgDirty = GPU.VRAMDirty_ABG.DeriveState(GPU.VRAMMap_ABG, GPU);
            GPU.MakeVRAMFlat_ABGCoherent(bgDirty);

            bgExtPalDirty = GPU.VRAMDirty_ABGExtPal.DeriveState(GPU.VRAMMap_ABGExtPal, GPU);
            GPU.MakeVRAMFlat_ABGExtPalCoherent(bgExtPalDirty);
            objExtPalDirty =
                GPU.VRAMDirty_AOBJExtPal.DeriveState(&GPU.VRAMMap_AOBJExtPal, GPU);
            GPU.MakeVRAMFlat_AOBJExtPalCoherent(objExtPalDirty);
        } else {
            auto _bgDirty = GPU.VRAMDirty_BBG.DeriveState(GPU.VRAMMap_BBG, GPU);
            GPU.MakeVRAMFlat_BBGCoherent(_bgDirty);
            for (int i = 0; i < 1024; i += 256)
                memcpy(&bgDirty.Data[i >> 6], _bgDirty.Data, 256 >> 3);

            bgExtPalDirty = GPU.VRAMDirty_BBGExtPal.DeriveState(GPU.VRAMMap_BBGExtPal, GPU);
            GPU.MakeVRAMFlat_BBGExtPalCoherent(bgExtPalDirty);
            objExtPalDirty =
                GPU.VRAMDirty_BOBJExtPal.DeriveState(&GPU.VRAMMap_BOBJExtPal, GPU);
            GPU.MakeVRAMFlat_BOBJExtPalCoherent(objExtPalDirty);
        }
    }

    // for each layer, check if the VRAM and palettes involved are dirty

    for (int layer = 0; layer < 4; layer++) {
        const uint32_t* rangeinfo = bg_vram_range_[layer];

        for (int r = 0; r < 4; r += 2) {
            if (rangeinfo[r] == 0xFFFFFFFF) continue;

            bool dirty = false;
            uint32_t rstart = (rangeinfo[r] >> 9) & 0x3FF;
            uint32_t rcount = (rangeinfo[r + 1] >> 9);
            if ((rstart + rcount) > 1024) {
                dirty = bgDirty.CheckRange(rstart, 1024 - rstart) ||
                        bgDirty.CheckRange(0, rcount - (1024 - rstart));
            } else
                dirty = bgDirty.CheckRange(rstart, rcount);

            if (dirty) layer_pre_dirty |= (1 << layer);
        }

        auto& cfg = layer_config_.uBGConfig[layer];
        if ((cfg.Type == 1 || cfg.Type == 3) && (cfg.PalOffset > 0)) {
            uint32_t pal = cfg.PalOffset - 1;
            // The GL calls CheckRange(pal, pal + 16) here — count = pal+16
            // reads past the 64-bit field when pal >= 48. The intent is
            // "any of this layer's 16 extended palettes dirty".
            if (check_range_clamped(bgExtPalDirty.Data, 1, pal, 16))
                layer_pre_dirty |= (1 << layer);
        } else if (cfg.Type <= 4) {
            if (GPU.PaletteDirty & palmask) layer_pre_dirty |= (1 << layer);
        }
    }

    if (layer_pre_dirty) comp_dirty = true;

    // Slice 1 crash instrument: per-frame [diag] header (frames 1-120,
    // once per update_and_render line 0). Live GPU2D registers (the
    // snapshot below is still the previous frame's); layer_pre_dirty is
    // this line's; PaletteDirty is still live here (cleared later in this
    // call); num_sprites_/sprite_dirty_ are the engine's; aux_mask/slot
    // are the parent's (aux_mask is sticky — the previous frame's usage).
    if (line == 0 && ((diag_frame_ >= 1 && diag_frame_ <= 120) || (diag_frame_ % 60) == 0)) {
        deko2d_diag(GPU2D.Num,
                    "frame %llu DispCnt=0x%08x BGmode=%u BGCnt=[0x%04x 0x%04x 0x%04x 0x%04x] LayerEnable=0x%02x layer_pre_dirty=0x%x PaletteDirty=0x%x num_sprites=%d sprite_dirty=%d aux_mask=0x%x slot=%u",
                    (unsigned long long)diag_frame_, GPU2D.DispCnt, GPU2D.DispCnt & 0x7,
                    GPU2D.BGCnt[0], GPU2D.BGCnt[1], GPU2D.BGCnt[2], GPU2D.BGCnt[3],
                    GPU2D.LayerEnable, layer_pre_dirty, GPU.PaletteDirty, num_sprites_,
                    (int)sprite_dirty_, parent_.aux_usage_mask(), parent_.slot());
    }

    if (parent_.need_partial_render()) comp_dirty = true;
    g_step(DekoRenderer::G2D_FLAT);

    // if needed, render sprites

    if ((comp_dirty || sprite_dirty_) && (line > 0)) {
        do_render_sprites(line);
    }

    // if needed, composite the previous screen section

    if (comp_dirty && (line > 0)) {
        render_screen(last_line_, line);
        last_line_ = line;
    }
    g_step(DekoRenderer::G2D_SPANS);

    // update registers

    unit_enabled_ = GPU2D.Enabled;
    dispcnt_ = GPU2D.DispCnt;
    layer_enable_ = GPU2D.LayerEnable;
    obj_enable_ = GPU2D.OBJEnable;
    forced_blank_ = GPU2D.ForcedBlank;
    for (int layer = 0; layer < 4; layer++) bgcnt_[layer] = GPU2D.BGCnt[layer];
    blend_cnt_ = GPU2D.BlendCnt;
    eva_ = GPU2D.EVA;
    evb_ = GPU2D.EVB;
    evy_ = GPU2D.EVY;

    if (layer_pre_dirty || layer_config_dirty_) update_layer_config();

    update_scanline_config(line);
    g_step(DekoRenderer::G2D_CFG);

    // update VRAM and palettes

    int dirtybits = GPU2D.Num ? 256 : 1024;
    if (bgDirty.CheckRange(0, dirtybits)) {
        uint8_t* vram;
        uint32_t vrammask;
        GPU2D.GetBGVRAM(vram, vrammask);

        int texlen = dirtybits >> 6;
        for (int i = 0; i < texlen;) {
            if (!bgDirty.Data[i]) {
                i++;
                continue;
            }

            int start = i * 32;
            for (;;) {
                i++;
                if (i >= texlen) break;
                if (!bgDirty.Data[i]) break;
            }
            int end = i * 32;

            upload_vram_rows(vram_tex_bg_, vram, start, end - start);
        }
    }

    if ((GPU.PaletteDirty & palmask) || bgExtPalDirty.CheckRange(0, 64)) {
        memcpy(&temp_pal_buffer_[0], &GPU.Palette[GPU2D.Num ? 0x400 : 0], 256 * 2);
        for (int s = 0; s < 4; s++) {
            for (int p = 0; p < 16; p++) {
                uint16_t* pal = GPU2D.GetBGExtPal(s, p);
                memcpy(&temp_pal_buffer_[(1 + ((s * 16) + p)) * 256], pal, 256 * 2);
            }
        }

        DkCopyBuf src = bump_upload(temp_pal_buffer_, sizeof(temp_pal_buffer_));
        if (src.addr) {
            DkImageView v;
            dkImageViewDefaults(&v, &pal_tex_bg_);
            diag_bgpal_++;
            copy_bump_to_image(src.addr, sizeof(temp_pal_buffer_), v, 0, 0, 256, 1 + (4 * 16));
        }
    }

    GPU.PaletteDirty &= ~palmask;
    g_step(DekoRenderer::G2D_UPLOAD);

    if (layer_pre_dirty) {
        // pre-render BG layers with the new settings. The barrier makes the
        // VRAM/palette uploads above (and any OBJ VRAM upload recorded by
        // DrawSprites in this line's HBlank) visible to the samplers.
        dkCmdBufBarrier(parent_.cmd(), DkBarrier_Full, DkInvalidateFlags_Image);
        for (int layer = 0; layer < 4; layer++) {
            if (!(layer_pre_dirty & (1 << layer))) continue;
            prerender_layer(layer);
        }
    }

    if (sprite_dirty_) {
        // OAM and VRAM have already been updated prior
        // palette needs to be updated here though

        num_sprites_ = 0;
        sprite_use_mosaic_ = false;
        update_oam(0, 192);

        memcpy(&temp_pal_buffer_[0], &GPU.Palette[GPU2D.Num ? 0x600 : 0x200], 256 * 2);
        {
            uint16_t* pal = GPU2D.GetOBJExtPal();
            memcpy(&temp_pal_buffer_[256], pal, 256 * 16 * 2);
        }

        DkCopyBuf src = bump_upload(temp_pal_buffer_, 256 * 17 * 2);
        if (src.addr) {
            DkImageView v;
            dkImageViewDefaults(&v, &pal_tex_obj_);
            copy_bump_to_image(src.addr, 256 * 17 * 2, v, 0, 0, 256, 1 + 16);
        }

        // Barrier before the atlas draw: the OBJ palette upload above (and
        // the OBJ VRAM uploads from DrawSprites) must be visible.
        dkCmdBufBarrier(parent_.cmd(), DkBarrier_Full, DkInvalidateFlags_Image);
        prerender_sprites();

        last_sprite_line_ = line;
    }

    g_step(DekoRenderer::G2D_PRE);
    layer_config_dirty_ = false;
    sprite_dirty_ = false;
}

void DekoRenderer2D::DrawScanline(uint32_t line) { update_and_render((int)line); }

void DekoRenderer2D::VBlank() {
    // Slice 1 crash instrument: VBlank entry marker (frames 1-120). The
    // log's last line pins the exact crash frame.
    if (diag_frame_ >= 1 && diag_frame_ <= 120) {
        deko2d_diag(GPU2D.Num, "frame %llu VBlank entry",
                    (unsigned long long)diag_frame_);
    }
    do_render_sprites(192);
    render_screen(last_line_, 192);

    last_sprite_line_ = 0;
    last_line_ = 0;

    // Black-screen instrument: what this engine did over the last 60 frames,
    // and the layer configs the prerenders and the compositor use.
    if (diag_frame_ > 0 && (diag_frame_ % 60) == 0) {
        deko2d_diag(GPU2D.Num,
                    "frame %llu activity: vram rows %u, bg pal uploads %u, prerenders L0 %u L1 %u L2 %u L3 %u, composites %u, layer_enable 0x%02x dispcnt 0x%08x",
                    (unsigned long long)diag_frame_, diag_rows_, diag_bgpal_, diag_pre_[0],
                    diag_pre_[1], diag_pre_[2], diag_pre_[3], diag_comp_, unsigned(layer_enable_),
                    dispcnt_);
        for (int l = 0; l < 4; l++) {
            const auto& c = layer_config_.uBGConfig[l];
            deko2d_diag(GPU2D.Num,
                        "frame %llu L%d cfg: Type=%u Size=%ux%u PalOffset=%u TileOffset=0x%x MapOffset=0x%x Clamp=%u pool=%u bgcnt=0x%04x prio=%u",
                        (unsigned long long)diag_frame_, l, c.Type, c.Size[0], c.Size[1],
                        c.PalOffset, c.TileOffset, c.MapOffset, c.Clamp, bg_layer_pool_idx_[l],
                        unsigned(bgcnt_[l]), unsigned(compositor_config_.uBGPrio[l]));
        }
        deko2d_diag(GPU2D.Num, "frame %llu uVRAMMask=0x%x", (unsigned long long)diag_frame_,
                    layer_config_.uVRAMMask);
        diag_rows_ = diag_bgpal_ = diag_comp_ = 0;
        for (auto& p : diag_pre_) p = 0;
    }
}

void DekoRenderer2D::dump_record() {
    DkCmdBuf cmd = parent_.cmd();
    const uint32_t bgheight = GPU2D.Num ? 128 : 512;
    constexpr uint32_t kDumpBytes = 6u << 20;
    if (!dump_mem_)
        dump_mem_ = make_memblock(parent_.device(), kDumpBytes,
                                  DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached);
    dump_count_ = 0;
    if (!dump_mem_) return;
    uint32_t off = 0;
    auto add = [&](const char* name, const DkImage* img, uint32_t w, uint32_t h, uint32_t bpp) {
        const uint32_t bytes = w * h * bpp;
        if (off + bytes > kDumpBytes || dump_count_ >= 6) return;
        DkImageView v;
        dkImageViewDefaults(&v, img);
        const DkImageRect rect{0, 0, 0, w, h, 1};
        const DkCopyBuf dst{dkMemBlockGetGpuAddr(dump_mem_) + off, 0, 0};
        dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
        DumpItem& it = dump_items_[dump_count_++];
        std::snprintf(it.name, sizeof it.name, "%s", name);
        it.off = off;
        it.w = w;
        it.h = h;
        it.bpp = bpp;
        off = (off + bytes + 255) & ~255u;
    };
    dkCmdBufBarrier(cmd, DkBarrier_Full, 0);
    add("vrambg", &vram_tex_bg_, 1024, bgheight, 1);
    add("palbg", &pal_tex_bg_, 256, 1 + 4 * 16, 2);
    for (int l = 0; l < 4; l++) {
        const uint32_t idx = bg_layer_pool_idx_[l];
        const uint32_t w = kLayerPoolSize[idx][0], h = kLayerPoolSize[idx][1];
        if (w * h > 512 * 512) continue;  // (a 1024-wide pool would not fit the dump)
        char name[8];
        std::snprintf(name, sizeof name, "L%d", l);
        add(name, &layer_pool_[idx], w, h, 4);
    }
}

void DekoRenderer2D::dump_write(unsigned long long frame) {
    if (!dump_mem_ || !dump_count_) return;
    dkMemBlockFlushCpuCache(dump_mem_, 0, 6u << 20);
    const uint8_t* base = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(dump_mem_));
    for (int i = 0; i < dump_count_; i++) {
        const DumpItem& it = dump_items_[i];
        const uint32_t bytes = it.w * it.h * it.bpp;
        uint32_t nonzero = 0;
        for (uint32_t b = 0; b < bytes; b++) nonzero += base[it.off + b] != 0;
        char path[112];
        std::snprintf(path, sizeof path, "sdmc:/switch/ph-recomp/diag/f%llu-%c-%s-%ux%u-%ubpp.bin",
                      frame, GPU2D.Num ? 'B' : 'A', it.name, it.w, it.h, it.bpp * 8);
        if (FILE* fp = std::fopen(path, "wb")) {
            std::fwrite(base + it.off, 1, bytes, fp);
            std::fclose(fp);
        }
        deko2d_diag(GPU2D.Num, "frame %llu dump %s %ux%u x%u B: nonzero bytes %u of %u", frame,
                    it.name, it.w, it.h, it.bpp, nonzero, bytes);
    }
    dump_count_ = 0;
}

void DekoRenderer2D::update_scanline_config(int line) {
    auto& cfg = scanline_config_.uScanline[line];

    // update BG layer coordinates
    // Y coordinates are adjusted to account for vertical mosaic
    // horizontal mosaic will be done during compositing

    uint32_t bgmode = dispcnt_ & 0x7;
    bool xmosaic = (GPU2D.BGMosaicSize[0] > 0);

    if (dispcnt_ & (1 << 3)) {
        // 3D layer
        int xpos = GPU.GPU3D.GetRenderXPos() & 0x1FF;
        cfg.BGOffset[0][0] = xpos - ((xpos & 0x100) << 1);
        cfg.BGOffset[0][1] = line;
        cfg.BGMosaicEnable[0] = false;
    } else {
        // text layer
        cfg.BGOffset[0][0] = GPU2D.BGXPos[0];
        if (GPU2D.BGCnt[0] & (1 << 6)) {
            cfg.BGOffset[0][1] = GPU2D.BGYPos[0] + GPU2D.BGMosaicLine;
            cfg.BGMosaicEnable[0] = xmosaic;
        } else {
            cfg.BGOffset[0][1] = GPU2D.BGYPos[0] + line;
            cfg.BGMosaicEnable[0] = false;
        }
    }

    // always a text layer
    cfg.BGOffset[1][0] = GPU2D.BGXPos[1];
    if (GPU2D.BGCnt[1] & (1 << 6)) {
        cfg.BGOffset[1][1] = GPU2D.BGYPos[1] + GPU2D.BGMosaicLine;
        cfg.BGMosaicEnable[1] = xmosaic;
    } else {
        cfg.BGOffset[1][1] = GPU2D.BGYPos[1] + line;
        cfg.BGMosaicEnable[1] = false;
    }

    if ((bgmode == 2) || (bgmode >= 4 && bgmode <= 6)) {
        // rotscale layer
        cfg.BGOffset[2][0] = GPU2D.BGXRefInternal[0];
        cfg.BGOffset[2][1] = GPU2D.BGYRefInternal[0];
        cfg.BGRotscale[0][0] = GPU2D.BGRotA[0];
        cfg.BGRotscale[0][1] = GPU2D.BGRotB[0];
        cfg.BGRotscale[0][2] = GPU2D.BGRotC[0];
        cfg.BGRotscale[0][3] = GPU2D.BGRotD[0];
    } else {
        // text layer
        cfg.BGOffset[2][0] = GPU2D.BGXPos[2];
        if (GPU2D.BGCnt[2] & (1 << 6))
            cfg.BGOffset[2][1] = GPU2D.BGYPos[2] + GPU2D.BGMosaicLine;
        else
            cfg.BGOffset[2][1] = GPU2D.BGYPos[2] + line;
    }

    if (GPU2D.BGCnt[2] & (1 << 6))
        cfg.BGMosaicEnable[2] = xmosaic;
    else
        cfg.BGMosaicEnable[2] = false;

    if (bgmode >= 1 && bgmode <= 5) {
        // rotscale layer
        cfg.BGOffset[3][0] = GPU2D.BGXRefInternal[1];
        cfg.BGOffset[3][1] = GPU2D.BGYRefInternal[1];
        cfg.BGRotscale[1][0] = GPU2D.BGRotA[1];
        cfg.BGRotscale[1][1] = GPU2D.BGRotB[1];
        cfg.BGRotscale[1][2] = GPU2D.BGRotC[1];
        cfg.BGRotscale[1][3] = GPU2D.BGRotD[1];
    } else {
        // text layer
        cfg.BGOffset[3][0] = GPU2D.BGXPos[3];
        if (GPU2D.BGCnt[3] & (1 << 6))
            cfg.BGOffset[3][1] = GPU2D.BGYPos[3] + GPU2D.BGMosaicLine;
        else
            cfg.BGOffset[3][1] = GPU2D.BGYPos[3] + line;
    }

    if (GPU2D.BGCnt[3] & (1 << 6))
        cfg.BGMosaicEnable[3] = xmosaic;
    else
        cfg.BGMosaicEnable[3] = false;

    uint16_t* pal = (uint16_t*)&GPU.Palette[GPU2D.Num ? 0x400 : 0];
    cfg.BackColor = pal[0];

    // mosaic

    cfg.MosaicSize[0] = GPU2D.BGMosaicSize[0];
    cfg.MosaicSize[1] = GPU2D.BGMosaicSize[1];
    cfg.MosaicSize[2] = GPU2D.OBJMosaicSize[0];
    cfg.MosaicSize[3] = GPU2D.OBJMosaicSize[1];

    // windows

    if (GPU2D.DispCnt & 0xE000)
        cfg.WinRegs = GPU2D.WinCnt[2];
    else
        cfg.WinRegs = 0xFF;

    if (GPU2D.DispCnt & (1 << 15))
        cfg.WinRegs |= (GPU2D.WinCnt[3] << 8);
    else
        cfg.WinRegs |= 0xFF00;

    if (GPU2D.DispCnt & (1 << 14))
        cfg.WinRegs |= (GPU2D.WinCnt[1] << 16);
    else
        cfg.WinRegs |= 0xFF0000;

    if (GPU2D.DispCnt & (1 << 13))
        cfg.WinRegs |= (GPU2D.WinCnt[0] << 24);
    else
        cfg.WinRegs |= 0xFF000000;

    cfg.WinMask = 0;

    if ((GPU2D.DispCnt & (1 << 13)) && (GPU2D.Win0Active & 0x1)) {
        int x0 = GPU2D.Win0Coords[0];
        int x1 = GPU2D.Win0Coords[1];

        if (x0 <= x1) {
            cfg.WinPos[0] = x0;
            cfg.WinPos[1] = x1;
            if (GPU2D.Win0Active == 0x3) cfg.WinMask |= (1 << 0);
            cfg.WinMask |= (1 << 1);
            GPU2D.Win0Active &= ~0x2;
        } else {
            cfg.WinPos[0] = x1;
            cfg.WinPos[1] = x0;
            if (GPU2D.Win0Active == 0x3) cfg.WinMask |= (1 << 0);
            cfg.WinMask |= (1 << 2);
            GPU2D.Win0Active |= 0x2;
        }
    } else {
        cfg.WinPos[0] = 256;
        cfg.WinPos[1] = 256;
    }

    if ((GPU2D.DispCnt & (1 << 14)) && (GPU2D.Win1Active & 0x1)) {
        int x0 = GPU2D.Win1Coords[0];
        int x1 = GPU2D.Win1Coords[1];

        if (x0 <= x1) {
            cfg.WinPos[2] = x0;
            cfg.WinPos[3] = x1;
            if (GPU2D.Win1Active == 0x3) cfg.WinMask |= (1 << 3);
            cfg.WinMask |= (1 << 4);
            GPU2D.Win1Active &= ~0x2;
        } else {
            cfg.WinPos[2] = x1;
            cfg.WinPos[3] = x0;
            if (GPU2D.Win1Active == 0x3) cfg.WinMask |= (1 << 3);
            cfg.WinMask |= (1 << 5);
            GPU2D.Win1Active |= 0x2;
        }
    } else {
        cfg.WinPos[2] = 256;
        cfg.WinPos[3] = 256;
    }

    // The per-slot Scanline UBO is written incrementally per line (a line's
    // data is final once written; the slot is only reused after its fence).
    uint8_t* ubo = static_cast<uint8_t*>(
        dkMemBlockGetCpuAddr(ubo_scanline_[parent_.slot()]));
    std::memcpy(ubo + line * sizeof(DekoScanlineConfig::Scanline), &cfg,
                sizeof(DekoScanlineConfig::Scanline));
}

void DekoRenderer2D::update_layer_config() {
    // which parts of VRAM hold display captures
    const int capturemask = GPU2D.Num ? 0x7 : 0x1F;
    int captureinfo[32];
    GPU2D.GetCaptureInfo_BG(captureinfo);

    uint32_t tilebase, mapbase;
    if (!GPU2D.Num) {
        tilebase = ((GPU2D.DispCnt >> 24) & 0x7) << 16;
        mapbase = ((GPU2D.DispCnt >> 27) & 0x7) << 16;
    } else {
        tilebase = 0;
        mapbase = 0;
    }

    int layertype[4] = {1, 1, 0, 0};
    switch (GPU2D.DispCnt & 0x7) {
        case 0: layertype[2] = 1; layertype[3] = 1; break;
        case 1: layertype[2] = 1; layertype[3] = 2; break;
        case 2: layertype[2] = 2; layertype[3] = 2; break;
        case 3: layertype[2] = 1; layertype[3] = 3; break;
        case 4: layertype[2] = 2; layertype[3] = 3; break;
        case 5: layertype[2] = 3; layertype[3] = 3; break;
        case 6:
            layertype[0] = 0;
            layertype[1] = 0;
            layertype[2] = 4;
            layertype[3] = 0;
            break;
        case 7: layertype[2] = 0; layertype[3] = 0; break;
    }

    for (int layer = 0; layer < 4; layer++) {
        int type = layertype[layer];
        diag_layer_skipped_[layer] = (type == 0);
        if (!type) continue;

        uint16_t bgcnt = GPU2D.BGCnt[layer];
        auto& cfg = layer_config_.uBGConfig[layer];

        cfg.TileOffset = tilebase + (((bgcnt >> 2) & 0xF) << 14);
        cfg.MapOffset = mapbase + (((bgcnt >> 8) & 0x1F) << 11);
        cfg.PalOffset = 0;

        bg_vram_range_[layer][0] = cfg.TileOffset;
        bg_vram_range_[layer][2] = cfg.MapOffset;

        if ((layer == 0) && (GPU2D.DispCnt & (1 << 3))) {
            // 3D layer

            cfg.Size[0] = 256;
            cfg.Size[1] = 192;
            cfg.Type = 6;
            cfg.Clamp = 1;

            bg_vram_range_[layer][0] = 0xFFFFFFFF;
            bg_vram_range_[layer][1] = 0xFFFFFFFF;
            bg_vram_range_[layer][2] = 0xFFFFFFFF;
            bg_vram_range_[layer][3] = 0xFFFFFFFF;
        } else if (type == 1) {
            // text layer

            uint32_t tilesz, mapsz;
            switch (bgcnt >> 14) {
                case 0: cfg.Size[0] = 256; cfg.Size[1] = 256; mapsz = 0x800; break;
                case 1: cfg.Size[0] = 512; cfg.Size[1] = 256; mapsz = 0x1000; break;
                case 2: cfg.Size[0] = 256; cfg.Size[1] = 512; mapsz = 0x1000; break;
                case 3: cfg.Size[0] = 512; cfg.Size[1] = 512; mapsz = 0x2000; break;
            }

            if (bgcnt & (1 << 7)) {
                // 256-color
                cfg.Type = 1;
                if (dispcnt_ & (1 << 30)) {
                    // extended palette
                    int paloff = layer;
                    if ((layer < 2) && (bgcnt & (1 << 13))) paloff += 2;
                    cfg.PalOffset = 1 + (16 * paloff);
                }

                tilesz = 0x10000;
            } else {
                // 16-color
                cfg.Type = 0;

                tilesz = 0x8000;
            }

            cfg.Clamp = 0;

            int n = kBGBaseIndex[0][bgcnt >> 14] + layer;
            bg_layer_pool_idx_[layer] = (uint32_t)n;

            bg_vram_range_[layer][1] = tilesz;
            bg_vram_range_[layer][3] = mapsz;
        } else if (type == 2) {
            // affine layer

            uint32_t mapsz;
            switch (bgcnt >> 14) {
                case 0: cfg.Size[0] = 128; cfg.Size[1] = 128; mapsz = 0x100; break;
                case 1: cfg.Size[0] = 256; cfg.Size[1] = 256; mapsz = 0x400; break;
                case 2: cfg.Size[0] = 512; cfg.Size[1] = 512; mapsz = 0x1000; break;
                case 3: cfg.Size[0] = 1024; cfg.Size[1] = 1024; mapsz = 0x4000; break;
            }

            cfg.Type = 2;
            cfg.Clamp = !(bgcnt & (1 << 13));

            int n = kBGBaseIndex[1][bgcnt >> 14] + layer - 2;
            bg_layer_pool_idx_[layer] = (uint32_t)n;

            bg_vram_range_[layer][1] = 0x4000;
            bg_vram_range_[layer][3] = mapsz;
        } else if (type == 3) {
            // extended layer

            if (bgcnt & (1 << 7)) {
                // bitmap modes

                uint32_t mapsz;
                switch (bgcnt >> 14) {
                    case 0: cfg.Size[0] = 128; cfg.Size[1] = 128; mapsz = 0x4000; break;
                    case 1: cfg.Size[0] = 256; cfg.Size[1] = 256; mapsz = 0x10000; break;
                    case 2: cfg.Size[0] = 512; cfg.Size[1] = 256; mapsz = 0x20000; break;
                    case 3: cfg.Size[0] = 512; cfg.Size[1] = 512; mapsz = 0x40000; break;
                }

                uint32_t tileoffset = 0;
                uint32_t mapoffset = ((bgcnt >> 8) & 0x1F) << 14;

                bg_vram_range_[layer][0] = 0xFFFFFFFF;
                bg_vram_range_[layer][1] = 0xFFFFFFFF;
                bg_vram_range_[layer][2] = mapoffset;
                bg_vram_range_[layer][3] = mapsz;

                if (bgcnt & (1 << 2)) {
                    // Direct-colour bitmap. If it is 128 or 256 wide it may be
                    // a display capture: then it reads the capture texture.
                    int capblock = -1;
                    if ((cfg.Size[0] == 128) || (cfg.Size[0] == 256)) {
                        uint32_t startaddr = mapoffset >> 14;
                        uint32_t endaddr = (mapoffset + (mapsz << 1) + 0x3FFF) >> 14;
                        for (uint32_t b = startaddr; b < endaddr; b++) {
                            int blk = captureinfo[b & capturemask];
                            if (blk != -1) capblock = blk;
                        }
                    }
                    if (capblock != -1) {
                        if (cfg.Size[0] == 128) {
                            cfg.Type = 7;
                            tileoffset = capblock;
                            mapoffset = (mapoffset >> 8) & 0x7F;
                        } else {
                            cfg.Type = 8;
                            tileoffset = capblock >> 2;
                            mapoffset = (mapoffset >> 9) & 0xFF;
                        }
                    } else
                        cfg.Type = 5;
                } else
                    cfg.Type = 4;

                cfg.TileOffset = tileoffset;
                cfg.MapOffset = mapoffset;

                int n = kBGBaseIndex[2][bgcnt >> 14] + layer - 2;
                bg_layer_pool_idx_[layer] = (uint32_t)n;
            } else {
                // rotscale w/ tiles

                uint32_t mapsz;
                switch (bgcnt >> 14) {
                    case 0: cfg.Size[0] = 128; cfg.Size[1] = 128; mapsz = 0x200; break;
                    case 1: cfg.Size[0] = 256; cfg.Size[1] = 256; mapsz = 0x800; break;
                    case 2: cfg.Size[0] = 512; cfg.Size[1] = 512; mapsz = 0x2000; break;
                    case 3: cfg.Size[0] = 1024; cfg.Size[1] = 1024; mapsz = 0x8000; break;
                }

                // this layer type is always 256-color
                cfg.Type = 3;
                if (dispcnt_ & (1 << 30)) {
                    // extended palette
                    int paloff = layer;
                    if ((layer < 2) && (bgcnt & (1 << 13))) paloff += 2;
                    cfg.PalOffset = 1 + (16 * paloff);
                }

                int n = kBGBaseIndex[1][bgcnt >> 14] + layer - 2;
                bg_layer_pool_idx_[layer] = (uint32_t)n;

                bg_vram_range_[layer][1] = 0x10000;
                bg_vram_range_[layer][3] = mapsz;
            }

            cfg.Clamp = !(bgcnt & (1 << 13));
        } else {  // if (type == 4)
            // large layer

            uint32_t mapsz;
            switch (bgcnt >> 14) {
                case 0: cfg.Size[0] = 512; cfg.Size[1] = 1024; mapsz = 0x80000; break;
                case 1: cfg.Size[0] = 1024; cfg.Size[1] = 512; mapsz = 0x80000; break;
                case 2: cfg.Size[0] = 512; cfg.Size[1] = 256; mapsz = 0x20000; break;
                case 3: cfg.Size[0] = 512; cfg.Size[1] = 512; mapsz = 0x40000; break;
            }

            cfg.Type = 4;
            cfg.TileOffset = 0;
            cfg.MapOffset = 0;
            cfg.Clamp = !(bgcnt & (1 << 13));

            int n = kBGBaseIndex[3][bgcnt >> 14];
            bg_layer_pool_idx_[layer] = (uint32_t)n;

            bg_vram_range_[layer][0] = 0xFFFFFFFF;
            bg_vram_range_[layer][1] = 0xFFFFFFFF;
            // NOTE (GL verbatim): BGVRAMRange[layer][2] keeps the MapOffset
            // computed at the top of the loop; only [0]/[1]/[3] are touched.
            bg_vram_range_[layer][3] = mapsz;
        }
    }

    // Push a fresh LayerConfig version into this frame's bump staging (the
    // GL does one glBufferSubData of the whole struct here).
    DkGpuAddr gpu = bump_alloc_ubo((uint32_t)sizeof(DekoLayerConfig));
    if (gpu) {
        std::memcpy(bump_cpu(gpu), &layer_config_, sizeof(layer_config_));
        layer_cfg_gpu_ = gpu;
    }

    // Slice 1 crash instrument: per-layer config block, once per frame
    // (frames 1-120). Type/Size/pool-idx are the post-update values;
    // skipped = layertype was 0 (BG modes 6/7 leave layers unconfigured,
    // so the config stays at Reset zeros: Type 0, Size (0,0)). If this
    // does not run in a frame, the config is unchanged from the previous
    // frame's block.
    if (diag_frame_ >= 1 && diag_frame_ <= 120 && diag_layer_log_frame_ != diag_frame_) {
        diag_layer_log_frame_ = diag_frame_;
        for (int layer = 0; layer < 4; layer++) {
            auto& cfg = layer_config_.uBGConfig[layer];
            deko2d_diag(GPU2D.Num, "frame %llu L%d: Type=%u Size=%ux%u pool=%u skipped=%d",
                        (unsigned long long)diag_frame_, layer, cfg.Type, cfg.Size[0],
                        cfg.Size[1], bg_layer_pool_idx_[layer],
                        (int)diag_layer_skipped_[layer]);
        }
    }
}

void DekoRenderer2D::update_oam(int ystart, int yend) {
    auto& cfg = sprite_config_;
    uint16_t* oam = oam_;

    // which parts of VRAM hold display captures
    const int capturemask = GPU2D.Num ? 0x7 : 0xF;
    int captureinfo[16];
    GPU2D.GetCaptureInfo_OBJ(captureinfo);

    for (int i = 0; i < 32; i++) {
        int16_t* rotscale = (int16_t*)&oam[(i * 16) + 3];
        auto& rotdst = cfg.uRotscale[i];

        rotdst[0] = rotscale[0];
        rotdst[1] = rotscale[4];
        rotdst[2] = rotscale[8];
        rotdst[3] = rotscale[12];
    }

    const uint8_t spritewidth[16] = {8, 16, 8, 8, 16, 32, 8, 8, 32, 32, 16, 8, 64, 64, 32, 8};
    const uint8_t spriteheight[16] = {8, 8, 16, 8, 16, 8, 32, 8,
                                      32, 16, 32, 8, 64, 32, 64, 8};

    for (int sprnum = 0; sprnum < 128; sprnum++) {
        uint16_t* attrib = &oam[sprnum * 4];

        uint32_t sprtype = (attrib[0] >> 8) & 0x3;
        if (sprtype == 2)  // sprite disabled
            continue;

        // note on sprite position:
        // X > 255 is interpreted as negative (-256..-1)
        // Y > 127 is interpreted as both positive (128..255) and negative (-128..-1)

        int32_t xpos = (int32_t)(attrib[1] << 23) >> 23;
        int32_t ypos = (int32_t)(attrib[0] << 24) >> 24;

        uint32_t sizeparam = (attrib[0] >> 14) | ((attrib[1] & 0xC000) >> 12);
        int32_t width = spritewidth[sizeparam];
        int32_t height = spriteheight[sizeparam];
        int32_t boundwidth = width;
        int32_t boundheight = height;

        if (sprtype == 3) {
            // double-size rotscale sprite
            boundwidth <<= 1;
            boundheight <<= 1;
        }

        if (xpos <= -boundwidth) continue;

        bool yc0 = ((ypos + boundheight) > ystart) && (ypos < yend);
        bool yc1 = (((ypos & 0xFF) + boundheight) > ystart) && ((ypos & 0xFF) < yend);
        if (!(yc0 || yc1)) continue;

        uint32_t sprmode = (attrib[0] >> 10) & 0x3;
        if (sprmode == 3) {
            if ((GPU2D.DispCnt & 0x60) == 0x60) continue;
            if ((attrib[2] >> 12) == 0) continue;
        }

        if (num_sprites_ >= 128) {
            deko2d_log(GPU2D.Num, "SPRITE BUFFER IS FULL!!!!!");
            break;
        }

        // add this sprite to the OAM array

        auto& sprcfg = cfg.uOAM[num_sprites_];

        sprcfg.Position[0] = xpos;
        sprcfg.Position[1] = ypos;
        sprcfg.Size[0] = width;
        sprcfg.Size[1] = height;
        sprcfg.BoundSize[0] = boundwidth;
        sprcfg.BoundSize[1] = boundheight;

        if (sprtype & 1) {
            sprcfg.Flip[0] = 0;
            sprcfg.Flip[1] = 0;
            sprcfg.Rotscale = (attrib[1] >> 9) & 0x1F;
        } else {
            sprcfg.Flip[0] = !!(attrib[1] & (1 << 12));
            sprcfg.Flip[1] = !!(attrib[1] & (1 << 13));
            sprcfg.Rotscale = (uint32_t)-1;
        }

        sprcfg.OBJMode = sprmode;
        sprcfg.Mosaic = !!(attrib[0] & (1 << 12)) && (sprmode != 2);
        sprcfg.BGPrio = (attrib[2] >> 10) & 0x3;

        uint32_t tilenum = attrib[2] & 0x3FF;

        if (sprmode == 3) {
            // bitmap sprite

            sprcfg.Type = 2;

            if (GPU2D.DispCnt & (1 << 6)) {
                // 1D mapping
                sprcfg.TileOffset = tilenum << (7 + ((GPU2D.DispCnt >> 22) & 0x1));
                sprcfg.TileStride = width * 2;
            } else {
                bool is256 = !!(GPU2D.DispCnt & (1 << 5));

                uint32_t tileoffset, tilestride;
                if (is256) {
                    // 2D mapping, 256 pixels
                    tileoffset = ((tilenum & 0x01F) << 4) + ((tilenum & 0x3E0) << 7);
                    tilestride = 256 * 2;
                } else {
                    // 2D mapping, 128 pixels
                    tileoffset = ((tilenum & 0x00F) << 4) + ((tilenum & 0x3F0) << 7);
                    tilestride = 128 * 2;
                }

                // A 128- or 256-wide direct-colour bitmap may be a display
                // capture: then it reads the capture texture.
                int capblock = -1;
                uint32_t startaddr = tileoffset >> 14;
                uint32_t endaddr = (tileoffset + (uint32_t)height * tilestride + 0x3FFF) >> 14;
                for (uint32_t b = startaddr; b < endaddr; b++) {
                    int blk = captureinfo[b & capturemask];
                    if (blk != -1) capblock = blk;
                }
                if (capblock != -1) {
                    if (!is256) {
                        sprcfg.Type = 3;
                        tilestride = capblock;
                        tileoffset &= 0x7FFF;
                    } else {
                        sprcfg.Type = 4;
                        tilestride = capblock >> 2;
                        tileoffset &= 0x1FFFF;
                    }
                }
                sprcfg.TileOffset = tileoffset;
                sprcfg.TileStride = tilestride;
            }

            sprcfg.PalOffset = 1 + (attrib[2] >> 12);  // alpha
        } else {
            if (GPU2D.DispCnt & (1 << 4)) {
                // 1D mapping
                sprcfg.TileOffset = tilenum << (5 + ((GPU2D.DispCnt >> 20) & 0x3));
                sprcfg.TileStride = (width >> 3) * 32;
                if (attrib[0] & (1 << 13)) sprcfg.TileStride <<= 1;
            } else {
                // 2D mapping
                sprcfg.TileOffset = tilenum << 5;
                sprcfg.TileStride = 32 * 32;
            }

            if (attrib[0] & (1 << 13)) {
                // 256-color sprite
                sprcfg.Type = 1;
                if (GPU2D.DispCnt & (1 << 31))
                    sprcfg.PalOffset = 1 + (attrib[2] >> 12);
                else
                    sprcfg.PalOffset = 0;
            } else {
                // 16-color sprite
                sprcfg.Type = 0;
                sprcfg.PalOffset = (attrib[2] >> 12) << 4;
            }
        }

        num_sprites_++;

        if (sprcfg.Mosaic && (GPU2D.OBJMosaicSize[0] > 0)) sprite_use_mosaic_ = true;
    }

    // Push only the live prefix (the GL's glBufferSubData range starts at
    // offset 0, so the rotscale sets at the head are included).
    const uint32_t size = (uint32_t)offsetof(DekoSpriteConfig, uOAM) +
                          (uint32_t)num_sprites_ * sizeof(cfg.uOAM[0]);
    DkGpuAddr gpu = bump_alloc_ubo(size);
    if (gpu) {
        std::memcpy(bump_cpu(gpu), &cfg, size);
        sprite_cfg_gpu_ = gpu;
        sprite_cfg_size_ = size;
    }
}

void DekoRenderer2D::update_compositor_config() {
    // compositor info buffer
    for (int i = 0; i < 4; i++) compositor_config_.uBGPrio[i] = (uint32_t)-1;

    for (int layer = 0; layer < 4; layer++) {
        if (!(layer_enable_ & (1 << layer))) continue;

        int prio = bgcnt_[layer] & 0x3;
        compositor_config_.uBGPrio[layer] = prio;
    }

    compositor_config_.uEnableOBJ = !!(layer_enable_ & (1 << 4));

    compositor_config_.uEnable3D = !!(dispcnt_ & (1 << 3));

    compositor_config_.uBlendCnt = blend_cnt_;
    compositor_config_.uBlendEffect = (blend_cnt_ >> 6) & 0x3;
    compositor_config_.uBlendCoef[0] = eva_;
    compositor_config_.uBlendCoef[1] = evb_;
    compositor_config_.uBlendCoef[2] = evy_;
    compositor_config_.uScaleFactor = parent_.scale();

    DkGpuAddr gpu = bump_alloc_ubo((uint32_t)sizeof(DekoCompositorConfig));
    if (gpu) {
        std::memcpy(bump_cpu(gpu), &compositor_config_, sizeof(compositor_config_));
        comp_cfg_gpu_ = gpu;
    }
}

// Slice 1 crash instrument: zero the layer pool textures once per boot.
// The pool images are GPU-only memory (never CPU-visible), so they start
// uninitialized; the compositor samples them, so a never-prerendered layer
// reads garbage VRAM. Clearing them once (in the first frame's command
// buffer, before any prerender) makes a never-prerendered layer read black
// instead — separating 'prerender never ran' from 'prerender ran but
// produced garbage' on the next flight's captures. Every later draw
// rebinds its own render target / viewport / scissor, so the state
// disturbance is harmless. A barrier after the clears orders them before
// the frame's prerender draws and compositor samples.
void DekoRenderer2D::zero_layer_pool() {
    DkCmdBuf cmd = parent_.cmd();
    for (uint32_t i = 0; i < kLayerPoolCount; i++) {
        DkImageView view;
        dkImageViewDefaults(&view, &layer_pool_[i]);
        dkCmdBufBindRenderTarget(cmd, &view, nullptr);
        const DkViewport vp{0, 0, (float)kLayerPoolSize[i][0], (float)kLayerPoolSize[i][1], 0, 1};
        dkCmdBufSetViewports(cmd, 0, &vp, 1);
        const DkScissor sc{0, 0, kLayerPoolSize[i][0], kLayerPoolSize[i][1]};
        dkCmdBufSetScissors(cmd, 0, &sc, 1);
        dkCmdBufClearColorSint(cmd, 0, 0xF, 0, 0, 0, 0);
    }
    // Order the clears before anything that later touches these images in
    // this command buffer (prerender draws, compositor samples).
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    pool_zeroed_ = true;
    deko2d_diag(GPU2D.Num, "layer pool zeroed (%u textures)", kLayerPoolCount);
}

// Slice 1 discriminator: zero the VRAM textures once per boot. The
// prerenders sample vram_tex_bg_/vram_tex_obj_, but the VRAM upload is
// gated on screenon, which is false while DispCnt=0 during boot — so the
// prerenders render stale GPU heap memory through the real palette, which
// is the source-proven static. deko3d memblocks are never zeroed. Clearing
// the two textures once (in the first frame's command buffer, before any
// prerender — same route as zero_layer_pool()) makes the static become
// solid BackColor if the mechanism is right. Later VRAM uploads overwrite
// the zeroed regions as rows become dirty, so this cannot break later
// rendering. Distinct from the pool zeroing and separately revertible.
void DekoRenderer2D::zero_vram_textures() {
    DkCmdBuf cmd = parent_.cmd();
    const uint32_t num = GPU2D.Num;
    const uint32_t bgheight = (num == 0) ? 512 : 128;
    const uint32_t objheight = (num == 0) ? 256 : 128;
    const DkImage* tex[2] = {&vram_tex_bg_, &vram_tex_obj_};
    const uint32_t height[2] = {bgheight, objheight};
    for (int i = 0; i < 2; i++) {
        DkImageView view;
        dkImageViewDefaults(&view, tex[i]);
        dkCmdBufBindRenderTarget(cmd, &view, nullptr);
        const DkViewport vp{0, 0, 1024.0f, (float)height[i], 0, 1};
        dkCmdBufSetViewports(cmd, 0, &vp, 1);
        const DkScissor sc{0, 0, 1024, height[i]};
        dkCmdBufSetScissors(cmd, 0, &sc, 1);
        dkCmdBufClearColorSint(cmd, 0, 0xF, 0, 0, 0, 0);
    }
    // The clears are 3D-engine render-target writes; the same command buffer
    // next copies dirty VRAM rows into these images. Without a barrier the
    // clear can land after the copy and zero frame 1's uploaded rows (which
    // are not re-uploaded until they are dirty again).
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    vram_zeroed_ = true;
    deko2d_diag(GPU2D.Num, "VRAM textures zeroed (bg %ux%u, obj %ux%u)",
                1024, bgheight, 1024, objheight);
}

void DekoRenderer2D::prerender_layer(int layer) {
    auto& cfg = layer_config_.uBGConfig[layer];

    // Slice 1 crash instrument: every prerender call (frames 1-120) with
    // the config it actually draws with.
    if (diag_frame_ >= 1 && diag_frame_ <= 120) {
        deko2d_diag(GPU2D.Num, "frame %llu prerender_layer L%d Type=%u Size=%ux%u pool=%u",
                    (unsigned long long)diag_frame_, layer, cfg.Type, cfg.Size[0], cfg.Size[1],
                    bg_layer_pool_idx_[layer]);
    }

    if (cfg.Type >= 6) return;

    // Slice 1 crash guard: a zero-size viewport/scissor is illegal (Vulkan
    // forbids viewport width/height 0; deko3d performs no validation, so it
    // goes straight to the NV GPU and can fault). A layer whose config was
    // never written (BG modes 6/7 leave layertype 0, update_layer_config
    // skips it) keeps Size (0,0). A zero-size layer has no pixels to draw;
    // skipping it is always correct. The guard itself applies always; only
    // the skip log is gated to the instrument window (frames 1-120).
    if (cfg.Size[0] == 0 || cfg.Size[1] == 0) {
        if (diag_frame_ >= 1 && diag_frame_ <= 120) {
            deko2d_diag(GPU2D.Num, "frame %llu prerender_layer L%d SKIP zero-size (Type=%u Size=%ux%u)",
                        (unsigned long long)diag_frame_, layer, cfg.Type, cfg.Size[0],
                        cfg.Size[1]);
        }
        return;
    }

    if (!parent_.shaders().Compiled(DekoShaderId::FullscreenVS) ||
        !parent_.shaders().Compiled(DekoShaderId::LayerPreFS))
        return;

    DkCmdBuf cmd = parent_.cmd();
    DkImageView view;
    dkImageViewDefaults(&view, &layer_pool_[bg_layer_pool_idx_[layer]]);
    dkCmdBufBindRenderTarget(cmd, &view, nullptr);
    diag_pre_[layer & 3]++;

    // Full-target viewport for the layer size (not the screen size).
    const DkViewport vp{0, 0, (float)cfg.Size[0], (float)cfg.Size[1], 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    const DkScissor sc{0, 0, cfg.Size[0], cfg.Size[1]};
    dkCmdBufSetScissors(cmd, 0, &sc, 1);

    bind_layer_pre_state(layer, layer_cfg_gpu_);
    draw_fullscreen_triangle(3);
}

void DekoRenderer2D::prerender_sprites() {
    if (!parent_.shaders().Compiled(DekoShaderId::SpritePreVS) ||
        !parent_.shaders().Compiled(DekoShaderId::SpritePreFS))
        return;

    uint16_t* vtxbuf = sprite_pre_vtx_data_;
    int vtxnum = 0;

    for (int i = 0; i < num_sprites_; i++) {
        auto& sprite = sprite_config_.uOAM[i];
        if (sprite.Type >= 3) continue;

        *vtxbuf++ = 0;
        *vtxbuf++ = 1;
        *vtxbuf++ = (uint16_t)i;
        *vtxbuf++ = 1;
        *vtxbuf++ = 0;
        *vtxbuf++ = (uint16_t)i;
        *vtxbuf++ = 1;
        *vtxbuf++ = 1;
        *vtxbuf++ = (uint16_t)i;
        *vtxbuf++ = 0;
        *vtxbuf++ = 1;
        *vtxbuf++ = (uint16_t)i;
        *vtxbuf++ = 0;
        *vtxbuf++ = 0;
        *vtxbuf++ = (uint16_t)i;
        *vtxbuf++ = 1;
        *vtxbuf++ = 0;
        *vtxbuf++ = (uint16_t)i;
        vtxnum += 6;
    }

    if (vtxnum == 0) return;

    DkCopyBuf vtx = bump_upload(sprite_pre_vtx_data_, vtxnum * 3 * sizeof(uint16_t));
    if (!vtx.addr) return;

    DkCmdBuf cmd = parent_.cmd();
    DkImageView view;
    dkImageViewDefaults(&view, &sprite_tex_);
    dkCmdBufBindRenderTarget(cmd, &view, nullptr);
    const DkViewport vp{0, 0, 1024, 512, 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    const DkScissor sc{0, 0, 1024, 512};
    dkCmdBufSetScissors(cmd, 0, &sc, 1);

    bind_sprite_pre_state(sprite_cfg_gpu_);

    dkCmdBufBindVtxBuffer(cmd, 0, vtx.addr, vtxnum * 3 * sizeof(uint16_t));
    const DkVtxAttribState attribs[2] = {
        make_attrib(0, 0, DkVtxAttribSize_2x16, DkVtxAttribType_Sint),  // position
        make_attrib(0, 4, DkVtxAttribSize_1x16, DkVtxAttribType_Sint),  // sprite index
    };
    dkCmdBufBindVtxAttribState(cmd, attribs, 2);
    const DkVtxBufferState bufstate[1] = {{3 * sizeof(uint16_t), 0}};
    dkCmdBufBindVtxBufferState(cmd, bufstate, 1);
    draw_fullscreen_triangle((uint32_t)vtxnum);
}

void DekoRenderer2D::do_render_sprites(int line) {
    int ystart = last_sprite_line_;
    int yend = line;

    // The GL uploads the sprite-scanline UBO range [ystart, yend) here,
    // before the draws (the per-slot memblock is written incrementally).
    uint8_t* ubo = static_cast<uint8_t*>(
        dkMemBlockGetCpuAddr(ubo_sprite_scanline_[parent_.slot()]));
    std::memcpy(ubo + ystart * sizeof(int32_t), &sprite_scanline_config_.uMosaicLine[ystart],
                (yend - ystart) * sizeof(int32_t));

    if (!parent_.shaders().Compiled(DekoShaderId::SpriteVS) ||
        !parent_.shaders().Compiled(DekoShaderId::SpriteFS))
        return;

    DkCmdBuf cmd = parent_.cmd();

    // Barrier: the atlas (SpritePre) and any OBJ VRAM upload must be
    // visible before this pass samples them.
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);

    DkImageView color_view;
    dkImageViewDefaults(&color_view, &obj_color_);
    DkImageView flags_view;
    dkImageViewDefaults(&flags_view, &obj_flags_);
    DkImageView depth_view;
    dkImageViewDefaults(&depth_view, &obj_depth_);
    const DkImageView* targets[2] = {&color_view, &flags_view};
    dkCmdBufBindRenderTargets(cmd, targets, 2, &depth_view);
    const DkViewport vp{0, 0, (float)parent_.screen_w(), (float)parent_.screen_h(), 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    bind_span_scissor(ystart, yend);

    // NOTE: the clear is per span, every call — NOT once per frame. Sprite
    // spans can overlap within a frame (LastSpriteLine only advances on a
    // SpriteDirty rebuild), and the clear is what makes re-drawing a span
    // idempotent: without it, the second draw's depth test would fail
    // against the first draw's depth values and the sprites would vanish.
    dkCmdBufClearColorSint(cmd, 0, 0xF, 0, 0, 0, 0);
    dkCmdBufClearColorSint(cmd, 1, 0xF, 0, 0, 0, 0);
    dkCmdBufClearDepthStencil(cmd, true, 1.0f, 0, 0);

    const DkGpuAddr mosaic_cfg = dkMemBlockGetGpuAddr(ubo_sprite_scanline_[parent_.slot()]);

    // Pass 1: mosaic-transparent. Colour writes off; flags G+A only. This
    // plants the mosaic/priority flags of transparent pixels, which the
    // compositor's CalcSpriteMosaic needs.
    bind_pass_state(false);
    bind_color_write(0x0, 0xA);
    if (sprite_use_mosaic_) {
        bind_sprite_state(sprite_cfg_gpu_, mosaic_cfg, 1);
        render_sprites(false, ystart, yend);
    }

    // Pass 2: OBJ window. Flags B only.
    bind_color_write(0x0, 0x4);
    bind_sprite_state(sprite_cfg_gpu_, mosaic_cfg, 0);
    render_sprites(true, ystart, yend);

    // Pass 3: main. Depth test LESS, depth writes on; colour full, flags
    // R+G+A (not B).
    bind_pass_state(true);
    bind_color_write(0xF, 0xB);
    bind_sprite_state(sprite_cfg_gpu_, mosaic_cfg, 0);
    render_sprites(false, ystart, yend);
}

void DekoRenderer2D::render_sprites(bool window, int ystart, int yend) {
    if (window) {
        if (!(GPU2D.DispCnt & (1 << 15))) return;
    }

    uint16_t* vtxbuf = sprite_vtx_data_;
    int vtxnum = 0;

    for (int i = 0; i < num_sprites_; i++) {
        auto& sprite = sprite_config_.uOAM[i];

        bool iswin = (sprite.OBJMode == 2);
        if (iswin != window) continue;

        int32_t xpos = sprite.Position[0];
        int32_t ypos = sprite.Position[1];
        int32_t boundwidth = sprite.BoundSize[0];
        int32_t boundheight = sprite.BoundSize[1];

        bool yc0 = ((ypos + boundheight) > ystart) && (ypos < yend);
        bool yc1 = (((ypos & 0xFF) + boundheight) > ystart) && ((ypos & 0xFF) < yend);

        if (yc0) {
            int32_t x0 = xpos, x1 = xpos + boundwidth;
            int32_t y0 = ypos, y1 = ypos + boundheight;

            *vtxbuf++ = (uint16_t)x0;
            *vtxbuf++ = (uint16_t)y1;
            *vtxbuf++ = 0;
            *vtxbuf++ = 1;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x1;
            *vtxbuf++ = (uint16_t)y0;
            *vtxbuf++ = 1;
            *vtxbuf++ = 0;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x1;
            *vtxbuf++ = (uint16_t)y1;
            *vtxbuf++ = 1;
            *vtxbuf++ = 1;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x0;
            *vtxbuf++ = (uint16_t)y1;
            *vtxbuf++ = 0;
            *vtxbuf++ = 1;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x0;
            *vtxbuf++ = (uint16_t)y0;
            *vtxbuf++ = 0;
            *vtxbuf++ = 0;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x1;
            *vtxbuf++ = (uint16_t)y0;
            *vtxbuf++ = 1;
            *vtxbuf++ = 0;
            *vtxbuf++ = (uint16_t)i;
            vtxnum += 6;
        }

        if (yc1) {
            ypos &= 0xFF;
            int32_t x0 = xpos, x1 = xpos + boundwidth;
            int32_t y0 = ypos, y1 = ypos + boundheight;

            *vtxbuf++ = (uint16_t)x0;
            *vtxbuf++ = (uint16_t)y1;
            *vtxbuf++ = 0;
            *vtxbuf++ = 1;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x1;
            *vtxbuf++ = (uint16_t)y0;
            *vtxbuf++ = 1;
            *vtxbuf++ = 0;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x1;
            *vtxbuf++ = (uint16_t)y1;
            *vtxbuf++ = 1;
            *vtxbuf++ = 1;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x0;
            *vtxbuf++ = (uint16_t)y1;
            *vtxbuf++ = 0;
            *vtxbuf++ = 1;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x0;
            *vtxbuf++ = (uint16_t)y0;
            *vtxbuf++ = 0;
            *vtxbuf++ = 0;
            *vtxbuf++ = (uint16_t)i;
            *vtxbuf++ = (uint16_t)x1;
            *vtxbuf++ = (uint16_t)y0;
            *vtxbuf++ = 1;
            *vtxbuf++ = 0;
            *vtxbuf++ = (uint16_t)i;
            vtxnum += 6;
        }
    }

    if (vtxnum == 0) return;

    DkCopyBuf vtx = bump_upload(sprite_vtx_data_, vtxnum * 5 * sizeof(uint16_t));
    if (!vtx.addr) return;

    DkCmdBuf cmd = parent_.cmd();
    dkCmdBufBindVtxBuffer(cmd, 0, vtx.addr, vtxnum * 5 * sizeof(uint16_t));
    const DkVtxAttribState attribs[3] = {
        make_attrib(0, 0, DkVtxAttribSize_2x16, DkVtxAttribType_Sint),  // position
        make_attrib(0, 4, DkVtxAttribSize_2x16, DkVtxAttribType_Sint),  // texcoord
        make_attrib(0, 8, DkVtxAttribSize_1x16, DkVtxAttribType_Sint),  // sprite index
    };
    dkCmdBufBindVtxAttribState(cmd, attribs, 3);
    const DkVtxBufferState bufstate[1] = {{5 * sizeof(uint16_t), 0}};
    dkCmdBufBindVtxBufferState(cmd, bufstate, 1);
    draw_fullscreen_triangle((uint32_t)vtxnum);
}

void DekoRenderer2D::render_screen(int ystart, int yend) {
    DkCmdBuf cmd = parent_.cmd();
    DkImageView view;
    dkImageViewDefaults(&view, &output_);
    dkCmdBufBindRenderTarget(cmd, &view, nullptr);
    bind_fullscreen();
    bind_span_scissor(ystart, yend);

    if (forced_blank_ || !unit_enabled_) {
        // GL: unit disabled -> B white, A black; forced blank -> white.
        const int32_t v = (!unit_enabled_ && GPU2D.Num == 0) ? 0 : 255;
        dkCmdBufClearColorSint(cmd, 0, 0xF, v, v, v, 255);
        return;
    }

    if (!parent_.shaders().Compiled(DekoShaderId::FullscreenVS) ||
        !parent_.shaders().Compiled(DekoShaderId::CompositorFS))
        return;

    // Barrier: pre-rendered layers, the sprite targets and the mosaic LUT
    // must be visible before the compositor samples them.
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);

    // The GL uploads the scanline UBO range [ystart, yend) here; the
    // per-slot memblock was already written incrementally by
    // UpdateScanlineConfig, so there is nothing to copy — bind the base.
    update_compositor_config();
    diag_comp_++;

    bind_compositor_state(layer_cfg_gpu_,
                          dkMemBlockGetGpuAddr(ubo_scanline_[parent_.slot()]),
                          comp_cfg_gpu_);
    draw_fullscreen_triangle(3);
}

void DekoRenderer2D::DrawSprites(uint32_t line) {
    ensure_frame_ubos();
    uint32_t oammask = 1 << GPU2D.Num;
    bool dirty = false;
    bool screenon = is_screen_on();

    sprite_scanline_config_.uMosaicLine[line] = GPU2D.OBJMosaicLine;

    uint32_t dispcnt_diff = GPU2D.DispCnt ^ sprite_dispcnt_;
    sprite_dispcnt_ = GPU2D.DispCnt;  // TODO CHECKME might not be right to do it here
    if (dispcnt_diff & 0x80F000F0) dirty = true;

    static_assert(melonDS::VRAMDirtyGranularity == 512);
    melonDS::NonStupidBitField<512> objDirty;

    // opt17: the OBJ flatten + upload + OAM block below also feeds r2d_upload.
    const bool g2d = parent_.gpu2d_split();
    const uint64_t g_t0 = g2d ? DekoRenderer::g2d_now() : 0;
    if (screenon) {
        if (GPU2D.Num == 0) {
            objDirty = GPU.VRAMDirty_AOBJ.DeriveState(GPU.VRAMMap_AOBJ, GPU);
            GPU.MakeVRAMFlat_AOBJCoherent(objDirty);
        } else {
            auto _objDirty = GPU.VRAMDirty_BOBJ.DeriveState(GPU.VRAMMap_BOBJ, GPU);
            GPU.MakeVRAMFlat_BOBJCoherent(_objDirty);
            memcpy(objDirty.Data, _objDirty.Data, 256 >> 3);
        }
    }

    uint8_t* vram;
    uint32_t vrammask;
    GPU2D.GetOBJVRAM(vram, vrammask);

    int texlen = (GPU2D.Num ? 256 : 512) >> 6;
    for (int i = 0; i < texlen;) {
        if (!objDirty.Data[i]) {
            i++;
            continue;
        }

        int start = i * 32;
        for (;;) {
            i++;
            if (i >= texlen) break;
            if (!objDirty.Data[i]) break;
        }
        int end = i * 32;

        upload_vram_rows(vram_tex_obj_, vram, start, end - start);
        dirty = true;
    }

    if ((GPU.OAMDirty & oammask) || sprite_config_dirty_) {
        memcpy(oam_, &GPU.OAM[GPU2D.Num ? 0x400 : 0], 0x400);
        GPU.OAMDirty &= ~oammask;
        sprite_config_dirty_ = false;
        dirty = true;
    }
    if (g2d) parent_.g2d_add(DekoRenderer::G2D_UPLOAD, DekoRenderer::g2d_now() - g_t0);

    // DrawScanline() for the next scanline will be called after this
    // so it will be able to do the actual sprite rendering
    if (dirty) sprite_dirty_ = true;
}
