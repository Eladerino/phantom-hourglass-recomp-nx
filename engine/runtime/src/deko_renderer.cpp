// Switch-only. The deko3d renderer — see deko_renderer.hpp for the frame
// flow. The in-workspace reference dialect is mkdd-nx switch/render_dk.c
// (device/queue/cmdbuf, descriptor + code memory, CopyImageToBuffer
// readback, CopyBufferToImage upload, BindShaders, per-slot fences,
// shutdown order). The Slice 0 test pattern is gone: Slice 1 renders the
// real 2D output through the two DekoRenderer2D engines and the final
// composite pass below.
#include "deko_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <sys/stat.h>  // mkdir (black-screen dump)

#include "NDS.h"  // melonDS::NDS (full definition, for nds.GPU in the ctor)
#include "deko_renderer2d.hpp"
#include "ft_clock.hpp"  // ntr::ftclock (opt17 gpu2d split timers)

namespace {

// The spike's log helper, kept: every deko3d log line is prefixed
// "[deko] " so it is greppable in stderr.log, with a flush so the line
// survives a crash.
void spike_log(const char* fmt, ...) {
    std::fprintf(stderr, "[deko] ");
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

}  // namespace

bool g_deko_diag = false;

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

DekoRenderer::DekoRenderer(melonDS::NDS& nds, int scale) : melonDS::Renderer(nds.GPU) {
    scale_ = (uint32_t)std::clamp(scale, 1, (int)kMaxScale);
    // The CPU-side aux input buffers (GLRenderer::AuxInputBuffer): [0] VRAM
    // 256x256, [1] FIFO 256x192. Value-initialised (zeroed).
    aux_input_[0] = std::make_unique<uint16_t[]>(256 * 256);
    aux_input_[1] = std::make_unique<uint16_t[]>(256 * 192);

    // The engines are owned by the base as unique_ptr<Renderer2D>; the
    // typed raw pointers below are non-owning aliases, null after
    // cleanup() destroys the engines.
    auto a = std::make_unique<DekoRenderer2D>(GPU.GPU2D_A, *this);
    auto b = std::make_unique<DekoRenderer2D>(GPU.GPU2D_B, *this);
    rend2d_a_ = a.get();
    rend2d_b_ = b.get();
    Rend2D_A = std::move(a);
    Rend2D_B = std::move(b);
    auto r3d = std::make_unique<DekoRenderer3D>(GPU.GPU3D, *this);
    rend3d_ = r3d.get();
    Rend3D = std::move(r3d);
}

DekoRenderer::~DekoRenderer() { cleanup(); }

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

void DekoRenderer::debug_cb(void*, const char* ctx, DkResult result, const char* msg) {
    std::fprintf(stderr, "[deko] [%s] (%d) %s\n", ctx, static_cast<int>(result), msg);
    std::fflush(stderr);
}

void DekoRenderer::add_cmd_mem(void*, DkCmdBuf, size_t need) {
    // Recordings are fixed-size: the cmdbuf memory was added at Init and
    // re-added after each VBlank clear. A grow request would mean the
    // recording overflowed its 1 MiB — log it loudly instead of growing.
    spike_log("add_cmd_mem: cmdbuf needs %zu more bytes (recording overflowed)", need);
}

DkMemBlock DekoRenderer::make_memblock(uint32_t size, uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, device_, align_up(size, DK_MEMBLOCK_ALIGNMENT));
    m.flags = flags;
    return dkMemBlockCreate(&m);
}

// The engine's make_image, reused: render targets take
// UsageRender|HwCompression (the mkdd render-to-texture combination);
// sampled-only images take no flags (the spike's pattern textures).
bool DekoRenderer::make_image(uint32_t w, uint32_t h, DkImageFormat format, uint32_t flags,
                              DkImage* out, DkMemBlock* mem_out) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, device_);
    m.format = format;
    m.dimensions[0] = w;
    m.dimensions[1] = h;
    m.mipLevels = 1;
    m.flags = flags;
    DkImageLayout lay;
    dkImageLayoutInitialize(&lay, &m);
    const uint32_t size = align_up((uint32_t)dkImageLayoutGetSize(&lay),
                                   (uint32_t)dkImageLayoutGetAlignment(&lay));
    DkMemBlock mem = make_memblock(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!mem) return false;
    dkImageInitialize(out, &lay, mem, 0);
    *mem_out = mem;
    return true;
}

// Per-slot bump allocator for the parent's own small UBO versions
// (FinalPassConfig, 816 B per span). It resets once per frame, when
// gpu_epoch_ moves (after VBlank's fence wait), so versions written in a
// frame stay live until that frame's GPU work is done. (It used to reset on
// a slot change only; the single-slot discriminator never changes slot, so
// the bump filled up and stayed full.)
DkGpuAddr DekoRenderer::bump_alloc(uint32_t size, uint32_t align) {
    if (bump_epoch_ != gpu_epoch_ || bump_slot_ != slot_) {
        bump_epoch_ = gpu_epoch_;
        bump_slot_ = slot_;
        bump_off_ = 0;
    }
    const uint32_t off = align_up(bump_off_, align);
    if (off + size > kParentBumpSize) {
        spike_log("parent bump exhausted (%u + %u > %u) — dropping FinalPassConfig version",
                  off, size, kParentBumpSize);
        return 0;
    }
    bump_off_ = off + size;
    return dkMemBlockGetGpuAddr(bump_[slot_]) + off;
}

void* DekoRenderer::bump_cpu(DkGpuAddr gpu) const {
    return static_cast<uint8_t*>(dkMemBlockGetCpuAddr(bump_[bump_slot_])) +
           static_cast<uint32_t>(gpu - dkMemBlockGetGpuAddr(bump_[bump_slot_]));
}

// Array render targets for display capture (2D or 2D array, RGBA8_Uint).
bool DekoRenderer::make_array_image(uint32_t w, uint32_t h, uint32_t layers, DkImage* out,
                                    DkMemBlock* mem_out) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, device_);
    m.type = DkImageType_2DArray;
    m.format = DkImageFormat_RGBA8_Uint;
    m.dimensions[0] = w;
    m.dimensions[1] = h;
    m.dimensions[2] = layers;
    m.mipLevels = 1;
    m.flags = DkImageFlags_UsageRender;
    DkImageLayout lay;
    dkImageLayoutInitialize(&lay, &m);
    const uint32_t size = align_up((uint32_t)dkImageLayoutGetSize(&lay),
                                   (uint32_t)dkImageLayoutGetAlignment(&lay));
    DkMemBlock mem = make_memblock(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!mem) return false;
    dkImageInitialize(out, &lay, mem, 0);
    *mem_out = mem;
    return true;
}

// ---------------------------------------------------------------------------
// Resource creation (Init steps 1 and 2)
// ---------------------------------------------------------------------------

bool DekoRenderer::make_resources() {
    // Device: mkdd uses DepthZeroToOne|OriginUpperLeft. (deko3d has no
    // MakerSet* functions — the spike assigns the maker fields directly;
    // dkDeviceCreate returns the handle, it does not take an out-param.)
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.userData = this;
    dm.cbDebug = &DekoRenderer::debug_cb;
    dm.flags = DkDeviceFlags_DepthZeroToOne | DkDeviceFlags_OriginUpperLeft;
    device_ = dkDeviceCreate(&dm);
    if (!device_) {
        spike_log("dkDeviceCreate failed");
        return false;
    }

    // Queue: mkdd uses Graphics|MediumPrio|DisableZcull, with the spike's
    // command-memory size and flush threshold.
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, device_);
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_MediumPrio | DkQueueFlags_DisableZcull;
    qm.commandMemorySize = kCmdSize;
    qm.flushThreshold = kCmdSize / 8;
    queue_ = dkQueueCreate(&qm);
    if (!queue_) {
        spike_log("dkQueueCreate failed");
        return false;
    }

    // Two command buffers + two command-memory blocks (mkdd's per-slot
    // pattern). The slack is deko3d's own requirement: it writes a few
    // words past a piece's end. The add-memory callback is registered (the
    // spike's form) so an overflow logs loudly instead of growing silently.
    for (int s = 0; s < 2; s++) {
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm, device_);
        cm.userData = this;
        cm.cbAddMem = &DekoRenderer::add_cmd_mem;
        cmd_[s] = dkCmdBufCreate(&cm);
        if (!cmd_[s]) {
            spike_log("dkCmdBufCreate failed (slot %d)", s);
            return false;
        }
        cmdmem_[s] = make_memblock(kCmdBufSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!cmdmem_[s]) {
            spike_log("cmdmem alloc failed (slot %d)", s);
            return false;
        }
    }

    // Descriptor memory: kPDescCount image + 1 sampler descriptors.
    desc_mem_ = make_memblock((kPDescCount + 1) * sizeof(DkImageDescriptor),
                              DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!desc_mem_) {
        spike_log("desc mem alloc failed");
        return false;
    }
    img_desc_ = dkMemBlockGetGpuAddr(desc_mem_);
    smp_desc_ = img_desc_ + kPDescCount * sizeof(DkImageDescriptor);

    // Code memory for the DKSH shader cache (8 shaders).
    code_mem_ = make_memblock(kCodeSize, DkMemBlockFlags_Code | DkMemBlockFlags_GpuCached);
    if (!code_mem_) {
        spike_log("code mem alloc failed");
        return false;
    }
    return true;
}

bool DekoRenderer::make_targets() {
    // Render targets: RGBA8_Unorm, renderable, HwCompression (the mkdd
    // render-to-texture combination). NOT double-buffered: the in-order
    // queue guarantees the copy completes before the next frame draws to
    // the same RT.
    for (int screen = 0; screen < 2; screen++) {
        if (!make_image(screen_w(), screen_h(), DkImageFormat_RGBA8_Unorm,
                        DkImageFlags_UsageRender | DkImageFlags_HwCompression,
                        &rt_[screen], &rt_mem_[screen])) {
            spike_log("render target %d alloc failed", screen);
            return false;
        }
    }

    // Readback staging: 2 frames x 2 screens, CpuCached|GpuUncached.
    for (int s = 0; s < 2; s++) {
        for (int screen = 0; screen < 2; screen++) {
            staging_[s][screen] = make_memblock(frame_bytes(),
                                                DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached);
            if (!staging_[s][screen]) {
                spike_log("staging alloc failed (slot %d screen %d)", s, screen);
                return false;
            }
            staging_cpu_[s][screen] = dkMemBlockGetCpuAddr(staging_[s][screen]);
        }
    }

    // Aux textures (GLRenderer::AuxInputTex, split: the FinalFS selects by
    // display mode, not by layer). R16_Uint, sampled only, no flags.
    if (!make_image(256, 256, DkImageFormat_R16_Uint, 0, &aux_vram_, &aux_vram_mem_)) {
        spike_log("aux VRAM texture alloc failed");
        return false;
    }
    if (!make_image(256, 192, DkImageFormat_R16_Uint, 0, &aux_fifo_, &aux_fifo_mem_)) {
        spike_log("aux FIFO texture alloc failed");
        return false;
    }

    // Display capture targets (before the engines' Init: they sample them).
    if (!make_array_image(256, 256, 4, &cap256_, &cap256_mem_) ||
        !make_array_image(128, 128, 16, &cap128_, &cap128_mem_) ||
        !make_array_image(256, 256, 1, &capcopy_, &capcopy_mem_)) {
        spike_log("capture texture alloc failed");
        return false;
    }

    // Per-slot aux staging (2 x 256 KiB: VRAM layer at offset 0, 128 KiB;
    // FIFO layer at 128 KiB, 96 KiB). Per-slot, not single: the span copies
    // are recorded during the frame while the previous frame may still be
    // executing its own copies.
    for (int s = 0; s < 2; s++) {
        aux_staging_[s] = make_memblock(kAuxStagingSize,
                                        DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!aux_staging_[s]) {
            spike_log("aux staging alloc failed (slot %d)", s);
            return false;
        }
        aux_staging_cpu_[s] = dkMemBlockGetCpuAddr(aux_staging_[s]);
    }

    // Parent bump staging (FinalPassConfig versions), per slot.
    for (int s = 0; s < 2; s++) {
        bump_[s] = make_memblock(kParentBumpSize,
                                 DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!bump_[s]) {
            spike_log("parent bump alloc failed (slot %d)", s);
            return false;
        }
    }
    bump_off_ = 0;
    bump_slot_ = 0;
    return true;
}

void DekoRenderer::write_descriptors() {
    // The parent's descriptor block: images 0-3 = OutputTex_A, OutputTex_B,
    // AuxVRAM, AuxFIFO; sampler 4 = nearest + clamp-to-edge (the FinalFS
    // samples with integer texelFetch, so wrap/filter never apply).
    uint8_t* cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(desc_mem_));
    DkImage out_a = rend2d_a_->output_image();
    DkImage out_b = rend2d_b_->output_image();
    const DkImage* images[kPDescCount] = {&out_a, &out_b, &aux_vram_, &aux_fifo_,
                                          rend3d_->image(), &cap256_, &capcopy_};
    for (uint32_t i = 0; i < kPDescCount; i++) {
        DkImageView v;
        dkImageViewDefaults(&v, images[i]);
        if (i == kPDesc3D) v.format = DkImageFormat_RGBA8_Uint;  // drawn as Unorm, read as integers
        DkImageDescriptor d;
        dkImageDescriptorInitialize(&d, &v, false, false);
        std::memcpy(cpu + i * sizeof(DkImageDescriptor), &d, sizeof(d));
    }
    DkSampler sampler;
    dkSamplerDefaults(&sampler);
    sampler.wrapMode[0] = DkWrapMode_ClampToEdge;
    sampler.wrapMode[1] = DkWrapMode_ClampToEdge;
    sampler.minFilter = DkFilter_Nearest;
    sampler.magFilter = DkFilter_Nearest;
    sampler.mipFilter = DkMipFilter_None;
    DkSamplerDescriptor sd;
    dkSamplerDescriptorInitialize(&sd, &sampler);
    std::memcpy(cpu + kPDescCount * sizeof(DkImageDescriptor), &sd, sizeof(sd));
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

bool DekoRenderer::Init() {
    if (g_deko_diag) std::fprintf(stderr, "[diag] DekoRenderer::Init entry\n");
    if (ready_) return true;
    if (!make_resources()) {
        cleanup();
        return false;
    }
    if (!make_targets()) {
        cleanup();
        return false;
    }
    // The shaders object owns the DKSH cache + uam worker thread (moved
    // from the Slice 0 renderer); RegisterAll only registers the 8 shader
    // sources — apply_video's tight loop drains the staged compile before
    // the core runs frames.
    shaders_ = std::make_unique<DekoShaders>(device_, code_mem_, kCodeSize);
    shaders_->RegisterAll();
    if (!rend3d_->Init()) {  // before the 2D engines: engine A samples its picture
        spike_log("3D renderer Init failed");
        cleanup();
        return false;
    }
    if (!rend2d_a_->Init() || !rend2d_b_->Init()) {
        spike_log("2D engine Init failed");
        cleanup();
        return false;
    }
    write_descriptors();
    // Prime both cmdbufs (VBlank clears the next slot after each submit;
    // slot 0 needs its memory before the first frame records into it).
    for (int s = 0; s < 2; s++) {
        dkCmdBufClear(cmd_[s]);
        dkCmdBufAddMemory(cmd_[s], cmdmem_[s], 0, kCmdBufSize - kCmdSlack);
    }
    ready_ = true;
    frame_ = 0;
    slot_ = 0;
    last_slot_ = 0;
    vblank_s_ = 0;
    vblank_n_ = 0;
    spike_log("ready (2D engines, 3D renderer, final composite, readback)");
    return true;
}

void DekoRenderer::Reset() {
    std::memset(&final_pass_config_, 0, sizeof(final_pass_config_));
    aux_usage_mask_ = 0;
    dispcnt_a_ = 0;
    dispcnt_b_ = 0;
    master_brightness_a_ = 0;
    master_brightness_b_ = 0;
    capture_cnt_ = 0;
    need_partial_render_ = false;
    last_line_ = 0;
    last_cap_line_ = 0;
    if (rend2d_a_) rend2d_a_->Reset();
    if (rend2d_b_) rend2d_b_->Reset();
    if (rend3d_) rend3d_->Reset();
}

void DekoRenderer::Stop() {
    cleanup();
}

void DekoRenderer::PostSavestate() {
    // The GL parent's PostSavestate: Reset() then each engine's
    // PostSavestate() (which is Reset() in the GL 2D engine, and drops the
    // cached register snapshots in the deko3d port).
    Reset();
    if (rend2d_a_) rend2d_a_->PostSavestate();
    if (rend2d_b_) rend2d_b_->PostSavestate();
}

void DekoRenderer::SetRenderSettings(melonDS::RendererSettings& settings) {
    better_polygons_ = settings.BetterPolygons;
    // The scale is fixed at construction (the targets are made in Init, before the core calls
    // this): apply_video makes a new renderer for a new scale, so a mismatch here is a bug there.
    if (settings.ScaleFactor != (int)scale_) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            spike_log("DekoRenderer: asked for scale %d, built at %u (apply_video should have made a new renderer)",
                      settings.ScaleFactor, scale_);
        }
    }
}

void DekoRenderer::cleanup() {
    if (!device_ && !queue_) return;
    // A frame may still be running (VBlank no longer waits for its own).
    if (queue_) dkQueueWaitIdle(queue_);
    // DESTRUCTION ORDER (critical): the engines are owned by the base as
    // unique_ptr<Renderer2D> and would be destroyed AFTER this class's
    // members — so destroy them explicitly FIRST, while the device still
    // exists, or their destructors would call dkMemBlockDestroy on a dead
    // device.
    Rend3D.reset();
    rend3d_ = nullptr;
    Rend2D_A.reset();
    Rend2D_B.reset();
    rend2d_a_ = nullptr;
    rend2d_b_ = nullptr;
    shaders_.reset();
    if (device_) {
        for (int s = 0; s < 2; s++) {
            if (cmd_[s]) dkCmdBufDestroy(cmd_[s]);
            if (cmdmem_[s]) dkMemBlockDestroy(cmdmem_[s]);
            if (staging_[s][0]) dkMemBlockDestroy(staging_[s][0]);
            if (staging_[s][1]) dkMemBlockDestroy(staging_[s][1]);
            if (aux_staging_[s]) dkMemBlockDestroy(aux_staging_[s]);
            if (bump_[s]) dkMemBlockDestroy(bump_[s]);
            if (ts_mem_[s]) dkMemBlockDestroy(ts_mem_[s]);
        }
        for (int screen = 0; screen < 2; screen++) {
            if (rt_mem_[screen]) dkMemBlockDestroy(rt_mem_[screen]);
        }
        if (aux_vram_mem_) dkMemBlockDestroy(aux_vram_mem_);
        for (DkMemBlock b : {cap256_mem_, cap128_mem_, capcopy_mem_, capture_rb_mem_})
            if (b) dkMemBlockDestroy(b);
        if (aux_fifo_mem_) dkMemBlockDestroy(aux_fifo_mem_);
        if (desc_mem_) dkMemBlockDestroy(desc_mem_);
        if (code_mem_) dkMemBlockDestroy(code_mem_);
        dkQueueDestroy(queue_);
        dkDeviceDestroy(device_);
    }
    std::memset(cmd_, 0, sizeof(cmd_));
    std::memset(cmdmem_, 0, sizeof(cmdmem_));
    std::memset(staging_, 0, sizeof(staging_));
    std::memset(staging_cpu_, 0, sizeof(staging_cpu_));
    std::memset(aux_staging_, 0, sizeof(aux_staging_));
    std::memset(aux_staging_cpu_, 0, sizeof(aux_staging_cpu_));
    std::memset(bump_, 0, sizeof(bump_));
    std::memset(ts_mem_, 0, sizeof(ts_mem_));
    std::memset(ts_cpu_, 0, sizeof(ts_cpu_));
    std::memset(rt_mem_, 0, sizeof(rt_mem_));
    aux_vram_mem_ = nullptr;
    cap256_mem_ = cap128_mem_ = capcopy_mem_ = capture_rb_mem_ = nullptr;
    aux_fifo_mem_ = nullptr;
    desc_mem_ = nullptr;
    code_mem_ = nullptr;
    queue_ = nullptr;
    device_ = nullptr;
    ready_ = false;
}

// ---------------------------------------------------------------------------
// Per-scanline work (GLRenderer::DrawScanline verbatim, plus the AuxInput
// fill that feeds the final pass)
// ---------------------------------------------------------------------------

void DekoRenderer::DrawScanline(melonDS::u32 line) {
    // opt17: r2d_parent is this whole call minus r2d_scan (the two engine calls below).
    const uint64_t g_parent_t0 = gpu2d_split_ ? ntr::ftclock::now() : 0;
    uint64_t g_scan_dt = 0;
    uint32_t dispcnt_a_diff = dispcnt_a_ ^ GPU.GPU2D_A.DispCnt;
    uint32_t dispcnt_b_diff = dispcnt_b_ ^ GPU.GPU2D_B.DispCnt;
    uint32_t capturecnt_diff = capture_cnt_ ^ GPU.CaptureCnt;

    bool need_render = false;
    bool need_capture = false;

    if (dispcnt_a_diff & 0xF0000)
        need_render = true;
    else if (dispcnt_b_diff & 0x10000)
        need_render = true;
    else if (master_brightness_a_ != GPU.MasterBrightnessA ||
             master_brightness_b_ != GPU.MasterBrightnessB)
        need_render = true;

    if (GPU.CaptureEnable && (capturecnt_diff & 0x7FFFFFFF)) {
        need_render = true;
        need_capture = true;
    }

    need_partial_render_ = need_render;
    if (gpu2d_split_) {
        const uint64_t g_scan_t0 = ntr::ftclock::now();
        Rend2D_A->DrawScanline(line);
        Rend2D_B->DrawScanline(line);
        g_scan_dt = ntr::ftclock::now() - g_scan_t0;
        g2d_ticks_[G2D_SCAN] += g_scan_dt;
    } else {
        Rend2D_A->DrawScanline(line);
        Rend2D_B->DrawScanline(line);
    }

    if (need_render && (line > 0)) {
        if (render_split_) rs_partials_frame_++;  // opt16: a partial composite span (yend < 192)
        render_screen(last_line_, line);
        last_line_ = line;
    }

    if (need_capture && (line > 0)) {
        do_capture(last_cap_line_, line);
        last_cap_line_ = line;
    }

    dispcnt_a_ = GPU.GPU2D_A.DispCnt;
    dispcnt_b_ = GPU.GPU2D_B.DispCnt;
    master_brightness_a_ = GPU.MasterBrightnessA;
    master_brightness_b_ = GPU.MasterBrightnessB;
    capture_cnt_ = GPU.CaptureCnt;

    final_pass_config_.uScreenSwap[line] = GPU.ScreenSwap;

    uint32_t dispcnt = GPU.GPU2D_A.DispCnt;
    uint32_t dispmode = (dispcnt >> 16) & 0x3;
    uint32_t capcnt = GPU.CaptureCnt;
    uint32_t capsel = (capcnt >> 29) & 0x3;
    uint32_t capA = (capcnt >> 24) & 0x1;
    uint32_t capB = (capcnt >> 25) & 0x1;
    bool checkcap = GPU.CaptureEnable && (capsel != 0);

    if (GPU.CaptureEnable && (capsel != 1) && line < 192) {
        if (capA == 0) {
            capture_srca_off_[line] = 0;
        } else {
            int xpos = GPU.GPU3D.GetRenderXPos() & 0x1FF;
            xpos -= ((xpos & 0x100) << 1);
            capture_srca_off_[line] = xpos;
        }
    }

    if ((dispmode == 2) || (checkcap && (capB == 0))) {
        aux_usage_mask_ |= (1 << 0);

        uint32_t vrambank = (dispcnt >> 18) & 0x3;
        uint32_t vramoffset = line * 256;
        uint32_t outoffset = line * 256;
        if (dispmode != 2) {
            uint32_t yoff = ((capcnt >> 26) & 0x3) << 14;
            vramoffset += yoff;
            outoffset += yoff;
        }

        vramoffset &= 0xFFFF;
        outoffset &= 0xFFFF;

        uint16_t* adst = &aux_input_[0][outoffset];

        if (GPU.VRAMMap_LCDC & (1 << vrambank)) {
            uint16_t* vram = (uint16_t*)GPU.VRAM[vrambank];
            for (int i = 0; i < 256; i++) {
                adst[i] = vram[vramoffset];
                vramoffset++;
            }
        } else {
            for (int i = 0; i < 256; i++) adst[i] = 0;
        }
    }

    if ((dispmode == 3) || (checkcap && (capB == 1))) {
        aux_usage_mask_ |= (1 << 1);

        uint16_t* adst = &aux_input_[1][line * 256];
        for (int i = 0; i < 256; i++) adst[i] = GPU.DispFIFOBuffer[i];
    }
    if (gpu2d_split_) g2d_ticks_[G2D_PARENT] += (ntr::ftclock::now() - g_parent_t0) - g_scan_dt;
}

void DekoRenderer::DrawSprites(melonDS::u32 line) {
    if (gpu2d_split_) {
        const uint64_t g_t0 = ntr::ftclock::now();
        Rend2D_A->DrawSprites(line);
        Rend2D_B->DrawSprites(line);
        g2d_ticks_[G2D_SPRITES] += ntr::ftclock::now() - g_t0;
    } else {
        Rend2D_A->DrawSprites(line);
        Rend2D_B->DrawSprites(line);
    }
}

// ---------------------------------------------------------------------------
// Final composite (GLRenderer::RenderScreen verbatim, deko3d calls)
// ---------------------------------------------------------------------------

void DekoRenderer::bind_final_pass_state() {
    DkCmdBuf cmd = cmd_[slot_];
    DkRasterizerState raster;
    dkRasterizerStateDefaults(&raster);
    raster.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd, &raster);
    DkColorState color;
    dkColorStateDefaults(&color);
    dkColorStateSetBlendEnable(&color, 0, false);  // FinalFS does the blending in-shader
    dkColorStateSetBlendEnable(&color, 1, false);
    dkCmdBufBindColorState(cmd, &color);
    DkColorWriteState write;
    dkColorWriteStateDefaults(&write);
    write.masks = 0xF | (0xF << 4);
    dkCmdBufBindColorWriteState(cmd, &write);
    DkBlendState blend[2];
    dkBlendStateDefaults(&blend[0]);
    dkBlendStateDefaults(&blend[1]);
    dkCmdBufBindBlendStates(cmd, 0, blend, 2);
    DkDepthStencilState depth;
    dkDepthStencilStateDefaults(&depth);
    depth.depthTestEnable = 0;
    depth.depthWriteEnable = 0;
    dkCmdBufBindDepthStencilState(cmd, &depth);
}

void DekoRenderer::render_screen(int ystart, int yend) {
    if (!ready_) return;
    DkCmdBuf cmd = cmd_[slot_];

    DkImageView top_view;
    dkImageViewDefaults(&top_view, &rt_[0]);
    DkImageView bot_view;
    dkImageViewDefaults(&bot_view, &rt_[1]);
    const DkImageView* targets[2] = {&top_view, &bot_view};
    dkCmdBufBindRenderTargets(cmd, targets, 2, nullptr);
    const DkViewport vp{0, 0, (float)screen_w(), (float)screen_h(), 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    const DkScissor sc{0, (uint32_t)ystart * scale_, screen_w(), (uint32_t)(yend - ystart) * scale_};
    dkCmdBufSetScissors(cmd, 0, &sc, 1);

    // Capture-aux: if the VRAM display source is a capture block, Slice 1
    // has no capture texture to bind — log loudly once and fall back to
    // the AuxInputTex path (the GL binds the capture block's texture).
    int vramcap = -1;
    if (aux_usage_mask_ & (1 << 0)) {
        uint32_t vrambank = (dispcnt_a_ >> 18) & 0x3;
        if (GPU.VRAMMap_LCDC & (1 << vrambank))
            vramcap = GPU.GetCaptureBlock_LCDC(vrambank << 17);
    }
    aux0_vram_cap_ = vramcap;  // the capture pass reads it as source B
    if (vramcap != -1 && !vramcap_logged_) {
        vramcap_logged_ = true;
        spike_log("VRAM-display source is a capture block (vramcap %d) — the final pass cannot show captures yet, using AuxInputTex",
                  vramcap);
        vramcap = -1;
    }

    if (!GPU.ScreensEnabled) {
        dkCmdBufClearColorFloat(cmd, 0, 0xF, 0, 0, 0, 1);
        dkCmdBufClearColorFloat(cmd, 1, 0xF, 0, 0, 0, 1);
        return;
    }

    if (!shaders_->Compiled(DekoShaderId::FullscreenVS) ||
        !shaders_->Compiled(DekoShaderId::FinalFS))
        return;

    final_pass_config_.uScaleFactor = scale_;
    final_pass_config_.uDispModeA = (dispcnt_a_ >> 16) & 0x3;
    final_pass_config_.uDispModeB = (dispcnt_b_ >> 16) & 0x1;
    final_pass_config_.uBrightModeA = (master_brightness_a_ >> 14) & 0x3;
    final_pass_config_.uBrightModeB = (master_brightness_b_ >> 14) & 0x3;
    final_pass_config_.uBrightFactorA = std::min(master_brightness_a_ & 0x1F, 16);
    final_pass_config_.uBrightFactorB = std::min(master_brightness_b_ & 0x1F, 16);
    // uAuxLayer/uAuxColorFactor are unused: the FinalFS selects the aux
    // texture by uDispModeA (2 = VRAM, 3 = FIFO).

    // Aux upload (the GL uploads the whole aux textures per span) from
    // this slot's staging, then the barrier that makes the copies and the
    // engines' OutputTex writes visible to the final-pass sampler.
    if (aux_usage_mask_) {
        uint8_t* staging = static_cast<uint8_t*>(aux_staging_cpu_[slot_]);
        if ((aux_usage_mask_ & (1 << 0)) && (vramcap == -1)) {
            std::memcpy(staging, aux_input_[0].get(), 256 * 256 * 2);
            DkImageView v;
            dkImageViewDefaults(&v, &aux_vram_);
            const DkCopyBuf src{dkMemBlockGetGpuAddr(aux_staging_[slot_]), 0, 0};
            const DkImageRect rect{0, 0, 0, 256, 256, 1};
            dkCmdBufCopyBufferToImage(cmd, &src, &v, &rect, 0);
        }
        if (aux_usage_mask_ & (1 << 1)) {
            std::memcpy(staging + 256 * 256 * 2, aux_input_[1].get(), 256 * 192 * 2);
            DkImageView v;
            dkImageViewDefaults(&v, &aux_fifo_);
            const DkCopyBuf src{dkMemBlockGetGpuAddr(aux_staging_[slot_]) + 256 * 256 * 2, 0, 0};
            const DkImageRect rect{0, 0, 0, 256, 192, 1};
            dkCmdBufCopyBufferToImage(cmd, &src, &v, &rect, 0);
        }
    }
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);

    // (uniform buffers must start on DK_UNIFORM_BUF_ALIGNMENT)
    DkGpuAddr cfg = bump_alloc(align_up((uint32_t)sizeof(DekoFinalPassConfig), DK_UNIFORM_BUF_ALIGNMENT),
                               DK_UNIFORM_BUF_ALIGNMENT);
    if (!cfg) return;
    std::memcpy(bump_cpu(cfg), &final_pass_config_, sizeof(final_pass_config_));

    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, kPDescCount);
    dkCmdBufBindSamplerDescriptorSet(cmd, smp_desc_, 1);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kFinalMainA,
                        dkMakeTextureHandle(0, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kFinalMainB,
                        dkMakeTextureHandle(1, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kFinalAuxVRAM,
                        dkMakeTextureHandle(2, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kFinalAuxFIFO,
                        dkMakeTextureHandle(3, 0));
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kFinalPassConfig, cfg,
                              sizeof(DekoFinalPassConfig));
    bind_final_pass_state();
    shaders_->BindProgram(cmd, DekoShaderId::FullscreenVS, DekoShaderId::FinalFS);
    dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
}

// ---------------------------------------------------------------------------
// VBlank / readback / capture
// ---------------------------------------------------------------------------

void DekoRenderer::VBlank() {
    if (!ready_) return;
    // opt17: vb_record runs from here to just before the slot fence wait at the prime below;
    // vb_slotwait covers that wait plus the prime (Clear/AddMemory).
    const uint64_t g_vb_t0 = gpu2d_split_ ? ntr::ftclock::now() : 0;
    if (gpu2d_split_) g2d_frames_++;
    // Slice 1 crash instrument: VBlank entry marker (frames 1-120).
    // frame_ counts completed frames, so the frame being submitted is
    // frame_+1 (matching the engines' diag_frame_). The log's last line
    // pins the exact crash frame.
    if (g_deko_diag && frame_ + 1 <= 120) {
        std::fprintf(stderr, "[diag] VBlank entry frame %llu\n",
                     (unsigned long long)(frame_ + 1));
        std::fflush(stderr);
    }
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t s = slot_;
    DkCmdBuf cmd = cmd_[s];
    // Slice 1 discriminator instrument: the frame being submitted is
    // frame_+1; the [diag] markers below are gated to frames 1-120 (the
    // crash is in frames 2-59, so the window covers it). If the single-slot
    // build still crashes, the last marker pins the crash to a sub-region.
    const uint64_t f = frame_ + 1;
    const bool diag_window = g_deko_diag && (f <= 120);
    const bool diag_60 = g_deko_diag && (diag_window || (f % 60) == 0);

    // opt16: arm the timestamp blocks on first use (the capture_rb_mem_ lazy pattern:
    // CpuCached|GpuUncached, created when the instrument is first armed, not at Init).
    if (render_split_ && !ts_mem_[0] && !rs_ts_failed_) {
        if (!make_ts_blocks()) {
            rs_ts_failed_ = true;
            render_split_ = false;
            spike_log("render-split: timestamp block allocation failed; instrument off");
        }
    }
    RecordTimestampProbe(3);  // opt16: T3, VBlank head (first command recorded in VBlank)
    Rend2D_A->VBlank();
    Rend2D_B->VBlank();
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu engines done\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }

    render_screen(last_line_, 192);
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu composite done\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }

    if (GPU.CaptureEnable) do_capture(last_cap_line_, 192);
    RecordTimestampProbe(4);  // opt16: T4, post-composite (the opt15 fence_render_ point)

    last_line_ = 0;
    last_cap_line_ = 0;

    // Readback: both RTs into this slot's staging buffers.
    dkCmdBufBarrier(cmd, DkBarrier_Full, 0);
    for (int screen = 0; screen < 2; screen++) {
        DkImageView v;
        dkImageViewDefaults(&v, &rt_[screen]);
        const DkImageRect rect{0, 0, 0, screen_w(), screen_h(), 1};
        const DkCopyBuf dst{dkMemBlockGetGpuAddr(staging_[s][screen]), 0, 0};
        dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
    }
    // Black-screen instrument: on the dump frames, also read back both 2D
    // engines' composited outputs (OutputTex A/B, RGBA8_Uint, DS 6-bit
    // values << 2), so the dump shows whether the engines or the final
    // pass lose the picture.
    const bool dump_frame = g_deko_diag && (f == 60 || f == 600 || f == 1800 || f == 3000);
    if (dump_frame && rend2d_a_ && rend2d_b_) {
        rend2d_a_->dump_record();
        rend2d_b_->dump_record();
        if (!dump_mem_) dump_mem_ = make_memblock(3 * frame_bytes(),
                                                  DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached);
        if (dump_mem_) {
            const DkImage outs[3] = {rend2d_a_->output_image(), rend2d_b_->output_image(), *rend3d_->image()};
            for (int e = 0; e < 3; e++) {
                DkImageView v;
                dkImageViewDefaults(&v, &outs[e]);
                const DkImageRect rect{0, 0, 0, screen_w(), screen_h(), 1};
                const DkCopyBuf dst{dkMemBlockGetGpuAddr(dump_mem_) + e * frame_bytes(), 0, 0};
                dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
            }
        }
    }
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu readback done\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }

    // The next frame can be submitted while this one is still running and
    // draws to the same targets: keep the readback copies ahead of it.
    dkCmdBufBarrier(cmd, DkBarrier_Full, 0);
    RecordTimestampProbe(5);  // opt16: T5, end (after the readback copies)
    dkCmdBufSignalFence(cmd, &fence_[s], true);
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu fence signaled\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }
    dkQueueSubmitCommands(queue_, dkCmdBufFinishList(cmd));
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu submitted\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }
    dkQueueFlush(queue_);
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu flushed\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }
    fenced_[s] = true;
    last_slot_ = s;
    frame_++;
    // opt16: remember this frame's instrument metadata; the fold happens at the next
    // prime, after that slot's fence is waited (see rs_fold).
    if (render_split_ && ts_mem_[s]) {
        rs_pending_[s] = true;
        rs_frame_partials_[s] = rs_partials_frame_;
        rs_frame_syncs_[s] = capture_syncs_ - rs_syncs_submit_;
        rs_frame_no3d_[s] = !rs_3d_frame_;
    }
    rs_syncs_submit_ = capture_syncs_;
    rs_partials_frame_ = 0;
    rs_3d_frame_ = false;

    // The dump below reads this frame's staging on the CPU, so it has to be
    // finished; every other frame is waited for in GetFramebuffers.
    if (dump_frame) dkFenceWait(&fence_[s], -1);
    // Staging used by the frame just finished (bytes): frames 1-120, then
    // every 60th, so a busy frame's size shows before it can overflow.
    if (diag_60) {
        std::fprintf(stderr, "[diag] VBlank frame %llu staging used: 2D-A %u 2D-B %u (of %u) parent %u (of %u)\n",
                     (unsigned long long)f, rend2d_a_ ? rend2d_a_->bump_used() : 0u,
                     rend2d_b_ ? rend2d_b_->bump_used() : 0u, DekoRenderer2D::bump_capacity(),
                     bump_epoch_ == gpu_epoch_ ? bump_off_ : 0u, kParentBumpSize);
        std::fflush(stderr);
    }
    // Black-screen instrument: the registers the final pass uses, every
    // 60th frame (frames 1-5 too).
    if (g_deko_diag && (f <= 5 || (f % 60) == 0)) {
        std::fprintf(stderr, "[diag] VBlank frame %llu final: ScreensEnabled=%d DispCntA=0x%08x DispCntB=0x%08x MBrightA=0x%04x MBrightB=0x%04x ScreenSwap=%d aux=0x%x\n",
                     (unsigned long long)f, int(GPU.ScreensEnabled), dispcnt_a_, dispcnt_b_,
                     unsigned(master_brightness_a_), unsigned(master_brightness_b_),
                     int(GPU.ScreenSwap), aux_usage_mask_);
        std::fflush(stderr);
    }
    if (dump_frame && dump_mem_) {
        dkMemBlockFlushCpuCache(dump_mem_, 0, 3 * frame_bytes());
        dkMemBlockFlushCpuCache(staging_[s][0], 0, frame_bytes());
        dkMemBlockFlushCpuCache(staging_[s][1], 0, frame_bytes());
        mkdir("sdmc:/switch/ph-recomp/diag", 0777);
        const uint8_t* dump = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(dump_mem_));
        const void* bufs[5] = {staging_cpu_[s][0], staging_cpu_[s][1], dump, dump + frame_bytes(), dump + 2 * frame_bytes()};
        const char* names[5] = {"top", "bottom", "outA", "outB", "out3D"};
        for (int i = 0; i < 5; i++) {
            char path[96];
            std::snprintf(path, sizeof path, "sdmc:/switch/ph-recomp/diag/f%llu-%s.rgba",
                          (unsigned long long)f, names[i]);
            if (FILE* fp = std::fopen(path, "wb")) {
                std::fwrite(bufs[i], 1, frame_bytes(), fp);
                std::fclose(fp);
            }
        }
        if (rend2d_a_) rend2d_a_->dump_write((unsigned long long)f);
        if (rend2d_b_) rend2d_b_->dump_write((unsigned long long)f);
        std::fprintf(stderr, "[diag] VBlank frame %llu dumped top/bottom/outA/outB/out3D (%ux%u RGBA, %u B each) to sdmc:/switch/ph-recomp/diag\n",
                     (unsigned long long)f, screen_w(), screen_h(), frame_bytes());
        std::fflush(stderr);
    }
    // Queue error state (a faulted queue still lets fence waits end, so a
    // passed fence does not prove the GPU work finished cleanly). This
    // frame may still be running, so a fault can show a frame or two late.
    if (diag_60) {
        std::fprintf(stderr, "[diag] VBlank frame %llu queue error state: %d\n",
                     (unsigned long long)f, dkQueueIsInErrorState(queue_) ? 1 : 0);
        std::fflush(stderr);
    }
    // Record the next frame into the other slot. Its cmdbuf, bumps, aux
    // staging and scanline UBOs were last used two frames ago; wait for that
    // frame's fence before reusing them. The bumps reset on gpu_epoch_.
    const uint32_t next = s ^ 1;
    const uint64_t g_vb_t1 = gpu2d_split_ ? ntr::ftclock::now() : 0;
    if (gpu2d_split_) g2d_ticks_[G2D_VBREC] += g_vb_t1 - g_vb_t0;
    if (fenced_[next]) {
        dkFenceWait(&fence_[next], -1);
        fenced_[next] = false;
    }
    slot_ = next;
    gpu_epoch_++;
    // opt16: the frame that last used this slot finished with the fence wait above;
    // fold its timestamps before the primed stream overwrites its block.
    if (rs_pending_[next]) rs_fold(next);
    dkCmdBufClear(cmd_[slot_]);
    dkCmdBufAddMemory(cmd_[slot_], cmdmem_[slot_], 0, kCmdBufSize - kCmdSlack);
    if (gpu2d_split_) g2d_ticks_[G2D_SLOTWAIT] += ntr::ftclock::now() - g_vb_t1;
    RecordTimestampProbe(0);  // opt16: T0, head of the primed frame's stream
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu next slot %u primed\n",
                     (unsigned long long)f, slot_);
        std::fflush(stderr);
    }

    const auto t1 = std::chrono::steady_clock::now();
    vblank_s_ += std::chrono::duration<double>(t1 - t0).count();
    vblank_n_++;
    if (vblank_n_ >= 60) {
        spike_log("vblank submit avg %.3f ms, framebuffer wait avg %.3f ms over %llu frames",
                  vblank_s_ / static_cast<double>(vblank_n_) * 1000.0,
                  wait_s_ / static_cast<double>(vblank_n_) * 1000.0,
                  static_cast<unsigned long long>(vblank_n_));
        if (capture_spans_ || capture_syncs_)
            spike_log("capture: %llu spans, %llu VRAM syncs since boot",
                      (unsigned long long)capture_spans_, (unsigned long long)capture_syncs_);
        if (rs_frames_ || rs_xcl_ || rs_bad_) {
            const double rn = rs_frames_ ? static_cast<double>(rs_frames_) : 1.0;
            spike_log("render-split: gpu frame-work %.2f ms (3d %.2f, residual-2d %.2f) final-span %.2f copies %.3f idle-gap %.2f over %llu frames (clean %llu, capture-xcl %llu)",
                      rs_work_s_ / rn, rs_3d_s_ / rn, (rs_work_s_ - rs_3d_s_) / rn, rs_span_s_ / rn,
                      rs_copy_s_ / rn, rs_idle_s_ / rn, (unsigned long long)rs_frames_,
                      (unsigned long long)rs_clean_, (unsigned long long)rs_xcl_);
            if (rs_clean_ && rs_clean_ != rs_frames_) {
                const double cn = static_cast<double>(rs_clean_);
                spike_log("render-split clean: gpu frame-work %.2f ms (3d %.2f, residual-2d %.2f) final-span %.2f copies %.3f idle-gap %.2f over %llu frames",
                          rs_cwork_s_ / cn, rs_c3d_s_ / cn, (rs_cwork_s_ - rs_c3d_s_) / cn,
                          rs_cspan_s_ / cn, rs_ccopy_s_ / cn, rs_cidle_s_ / cn,
                          (unsigned long long)rs_clean_);
            }
            if (rs_bad_)
                spike_log("render-split: %llu frames dropped (non-monotonic timestamps)",
                          (unsigned long long)rs_bad_);
            rs_work_s_ = rs_3d_s_ = rs_span_s_ = rs_copy_s_ = rs_idle_s_ = 0;
            rs_cwork_s_ = rs_c3d_s_ = rs_cspan_s_ = rs_ccopy_s_ = rs_cidle_s_ = 0;
            rs_frames_ = rs_clean_ = rs_xcl_ = rs_bad_ = rs_no3d_ = 0;
        }
        wait_s_ = 0;
        vblank_s_ = 0;
        vblank_n_ = 0;
    }
}

// ---------------------------------------------------------------------------
// opt16 render-split instrument: in-stream GPU timestamp probes. Six probes
// per frame in the slot's own stream (execution is in-order on the one queue,
// so the deltas are GPU execution times): T0 stream head (recorded at the
// prime), T1/T2 around the 3D render, T3 VBlank head, T4 post-composite,
// T5 after the readback copies. Buckets: frame work T3-T0, 3D T2-T1, final
// composite span T4-T3, copies T5-T4, residual-2D = frame work - 3D, queue
// idle gap T0(N) - T5(N-1).
// ---------------------------------------------------------------------------

void DekoRenderer::RecordTimestampProbe(int k) {
    if (!render_split_ || !ts_mem_[slot_]) return;
    if (k == 1) rs_3d_frame_ = true;
    dkCmdBufReportCounter(cmd_[slot_], DkCounter_Timestamp,
                          dkMemBlockGetGpuAddr(ts_mem_[slot_]) + 16u * uint32_t(k));
}

// opt17: the Start3DRendering bracket (deko_renderer.hpp) routes through here so r3d_record
// times Rend3D->RenderFrame() without a clock read when the split is off.
void DekoRenderer::render_3d_frame() {
    if (!gpu2d_split_) {
        Rend3D->RenderFrame();
        return;
    }
    const uint64_t g_t0 = ntr::ftclock::now();
    Rend3D->RenderFrame();
    g2d_ticks_[G2D_3D] += ntr::ftclock::now() - g_t0;
}

DekoRenderer::G2dSplit DekoRenderer::take_gpu2d_split() {
    G2dSplit out;
    for (int i = 0; i < G2D_COUNT; i++) {
        out.ticks[i] = g2d_ticks_[i];
        g2d_ticks_[i] = 0;
    }
    out.cap_calls = g2d_cap_calls_;
    g2d_cap_calls_ = 0;
    out.frames = g2d_frames_;
    g2d_frames_ = 0;
    return out;
}

bool DekoRenderer::make_ts_blocks() {
    for (int s = 0; s < 2; s++) {
        if (ts_mem_[s]) continue;
        ts_mem_[s] = make_memblock(8 * 16,
                                   DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached);
        if (!ts_mem_[s]) return false;
        ts_cpu_[s] = static_cast<const uint64_t*>(dkMemBlockGetCpuAddr(ts_mem_[s]));
    }
    return true;
}

void DekoRenderer::rs_fold(int s) {
    rs_pending_[s] = false;
    // A capture sync submitted this frame's stream in two segments: the
    // single-stream timestamp arithmetic does not hold. Counted, excluded.
    if (rs_frame_syncs_[s] > 0) {
        rs_xcl_++;
        return;
    }
    dkMemBlockFlushCpuCache(ts_mem_[s], 0, 8 * 16);
    const uint64_t* tp = ts_cpu_[s];
    // (opt17: each report is a 16-byte record, counter value at +0 and the timestamp at +8,
    // so timestamp k lives at ts_cpu_[s][2*k + 1]; the buckets below keep their form.)
    const uint64_t t[8] = {tp[1], tp[3], tp[5], tp[7], tp[9], tp[11], tp[13], tp[15]};
    const bool no3d = rs_frame_no3d_[s];
    // Without a 3D bracket, T1/T2 hold a stale frame's values: check the
    // chain that was actually recorded this frame.
    const bool mono = no3d ? (t[0] <= t[3] && t[3] <= t[4] && t[4] <= t[5])
                           : (t[0] <= t[1] && t[1] <= t[2] && t[2] <= t[3] && t[3] <= t[4] &&
                              t[4] <= t[5]);
    if (!mono) {
        rs_bad_++;
        return;
    }
    const double work = static_cast<double>(dkTimestampToNs(t[3] - t[0])) / 1e6;
    const double r3d = no3d ? 0.0 : static_cast<double>(dkTimestampToNs(t[2] - t[1])) / 1e6;
    const double span = static_cast<double>(dkTimestampToNs(t[4] - t[3])) / 1e6;
    const double copy = static_cast<double>(dkTimestampToNs(t[5] - t[4])) / 1e6;
    const double idle = (rs_prev_t5_ok_ && t[0] >= rs_prev_t5_)
                            ? static_cast<double>(dkTimestampToNs(t[0] - rs_prev_t5_)) / 1e6
                            : 0.0;
    rs_prev_t5_ = t[5];
    rs_prev_t5_ok_ = true;
    rs_work_s_ += work;
    rs_3d_s_ += r3d;
    rs_span_s_ += span;
    rs_copy_s_ += copy;
    rs_idle_s_ += idle;
    rs_frames_++;
    if (no3d) rs_no3d_++;
    if (rs_frame_partials_[s] == 0) {
        rs_cwork_s_ += work;
        rs_c3d_s_ += r3d;
        rs_cspan_s_ += span;
        rs_ccopy_s_ += copy;
        rs_cidle_s_ += idle;
        rs_clean_++;
    }
}

void DekoRenderer::VBlankEnd() {
    // GL verbatim. (The core never calls this at pin 906e9eb, so the mask
    // is sticky in practice — the same as the GL: once a display mode uses
    // the aux textures, the upload runs for every later span.)
    aux_usage_mask_ = 0;
}

void DekoRenderer::AllocCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len) {
    if (!alloc_capture_logged_) {
        alloc_capture_logged_ = true;
        spike_log("first AllocCapture (bank %u start %u size %u)", bank, start, len);
    }
    if (rend2d_a_) rend2d_a_->MarkCaptureDirty();
    if (rend2d_b_) rend2d_b_->MarkCaptureDirty();
}

// GLRenderer::DoCapture at 1x: draw lines [ystart, yend) of the capture into
// its block. Recorded in this frame's command buffer after the composite.
void DekoRenderer::do_capture(int ystart, int yend) {
    if (!ready_ || !shaders_->Compiled(DekoShaderId::FullscreenVS) ||
        !shaders_->Compiled(DekoShaderId::CaptureFS))
        return;
    const uint32_t dispcnt = dispcnt_a_;
    const uint32_t capcnt = capture_cnt_;
    const uint32_t dispmode = (dispcnt >> 16) & 0x3;
    const uint32_t srcA = (capcnt >> 24) & 0x1;
    const uint32_t srcB = (capcnt >> 25) & 0x1;
    const uint32_t srcBblock = (dispcnt >> 18) & 0x3;
    const uint32_t srcBoffset = (dispmode == 2) ? 0 : ((capcnt >> 26) & 0x3);
    const uint32_t dstblock = (capcnt >> 16) & 0x3;
    const uint32_t dstoffset = (capcnt >> 18) & 0x3;
    const uint32_t capsize = (capcnt >> 20) & 0x3;
    const uint32_t dstmode = (capcnt >> 29) & 0x3;
    const uint32_t eva = std::min(capcnt & 0x1F, 16u);
    const uint32_t evb = std::min((capcnt >> 8) & 0x1F, 16u);

    const int dstwidth = capsize == 0 ? 128 : 256;
    const int dstheight = capsize == 0 ? 128 : 64 * (int)capsize;
    const int bufheight = capsize == 0 ? 128 : 256;
    if (ystart >= dstheight) return;
    if (yend > dstheight) yend = dstheight;
    if (ystart >= yend) return;

    DkCmdBuf cmd = cmd_[slot_];
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);

    // Source B: VRAM/FIFO as uploaded for the final pass, or the capture
    // that VRAM bank holds (copied first if it is the bank being written).
    const bool useSrcB = (dstmode == 1) || (dstmode == 2 && evb > 0);
    int bkind = 0, blayer = 0;
    uint32_t capdesc = kPDescCap256;
    if (useSrcB && srcB == 0 && aux0_vram_cap_ != -1) {
        bkind = 1;
        if (dstblock == srcBblock) {
            DkImageView from, to;
            dkImageViewDefaults(&from, &cap256_);
            dkImageViewDefaults(&to, &capcopy_);
            const int y1 = (int)srcBoffset * 64 + yend;
            for (int r = (int)srcBoffset * 64 + ystart; r < y1;) {
                const int row = r & 255;
                const int n = std::min(y1 - r, 256 - row);
                const DkImageRect sr{0, (uint32_t)row, srcBblock, 256, (uint32_t)n, 1};
                const DkImageRect dr{0, (uint32_t)row, 0, 256, (uint32_t)n, 1};
                dkCmdBufCopyImage(cmd, &from, &sr, &to, &dr, 0);
                r += n;
            }
            dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
            capdesc = kPDescCapCopy;
        } else {
            blayer = (int)srcBblock;
        }
    }

    struct {
        int32_t dst[4], lines[4], srcb[4], misc[4];
        int32_t srca_off[48][4];
    } cfg = {};
    cfg.dst[0] = dstwidth;
    cfg.dst[1] = bufheight;
    cfg.dst[2] = capsize == 0 ? 0 : (int)dstoffset * 64;
    cfg.dst[3] = bufheight;
    cfg.lines[0] = ystart;
    cfg.lines[1] = yend;
    cfg.lines[2] = (int)srcA;
    cfg.lines[3] = (int)dstmode;
    cfg.srcb[0] = bkind;
    cfg.srcb[1] = blayer;
    cfg.srcb[2] = srcB == 0 ? 64 * (int)srcBoffset : 0;
    cfg.srcb[3] = (int)eva;
    cfg.misc[0] = (int)evb;
    cfg.misc[1] = (int)scale_;  // the captures stay at the DS's size: source A is read at scale (one sample a pixel)
    for (int i = 0; i < 192; i++) cfg.srca_off[i >> 2][i & 3] = capture_srca_off_[i];
    const uint32_t cfg_size = align_up((uint32_t)sizeof(cfg), DK_UNIFORM_BUF_ALIGNMENT);
    const DkGpuAddr cfg_gpu = bump_alloc(cfg_size, DK_UNIFORM_BUF_ALIGNMENT);
    if (!cfg_gpu) return;
    std::memcpy(bump_cpu(cfg_gpu), &cfg, sizeof(cfg));

    DkImageView rt;
    dkImageViewDefaults(&rt, capsize == 0 ? &cap128_ : &cap256_);
    rt.layerOffset = (uint16_t)(capsize == 0 ? ((dstblock << 2) | dstoffset) : dstblock);
    rt.layerCount = 1;
    const DkImageView* targets[1] = {&rt};
    dkCmdBufBindRenderTargets(cmd, targets, 1, nullptr);
    const DkViewport vp{0, 0, (float)dstwidth, (float)bufheight, 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    const DkScissor sc{0, 0, (uint32_t)dstwidth, (uint32_t)bufheight};
    dkCmdBufSetScissors(cmd, 0, &sc, 1);
    bind_final_pass_state();  // no blending, no depth, all channels written

    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, kPDescCount);
    dkCmdBufBindSamplerDescriptorSet(cmd, smp_desc_, 1);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCaptureSrcA,
                        dkMakeTextureHandle(srcA ? kPDesc3D : kPDescOutA, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCaptureSrcB,
                        dkMakeTextureHandle(srcB ? kPDescAuxFIFO : kPDescAuxVRAM, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, deko_tex::kCaptureSrcBCap, dkMakeTextureHandle(capdesc, 0));
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, deko_ub::kCaptureConfig, cfg_gpu, cfg_size);
    shaders_->BindProgram(cmd, DekoShaderId::FullscreenVS, DekoShaderId::CaptureFS);
    dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    // The engines and the next captures sample it.
    dkCmdBufBarrier(cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);

    capture_spans_++;
    if (capture_logged_ < 4) {
        capture_logged_++;
        spike_log("capture lines %d-%d: CaptureCnt %08x (bank %u block %u size %u mode %u, A=%s, B=%s%s) DispCntA %08x",
                  ystart, yend, capcnt, dstblock, dstoffset, capsize, dstmode, srcA ? "3D" : "2D",
                  srcB ? "FIFO" : "VRAM", bkind ? " capture" : "", dispcnt);
    }
}

// GLRenderer::SyncVRAMCapture: something reads a capture through VRAM, so
// copy it back. This waits for the GPU (what the GL's glReadPixels does).
void DekoRenderer::SyncVRAMCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len,
                                   bool complete) {
    (void)complete;
    if (!ready_ || bank >= 4) return;
    // opt17: cap_sync times the whole call (WaitIdle + CPU convert), wherever it is invoked from.
    const uint64_t g_cap_t0 = gpu2d_split_ ? ntr::ftclock::now() : 0;
    if (!capture_rb_mem_) {
        capture_rb_mem_ = make_memblock(256 * 256 * 4, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached);
        if (!capture_rb_mem_) return;
    }
    if (gpu2d_split_) g2d_cap_calls_++;
    capture_syncs_++;
    if (capture_syncs_ <= 3 || capture_syncs_ == 100 || capture_syncs_ == 1000)
        spike_log("VRAM sync %llu of a capture (bank %u start %u size %u) — waits for the GPU",
                  (unsigned long long)capture_syncs_, bank, start, len);
    const bool small = (len == 0);
    const uint32_t w = small ? 128 : 256;
    DkCmdBuf cmd = cmd_[slot_];
    dkCmdBufBarrier(cmd, DkBarrier_Full, 0);
    DkImageView v;
    dkImageViewDefaults(&v, small ? &cap128_ : &cap256_);
    const DkImageRect rect{0, 0, small ? ((bank << 2) | start) : bank, w, w, 1};
    const DkCopyBuf dst{dkMemBlockGetGpuAddr(capture_rb_mem_), 0, 0};
    dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
    dkQueueSubmitCommands(queue_, dkCmdBufFinishList(cmd));
    dkQueueWaitIdle(queue_);
    dkMemBlockFlushCpuCache(capture_rb_mem_, 0, w * w * 4);

    const uint8_t* px = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(capture_rb_mem_));
    uint8_t* vram = GPU.VRAM[bank];
    auto convert_rows = [&](uint32_t row0, uint32_t rows, uint8_t* out) {
        for (uint32_t y = row0; y < row0 + rows; y++) {
            for (uint32_t x = 0; x < w; x++) {
                const uint8_t* p = px + (y * w + x) * 4;
                const uint16_t c = (uint16_t)((p[0] >> 3) | ((p[1] >> 3) << 5) | ((p[2] >> 3) << 10) |
                                              (p[3] ? 0x8000 : 0));
                std::memcpy(out + ((y - row0) * w + x) * 2, &c, 2);
            }
        }
    };
    if (small) {
        convert_rows(0, 128, &vram[start * 64 * 512]);
        for (uint32_t j = start * 64; j < (start + 1) * 64; j++) GPU.VRAMDirty[bank][j] = true;
    } else {
        uint32_t pos = start;
        for (uint32_t i = 0; i < len;) {
            uint32_t end = pos + len;
            if (end > 4) end = 4;
            convert_rows(pos * 64, (end - pos) * 64, &vram[pos * 64 * 512]);
            for (uint32_t j = pos * 64; j < end * 64; j++) GPU.VRAMDirty[bank][j] = true;
            i += (end - pos);
            pos += (end - pos);
            pos &= 3;
        }
    }
    if (gpu2d_split_) g2d_ticks_[G2D_CAPSYNC] += ntr::ftclock::now() - g_cap_t0;
}

bool DekoRenderer::GetFramebuffers(void** top, void** bottom) {
    if (!ready_) return false;
    // Slice 1 discriminator instrument: GetFramebuffers entry marker
    // (frames 1-120). frame_ counts completed frames, so this is the frame
    // whose GPU work just completed. The crash is in the VBlank ->
    // GetFramebuffers region on frame 2, so the entry/return pair brackets
    // it; the log's last line pins the exact crash frame.
    if (g_deko_diag && frame_ >= 1 && frame_ <= 120) {
        std::fprintf(stderr, "[diag] GetFramebuffers entry frame %llu\n",
                     (unsigned long long)frame_);
        std::fflush(stderr);
    }
    // Wait on the most recently submitted frame's fence, flush the CPU
    // cache, return that frame's staging pointers.
    // (opt12, the staging gate: with the presenter thread on, the game thread does neither — the
    // presenter waits this frame's fence itself (WaitPresentSlot, before it reads the pointers), so
    // emulation of the next frame starts while the GPU finishes this one. deko_diag still waits
    // here: its pixel scan below reads the staging on this thread.)
    if (!present_thread_ || g_deko_diag) {
        const auto w0 = std::chrono::steady_clock::now();
        dkFenceWait(&fence_[last_slot_], -1);
        wait_s_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
        dkMemBlockFlushCpuCache(staging_[last_slot_][0], 0, frame_bytes());
        dkMemBlockFlushCpuCache(staging_[last_slot_][1], 0, frame_bytes());
    }
    *top = staging_cpu_[last_slot_][0];
    *bottom = staging_cpu_[last_slot_][1];
    // Black-screen instrument: what the frontend is handed, frames 1-5 and
    // every 60th. nonblack = pixels with any RGB bit set; or = OR of every
    // pixel; mid = the pixel at (128, 96); hash = FNV-1a over the frame.
    if (g_deko_diag && (frame_ <= 5 || (frame_ % 60) == 0)) {
        for (int screen = 0; screen < 2; screen++) {
            const uint32_t* px = static_cast<const uint32_t*>(staging_cpu_[last_slot_][screen]);
            uint32_t nonblack = 0, orv = 0;
            uint64_t h = 1469598103934665603ull;
            for (uint32_t i = 0; i < screen_w() * screen_h(); i++) {
                const uint32_t p = px[i];
                if (p & 0x00FFFFFFu) nonblack++;
                orv |= p;
                h = (h ^ p) * 1099511628211ull;
            }
            std::fprintf(stderr, "[diag] fb frame %llu %s nonblack %u or %08x mid %08x hash %016llx\n",
                         (unsigned long long)frame_, screen ? "bottom" : "top", nonblack, orv,
                         px[(screen_h() / 2) * screen_w() + screen_w() / 2], (unsigned long long)h);
        }
        std::fflush(stderr);
    }
    // Slice 1 crash instrument: GetFramebuffers return marker (frames
    // 1-120). frame_ counts completed frames, so this is the frame whose
    // GPU work just completed. The log's last line pins the exact crash
    // frame.
    if (g_deko_diag && frame_ >= 1 && frame_ <= 120) {
        std::fprintf(stderr, "[diag] GetFramebuffers return frame %llu\n",
                     (unsigned long long)frame_);
        std::fflush(stderr);
    }
    return true;
}

// opt12: the presenter thread's half of the GetFramebuffers gate (see there). Waits only the handed
// slot's fence (fence_[] is stable member storage: a fence's address is baked into the submitted
// command list), then flushes that slot's staging caches. The wait is charged to wait_s_, so the
// VBlank log's "framebuffer wait avg" keeps measuring it — now on the presenter thread.
void DekoRenderer::WaitPresentSlot(int slot) {
    if (!ready_ || slot < 0 || slot > 1) return;
    const auto w0 = std::chrono::steady_clock::now();
    dkFenceWait(&fence_[slot], -1);
    wait_s_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
    dkMemBlockFlushCpuCache(staging_[slot][0], 0, frame_bytes());
    dkMemBlockFlushCpuCache(staging_[slot][1], 0, frame_bytes());
}

bool DekoRenderer::NeedsShaderCompile() {
    return shaders_ ? shaders_->NeedsShaderCompile() : false;
}

void DekoRenderer::ShaderCompileStep(int& current, int& count) {
    if (shaders_) shaders_->ShaderCompileStep(current, count);
}
