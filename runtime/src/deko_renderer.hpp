// Switch-only. The deko3d renderer: a deko3d device, a textured quad, and a readback
// to CPU. Phase 0 spike (see PHASE0-SPIKE-PLAN.md); promoted to the permanent GPU-slot
// backend in Phase 1 Slice 0 (DEKO3D-PHASE1-DESIGN-20261201.md) — still the test pattern,
// no melonDS rendering yet (that is Slices 1-2).
//
// Built always on Switch (runtime/CMakeLists.txt); never included on host builds.
// The only file in the runtime that includes <deko3d.h>.
#pragma once

#include <cstdint>

#include <deko3d.h>

#include "GPU.h"  // melonDS::Renderer (melonds_core exposes src/ as include)

namespace melonDS {
class NDS;
}

// One 256x192 DS screen, in the exact layout the software renderer returns:
// 32-bit BGRA values (bytes [BB, GG, RR, AA], little-endian) — the presenter
// uploads them as GL_RGBA with a shader swizzle, so the fragment shader must
// output R/B-swapped (see deko_renderer.cpp).
class DekoRenderer : public melonDS::Renderer {
public:
    explicit DekoRenderer(melonDS::NDS& nds);
    ~DekoRenderer() override;

    bool Init() override;
    void Reset() override;
    void Stop() override;
    void SetRenderSettings(melonDS::RendererSettings& settings) override;
    void DrawScanline(melonDS::u32 line) override {}  // spike: no 2D
    void DrawSprites(melonDS::u32 line) override {}   // spike: no 2D
    void Start3DRendering() override {}      // MUST override: the base derefs a null Rend3D
    void Finish3DRendering() override {}     // (the core calls all three every frame;
    void Restart3DRendering() override {}    // GPU.cpp:1165/1193/1289/1343)
    void VBlank() override;                  // spike: quad + readback (both screens)
    void VBlankEnd() override {}
    void AllocCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len) override {}
    void SyncVRAMCapture(melonDS::u32 bank, melonDS::u32 start, melonDS::u32 len, bool complete) override {}
    bool GetFramebuffers(void** top, void** bottom) override;
    bool NeedsShaderCompile() override { return false; }  // shaders compile in Init()
    void ShaderCompileStep(int& current, int& count) override {}

    // (No PreSavestate/PostSavestate override: the spike holds no GPU resource
    // derived from save data. Phase 1 must override PostSavestate.)

private:
    static constexpr uint32_t kWidth = 256;
    static constexpr uint32_t kHeight = 192;
    static constexpr uint32_t kPixels = kWidth * kHeight;
    static constexpr uint32_t kFrameBytes = kPixels * 4;  // 196,608
    static constexpr uint32_t kCodeSize = 256u << 10;     // DKSH code memory (2 tiny shaders)
    static constexpr uint32_t kCmdSize = 1u << 20;        // command memory (MKDD: CMD_SIZE)
    static constexpr uint32_t kCmdSlack = 256;            // deko3d writes a few words past a piece's end (MKDD)

    void cleanup();  // idempotent: destroys everything Init() made, in reverse order
    bool make_resources();   // device/queue/cmdbuf/descriptors/code memory (Init step 1)
    bool make_targets();     // RT textures + staging buffers + pattern textures (Init step 2)
    bool make_shaders();     // DKSH cache lookup, else uam compile on a worker thread (Init step 3)
    bool upload_patterns();  // CPU pattern -> the two pattern textures (Init step 4)
    bool load_dksh(const uint8_t* dksh, size_t size, DkShader* out);
    bool shader_from_cache(bool frag, const char* src, DkShader* out);
    void cache_store(uint64_t key, const uint8_t* dksh, size_t size);
    DkMemBlock make_memblock(uint32_t size, uint32_t flags);
    bool make_image(uint32_t w, uint32_t h, bool render, DkImage* out, DkMemBlock* mem_out);
    void write_descriptors();  // pattern textures + sampler into desc_mem_ (Init-time memcpy)
    void bind_pass_state();  // rasterizer/color/depth state for the fullscreen quad (MKDD pass_state)
    void draw_frame();       // the VBlank body: quad into both RTs, copy to staging, wait, flush
    void upload_marker();    // re-upload the top screen's 8x8 corner block (liveness alternation)

    static void add_cmd_mem(void* user, DkCmdBuf cmd, size_t need);  // log-only: recordings are fixed-size
    static void debug_cb(void* user, const char* ctx, DkResult result, const char* msg);

    DkDevice device_ = nullptr;
    DkQueue queue_ = nullptr;
    DkCmdBuf cmd_ = nullptr;
    DkMemBlock cmdmem_ = nullptr;    // command memory, re-added after every dkCmdBufClear
    DkMemBlock desc_mem_ = nullptr;  // 2 image + 1 sampler descriptors
    DkMemBlock code_mem_ = nullptr;  // DKSH code
    uint32_t code_used_ = 0;
    DkGpuAddr img_desc_ = 0;  // base of the image descriptors in desc_mem_
    DkGpuAddr smp_desc_ = 0;  // base of the sampler descriptor in desc_mem_
    DkMemBlock upload_ = nullptr;  // staging for pattern uploads (kFrameBytes, reused for markers)
    DkMemBlock staging_[2] = {};   // CPU-visible readback buffers; GetFramebuffers() returns these
    void* staging_cpu_[2] = {};
    DkImage rt_[2] = {};          // render targets, 256x192 RGBA8
    DkMemBlock rt_mem_[2] = {};
    DkImage pattern_[2] = {};     // test-pattern textures (top/bottom differ by corner marker)
    DkMemBlock pattern_mem_[2] = {};
    DkShader vs_ = {};
    DkShader fs_ = {};
    bool vs_ok_ = false;
    bool fs_ok_ = false;

    bool ready_ = false;
    uint64_t frame_ = 0;
    bool marker_bright_ = true;  // the top screen's corner block alternates every 30 frames
    // Spike instrumentation (§6 step 5): average VBlank render+readback time, logged every 60 frames.
    double vblank_s_ = 0;
    uint64_t vblank_n_ = 0;
};
