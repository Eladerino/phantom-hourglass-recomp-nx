// Switch-only. See deko_renderer3d.hpp.
#include "deko_renderer3d.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "deko_renderer.hpp"

using melonDS::Polygon;
using melonDS::Vertex;

namespace melonDS {
extern int FfccSmoothTex;  // ffcc patch (third_party/CMakeLists.txt, GPU3D.cpp): 0 off, 1 smooth, 2 sharp, 3 xBR
}

namespace {

void log3d(const char* fmt, ...) {
    std::fprintf(stderr, "[deko3D] ");
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

uint32_t poly_id(const Polygon* p) { return (p->Attr >> 24) & 0x3F; }
// Alpha 31: the polygon has both opaque and translucent pixels.
bool need_opaque(const Polygon* p) { return (p->Attr & 0x001F0000) == 0x001F0000; }
DkCompareOp depth_op(const Polygon* p) {
    return (p->Attr & (1 << 14)) ? DkCompareOp_Lequal : DkCompareOp_Less;
}

DkVtxAttribState attrib(uint32_t offset, DkVtxAttribSize size, DkVtxAttribType type) {
    DkVtxAttribState a{};
    a.bufferId = 0;
    a.offset = offset;
    a.size = size;
    a.type = type;
    return a;
}

}  // namespace

// ---------------------------------------------------------------------------
// Texture cache storage
// ---------------------------------------------------------------------------

uint32_t DekoTexLoader::GenerateTexture(melonDS::u32 width, melonDS::u32 height, melonDS::u32 layers) {
    DekoRenderer3D& r = *owner_;
    if (r.free_handles_.empty()) {
        log3d("out of texture descriptors");
        return 0;
    }
    const uint32_t handle = r.free_handles_.back();
    DekoRenderer3D::Texture& t = r.textures_[handle];
    if (!r.make_image(width, height, layers, DkImageFormat_RGBA8_Uint, 0, &t.image, &t.mem)) {
        log3d("texture array %ux%ux%u alloc failed", width, height, layers);
        return 0;
    }
    r.free_handles_.pop_back();
    r.write_descriptor(handle, &t.image);
    return handle;
}

void DekoTexLoader::UploadTexture(uint32_t handle, melonDS::u32 width, melonDS::u32 height,
                                  melonDS::u32 layer, void* data) {
    if (!handle) return;
    DekoRenderer3D& r = *owner_;
    r.copy_to_image(&r.textures_[handle].image, layer, width, height, data, width * height * 4);
}

void DekoTexLoader::DeleteTexture(uint32_t handle) {
    if (!handle) return;
    DekoRenderer3D& r = *owner_;
    DekoRenderer3D::Texture& t = r.textures_[handle];
    r.begin_epoch();  // so this goes after what the slot's last frame left, not with it
    r.dead_[r.parent_.slot()].push_back({t.mem, handle});
    t.mem = nullptr;
}

// ---------------------------------------------------------------------------
// Resources
// ---------------------------------------------------------------------------

DekoRenderer3D::DekoRenderer3D(melonDS::GPU3D& gpu3D, DekoRenderer& parent)
    : melonDS::Renderer3D(gpu3D), parent_(parent), texcache_(gpu3D.GPU, DekoTexLoader(this)) {}

DekoRenderer3D::~DekoRenderer3D() { cleanup(); }

DkMemBlock DekoRenderer3D::make_memblock(uint32_t size, uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, parent_.device(), align_up(size, DK_MEMBLOCK_ALIGNMENT));
    m.flags = flags;
    return dkMemBlockCreate(&m);
}

// layers 0 = a plain 2D image. No HwCompression: these are uploaded to, or
// sampled in another format than they are drawn in.
bool DekoRenderer3D::make_image(uint32_t w, uint32_t h, uint32_t layers, DkImageFormat format,
                                uint32_t flags, DkImage* out, DkMemBlock* mem_out) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, parent_.device());
    m.type = layers ? DkImageType_2DArray : DkImageType_2D;
    m.format = format;
    m.dimensions[0] = w;
    m.dimensions[1] = h;
    if (layers) m.dimensions[2] = layers;
    m.flags = flags;
    DkImageLayout lay;
    dkImageLayoutInitialize(&lay, &m);
    const uint32_t size =
        align_up((uint32_t)dkImageLayoutGetSize(&lay), (uint32_t)dkImageLayoutGetAlignment(&lay));
    DkMemBlock mem = make_memblock(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!mem) return false;
    dkImageInitialize(out, &lay, mem, 0);
    *mem_out = mem;
    return true;
}

void DekoRenderer3D::write_descriptor(uint32_t index, const DkImage* image) {
    DkImageView v;
    dkImageViewDefaults(&v, image);
    DkImageDescriptor d;
    dkImageDescriptorInitialize(&d, &v, false, false);
    std::memcpy(static_cast<uint8_t*>(dkMemBlockGetCpuAddr(desc_mem_)) + index * sizeof(d), &d, sizeof(d));
}

bool DekoRenderer3D::Init() {
    if (ready_) return true;
    const uint32_t rt = DkImageFlags_UsageRender;
    // (The picture and its depth / attributes at the internal resolution; the clear bitmap is the DS's.)
    const uint32_t sw = parent_.screen_w(), sh = parent_.screen_h();
    if (!make_image(sw, sh, 0, DkImageFormat_RGBA8_Unorm, rt, &color_, &color_mem_) ||
        !make_image(sw, sh, 0, DkImageFormat_RGBA8_Unorm, rt, &attr_, &attr_mem_) ||
        !make_image(sw, sh, 0, DkImageFormat_Z24S8, rt, &depth_, &depth_mem_) ||
        !make_image(256, 256, 0, DkImageFormat_RGBA8_Uint, 0, &clear_color_, &clear_color_mem_) ||
        !make_image(256, 256, 0, DkImageFormat_R32_Uint, 0, &clear_depth_, &clear_depth_mem_)) {
        log3d("image creation failed");
        return false;
    }
    const uint32_t dsize = kDescCount * sizeof(DkImageDescriptor) + sizeof(DkSamplerDescriptor);
    const uint32_t cpu_write = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    desc_mem_ = make_memblock(dsize, cpu_write);
    for (int s = 0; s < 2; s++) staging_[s] = make_memblock(kStagingSize, cpu_write);
    if (!desc_mem_ || !staging_[0] || !staging_[1]) {
        log3d("memory block creation failed");
        return false;
    }
    std::memset(dkMemBlockGetCpuAddr(desc_mem_), 0, dsize);
    img_desc_ = dkMemBlockGetGpuAddr(desc_mem_);
    smp_desc_ = img_desc_ + kDescCount * sizeof(DkImageDescriptor);
    write_descriptor(kDescDepth, &depth_);
    write_descriptor(kDescAttr, &attr_);
    write_descriptor(kDescClearColor, &clear_color_);
    write_descriptor(kDescClearDepth, &clear_depth_);
    DkSampler sm;
    dkSamplerDefaults(&sm);  // nearest; every read is a texelFetch
    DkSamplerDescriptor sd;
    dkSamplerDescriptorInitialize(&sd, &sm);
    std::memcpy(static_cast<uint8_t*>(dkMemBlockGetCpuAddr(desc_mem_)) + kDescCount * sizeof(DkImageDescriptor),
                &sd, sizeof(sd));

    // Handle 0 is a one-layer placeholder, bound while nothing is textured.
    textures_.resize(kMaxTextures);
    if (!make_image(8, 8, 1, DkImageFormat_RGBA8_Uint, 0, &textures_[0].image, &textures_[0].mem)) {
        log3d("placeholder texture failed");
        return false;
    }
    write_descriptor(0, &textures_[0].image);
    free_handles_.clear();
    for (uint32_t i = kMaxTextures - 1; i > 0; i--) free_handles_.push_back(i);
    ready_ = true;
    log3d("ready");
    return true;
}

// The parent has waited for the queue to go idle.
void DekoRenderer3D::cleanup() {
    ready_ = false;
    for (int s = 0; s < 2; s++) {
        for (const Dead& d : dead_[s])
            if (d.mem) dkMemBlockDestroy(d.mem);
        dead_[s].clear();
        for (DkMemBlock b : extra_[s]) dkMemBlockDestroy(b);
        extra_[s].clear();
    }
    for (Texture& t : textures_)
        if (t.mem) dkMemBlockDestroy(t.mem);
    textures_.clear();
    for (DkMemBlock* b : {&color_mem_, &attr_mem_, &depth_mem_, &clear_color_mem_, &clear_depth_mem_, &desc_mem_,
                          &staging_[0], &staging_[1]}) {
        if (*b) dkMemBlockDestroy(*b);
        *b = nullptr;
    }
}

void DekoRenderer3D::Reset() {
    if (ready_) texcache_.Reset();
    clear_bitmap_dirty_ = 3;
    rendered_ = false;
}

// ---------------------------------------------------------------------------
// Per-frame staging
// ---------------------------------------------------------------------------

void DekoRenderer3D::begin_epoch() {
    if (epoch_ == parent_.gpu_epoch()) return;
    epoch_ = parent_.gpu_epoch();
    const uint32_t s = parent_.slot();
    // VBlank has waited for this slot's last frame, and everything before it.
    for (const Dead& d : dead_[s]) {
        if (d.mem) dkMemBlockDestroy(d.mem);
        free_handles_.push_back(d.handle);
    }
    dead_[s].clear();
    for (DkMemBlock b : extra_[s]) dkMemBlockDestroy(b);
    extra_[s].clear();
    cur_block_ = staging_[s];
    cur_size_ = kStagingSize;
    cur_off_ = 0;
}

DkGpuAddr DekoRenderer3D::alloc(uint32_t size, uint32_t align, void** cpu) {
    begin_epoch();
    uint32_t off = align_up(cur_off_, align);
    if (off + size > cur_size_) {
        const uint32_t want = align_up(std::max(size, kStagingSize), DK_MEMBLOCK_ALIGNMENT);
        DkMemBlock b = make_memblock(want, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        if (!b) {
            log3d("staging block of %u bytes failed", want);
            return 0;
        }
        extra_[parent_.slot()].push_back(b);
        cur_block_ = b;
        cur_size_ = want;
        off = 0;
    }
    cur_off_ = off + size;
    *cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(cur_block_)) + off;
    return dkMemBlockGetGpuAddr(cur_block_) + off;
}

void DekoRenderer3D::copy_to_image(const DkImage* image, uint32_t layer, uint32_t w, uint32_t h,
                                   const void* data, uint32_t bytes) {
    void* cpu = nullptr;
    const DkGpuAddr gpu = alloc(bytes, 16, &cpu);
    if (!gpu) return;
    std::memcpy(cpu, data, bytes);
    DkImageView v;
    dkImageViewDefaults(&v, image);
    const DkCopyBuf src{gpu, 0, 0};
    const DkImageRect rect{0, 0, layer, w, h, 1};
    dkCmdBufCopyBufferToImage(parent_.cmd(), &src, &v, &rect, 0);
    stat_uploads_++;
    stat_upload_bytes_ += bytes;
}

// ---------------------------------------------------------------------------
// Polygons
// ---------------------------------------------------------------------------

// Consecutive polygons with the same key (and texture) can be one draw.
uint32_t DekoRenderer3D::poly_key(const Polygon* p) const {
    uint32_t key = (p->Attr >> 14) & 0x1;  // depth test
    if (p->IsShadowMask) return key | 0x30000;
    key |= poly_id(p) << 8;
    if (p->Translucent) {
        key |= p->IsShadow ? 0x20000 : 0x10000;
        key |= (p->Attr >> 10) & 0x2;  // depth write
        key |= (p->Attr >> 13) & 0x4;  // fog
        if (need_opaque(p)) key |= 0x4000;
    }
    return key;
}

void DekoRenderer3D::build_polygons() {
    num_polys_ = 0;
    any_translucent_ = false;
    const bool better = parent_.better_polygons();
    uint32_t nvtx = 0, nidx = 0;
    for (uint32_t i = 0; i < GPU3D.RenderNumPolygons; i++) {
        Polygon* p = GPU3D.RenderPolygonRAM[i];
        if (p->Degenerate) continue;
        Poly& out = polys_[num_polys_++];
        out.data = p;
        out.key = poly_key(p);
        if (p->Translucent) any_translucent_ = true;
        if (better && p->Type != 1 && p->NumVertices > 3) {  // (a fan around the centre: one more vertex)
            nvtx += p->NumVertices + 1;
            nidx += p->NumVertices * 3;
        } else {
            nvtx += p->NumVertices;
            nidx += p->NumVertices >= 3 ? (p->NumVertices - 2) * 3 : 2;
        }
    }
    if (!num_polys_) return;

    void* vcpu = nullptr;
    void* icpu = nullptr;
    vtx_bytes_ = nvtx * sizeof(Vtx);
    vtx_gpu_ = alloc(vtx_bytes_, 16, &vcpu);
    idx_gpu_ = vtx_gpu_ ? alloc(nidx * 2, 16, &icpu) : 0;
    if (!vtx_gpu_ || !idx_gpu_) {
        num_polys_ = 0;
        return;
    }
    Vtx* vout = static_cast<Vtx*>(vcpu);
    uint16_t* iout = static_cast<uint16_t*>(icpu);
    uint32_t v = 0, idx = 0;

    const bool tex_enable = GPU3D.RenderDispCnt & 1;
    uint32_t last_param = 0, last_pal = 0, last_tex = 0, last_layer = 0;

    for (int i = 0; i < num_polys_; i++) {
        Poly& rp = polys_[i];
        const Polygon* p = rp.data;

        const uint32_t param = p->TexParam & ~0xC00F0000u;
        uint32_t texword = 0;
        rp.tex = 0;
        if (tex_enable && ((param >> 26) & 7) != 0) {
            if (!last_tex || param != last_param || p->TexPalette != last_pal) {
                melonDS::u32* variant = nullptr;
                texcache_.GetTexture(param, p->TexPalette, last_tex, last_layer, variant);
                last_param = param;
                last_pal = p->TexPalette;
            }
            rp.tex = last_tex;
            if (last_tex)
                texword = last_layer | (((param >> 20) & 7) << 8) | (((param >> 23) & 7) << 11) |
                          (((p->TexParam >> 16) & 0xF) << 14) | (1u << 18);
        }

        const uint32_t first = v;
        auto put = [&](uint32_t j) {
            const Vertex* vt = p->Vertices[j];
            uint32_t z = (uint32_t)p->FinalZ[j];
            if (p->Attr & (1 << 14)) {  // "equal" passes within a margin on the DS
                const uint32_t margin = p->WBuffer ? 0xFF : 0x200;
                z = z > margin ? z - margin : 0;
            }
            Vtx o;
            // (1/16 pixel units, the VS divides them back. Upscaled: the sub-pixel position the core
            // keeps for the GL renderer (HiresPosition, 4 fraction bits), else the DS's own pixel.)
            if (parent_.scale() > 1) {
                o.x = (uint16_t)vt->HiresPosition[0];
                o.y = (uint16_t)vt->HiresPosition[1];
            } else {
                o.x = (uint16_t)(vt->FinalPosition[0] << 4);
                o.y = (uint16_t)(vt->FinalPosition[1] << 4);
            }
            o.z = z;
            o.w = (uint32_t)std::max<melonDS::s32>(p->FinalW[j], 1);
            for (int c = 0; c < 3; c++) o.color[c] = (uint8_t)(vt->FinalColor[c] >> 1);
            o.color[3] = (uint8_t)((p->Attr >> 16) & 0x1F);
            o.s = vt->TexCoords[0];
            o.t = vt->TexCoords[1];
            o.attr = p->Attr;
            o.tex = texword;
            vout[v++] = o;
        };

        rp.first_index = idx;
        rp.line = p->Type == 1;
        if (rp.line) {
            // The first vertex, and the first one somewhere else.
            put(0);
            for (uint32_t j = 1; j < p->NumVertices; j++) {
                if (p->Vertices[j]->FinalPosition[0] == p->Vertices[0]->FinalPosition[0] &&
                    p->Vertices[j]->FinalPosition[1] == p->Vertices[0]->FinalPosition[1])
                    continue;
                put(j);
                iout[idx++] = (uint16_t)first;
                iout[idx++] = (uint16_t)(first + 1);
                break;
            }
        } else if (better && p->NumVertices > 3) {
            // GLRenderer3D's 'better' splitting: a centre vertex (position averaged, Z/colour/texture
            // coordinates averaged perspective-correctly through 1/W), then a fan of one triangle per edge.
            const uint32_t n = p->NumVertices;
            v++;  // (the centre goes first, filled in once the corners are out)
            uint32_t cx = 0, cy = 0;
            float cw = 0, cz = 0, cr = 0, cg = 0, cb = 0, cs = 0, ct = 0;
            for (uint32_t j = 0; j < n; j++) {
                put(j);
                const Vtx& o = vout[v - 1];
                cx += o.x, cy += o.y;
                const float fw = float(std::max<melonDS::s32>(p->FinalW[j], 1)) * float(n);
                cw += 1.0f / fw;
                cz += p->WBuffer ? float(o.z) / fw : float(o.z);  // (o.z: after the "equal" margin)
                cr += float(o.color[0]) / fw, cg += float(o.color[1]) / fw, cb += float(o.color[2]) / fw;
                cs += float(o.s) / fw, ct += float(o.t) / fw;
                if (j >= 1) {
                    iout[idx++] = (uint16_t)first;
                    iout[idx++] = (uint16_t)(v - 2);
                    iout[idx++] = (uint16_t)(v - 1);
                }
            }
            iout[idx++] = (uint16_t)first;
            iout[idx++] = (uint16_t)(v - 1);
            iout[idx++] = (uint16_t)(first + 1);
            cw = 1.0f / cw;
            cz = p->WBuffer ? cz * cw : cz / float(n);
            Vtx c = vout[first + 1];  // (attr, tex word and alpha as the corners')
            c.x = (uint16_t)(cx / n);
            c.y = (uint16_t)(cy / n);
            c.z = (uint32_t)cz;
            c.w = std::max<uint32_t>((uint32_t)cw, 1);
            c.color[0] = (uint8_t)std::clamp(cr * cw, 0.0f, 255.0f);
            c.color[1] = (uint8_t)std::clamp(cg * cw, 0.0f, 255.0f);
            c.color[2] = (uint8_t)std::clamp(cb * cw, 0.0f, 255.0f);
            c.s = (int16_t)std::lround(cs * cw);
            c.t = (int16_t)std::lround(ct * cw);
            vout[first] = c;
        } else {
            for (uint32_t j = 0; j < p->NumVertices; j++) {
                put(j);
                if (j < 2) continue;
                iout[idx++] = (uint16_t)first;
                iout[idx++] = (uint16_t)(v - 2);
                iout[idx++] = (uint16_t)(v - 1);
            }
        }
        rp.num_indices = idx - rp.first_index;
    }
}

// ---------------------------------------------------------------------------
// State and draws
// ---------------------------------------------------------------------------

DekoShaderId DekoRenderer3D::mode_fs(int mode) const {
    static constexpr DekoShaderId ids[2][3] = {
        {DekoShaderId::Opaque3DZFS, DekoShaderId::Translucent3DZFS, DekoShaderId::ShadowMask3DZFS},
        {DekoShaderId::Opaque3DWFS, DekoShaderId::Translucent3DWFS, DekoShaderId::ShadowMask3DWFS}};
    return ids[GPU3D.RenderPolygonRAM[0]->WBuffer ? 1 : 0][mode];
}

void DekoRenderer3D::bind_state(const State& s) {
    DkCmdBuf cmd = parent_.cmd();
    const bool all = !cur_valid_;
    if (all || s.fs != cur_.fs) parent_.shaders().BindProgram(cmd, DekoShaderId::Render3DVS, s.fs);
    if (all || s.blend != cur_.blend) {
        DkColorState cs;
        dkColorStateDefaults(&cs);
        dkColorStateSetBlendEnable(&cs, 0, s.blend);
        dkColorStateSetBlendEnable(&cs, 1, false);
        dkCmdBufBindColorState(cmd, &cs);
    }
    if (all || s.mask_color != cur_.mask_color || s.mask_attr != cur_.mask_attr) {
        DkColorWriteState cw;
        dkColorWriteStateDefaults(&cw);
        cw.masks = s.mask_color | (uint32_t(s.mask_attr) << 4);
        dkCmdBufBindColorWriteState(cmd, &cw);
    }
    if (all || s.depth != cur_.depth || s.depth_write != cur_.depth_write || s.stencil != cur_.stencil ||
        s.stencil_zfail != cur_.stencil_zfail || s.stencil_pass != cur_.stencil_pass) {
        DkDepthStencilState ds;
        dkDepthStencilStateDefaults(&ds);
        ds.depthTestEnable = true;
        ds.depthWriteEnable = s.depth_write;
        ds.depthCompareOp = s.depth;
        ds.stencilTestEnable = true;
        ds.stencilFrontFailOp = ds.stencilBackFailOp = DkStencilOp_Keep;
        ds.stencilFrontDepthFailOp = ds.stencilBackDepthFailOp = s.stencil_zfail;
        ds.stencilFrontPassOp = ds.stencilBackPassOp = s.stencil_pass;
        ds.stencilFrontCompareOp = ds.stencilBackCompareOp = s.stencil;
        dkCmdBufBindDepthStencilState(cmd, &ds);
    }
    if (all || s.stencil_write != cur_.stencil_write || s.stencil_ref != cur_.stencil_ref ||
        s.stencil_mask != cur_.stencil_mask)
        dkCmdBufSetStencil(cmd, DkFace_FrontAndBack, s.stencil_write, s.stencil_ref, s.stencil_mask);
    cur_ = s;
    cur_valid_ = true;
}

void DekoRenderer3D::draw_range(int first, uint32_t indices, uint32_t tex) {
    if (!indices) return;
    DkCmdBuf cmd = parent_.cmd();
    if (tex && tex != cur_tex_) {
        dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(tex, 0));
        cur_tex_ = tex;
    }
    dkCmdBufDrawIndexed(cmd, polys_[first].line ? DkPrimitive_Lines : DkPrimitive_Triangles, indices, 1,
                        polys_[first].first_index, 0, 0);
    stat_draws_++;
}

int DekoRenderer3D::draw_one(int i) {
    draw_range(i, polys_[i].num_indices, polys_[i].tex);
    return 1;
}

int DekoRenderer3D::draw_batch(int i) {
    uint32_t tex = polys_[i].tex, indices = 0;
    int end = i;
    for (; end < num_polys_; end++) {
        const Poly& p = polys_[end];
        if (p.line != polys_[i].line || p.key != polys_[i].key) break;
        if (p.tex && tex && p.tex != tex) break;  // (an untextured polygon fits any batch)
        if (p.tex) tex = p.tex;
        indices += p.num_indices;
    }
    draw_range(i, indices, tex);
    return end - i;
}

void DekoRenderer3D::bind_targets(bool with_depth_and_attr) {
    DkCmdBuf cmd = parent_.cmd();
    DkImageView color, attr, depth;
    dkImageViewDefaults(&color, &color_);
    dkImageViewDefaults(&attr, &attr_);
    dkImageViewDefaults(&depth, &depth_);
    const DkImageView* targets[2] = {&color, &attr};
    dkCmdBufBindRenderTargets(cmd, targets, with_depth_and_attr ? 2 : 1, with_depth_and_attr ? &depth : nullptr);
    const DkViewport vp{0, 0, (float)parent_.screen_w(), (float)parent_.screen_h(), 0, 1};
    dkCmdBufSetViewports(cmd, 0, &vp, 1);
    const DkScissor sc{0, 0, parent_.screen_w(), parent_.screen_h()};
    dkCmdBufSetScissors(cmd, 0, &sc, 1);
}

void DekoRenderer3D::bind_frame_state() {
    DkCmdBuf cmd = parent_.cmd();
    dkCmdBufBindImageDescriptorSet(cmd, img_desc_, kDescCount);
    dkCmdBufBindSamplerDescriptorSet(cmd, smp_desc_, 1);
    dkCmdBufBarrier(cmd, DkBarrier_None, DkInvalidateFlags_Descriptors);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(0, 0));
    cur_tex_ = 0;
    cur_valid_ = false;
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, cfg_gpu_, align_up(sizeof(Config), DK_UNIFORM_BUF_ALIGNMENT));
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd, &rs);
    // DISP3DCNT bit 3: alpha blending. Alpha keeps the larger of the two.
    const bool blend = GPU3D.RenderDispCnt & (1 << 3);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    dkBlendStateSetOps(&bs, DkBlendOp_Add, DkBlendOp_Max);
    dkBlendStateSetFactors(&bs, blend ? DkBlendFactor_SrcAlpha : DkBlendFactor_One,
                           blend ? DkBlendFactor_InvSrcAlpha : DkBlendFactor_Zero, DkBlendFactor_One,
                           DkBlendFactor_One);
    dkCmdBufBindBlendStates(cmd, 0, &bs, 1);
}

// ---------------------------------------------------------------------------
// The clear plane
// ---------------------------------------------------------------------------

void DekoRenderer3D::update_clear_bitmap() {
    std::vector<uint32_t> tmp(256 * 256);
    if (clear_bitmap_dirty_ & 1) {
        const auto* vram = reinterpret_cast<const uint16_t*>(&GPU.VRAMFlat_Texture[0x40000]);
        for (size_t i = 0; i < tmp.size(); i++) {
            const uint32_t c = vram[i];
            uint32_t r = (c << 1) & 0x3E, g = (c >> 4) & 0x3E, b = (c >> 9) & 0x3E;
            r += r != 0;
            g += g != 0;
            b += b != 0;
            tmp[i] = r | (g << 8) | (b << 16) | ((c & 0x8000) ? 31u << 24 : 0);
        }
        copy_to_image(&clear_color_, 0, 256, 256, tmp.data(), 256 * 256 * 4);
    }
    if (clear_bitmap_dirty_ & 2) {
        const auto* vram = reinterpret_cast<const uint16_t*>(&GPU.VRAMFlat_Texture[0x60000]);
        for (size_t i = 0; i < tmp.size(); i++)
            tmp[i] = ((vram[i] & 0x7FFFu) * 0x200 + 0x1FF) | ((vram[i] & 0x8000u) << 9);
        copy_to_image(&clear_depth_, 0, 256, 256, tmp.data(), 256 * 256 * 4);
    }
    clear_bitmap_dirty_ = 0;
}

void DekoRenderer3D::clear_buffers() {
    DkCmdBuf cmd = parent_.cmd();
    const uint32_t a1 = GPU3D.RenderClearAttr1, a2 = GPU3D.RenderClearAttr2;
    const float depth = float((a2 & 0x7FFF) * 0x200 + 0x1FF) / 16777216.0f;
    dkCmdBufClearColorFloat(cmd, 0, 0xF, float(a1 & 0x1F) / 31.0f, float((a1 >> 5) & 0x1F) / 31.0f,
                            float((a1 >> 10) & 0x1F) / 31.0f, float((a1 >> 16) & 0x1F) / 31.0f);
    dkCmdBufClearColorFloat(cmd, 1, 0xF, float((a1 >> 24) & 0x3F) / 63.0f, 0, float((a1 >> 15) & 1), 1);
    dkCmdBufClearDepthStencil(cmd, true, depth, 0xFF, 0xFF);

    if (!(GPU3D.RenderDispCnt & (1 << 14))) return;
    // Clear bitmap: the same buffers, filled from texture memory.
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cmd, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    cw.masks = 0xFF;
    dkCmdBufBindColorWriteState(cmd, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthCompareOp = DkCompareOp_Always;
    dkCmdBufBindDepthStencilState(cmd, &ds);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(kDescClearColor, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 1, dkMakeTextureHandle(kDescClearDepth, 0));
    parent_.shaders().BindProgram(cmd, DekoShaderId::FullscreenVS, DekoShaderId::ClearBitmap3DFS);
    dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(0, 0));
}

// ---------------------------------------------------------------------------
// The scene (GLRenderer3D::RenderSceneChunk)
// ---------------------------------------------------------------------------
//
// Stencil values: 0xFF background, 0xFE shadow mask on background,
// 00pppppp opaque polygon ID p, 01pppppp translucent polygon ID p,
// bit 7 (third pass) shadow mask.
// Translucent polygons draw on opaque pixels, and on translucent pixels of
// another polygon ID.

// One translucent (or shadow) polygon or batch; moves i past what it drew.
void DekoRenderer3D::draw_translucent(int& i, bool background_pass) {
    const Polygon* p = polys_[i].data;
    const uint8_t id = (uint8_t)poly_id(p);
    const uint8_t fog = (GPU3D.RenderDispCnt & (1 << 7)) ? 0x4 : 0;
    const bool split = need_opaque(p);

    if (split) {  // its opaque pixels first
        State s;
        s.fs = mode_fs(0);
        s.mask_attr = 0x3 | fog;
        s.depth = depth_op(p);
        s.depth_write = true;
        s.stencil_pass = DkStencilOp_Replace;
        s.stencil_ref = id;
        bind_state(s);
        draw_one(i);
    }

    State s;
    s.fs = mode_fs(1);
    s.mask_attr = (p->Attr & (1 << 15)) ? 0 : fog;
    s.depth = depth_op(p);
    s.depth_write = (p->Attr & (1 << 11)) != 0;

    if (background_pass) {
        if (p->IsShadow) {
            // A shadow on the clear plane shows only where their polygon IDs match.
            if (id != ((GPU3D.RenderClearAttr1 >> 24) & 0x3F)) {
                i++;
                return;
            }
            s.blend = true;
            s.stencil_ref = 0xFE;
            s.stencil_mask = 0xFF;
        } else {
            s.stencil_ref = 0xFF;
            s.stencil_mask = 0xFE;
        }
        // Background (all ones) inverted under this mask becomes 0x40 | id.
        s.stencil = DkCompareOp_Equal;
        s.stencil_pass = DkStencilOp_Invert;
        s.stencil_write = (uint8_t)~(0x40 | id);
        bind_state(s);
        i += split ? draw_one(i) : draw_batch(i);
        return;
    }

    if (p->IsShadow) {
        // No shadow on a surface with the shadow's own polygon ID.
        State c = s;
        c.mask_color = c.mask_attr = 0;
        c.depth_write = false;
        c.stencil = DkCompareOp_Equal;
        c.stencil_ref = id;
        c.stencil_mask = 0x3F;
        c.stencil_pass = DkStencilOp_Zero;
        c.stencil_write = 0x80;
        bind_state(c);
        draw_one(i);

        s.blend = true;
        s.stencil = DkCompareOp_Equal;
        s.stencil_ref = 0xC0 | id;
        s.stencil_mask = 0x80;
        s.stencil_pass = DkStencilOp_Replace;
        s.stencil_write = 0x7F;
        bind_state(s);
        i += draw_one(i);
        return;
    }

    s.blend = true;
    s.stencil = DkCompareOp_NotEqual;
    s.stencil_ref = 0x40 | id;
    s.stencil_mask = 0x7F;
    s.stencil_pass = DkStencilOp_Replace;
    s.stencil_write = 0x7F;
    bind_state(s);
    i += split ? draw_one(i) : draw_batch(i);
}

void DekoRenderer3D::draw_scene() {
    const uint8_t fog = (GPU3D.RenderDispCnt & (1 << 7)) ? 0x4 : 0;

    // Pass 1: opaque polygons.
    for (int i = 0; i < num_polys_;) {
        const Polygon* p = polys_[i].data;
        if (p->IsShadowMask || p->Translucent) {
            i++;
            continue;
        }
        State s;
        s.fs = mode_fs(0);
        s.mask_attr = 0x3 | fog;
        s.depth = depth_op(p);
        s.depth_write = true;
        s.stencil_pass = DkStencilOp_Replace;
        s.stencil_ref = (uint8_t)poly_id(p);
        bind_state(s);
        i += draw_batch(i);
    }
    if (!any_translucent_) return;

    // Pass 2: translucent pixels on a transparent clear plane, unblended.
    if ((GPU3D.RenderClearAttr1 & 0x001F0000) == 0) {
        for (int i = 0; i < num_polys_;) {
            const Polygon* p = polys_[i].data;
            if (p->IsShadowMask) {
                State s;  // where it is behind something: 0xFF becomes 0xFE
                s.fs = mode_fs(2);
                s.mask_color = 0;
                s.stencil = DkCompareOp_Equal;
                s.stencil_ref = 0xFF;
                s.stencil_zfail = DkStencilOp_Invert;
                s.stencil_write = 0x01;
                bind_state(s);
                i += draw_batch(i);
            } else if (p->Translucent) {
                draw_translucent(i, true);
            } else {
                i++;
            }
        }
    }

    // Pass 3: translucent pixels on everything else.
    for (int i = 0; i < num_polys_;) {
        const Polygon* p = polys_[i].data;
        if (p->IsShadowMask) {
            dkCmdBufClearDepthStencil(parent_.cmd(), false, 0, 0x80, 0);
            State s;  // where it is behind something: set bit 7
            s.fs = mode_fs(2);
            s.mask_color = 0;
            s.stencil_ref = 0x80;
            s.stencil_mask = 0x80;
            s.stencil_zfail = DkStencilOp_Replace;
            s.stencil_write = 0x80;
            bind_state(s);
            i += draw_batch(i);
        } else if (p->Translucent) {
            draw_translucent(i, false);
        } else {
            i++;
        }
    }
}

// Edge marking, then fog: full-screen passes that read depth and attributes.
void DekoRenderer3D::draw_final_passes() {
    const uint32_t dispcnt = GPU3D.RenderDispCnt;
    if (!(dispcnt & ((1 << 5) | (1 << 7)))) return;
    DkCmdBuf cmd = parent_.cmd();
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    bind_targets(false);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(kDescDepth, 0));
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 1, dkMakeTextureHandle(kDescAttr, 0));
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false;
    ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cmd, &ds);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, true);
    dkCmdBufBindColorState(cmd, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    cw.masks = 0xF;
    dkCmdBufBindColorWriteState(cmd, &cw);

    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    if (dispcnt & (1 << 5)) {
        dkBlendStateSetFactors(&bs, DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha, DkBlendFactor_Zero,
                               DkBlendFactor_One);
        dkCmdBufBindBlendStates(cmd, 0, &bs, 1);
        parent_.shaders().BindProgram(cmd, DekoShaderId::FullscreenVS, DekoShaderId::Edge3DFS);
        dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    }
    if (dispcnt & (1 << 7)) {
        const bool alpha_only = dispcnt & (1 << 6);
        dkBlendStateSetFactors(&bs, alpha_only ? DkBlendFactor_Zero : DkBlendFactor_ConstColor,
                               alpha_only ? DkBlendFactor_One : DkBlendFactor_InvSrcAlpha,
                               DkBlendFactor_ConstAlpha, DkBlendFactor_InvSrcAlpha);
        dkCmdBufBindBlendStates(cmd, 0, &bs, 1);
        const uint32_t c = GPU3D.RenderFogColor;
        dkCmdBufSetBlendConst(cmd, float(c & 0x1F) / 31.0f, float((c >> 5) & 0x1F) / 31.0f,
                              float((c >> 10) & 0x1F) / 31.0f, float((c >> 16) & 0x1F) / 31.0f);
        parent_.shaders().BindProgram(cmd, DekoShaderId::FullscreenVS, DekoShaderId::Fog3DFS);
        dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
    }
}

void DekoRenderer3D::RenderFrame() {
    if (!ready_) return;
    const auto t0 = std::chrono::steady_clock::now();
    melonDS::u8 clear_dirty = 0;
    const bool tex_changed = texcache_.Update(clear_dirty);
    clear_bitmap_dirty_ |= clear_dirty;
    if (!tex_changed && GPU3D.RenderFrameIdentical && rendered_) return;
    for (int i = (int)DekoShaderId::Render3DVS; i < (int)DekoShaderId::kCount; i++)
        if (!parent_.shaders().Compiled((DekoShaderId)i)) return;

    DkCmdBuf cmd = parent_.cmd();
    // Earlier draws may still read the picture, and the textures about to be replaced.
    dkCmdBufBarrier(cmd, DkBarrier_Full, 0);

    void* cpu = nullptr;
    const uint32_t cfg_size = align_up(sizeof(Config), DK_UNIFORM_BUF_ALIGNMENT);
    cfg_gpu_ = alloc(cfg_size, DK_UNIFORM_BUF_ALIGNMENT, &cpu);
    if (!cfg_gpu_) return;
    Config cfg = {};
    auto rgb = [](float* out, uint32_t c) {
        out[0] = float(c & 0x1F) / 31.0f;
        out[1] = float((c >> 5) & 0x1F) / 31.0f;
        out[2] = float((c >> 10) & 0x1F) / 31.0f;
    };
    for (int i = 0; i < 32; i++) rgb(cfg.toon[i], GPU3D.RenderToonTable[i]);
    for (int i = 0; i < 8; i++) rgb(cfg.edge[i], GPU3D.RenderEdgeTable[i]);
    for (int i = 0; i < 34; i++) cfg.fog_density[i][0] = float(GPU3D.RenderFogDensityTable[i]) / 127.0f;
    cfg.misc[0] = GPU3D.RenderDispCnt;
    cfg.misc[1] = GPU3D.RenderFogOffset;
    cfg.misc[2] = GPU3D.RenderFogShift;
    cfg.misc[3] = GPU3D.RenderAlphaRef;
    cfg.clear[0] = (GPU3D.RenderClearAttr2 >> 16) & 0xFF;
    cfg.clear[1] = (GPU3D.RenderClearAttr2 >> 24) & 0xFF;
    cfg.clear[2] = (GPU3D.RenderClearAttr1 >> 24) & 0x3F;
    cfg.clear[3] = parent_.scale();  // (the edge and fog passes read the targets at this scale)
    cfg.tex[0] = (uint32_t)std::clamp(melonDS::FfccSmoothTex, 0, 3);  // (apply_video sets it, as for the GL renderer)
    std::memcpy(cpu, &cfg, sizeof(cfg));

    if (GPU3D.RenderDispCnt & (1 << 14)) update_clear_bitmap();
    build_polygons();  // (uploads new textures)
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);

    bind_frame_state();
    bind_targets(true);
    clear_buffers();
    if (num_polys_) {
        const DkVtxBufferState buf = {sizeof(Vtx), 0};
        const DkVtxAttribState attribs[5] = {
            attrib(0, DkVtxAttribSize_2x16, DkVtxAttribType_Uint),   // x, y
            attrib(4, DkVtxAttribSize_2x32, DkVtxAttribType_Uint),   // z, w
            attrib(12, DkVtxAttribSize_4x8, DkVtxAttribType_Uint),   // colour, alpha
            attrib(16, DkVtxAttribSize_2x16, DkVtxAttribType_Sint),  // s, t
            attrib(20, DkVtxAttribSize_2x32, DkVtxAttribType_Uint),  // attr, tex
        };
        dkCmdBufBindVtxAttribState(cmd, attribs, 5);
        dkCmdBufBindVtxBufferState(cmd, &buf, 1);
        dkCmdBufBindVtxBuffer(cmd, 0, vtx_gpu_, vtx_bytes_);
        dkCmdBufBindIdxBuffer(cmd, DkIdxFormat_Uint16, idx_gpu_);
        draw_scene();
    }
    draw_final_passes();
    // The 2D compositor samples the picture, through its own descriptors.
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    rendered_ = true;

    stat_polys_ += num_polys_;
    stat_s_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (++stat_frames_ == 60) {
        log3d("60 frames: avg %llu polygons, %llu draws, %.3f ms CPU; %llu uploads (%llu KB); DISP3DCNT %04x",
              (unsigned long long)(stat_polys_ / 60), (unsigned long long)(stat_draws_ / 60), stat_s_ / 60 * 1000.0,
              (unsigned long long)stat_uploads_, (unsigned long long)(stat_upload_bytes_ >> 10),
              (unsigned)GPU3D.RenderDispCnt);
        stat_frames_ = stat_polys_ = stat_draws_ = stat_uploads_ = stat_upload_bytes_ = 0;
        stat_s_ = 0;
    }
}
