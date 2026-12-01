// Switch-only. The Phase 0 deko3d spike: no melonDS rendering, just a deko3d device,
// a textured quad, and a readback to CPU. See PHASE0-SPIKE-PLAN.md.
//
// deko3d is used offscreen only: no swapchain, no dkQueuePresentImage, the display
// stays owned by the SDL3/Mesa GLES presenter. All deko3d calls follow the dialect
// of the in-workspace reference, mkdd-nx switch/render_dk.c (device/queue/cmdbuf,
// descriptor + code memory, CopyImageToBuffer + WaitIdle + FlushCpuCache readback,
// CopyBufferToImage upload, BindShaders, shutdown order).
//
// Shaders are compiled at Init() by the vendored uam (route (B) of the plan) on a
// worker thread with an 8 MB stack — uam's Mesa frontend recurses deeply (mkdd-nx
// switch/uam_c.h) — and the DKSH is cached to sdmc:/switch/ph-recomp/dksh.bin.
#include "deko_renderer.hpp"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <switch.h>

#include "NDS.h"
#include "uam_c.h"

namespace {

// One line per step, to stderr (main.cpp redirects it to
// sdmc:/switch/ph-recomp/stderr.log), so a failure names its step in the log.
void spike_log(const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    std::fprintf(stderr, "[dekospike] ");
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, "\n");
    va_end(ap);
    std::fflush(stderr);
}

uint32_t spike_align(uint32_t x, uint32_t a) { return (x + (a - 1)) & ~(a - 1); }

// FNV-1a (mkdd-nx render_dk.c fnv).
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

// The two shaders, in the dialect mkdd-nx's shaders_glsl.h proves through this
// exact vendored uam: GLSL ES 3.20, explicit sampler binding (uam requires it),
// plain `out vec4` for the single render target.
//
// VS: fullscreen triangle, positions generated from gl_VertexID (no vertex
// buffer). The UV flip is deliberate, not a guess: deko3d clip space is y-up
// (NDC +1 is image row 0) and OriginUpperLeft makes texel row 0 the top of
// every target (render_dk.c header comment), so the top of the screen (NDC
// y = +1, p.y = 1) must sample v = 0. `v_uv = p` (the plan's sketch) would put
// the pattern upside down; the flight's checker strip verifies this either way.
// FS: sample the pattern, swap R/B so the staging bytes are BGRA (§3.3 of the
// plan): the presenter expects 0xAARRGGBB in memory (bytes [BB, GG, RR, AA]).
constexpr const char* kVsSrc =
    "#version 320 es\n"
    "layout(location = 0) out vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "    v_uv = vec2(p.x, 1.0 - p.y);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
constexpr const char* kFsSrc =
    "#version 320 es\n"
    "precision highp float;\n"
    "layout(binding = 0) uniform sampler2D u_tex;\n"
    "layout(location = 0) in vec2 v_uv;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "    vec4 tex = texture(u_tex, v_uv);\n"
    "    o = vec4(tex.b, tex.g, tex.r, tex.a);\n"
    "}\n";

// One RGBA8 pixel as a u32: byte 0 is R, so on little-endian
// value = (A << 24) | (B << 16) | (G << 8) | R.
uint32_t rgba(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | (uint32_t(b) << 16) | (uint32_t(g) << 8) | uint32_t(r);
}

// The §3.4 test pattern: quadrants red/green/blue/white (a missing R/B swap
// exchanges red and blue), a 1-pixel white border (proves the copy rect is
// exactly 256x192), a 16x16 checker strip along the bottom edge (proves no
// vertical/horizontal flip), and a per-screen corner marker (top screen:
// 8x8 block top-left; bottom screen: 8x8 block bottom-right — proves the two
// screens are not swapped).
void make_pattern(uint32_t* px, bool top_screen) {
    constexpr uint32_t kW = 256, kH = 192;
    for (uint32_t y = 0; y < kH; y++) {
        for (uint32_t x = 0; x < kW; x++) {
            uint32_t c;
            if (x < 128 && y < 96) c = rgba(255, 0, 0);
            else if (x >= 128 && y < 96) c = rgba(0, 255, 0);
            else if (x < 128) c = rgba(0, 0, 255);
            else c = rgba(255, 255, 255);
            if (y >= 176) c = (((x / 16) + (y / 16)) & 1) ? rgba(255, 255, 255) : rgba(0, 0, 0);
            if (x == 0 || x == 255 || y == 0 || y == 191) c = rgba(255, 255, 255);
            px[y * kW + x] = c;
        }
    }
    const uint32_t mx = top_screen ? 4 : 244, my = top_screen ? 4 : 164;
    for (uint32_t y = my; y < my + 8; y++)
        for (uint32_t x = mx; x < mx + 8; x++) px[y * kW + x] = rgba(255, 255, 255);
}

struct CompileWork {
    const char* vs_src = nullptr;
    const char* fs_src = nullptr;
    uint8_t* vs_dksh = nullptr;
    size_t vs_size = 0;
    uint8_t* fs_dksh = nullptr;
    size_t fs_size = 0;
    char vs_log[1024] = {};
    char fs_log[1024] = {};
    bool vs_ok = false;
    bool fs_ok = false;
};

// uam is NOT reentrant (one static gl_context) and its frontend recurses
// deeply: one thread, one compile at a time, 8 MB stack (mkdd-nx uam_c.h).
void compile_worker(void* arg) {
    CompileWork* w = static_cast<CompileWork*>(arg);
    uamc_init();
    w->vs_ok = uamc_compile(false, w->vs_src, &w->vs_dksh, &w->vs_size, w->vs_log, sizeof w->vs_log);
    w->fs_ok = uamc_compile(true, w->fs_src, &w->fs_dksh, &w->fs_size, w->fs_log, sizeof w->fs_log);
}

}  // namespace

DekoRenderer::DekoRenderer(melonDS::NDS& nds) : melonDS::Renderer(nds.GPU) {}

DekoRenderer::~DekoRenderer() { cleanup(); }

void DekoRenderer::add_cmd_mem(void* user, DkCmdBuf cmd, size_t need) {
    // Log-only: the spike's recordings are a fixed ~20 commands in a 1 MB block,
    // so growth means a bug in the recording, not a need for more memory.
    // (The maker's userData is deliberately left unset.)
    (void)user;
    (void)cmd;
    spike_log("command buffer out of memory (need %zu)", need);
}

void DekoRenderer::debug_cb(void* user, const char* ctx, DkResult result, const char* msg) {
    (void)user;
    spike_log("deko3d: %s: %s (result %d)", ctx ? ctx : "?", msg ? msg : "", (int)result);
}

DkMemBlock DekoRenderer::make_memblock(uint32_t size, uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, device_, spike_align(size, DK_MEMBLOCK_ALIGNMENT));
    m.flags = flags;
    return dkMemBlockCreate(&m);
}

bool DekoRenderer::make_image(uint32_t w, uint32_t h, bool render, DkImage* out, DkMemBlock* mem_out) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, device_);
    m.format = DkImageFormat_RGBA8_Unorm;
    m.dimensions[0] = w;
    m.dimensions[1] = h;
    m.mipLevels = 1;
    if (render) {
        // MKDD's swapchain render-target flags minus UsagePresent (the spike
        // never presents): this combination is proven copyable by capture_maybe().
        m.flags = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine | DkImageFlags_HwCompression;
    }
    DkImageLayout lay;
    dkImageLayoutInitialize(&lay, &m);
    const uint32_t size = spike_align((uint32_t)dkImageLayoutGetSize(&lay),
                                      (uint32_t)dkImageLayoutGetAlignment(&lay));
    DkMemBlock mem = make_memblock(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!mem) return false;
    dkImageInitialize(out, &lay, mem, 0);
    *mem_out = mem;
    return true;
}

void DekoRenderer::write_descriptors() {
    // Written at Init (not recording), so plain memcpy to the CPU address —
    // the desc_write pattern in render_dk.c. Image descriptors 0/1 are the two
    // pattern textures; sampler descriptor 0 is nearest, clamp-to-edge.
    uint8_t* cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(desc_mem_));
    for (int s = 0; s < 2; s++) {
        DkImageView v;
        dkImageViewDefaults(&v, &pattern_[s]);
        DkImageDescriptor d;
        dkImageDescriptorInitialize(&d, &v, false, false);
        std::memcpy(cpu + s * sizeof(DkImageDescriptor), &d, sizeof d);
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
    std::memcpy(cpu + 2 * sizeof(DkImageDescriptor), &sd, sizeof sd);
}

bool DekoRenderer::make_resources() {
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.cbDebug = &DekoRenderer::debug_cb;
    dm.flags = DkDeviceFlags_DepthZeroToOne | DkDeviceFlags_OriginUpperLeft;
    device_ = dkDeviceCreate(&dm);
    if (!device_) {
        spike_log("device creation failed");
        return false;
    }
    spike_log("device ok");

    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, device_);
    // Zcull: the spike draws one fullscreen triangle with the depth test off,
    // so zcull can only hurt — MKDD's own comment records it losing whole
    // tiles of depth-biased decals with zcull on. Disabled, per the MKDD
    // zcull=false path (the plan's "leave at default" is ambiguous: MKDD
    // always passes one of Enable/DisableZcull, never neither).
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_MediumPrio | DkQueueFlags_DisableZcull;
    qm.commandMemorySize = kCmdSize;
    qm.flushThreshold = kCmdSize / 8;
    queue_ = dkQueueCreate(&qm);
    if (!queue_) {
        spike_log("queue creation failed");
        return false;
    }
    spike_log("queue ok");

    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, device_);
    cm.cbAddMem = &DekoRenderer::add_cmd_mem;
    cmd_ = dkCmdBufCreate(&cm);
    if (!cmd_) {
        spike_log("command buffer creation failed");
        return false;
    }
    cmdmem_ = make_memblock(kCmdSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!cmdmem_) {
        spike_log("command memory allocation failed");
        return false;
    }

    const uint32_t dsize = 2 * sizeof(DkImageDescriptor) + sizeof(DkSamplerDescriptor);
    desc_mem_ = make_memblock(dsize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!desc_mem_) {
        spike_log("descriptor memory allocation failed");
        return false;
    }
    std::memset(dkMemBlockGetCpuAddr(desc_mem_), 0, dsize);
    img_desc_ = dkMemBlockGetGpuAddr(desc_mem_);
    smp_desc_ = img_desc_ + 2 * sizeof(DkImageDescriptor);

    code_mem_ = make_memblock(kCodeSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached |
                                             DkMemBlockFlags_Code);
    if (!code_mem_) {
        spike_log("code memory allocation failed");
        return false;
    }
    spike_log("command/descriptor/code memory ok");
    return true;
}

bool DekoRenderer::make_targets() {
    for (int s = 0; s < 2; s++) {
        if (!make_image(kWidth, kHeight, true, &rt_[s], &rt_mem_[s])) {
            spike_log("render-target %d creation failed", s);
            return false;
        }
        staging_[s] = make_memblock(kFrameBytes, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached);
        if (!staging_[s]) {
            spike_log("staging buffer %d allocation failed", s);
            return false;
        }
        staging_cpu_[s] = dkMemBlockGetCpuAddr(staging_[s]);
        if (!make_image(kWidth, kHeight, false, &pattern_[s], &pattern_mem_[s])) {
            spike_log("pattern texture %d creation failed", s);
            return false;
        }
    }
    upload_ = make_memblock(kFrameBytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!upload_) {
        spike_log("upload staging allocation failed");
        return false;
    }
    write_descriptors();
    spike_log("render targets, staging buffers and pattern textures ok");
    return true;
}

// mkdd-nx render_dk.c dksh_load, verbatim in shape: the DKSH header names the
// control and code sizes; the code bytes are copied into code memory and the
// shader is initialized from them. (Relies on deko3d consuming the control
// data at dkShaderInitialize: MKDD frees the DKSH buffer right after install.)
bool DekoRenderer::load_dksh(const uint8_t* dksh, size_t size, DkShader* out) {
    struct Hdr {
        uint32_t magic, header_sz, control_sz, code_sz, programs_off, num_programs;
    };
    if (size < sizeof(Hdr)) return false;
    Hdr h;
    std::memcpy(&h, dksh, sizeof h);
    if (h.control_sz + h.code_sz > size) return false;
    const uint32_t off = spike_align(code_used_, DK_SHADER_CODE_ALIGNMENT);
    if (off + h.code_sz + DK_SHADER_CODE_UNUSABLE_SIZE > kCodeSize) return false;
    std::memcpy(static_cast<uint8_t*>(dkMemBlockGetCpuAddr(code_mem_)) + off, dksh + h.control_sz,
                h.code_sz);
    code_used_ = off + h.code_sz;
    DkShaderMaker m;
    dkShaderMakerDefaults(&m, code_mem_, off);
    m.control = dksh;
    m.programId = 0;
    dkShaderInitialize(out, &m);
    return dkShaderIsValid(out);
}

bool DekoRenderer::shader_from_cache(bool frag, const char* src, DkShader* out) {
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

void DekoRenderer::cache_store(uint64_t key, const uint8_t* dksh, size_t size) {
    // Read the existing valid entries, then rewrite the file with the new one
    // appended. The file is tiny and stores happen at most twice per boot,
    // only on a cache miss — rewriting avoids ever appending after a torn tail.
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
        spike_log("cannot write DKSH cache %s", kCachePath);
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

bool DekoRenderer::make_shaders() {
    vs_ok_ = shader_from_cache(false, kVsSrc, &vs_);
    fs_ok_ = shader_from_cache(true, kFsSrc, &fs_);
    if (vs_ok_ && fs_ok_) {
        spike_log("shaders ok (DKSH cache)");
        return true;
    }
    CompileWork w;
    w.vs_src = kVsSrc;
    w.fs_src = kFsSrc;
    Thread th;
    const Result rc = threadCreate(&th, &compile_worker, &w, nullptr, 8u << 20, 0x3B, -2);
    if (R_FAILED(rc)) {
        spike_log("shader compile thread failed (%#x)", rc);
        return false;
    }
    threadStart(&th);
    threadWaitForExit(&th);
    threadClose(&th);
    if (!vs_ok_) {
        if (!w.vs_ok) {
            spike_log("vertex shader compile failed: %s", w.vs_log);
            std::free(w.vs_dksh);
            std::free(w.fs_dksh);
            return false;
        }
        if (!load_dksh(w.vs_dksh, w.vs_size, &vs_)) {
            spike_log("vertex shader DKSH unusable");
            std::free(w.vs_dksh);
            std::free(w.fs_dksh);
            return false;
        }
        vs_ok_ = true;
        cache_store(shader_key(false, kVsSrc), w.vs_dksh, w.vs_size);
    }
    if (!fs_ok_) {
        if (!w.fs_ok) {
            spike_log("fragment shader compile failed: %s", w.fs_log);
            std::free(w.vs_dksh);
            std::free(w.fs_dksh);
            return false;
        }
        if (!load_dksh(w.fs_dksh, w.fs_size, &fs_)) {
            spike_log("fragment shader DKSH unusable");
            std::free(w.vs_dksh);
            std::free(w.fs_dksh);
            return false;
        }
        fs_ok_ = true;
        cache_store(shader_key(true, kFsSrc), w.fs_dksh, w.fs_size);
    }
    std::free(w.vs_dksh);
    std::free(w.fs_dksh);
    spike_log("shaders ok (uam compile)");
    return true;
}

bool DekoRenderer::upload_patterns() {
    // The upload staging block is CpuUncached, so the memcpy is visible to
    // the GPU with no cache flush (the gfx_tex_upload pattern in render_dk.c).
    std::vector<uint32_t> px(kPixels);
    for (int s = 0; s < 2; s++) {
        make_pattern(px.data(), s == 0);
        std::memcpy(dkMemBlockGetCpuAddr(upload_), px.data(), kFrameBytes);
        DkImageView v;
        dkImageViewDefaults(&v, &pattern_[s]);
        const DkCopyBuf src{dkMemBlockGetGpuAddr(upload_), 0, 0};
        const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
        dkCmdBufClear(cmd_);
        dkCmdBufAddMemory(cmd_, cmdmem_, 0, kCmdSize - kCmdSlack);
        dkCmdBufCopyBufferToImage(cmd_, &src, &v, &rect, 0);
        dkQueueSubmitCommands(queue_, dkCmdBufFinishList(cmd_));
        dkQueueFlush(queue_);
        dkQueueWaitIdle(queue_);
    }
    spike_log("pattern textures uploaded");
    return true;
}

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
    if (!make_shaders()) {
        cleanup();
        return false;
    }
    if (!upload_patterns()) {
        cleanup();
        return false;
    }
    ready_ = true;
    frame_ = 0;
    marker_bright_ = true;  // the re-uploaded pattern starts with a white marker
    vblank_s_ = 0;
    vblank_n_ = 0;
    spike_log("ready");
    return true;
}

void DekoRenderer::Reset() {
    // Resources survive a reset — only the frame content is stale.
}

void DekoRenderer::Stop() { cleanup(); }

void DekoRenderer::cleanup() {
    // Shutdown order from render_dk.c gfx_close: wait idle, destroy cmdbuf,
    // destroy queue, free the memblocks, destroy the device. Every step is
    // null-guarded so a partial Init() and a repeated Stop() are both safe.
    // (DkImage/DkShader are plain descriptors into the memblocks: no destroy
    // call of their own, the memory going away frees them.)
    ready_ = false;
    if (queue_) dkQueueWaitIdle(queue_);
    if (cmd_) {
        dkCmdBufDestroy(cmd_);
        cmd_ = nullptr;
    }
    if (queue_) {
        dkQueueDestroy(queue_);
        queue_ = nullptr;
    }
    DkMemBlock* blocks[] = {&cmdmem_, &desc_mem_, &code_mem_, &upload_, &staging_[0],
                            &staging_[1], &rt_mem_[0], &rt_mem_[1], &pattern_mem_[0], &pattern_mem_[1]};
    for (DkMemBlock* b : blocks) {
        if (*b) {
            dkMemBlockDestroy(*b);
            *b = nullptr;
        }
    }
    if (device_) {
        dkDeviceDestroy(device_);
        device_ = nullptr;
    }
    img_desc_ = smp_desc_ = 0;
    code_used_ = 0;
    staging_cpu_[0] = staging_cpu_[1] = nullptr;
    vs_ok_ = fs_ok_ = false;
}

void DekoRenderer::SetRenderSettings(melonDS::RendererSettings& settings) {
    // The spike is 1x by design; anything else is ignored (once, not per frame).
    if (settings.ScaleFactor != 1) {
        static bool told = false;
        if (!told) {
            told = true;
            spike_log("renders at 1x regardless of scale %d", settings.ScaleFactor);
        }
    }
}

// mkdd-nx render_dk.c pass_state(false): no culling, no blend, no depth.
void DekoRenderer::bind_pass_state() {
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd_, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, false);
    dkCmdBufBindColorState(cmd_, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(cmd_, &cw);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    dkCmdBufBindBlendStates(cmd_, 0, &bs, 1);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cmd_, &ds);
}

void DekoRenderer::upload_marker() {
    // The top screen's 8x8 corner block, re-uploaded as an 8x8 region of the
    // top pattern texture. Called from draw_frame() before the draws, so the
    // Full+Image barrier below makes it visible to the sampler.
    const uint32_t c = marker_bright_ ? 0xFFFFFFFFu : 0xFF000000u;  // white / black, opaque
    uint32_t px[64];
    for (int i = 0; i < 64; i++) px[i] = c;
    std::memcpy(dkMemBlockGetCpuAddr(upload_), px, sizeof px);
    DkImageView v;
    dkImageViewDefaults(&v, &pattern_[0]);
    const DkCopyBuf src{dkMemBlockGetGpuAddr(upload_), 0, 0};
    const DkImageRect rect{4, 4, 0, 8, 8, 1};
    dkCmdBufCopyBufferToImage(cmd_, &src, &v, &rect, 0);
}

void DekoRenderer::draw_frame() {
    dkCmdBufClear(cmd_);
    dkCmdBufAddMemory(cmd_, cmdmem_, 0, kCmdSize - kCmdSlack);
    // Descriptors were written at Init (not recording): invalidate before
    // first use (the sync_before_use pattern in render_dk.c).
    dkCmdBufBarrier(cmd_, DkBarrier_None, DkInvalidateFlags_Descriptors);
    // Liveness alternation: every 30 frames the top screen's corner block
    // flips brightness (re-uploaded here, before the draw).
    if (frame_ != 0 && frame_ % 30 == 0) {
        marker_bright_ = !marker_bright_;
        upload_marker();
    }
    // The pattern upload (Init) and any marker re-upload must be visible to
    // the sampler before the draws.
    dkCmdBufBarrier(cmd_, DkBarrier_Full, DkInvalidateFlags_Image);

    const DkShader* shaders[2] = {&vs_, &fs_};
    dkCmdBufBindShaders(cmd_, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindImageDescriptorSet(cmd_, img_desc_, 2);
    dkCmdBufBindSamplerDescriptorSet(cmd_, smp_desc_, 1);
    bind_pass_state();

    for (int s = 0; s < 2; s++) {
        dkCmdBufBindTexture(cmd_, DkStage_Fragment, 0, dkMakeTextureHandle((uint32_t)s, 0));
        DkImageView v;
        dkImageViewDefaults(&v, &rt_[s]);
        dkCmdBufBindRenderTarget(cmd_, &v, nullptr);
        const DkViewport vp{0, 0, (float)kWidth, (float)kHeight, 0, 1};
        dkCmdBufSetViewports(cmd_, 0, &vp, 1);
        const DkScissor sc{0, 0, kWidth, kHeight};
        dkCmdBufSetScissors(cmd_, 0, &sc, 1);
        dkCmdBufDraw(cmd_, DkPrimitive_Triangles, 3, 1, 0, 0);
        // The capture_maybe() readback, verbatim: full barrier, copy the RT
        // to the staging buffer, submit, wait idle, flush the CPU cache.
        dkCmdBufBarrier(cmd_, DkBarrier_Full, 0);
        const DkImageRect rect{0, 0, 0, kWidth, kHeight, 1};
        const DkCopyBuf dst{dkMemBlockGetGpuAddr(staging_[s]), 0, 0};
        dkCmdBufCopyImageToBuffer(cmd_, &v, &rect, &dst, 0);
    }

    dkQueueSubmitCommands(queue_, dkCmdBufFinishList(cmd_));
    dkQueueFlush(queue_);
    dkQueueWaitIdle(queue_);  // spike sync: full drain; Phase 1 replaces this with fences
    // MANDATORY: Tegra CPU/GPU caches are not coherent; without the flush the
    // CPU reads stale bytes (capture_maybe() does this at render_dk.c:893).
    dkMemBlockFlushCpuCache(staging_[0], 0, kFrameBytes);
    dkMemBlockFlushCpuCache(staging_[1], 0, kFrameBytes);
}

void DekoRenderer::VBlank() {
    if (!ready_) return;
    const auto t0 = std::chrono::steady_clock::now();
    draw_frame();
    const auto t1 = std::chrono::steady_clock::now();
    vblank_s_ += std::chrono::duration<double>(t1 - t0).count();
    vblank_n_++;
    frame_++;
    // Spike instrumentation (§6 step 5/6h): average VBlank render+readback
    // time, logged every 60 frames (~1 s).
    if (vblank_n_ >= 60) {
        spike_log("vblank render+readback avg %.3f ms over %llu frames",
                  vblank_s_ / (double)vblank_n_ * 1000.0, (unsigned long long)vblank_n_);
        vblank_s_ = 0;
        vblank_n_ = 0;
    }
}

bool DekoRenderer::GetFramebuffers(void** top, void** bottom) {
    if (!ready_) return false;
    *top = staging_cpu_[0];
    *bottom = staging_cpu_[1];
    return true;
}
