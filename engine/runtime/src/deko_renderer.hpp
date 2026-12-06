// Switch-only. The deko3d renderer: a deko3d device, two DekoRenderer2D
// engines (A/B), a final composite pass, and a fence-per-frame readback to
// CPU. Phase 1 Slice 1 (DEKO3D-PHASE1-DESIGN-20261201.md).
//
// deko3d is used offscreen only: no swapchain, no dkQueuePresentImage, the
// display stays owned by the SDL3/Mesa GLES presenter. All deko3d calls
// follow the dialect of the in-workspace reference, mkdd-nx
// switch/render_dk.c (device/queue/cmdbuf, descriptor + code memory,
// CopyImageToBuffer readback, CopyBufferToImage upload, BindShaders,
// per-slot fences, shutdown order).
//
// Frame flow (two cmdbufs + two fences, alternating per frame — mkdd's
// per-slot pattern): the core's DrawScanline/DrawSprites calls record the
// engines' work into the current slot's cmdbuf; VBlank() records the final
// composite + the readback copies, signals the slot's fence and submits,
// then waits on the PREVIOUS frame's fence (so the other slot's resources
// can be reused) and clears the next slot's cmdbuf. GetFramebuffers() waits
// on the most recently submitted frame's fence, flushes the CPU cache, and
// returns that frame's staging pointers. The RTs are not double-buffered
// (the in-order queue guarantees the copy completes before the next frame's
// draw to the same RT); the staging buffers are (2 frames x 2 screens).
//
// Built always on Switch (runtime/CMakeLists.txt); never included on host
// builds. The only files in the runtime that include <deko3d.h> are
// deko_renderer.* and deko_renderer2d.*.
#pragma once

#include <cstdint>
#include <memory>

#include <deko3d.h>

#include "GPU.h"  // melonDS::Renderer (melonds_core exposes src/ as include)
#include "deko_renderer2d.hpp"  // DekoLayerConfig etc. (FinalPassConfig)
#include "deko_renderer3d.hpp"
#include "deko_shaders.hpp"

// One 256x192 DS screen, in the exact layout the software renderer returns:
// 32-bit BGRA values (bytes [BB, GG, RR, AA], little-endian) — the presenter
// uploads them as GL_RGBA with a shader swizzle, so the fragment shader must
// output R/B-swapped (see deko_renderer.cpp).
// The deko3d bring-up instruments ([diag] stderr lines, the per-frame framebuffer hash and the frame
// dumps to sdmc:/switch/ph-recomp/diag): off unless VideoSettings::deko_diag (settings.ini deko_diag=1).
// Each [diag] line is an unbuffered SD write on the game thread (16-18 a frame at boot, 22-26 ms VBlank
// windows in the 274f18c release log), so release runs keep them off.
extern bool g_deko_diag;

class DekoRenderer : public melonDS::Renderer {
public:
    // `scale`: the internal resolution (1-4), fixed for the renderer's life: apply_video makes a new
    // renderer when it changes (as it does for a new widescreen width on the GL renderers).
    explicit DekoRenderer(melonDS::NDS& nds, int scale = 1);
    ~DekoRenderer() override;

    bool Init() override;
    void Reset() override;
    void Stop() override;
    void PostSavestate() override;
    void SetRenderSettings(melonDS::RendererSettings& settings) override;
    void DrawScanline(melonDS::u32 line) override;
    void DrawSprites(melonDS::u32 line) override;
    // (The core calls all three every frame; Rend3D is null after Stop().)
    void Start3DRendering() override { if (Rend3D) Rend3D->RenderFrame(); }
    void Finish3DRendering() override {}
    void Restart3DRendering() override {}
    void VBlank() override;
    void VBlankEnd() override;
    void AllocCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len) override;
    void SyncVRAMCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len,
                         bool complete) override;
    bool GetFramebuffers(void** top, void** bottom) override;
    // opt12 (presenter thread): when on, GetFramebuffers() returns the staging pointers WITHOUT waiting
    // the frame's fence or flushing the CPU cache; the presenter thread calls WaitPresentSlot() with the
    // slot it was handed (Frame::fb_slot) before reading them. Set by apply_video on the live renderer.
    void set_present_thread(bool on) { present_thread_ = on; }
    int last_slot_index() const { return int(last_slot_); }
    void WaitPresentSlot(int slot);
    // opt15 spike (zero-copy present; zerocopy-present-design.md): when armed by apply_video
    // (present_zerocopy, ANDed with present_thread), VBlank skips the staging readback and the
    // frontend presents the final render targets through a deko swapchain on the default window,
    // driven by the three calls below at the frontend's drain points.
    void set_present_zerocopy(bool on) { present_zerocopy_ = on; }
    bool ZerocopyBegin();
    bool ZerocopyPresent(int slot, float tx, float ty, float tw, float th, float bx, float by, float bw,
                         float bh, bool top_shown, bool bottom_shown);
    void ZerocopyEnd();
    bool NeedsShaderCompile() override;
    void ShaderCompileStep(int& current, int& count) override;

    // Accessors for the DekoRenderer2D engines (the parent outlives them).
    DkDevice device() const { return device_; }
    DkCmdBuf cmd() const { return cmd_[slot_]; }
    uint32_t slot() const { return slot_; }
    // Bumps once per VBlank, when recording moves to the other slot (whose last
    // frame's fence has passed). The per-frame staging (both bumps, the frame
    // UBO versions) resets on a change of this.
    uint64_t gpu_epoch() const { return gpu_epoch_; }
    uint32_t aux_usage_mask() const { return aux_usage_mask_; }
    DekoShaders& shaders() { return *shaders_; }
    // The 3D picture, for engine A's BG0 (null before the 3D renderer exists).
    const DkImage* image3d() const { return rend3d_ ? rend3d_->image() : nullptr; }
    // Display captures (RGBA8_Uint arrays): 4 banks of 256x256, 16 blocks of 128x128.
    const DkImage* capture256() const { return &cap256_; }
    const DkImage* capture128() const { return &cap128_; }
    bool need_partial_render() const { return need_partial_render_; }
    // The internal resolution: each screen is (256 x 192) * scale(). The engines' OBJ layers and
    // outputs, the 3D picture and the final targets are this size; the BG layers, the sprite atlas,
    // the aux inputs and the display captures stay at the DS's own size.
    uint32_t scale() const { return scale_; }
    // "3D fixes: Seams" (RendererSettings::BetterPolygons): quads and bigger polygons are drawn as a fan around
    // their centre, as GLRenderer3D does, so the split along one diagonal does not bend their textures.
    bool better_polygons() const { return better_polygons_; }
    uint32_t screen_w() const { return kWidth * scale_; }
    uint32_t screen_h() const { return kHeight * scale_; }
    static constexpr uint32_t kMaxScale = 4;

private:
    static constexpr uint32_t kWidth = 256;
    static constexpr uint32_t kHeight = 192;
    static constexpr uint32_t kPixels = kWidth * kHeight;
    static constexpr uint32_t kFrameBytes = kPixels * 4;  // 196,608 (at 1x; frame_bytes() at scale)
    uint32_t frame_bytes() const { return kFrameBytes * scale_ * scale_; }
    static constexpr uint32_t kCodeSize = 1u << 20;       // DKSH code memory (8 shaders)
    static constexpr uint32_t kCmdSize = 1u << 20;        // the queue's own command memory (MKDD: CMD_SIZE)
    static constexpr uint32_t kCmdBufSize = 4u << 20;     // recorded commands, per slot (a 3D frame can have ~4,000 draws)
    static constexpr uint32_t kCmdSlack = 256;            // deko3d writes a few words past a piece's end (MKDD)
    static constexpr uint32_t kParentBumpSize = 256u << 10;  // per-slot bump (FinalPassConfig versions)
    static constexpr uint32_t kAuxStagingSize = 256u << 10;  // per-slot aux staging (128 KiB VRAM + 96 KiB FIFO)

    void cleanup();  // idempotent: destroys everything Init() made, in reverse order
    bool make_resources();   // device/queue/cmdbufs/descriptors/code memory (Init step 1)
    bool make_array_image(uint32_t w, uint32_t h, uint32_t layers, DkImage* out, DkMemBlock* mem_out);
    void do_capture(int ystart, int yend);  // GLRenderer::DoCapture
    bool make_targets();     // RTs + staging + aux textures + bump (Init step 2)
    void write_descriptors();  // engine outputs + aux textures + sampler (after engines Init)
    DkMemBlock make_memblock(uint32_t size, uint32_t flags);
    bool make_image(uint32_t w, uint32_t h, DkImageFormat format, uint32_t flags,
                    DkImage* out, DkMemBlock* mem_out);
    void render_screen(int ystart, int yend);  // final composite for a span
    void wait_slot_fences(int slot);  // the split fence wait (fence_render_ then fence_), opt15 instrument
    void bind_final_pass_state();
    DkGpuAddr bump_alloc(uint32_t size, uint32_t align = 16);
    void* bump_cpu(DkGpuAddr gpu) const;

    static void add_cmd_mem(void* user, DkCmdBuf cmd, size_t need);  // log-only: recordings are fixed-size
    static void debug_cb(void* user, const char* ctx, DkResult result, const char* msg);

    DkDevice device_ = nullptr;
    DkQueue queue_ = nullptr;
    DkCmdBuf cmd_[2] = {};        // one per frame slot
    DkMemBlock cmdmem_[2] = {};   // one per frame slot
    DkFence fence_[2] = {};       // one per frame slot (zero-initialised opaque)
    DkFence fence_render_[2] = {};  // opt15 instrument: signalled after the composite, before the readback copies
    bool fenced_[2] = {};         // true once the slot's fence has been signalled
    uint32_t slot_ = 0;           // slot being recorded into
    uint32_t last_slot_ = 0;      // slot of the most recently submitted frame
    DkMemBlock desc_mem_ = nullptr;  // 4 image + 1 sampler descriptors
    DkMemBlock code_mem_ = nullptr;  // DKSH code
    std::unique_ptr<DekoShaders> shaders_;  // created in Init (needs the device)
    DkGpuAddr img_desc_ = 0;      // base of the image descriptors in desc_mem_
    DkGpuAddr smp_desc_ = 0;      // base of the sampler descriptor in desc_mem_

    // Readback: 2 frames x 2 screens. GetFramebuffers() returns the most
    // recently submitted frame's pair.
    DkMemBlock staging_[2][2] = {};  // [slot][screen]
    void* staging_cpu_[2][2] = {};
    DkImage rt_[2] = {};          // render targets: [0] top screen, [1] bottom
    DkMemBlock rt_mem_[2] = {};

    // VRAM/FIFO display inputs (GLRenderer::AuxInputTex, split into two
    // textures — the FinalFS selects by display mode, not by layer).
    DkImage aux_vram_ = {};       // R16_Uint, 256x256 (one row per scanline)
    DkMemBlock aux_vram_mem_ = {};
    DkImage aux_fifo_ = {};       // R16_Uint, 256x192
    DkMemBlock aux_fifo_mem_ = {};
    // CPU-side aux input, filled per line in DrawScanline (GL verbatim).
    std::unique_ptr<uint16_t[]> aux_input_[2];  // [0] VRAM 256x256, [1] FIFO 256x192

    // Display capture (GLRenderer CaptureOutput256/128Tex, CaptureVRAMTex).
    // RGBA8_Uint: colour 6-bit << 2 (or 5-bit << 3), alpha 0 or 255.
    DkImage cap256_ = {}, cap128_ = {}, capcopy_ = {};
    DkMemBlock cap256_mem_ = nullptr, cap128_mem_ = nullptr, capcopy_mem_ = nullptr;
    DkMemBlock capture_rb_mem_ = nullptr;  // SyncVRAMCapture readback
    int32_t capture_srca_off_[192] = {};   // 3D scroll per line (CaptureConfig.uSrcAOffset)
    int aux0_vram_cap_ = -1;               // GLRenderer::Aux0VRAMCap
    uint64_t capture_spans_ = 0, capture_syncs_ = 0, capture_logged_ = 0;
    // Per-slot staging for the aux upload (see render_screen: a single
    // buffer would race — the span copies are recorded during the frame
    // while the previous frame may still be executing).
    DkMemBlock aux_staging_[2] = {};
    void* aux_staging_cpu_[2] = {};

    // Parent bump staging (FinalPassConfig versions), one per frame slot.
    DkMemBlock bump_[2] = {};
    uint32_t bump_off_ = 0;
    uint32_t bump_slot_ = 0;
    uint64_t bump_epoch_ = ~0ull;  // gpu_epoch_ the bump offset belongs to
    uint64_t gpu_epoch_ = 0;       // see gpu_epoch()
    DkMemBlock dump_mem_ = nullptr;  // black-screen dump: engine outputs A/B readback

    // The engines, typed (the base owns the same objects as Rend2D_A/B).
    DekoRenderer2D* rend2d_a_ = nullptr;
    DekoRenderer2D* rend2d_b_ = nullptr;
    DekoRenderer3D* rend3d_ = nullptr;

    // Final-pass state (GLRenderer members, same names where they map).
    DekoFinalPassConfig final_pass_config_ = {};
    uint32_t dispcnt_a_ = 0;
    uint32_t dispcnt_b_ = 0;
    uint16_t master_brightness_a_ = 0;
    uint16_t master_brightness_b_ = 0;
    uint32_t capture_cnt_ = 0;
    bool need_partial_render_ = false;
    int last_line_ = 0;
    int last_cap_line_ = 0;
    uint32_t aux_usage_mask_ = 0;
    bool vramcap_logged_ = false;
    // The parent's image descriptors.
    static constexpr uint32_t kPDescOutA = 0, kPDescOutB = 1, kPDescAuxVRAM = 2, kPDescAuxFIFO = 3,
                              kPDesc3D = 4, kPDescCap256 = 5, kPDescCapCopy = 6, kPDescCount = 7;
    bool alloc_capture_logged_ = false;

    uint32_t scale_ = 1;  // see scale()
    bool better_polygons_ = false;
    bool ready_ = false;
    bool present_thread_ = false;  // see set_present_thread
    uint64_t frame_ = 0;
    // Slice 1 instrumentation: average VBlank render+readback time, logged every 60 frames.
    double vblank_s_ = 0;
    double wait_s_ = 0;  // GetFramebuffers' fence waits
    uint64_t vblank_n_ = 0;
    // opt15 instrument: the fence wait split at fence_render_ (render vs copy/completion), counted
    // in wait_slot_fences and printed with the 60-frame witness.
    double fence_render_wait_s_ = 0, fence_copy_wait_s_ = 0;
    uint64_t fence_split_n_ = 0;
    // opt15 spike: the zero-copy present state (a second queue + swapchain on the same device).
    bool present_zerocopy_ = false;  // see set_present_zerocopy
    bool zc_armed_ = false;
    DkQueue zc_queue_ = nullptr;
    DkCmdBuf zc_cmd_ = nullptr;
    DkMemBlock zc_cmdmem_ = nullptr;
    DkSwapchain zc_swapchain_ = nullptr;
    static constexpr uint32_t kZcImages = 2;
    static constexpr uint32_t kZcCmdSize = 256u << 10;
    DkImage zc_images_[kZcImages] = {};
    DkMemBlock zc_img_mem_ = nullptr;
    DkFence zc_done_fence_[2] = {};  // signalled by the present queue after a frame's blits
    bool zc_present_pending_ = false;  // a present of last_slot_'s frame is submitted (presenter-side write, VBlank reads)
    double zc_acquire_s_ = 0, zc_acquire_max_s_ = 0, zc_submit_s_ = 0;
    uint64_t zc_present_n_ = 0;
};
