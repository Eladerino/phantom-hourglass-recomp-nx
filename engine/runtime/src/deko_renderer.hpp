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
#include "ft_clock.hpp"  // ntr::ftclock (opt17 gpu2d split timers)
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
    void Start3DRendering() override {
        if (Rend3D) {
            RecordTimestampProbe(1);  // opt16: T1, pre-3D
            render_3d_frame();        // opt17: Rend3D->RenderFrame(), timed as r3d_record when armed
            RecordTimestampProbe(2);  // opt16: T2, post-3D
        }
    }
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
    // opt16 (render-split instrument): when on, VBlank/DrawScanline record six in-stream GPU
    // timestamp probes per frame (dkCmdBufReportCounter) and the 60-frame witness gains the
    // render-split line. Set by apply_video on the live renderer, like set_present_thread.
    // When off, no timestamp block is allocated and no probe is recorded: opt14 behaviour.
    void set_render_split(bool on) { render_split_ = on; }
    // opt17 (gpu2d split instrument): when on, the renderer region timers below accumulate host CPU
    // ticks (ntr::ftclock) per region, folded by the runtime into the gpu2d-split witness every 60
    // frames. Set by apply_video from RuntimeOptions::gpu2d_split, like set_render_split. When off,
    // every timer site is a single predictable branch and no clock is read.
    void set_gpu2d_split(bool on) { gpu2d_split_ = on; }
    bool gpu2d_split() const { return gpu2d_split_; }
    static uint64_t g2d_now() { return ntr::ftclock::now(); }
    // opt17 region buckets (renderer-level views of the Event_LCD gpu2d bucket; see gpu2d-split-design).
    enum G2dBucket : int {
        G2D_SCAN = 0,  // r2d_scan: both engines' update_and_render, from DrawScanline
        G2D_FLAT,      // r2d_flatten: DeriveState/MakeVRAMFlat* + dirty checks, inside update_and_render
        G2D_SPANS,     // r2d_spans: do_render_sprites + engine render_screen, inside update_and_render
        G2D_CFG,       // r2d_config: register snapshot + layer/scanline config, inside update_and_render
        G2D_UPLOAD,    // r2d_upload: BG/palette uploads in update_and_render + the OBJ block in DrawSprites
        G2D_PRE,       // r2d_prerender: prerender_layer loop + sprite block, inside update_and_render
        G2D_SPRITES,   // r2d_sprites: DekoRenderer2D::DrawSprites total, from DekoRenderer::DrawSprites
        G2D_PARENT,    // r2d_parent: DrawScanline total minus r2d_scan
        G2D_3D,        // r3d_record: Rend3D->RenderFrame(), from Start3DRendering
        G2D_VBREC,     // vb_record: VBlank entry to just before the slot fence wait
        G2D_SLOTWAIT,  // vb_slotwait: the slot fence wait + prime (Clear/AddMemory)
        G2D_CAPSYNC,   // cap_sync: SyncVRAMCapture entry to exit
        G2D_COUNT
    };
    void g2d_add(G2dBucket b, uint64_t dt) {
        if (gpu2d_split_) g2d_ticks_[b] += dt;
    }
    struct G2dSplit {
        uint64_t ticks[G2D_COUNT] = {};
        uint64_t cap_calls = 0;  // SyncVRAMCapture calls in the window
        uint64_t frames = 0;     // VBlanks in the window (the per-frame divisor)
    };
    G2dSplit take_gpu2d_split();  // copy + reset the window accumulators (game thread only)
    // Record GPU timestamp probe k (0..5) into the current slot's timestamp block, at the
    // stream position of the call. No-op unless the instrument is armed and allocated.
    void RecordTimestampProbe(int k);
    int last_slot_index() const { return int(last_slot_); }
    void WaitPresentSlot(int slot);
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
    bool make_ts_blocks();   // opt16: allocate the per-slot GPU timestamp blocks (once)
    void render_3d_frame();  // opt17: Rend3D->RenderFrame() bracketed for r3d_record
    void rs_fold(int s);     // opt16: fold slot s's finished frame timestamps into the window sums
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
    // opt16 render-split instrument state (all inert unless render_split_):
    bool render_split_ = false;  // see set_render_split
    // opt17 gpu2d split instrument state (all inert unless gpu2d_split_):
    bool gpu2d_split_ = false;  // see set_gpu2d_split
    uint64_t g2d_ticks_[G2D_COUNT] = {};  // tick sums per region bucket, window (game thread only)
    uint64_t g2d_cap_calls_ = 0;
    uint64_t g2d_frames_ = 0;
    DkMemBlock ts_mem_[2] = {};        // per-slot timestamp blocks: 8 x 16-byte report records, CpuCached|GpuUncached
    const uint64_t* ts_cpu_[2] = {};   // (the capture_rb_mem_ pattern)
    bool rs_ts_failed_ = false;        // allocation failed once: stay off, do not retry per frame
    bool rs_pending_[2] = {};          // the slot holds an armed frame not yet folded
    uint32_t rs_frame_partials_[2] = {};  // partial composite spans recorded in the slot's frame
    uint64_t rs_frame_syncs_[2] = {};     // capture syncs that occurred during the slot's frame
    bool rs_frame_no3d_[2] = {};          // Start3DRendering never ran for the slot's frame
    uint32_t rs_partials_frame_ = 0;      // partial spans in the frame being recorded
    bool rs_3d_frame_ = false;            // the 3D bracket ran for the frame being recorded
    uint64_t rs_syncs_submit_ = 0;        // capture_syncs_ as of the last submit
    bool rs_prev_t5_ok_ = false;          // rs_prev_t5_ holds the last folded frame's T5
    uint64_t rs_prev_t5_ = 0;
    // Window sums (emu thread only, folded at the prime fence-wait, reset with the 60-frame
    // witness): all valid folded frames, and the clean (partial-span-free) subset.
    double rs_work_s_ = 0, rs_3d_s_ = 0, rs_span_s_ = 0, rs_copy_s_ = 0, rs_idle_s_ = 0;
    double rs_cwork_s_ = 0, rs_c3d_s_ = 0, rs_cspan_s_ = 0, rs_ccopy_s_ = 0, rs_cidle_s_ = 0;
    uint64_t rs_frames_ = 0, rs_clean_ = 0, rs_xcl_ = 0, rs_bad_ = 0, rs_no3d_ = 0;
    // Slice 1 instrumentation: average VBlank render+readback time, logged every 60 frames.
    double vblank_s_ = 0;
    double wait_s_ = 0;  // GetFramebuffers' fence waits
    uint64_t vblank_n_ = 0;
};
