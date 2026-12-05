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

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

DekoRenderer::DekoRenderer(melonDS::NDS& nds) : melonDS::Renderer(nds.GPU) {
    // The CPU-side aux input buffers (GLRenderer::AuxInputBuffer): [0] VRAM
    // 256x256, [1] FIFO 256x192. Value-initialised (zeroed).
    aux_input_[0] = std::make_unique<uint16_t[]>(256 * 256);
    aux_input_[1] = std::make_unique<uint16_t[]>(256 * 192);

    // The engines are owned by the base as unique_ptr<Renderer2D>; the
    // typed raw pointers below are non-owning aliases, null after
    // cleanup() destroys the engines. Rend3D stays null in Slice 1 — the
    // 3D layer shows the black3d texture; the 3D hooks are no-ops.
    auto a = std::make_unique<DekoRenderer2D>(GPU.GPU2D_A, *this);
    auto b = std::make_unique<DekoRenderer2D>(GPU.GPU2D_B, *this);
    rend2d_a_ = a.get();
    rend2d_b_ = b.get();
    Rend2D_A = std::move(a);
    Rend2D_B = std::move(b);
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
        cmdmem_[s] = make_memblock(kCmdSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!cmdmem_[s]) {
            spike_log("cmdmem alloc failed (slot %d)", s);
            return false;
        }
    }

    // Descriptor memory: 4 image + 1 sampler descriptors (4 bytes each).
    desc_mem_ = make_memblock(5 * sizeof(DkImageDescriptor),
                              DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!desc_mem_) {
        spike_log("desc mem alloc failed");
        return false;
    }
    img_desc_ = dkMemBlockGetGpuAddr(desc_mem_);
    smp_desc_ = img_desc_ + 4 * sizeof(DkImageDescriptor);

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
        if (!make_image(kWidth, kHeight, DkImageFormat_RGBA8_Unorm,
                        DkImageFlags_UsageRender | DkImageFlags_HwCompression,
                        &rt_[screen], &rt_mem_[screen])) {
            spike_log("render target %d alloc failed", screen);
            return false;
        }
    }

    // Readback staging: 2 frames x 2 screens, CpuCached|GpuUncached.
    for (int s = 0; s < 2; s++) {
        for (int screen = 0; screen < 2; screen++) {
            staging_[s][screen] = make_memblock(kFrameBytes,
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
    const DkImage* images[4] = {&out_a, &out_b, &aux_vram_, &aux_fifo_};
    for (int i = 0; i < 4; i++) {
        DkImageView v;
        dkImageViewDefaults(&v, images[i]);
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
    std::memcpy(cpu + 4 * sizeof(DkImageDescriptor), &sd, sizeof(sd));
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

bool DekoRenderer::Init() {
    std::fprintf(stderr, "[diag] DekoRenderer::Init entry\n");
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
        dkCmdBufAddMemory(cmd_[s], cmdmem_[s], 0, kCmdSize - kCmdSlack);
    }
    ready_ = true;
    frame_ = 0;
    slot_ = 0;
    last_slot_ = 0;
    vblank_s_ = 0;
    vblank_n_ = 0;
    spike_log("ready (Slice 1: 2D engines + final composite + readback)");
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
    // Rend3D is null in Slice 1 (the GL calls Rend3D->Reset() here; do not).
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
    // 1x only in Phase 1 (the spike logged once when asked for anything
    // else); the scale decision comes from Phase 2 measurement.
    if (settings.ScaleFactor != 1) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            spike_log("DekoRenderer is 1x only in Phase 1 (requested scale %u)",
                      settings.ScaleFactor);
        }
    }
}

void DekoRenderer::cleanup() {
    if (!device_ && !queue_) return;
    // DESTRUCTION ORDER (critical): the engines are owned by the base as
    // unique_ptr<Renderer2D> and would be destroyed AFTER this class's
    // members — so destroy them explicitly FIRST, while the device still
    // exists, or their destructors would call dkMemBlockDestroy on a dead
    // device.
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
        }
        for (int screen = 0; screen < 2; screen++) {
            if (rt_mem_[screen]) dkMemBlockDestroy(rt_mem_[screen]);
        }
        if (aux_vram_mem_) dkMemBlockDestroy(aux_vram_mem_);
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
    std::memset(rt_mem_, 0, sizeof(rt_mem_));
    aux_vram_mem_ = nullptr;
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
    Rend2D_A->DrawScanline(line);
    Rend2D_B->DrawScanline(line);

    if (need_render && (line > 0)) {
        render_screen(last_line_, line);
        last_line_ = line;
    }

    if (need_capture && (line > 0)) {
        // Slice 1: DoCapture is a no-op (capture is Slice 3). The span is
        // still consumed so LastCapLine tracks the GL's cursor.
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
}

void DekoRenderer::DrawSprites(melonDS::u32 line) {
    Rend2D_A->DrawSprites(line);
    Rend2D_B->DrawSprites(line);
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
    const DkViewport vp{0, 0, (float)kWidth, (float)kHeight, 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    const DkScissor sc{0, (uint32_t)ystart, kWidth, (uint32_t)(yend - ystart)};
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
    if (vramcap != -1 && !vramcap_logged_) {
        vramcap_logged_ = true;
        spike_log("VRAM-display source is a capture block (vramcap %d) — Slice 1 has no capture textures, using AuxInputTex",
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

    final_pass_config_.uScaleFactor = 1;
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

    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, 4);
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
    // Slice 1 crash instrument: VBlank entry marker (frames 1-120).
    // frame_ counts completed frames, so the frame being submitted is
    // frame_+1 (matching the engines' diag_frame_). The log's last line
    // pins the exact crash frame.
    if (frame_ + 1 <= 120) {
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
    const bool diag_window = (f <= 120);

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

    if (GPU.CaptureEnable) {
        // Slice 1: DoCapture is a no-op (capture is Slice 3).
        last_cap_line_ = 192;
    }

    last_line_ = 0;
    last_cap_line_ = 0;

    // Readback: both RTs into this slot's staging buffers.
    dkCmdBufBarrier(cmd, DkBarrier_Full, 0);
    for (int screen = 0; screen < 2; screen++) {
        DkImageView v;
        dkImageViewDefaults(&v, &rt_[screen]);
        const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
        const DkCopyBuf dst{dkMemBlockGetGpuAddr(staging_[s][screen]), 0, 0};
        dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
    }
    // Black-screen instrument: on the dump frames, also read back both 2D
    // engines' composited outputs (OutputTex A/B, RGBA8_Uint, DS 6-bit
    // values << 2), so the dump shows whether the engines or the final
    // pass lose the picture.
    const bool dump_frame = (f == 60 || f == 120 || f == 600 || f == 1800);
    if (dump_frame && rend2d_a_ && rend2d_b_) {
        rend2d_a_->dump_record();
        rend2d_b_->dump_record();
        if (!dump_mem_) dump_mem_ = make_memblock(2 * kFrameBytes,
                                                  DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached);
        if (dump_mem_) {
            const DkImage outs[2] = {rend2d_a_->output_image(), rend2d_b_->output_image()};
            for (int e = 0; e < 2; e++) {
                DkImageView v;
                dkImageViewDefaults(&v, &outs[e]);
                const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
                const DkCopyBuf dst{dkMemBlockGetGpuAddr(dump_mem_) + e * kFrameBytes, 0, 0};
                dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
            }
        }
    }
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu readback done\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }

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

    // DISCRIMINATOR TEST (Slice 1 crash, frame 2): single-slot mode — force
    // slot 0 always (the spike's serialize-per-frame pattern via the fence).
    // Frame 2 is the first frame ever to record into and submit from cmd_[1];
    // the two-cmdbuf / slot-1 first-use pattern is Slice-1-new and unproven
    // past frame 1. Staying on cmd_[0] tests whether that pattern is the
    // crash. Wait on the JUST-submitted slot's own fence, then Clear +
    // AddMemory cmd_[0] after its own fence signals. The fence wait also
    // serializes the per-slot resources (bump, aux staging, scanline UBOs):
    // the previous frame's GPU work is done before the next frame records
    // into slot 0 again. Revert: delete this block and restore the two-slot
    // block below it.
    dkFenceWait(&fence_[s], -1);
    fenced_[s] = false;
    // Staging used by the frame just finished (bytes): frames 1-120, then
    // every 60th, so a busy frame's size shows before it can overflow.
    if (diag_window || (f % 60) == 0) {
        std::fprintf(stderr, "[diag] VBlank frame %llu staging used: 2D-A %u 2D-B %u (of %u) parent %u (of %u)\n",
                     (unsigned long long)f, rend2d_a_ ? rend2d_a_->bump_used() : 0u,
                     rend2d_b_ ? rend2d_b_->bump_used() : 0u, DekoRenderer2D::bump_capacity(),
                     bump_epoch_ == gpu_epoch_ ? bump_off_ : 0u, kParentBumpSize);
        std::fflush(stderr);
    }
    // Black-screen instrument: the registers the final pass uses, every
    // 60th frame (frames 1-5 too).
    if (f <= 5 || (f % 60) == 0) {
        std::fprintf(stderr, "[diag] VBlank frame %llu final: ScreensEnabled=%d DispCntA=0x%08x DispCntB=0x%08x MBrightA=0x%04x MBrightB=0x%04x ScreenSwap=%d aux=0x%x\n",
                     (unsigned long long)f, int(GPU.ScreensEnabled), dispcnt_a_, dispcnt_b_,
                     unsigned(master_brightness_a_), unsigned(master_brightness_b_),
                     int(GPU.ScreenSwap), aux_usage_mask_);
        std::fflush(stderr);
    }
    if (dump_frame && dump_mem_) {
        dkMemBlockFlushCpuCache(dump_mem_, 0, 2 * kFrameBytes);
        dkMemBlockFlushCpuCache(staging_[s][0], 0, kFrameBytes);
        dkMemBlockFlushCpuCache(staging_[s][1], 0, kFrameBytes);
        mkdir("sdmc:/switch/ph-recomp/diag", 0777);
        const void* bufs[4] = {staging_cpu_[s][0], staging_cpu_[s][1], dkMemBlockGetCpuAddr(dump_mem_),
                               static_cast<uint8_t*>(dkMemBlockGetCpuAddr(dump_mem_)) + kFrameBytes};
        const char* names[4] = {"top", "bottom", "outA", "outB"};
        for (int i = 0; i < 4; i++) {
            char path[96];
            std::snprintf(path, sizeof path, "sdmc:/switch/ph-recomp/diag/f%llu-%s.rgba",
                          (unsigned long long)f, names[i]);
            if (FILE* fp = std::fopen(path, "wb")) {
                std::fwrite(bufs[i], 1, kFrameBytes, fp);
                std::fclose(fp);
            }
        }
        if (rend2d_a_) rend2d_a_->dump_write((unsigned long long)f);
        if (rend2d_b_) rend2d_b_->dump_write((unsigned long long)f);
        std::fprintf(stderr, "[diag] VBlank frame %llu dumped top/bottom/outA/outB (256x192 RGBA, %u B each) to sdmc:/switch/ph-recomp/diag\n",
                     (unsigned long long)f, kFrameBytes);
        std::fflush(stderr);
    }
    // The frame's GPU work is done: the per-frame staging may be reused.
    gpu_epoch_++;
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu fence waited\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }
    // Claude's debug-library discriminator: after the fence wait, log
    // whether the queue is in an error state. A faulted queue advances
    // its completion counter so waits end, so "fence waited" alone does
    // not prove the frame's GPU work finished cleanly.
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu queue error state: %d\n",
                     (unsigned long long)f, dkQueueIsInErrorState(queue_) ? 1 : 0);
        std::fflush(stderr);
    }
    // slot_ stays 0; do not advance.
    dkCmdBufClear(cmd_[0]);
    dkCmdBufAddMemory(cmd_[0], cmdmem_[0], 0, kCmdSize - kCmdSlack);
    if (diag_window) {
        std::fprintf(stderr, "[diag] VBlank frame %llu cmdbuf re-primed\n",
                     (unsigned long long)f);
        std::fflush(stderr);
    }

    // DISCRIMINATOR: two-slot path disabled (see the single-slot block
    // above). Revert by deleting that block and uncommenting this one.
    // The other slot's resources (bump, aux staging, scanline UBOs) are
    // reused by the next frame's recording; wait until its fence passes.
    // const uint32_t next = s ^ 1;
    // if (fenced_[next]) {
    //     dkFenceWait(&fence_[next], -1);
    //     fenced_[next] = false;
    // }
    // slot_ = next;
    // gpu_epoch_++;  (keep: the bumps reset on the epoch, not the slot)
    // dkCmdBufClear(cmd_[slot_]);
    // dkCmdBufAddMemory(cmd_[slot_], cmdmem_[slot_], 0, kCmdSize - kCmdSlack);

    const auto t1 = std::chrono::steady_clock::now();
    vblank_s_ += std::chrono::duration<double>(t1 - t0).count();
    vblank_n_++;
    if (vblank_n_ >= 60) {
        spike_log("vblank render+readback avg %.3f ms over %llu frames",
                  vblank_s_ / static_cast<double>(vblank_n_) * 1000.0,
                  static_cast<unsigned long long>(vblank_n_));
        vblank_s_ = 0;
        vblank_n_ = 0;
    }
}

void DekoRenderer::VBlankEnd() {
    // GL verbatim. (The core never calls this at pin 906e9eb, so the mask
    // is sticky in practice — the same as the GL: once a display mode uses
    // the aux textures, the upload runs for every later span.)
    aux_usage_mask_ = 0;
}

void DekoRenderer::AllocCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len) {
    // Slice 1: capture is Slice 3. A game using it is a gap — log loudly
    // once per boot so it is visible in stderr.log.
    if (!alloc_capture_logged_) {
        alloc_capture_logged_ = true;
        spike_log("AllocCapture called (bank %u start 0x%x len %u) — capture is Slice 3, ignored",
                  bank, start, len);
    }
    (void)bank;
    (void)start;
    (void)len;
}

void DekoRenderer::SyncVRAMCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len,
                                   bool complete) {
    // Slice 1: capture is Slice 3.
    (void)bank;
    (void)start;
    (void)len;
    (void)complete;
}

bool DekoRenderer::GetFramebuffers(void** top, void** bottom) {
    if (!ready_) return false;
    // Slice 1 discriminator instrument: GetFramebuffers entry marker
    // (frames 1-120). frame_ counts completed frames, so this is the frame
    // whose GPU work just completed. The crash is in the VBlank ->
    // GetFramebuffers region on frame 2, so the entry/return pair brackets
    // it; the log's last line pins the exact crash frame.
    if (frame_ >= 1 && frame_ <= 120) {
        std::fprintf(stderr, "[diag] GetFramebuffers entry frame %llu\n",
                     (unsigned long long)frame_);
        std::fflush(stderr);
    }
    // Wait on the most recently submitted frame's fence, flush the CPU
    // cache, return that frame's staging pointers.
    dkFenceWait(&fence_[last_slot_], -1);
    dkMemBlockFlushCpuCache(staging_[last_slot_][0], 0, kFrameBytes);
    dkMemBlockFlushCpuCache(staging_[last_slot_][1], 0, kFrameBytes);
    *top = staging_cpu_[last_slot_][0];
    *bottom = staging_cpu_[last_slot_][1];
    // Black-screen instrument: what the frontend is handed, frames 1-5 and
    // every 60th. nonblack = pixels with any RGB bit set; or = OR of every
    // pixel; mid = the pixel at (128, 96); hash = FNV-1a over the frame.
    if (frame_ <= 5 || (frame_ % 60) == 0) {
        for (int screen = 0; screen < 2; screen++) {
            const uint32_t* px = static_cast<const uint32_t*>(staging_cpu_[last_slot_][screen]);
            uint32_t nonblack = 0, orv = 0;
            uint64_t h = 1469598103934665603ull;
            for (uint32_t i = 0; i < kWidth * kHeight; i++) {
                const uint32_t p = px[i];
                if (p & 0x00FFFFFFu) nonblack++;
                orv |= p;
                h = (h ^ p) * 1099511628211ull;
            }
            std::fprintf(stderr, "[diag] fb frame %llu %s nonblack %u or %08x mid %08x hash %016llx\n",
                         (unsigned long long)frame_, screen ? "bottom" : "top", nonblack, orv,
                         px[96 * kWidth + 128], (unsigned long long)h);
        }
        std::fflush(stderr);
    }
    // Slice 1 crash instrument: GetFramebuffers return marker (frames
    // 1-120). frame_ counts completed frames, so this is the frame whose
    // GPU work just completed. The log's last line pins the exact crash
    // frame.
    if (frame_ >= 1 && frame_ <= 120) {
        std::fprintf(stderr, "[diag] GetFramebuffers return frame %llu\n",
                     (unsigned long long)frame_);
        std::fflush(stderr);
    }
    return true;
}

bool DekoRenderer::NeedsShaderCompile() {
    return shaders_ ? shaders_->NeedsShaderCompile() : false;
}

void DekoRenderer::ShaderCompileStep(int& current, int& count) {
    if (shaders_) shaders_->ShaderCompileStep(current, count);
}
