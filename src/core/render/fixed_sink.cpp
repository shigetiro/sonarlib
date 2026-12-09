// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/fixed_sink.hpp"

#include "render/null_sink.hpp"
#include "render/texture_convert.hpp"
#include "runtime/pacer.hpp"
#include "runtime/window.hpp"
#if defined(SONAR_WITH_UI)
#include "render/fixed_ui_renderer.hpp"
#include "ui/ui.hpp"
#endif

#include <sonar/base/handle_pool.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/log.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#if defined(SL_PLATFORM_DREAMCAST)
#include <malloc.h>
extern "C" void* sbrk(intptr_t);
extern "C" void sl_dc_vram_mesh_pool(void** base, uint32_t* size);
#endif

namespace sonar::render {
namespace {

constexpr const char* log_module = "fixed";

#if defined(SL_PLATFORM_DREAMCAST)
// Thread-safe first-fit coalescing allocator over the dedicated 1.0 MiB PowerVR2 VRAM mesh pool carved out in
// Gl1Driver::init(). Offloads static 3D vertex/normal/index/morph arrays out of 16 MB Main RAM into 8 MB VRAM.
class DcVramMeshPool {
  public:
    static DcVramMeshPool& instance() {
        static DcVramMeshPool pool;
        return pool;
    }

    void* alloc(size_t bytes) {
        if (bytes == 0)
            return nullptr;
        const uint32_t need = static_cast<uint32_t>((bytes + 31u) & ~size_t{31u});
        std::lock_guard lock(mutex_);
        if (!inited_) {
            inited_ = true;
            void* p = nullptr;
            uint32_t sz = 0;
            sl_dc_vram_mesh_pool(&p, &sz);
            if (p && sz >= 32u) {
                base_ = static_cast<uint8_t*>(p);
                total_ = sz;
                (void)blocks_.push_back(Block{0, sz, true});
            }
        }
        if (!base_)
            return nullptr;
        for (size_t i = 0; i < blocks_.size(); ++i) {
            if (!blocks_[i].free || blocks_[i].size < need)
                continue;
            const uint32_t off = blocks_[i].off;
            const uint32_t rem = blocks_[i].size - need;
            if (rem >= 32u && blocks_.push_back(Block{})) {
                for (size_t j = blocks_.size() - 1; j > i + 1; --j)
                    blocks_[j] = blocks_[j - 1];
                blocks_[i].size = need;
                blocks_[i + 1] = Block{off + need, rem, true};
            }
            blocks_[i].free = false;
            return base_ + off;
        }
        return nullptr;
    }

    void free(void* ptr) {
        if (!ptr)
            return;
        std::lock_guard lock(mutex_);
        if (!base_)
            return;
        const auto addr = reinterpret_cast<uintptr_t>(ptr);
        const auto base_addr = reinterpret_cast<uintptr_t>(base_);
        if (addr < base_addr || addr >= base_addr + total_)
            return;
        const uint32_t off = static_cast<uint32_t>(addr - base_addr);
        for (size_t i = 0; i < blocks_.size(); ++i) {
            if (blocks_[i].off != off)
                continue;
            blocks_[i].free = true;
            if (i + 1 < blocks_.size() && blocks_[i + 1].free) {
                blocks_[i].size += blocks_[i + 1].size;
                for (size_t j = i + 1; j + 1 < blocks_.size(); ++j)
                    blocks_[j] = blocks_[j + 1];
                blocks_.pop_back();
            }
            if (i > 0 && blocks_[i - 1].free) {
                blocks_[i - 1].size += blocks_[i].size;
                for (size_t j = i; j + 1 < blocks_.size(); ++j)
                    blocks_[j] = blocks_[j + 1];
                blocks_.pop_back();
            }
            return;
        }
    }

  private:
    struct Block {
        uint32_t off = 0;
        uint32_t size = 0;
        bool free = false;
    };

    std::mutex mutex_;
    uint8_t* base_ = nullptr;
    uint32_t total_ = 0;
    bool inited_ = false;
    Vector<Block> blocks_;
};

// Read-only typed array that stores elements in PowerVR2 VRAM (via 32-bit word writes to satisfy Dreamcast's 64-bit
// VRAM bus) and transparently falls back to Main RAM when the VRAM mesh pool is full.
template <typename T>
class VramArray {
  public:
    VramArray() = default;
    ~VramArray() { clear(); }
    VramArray(const VramArray&) = delete;
    VramArray& operator=(const VramArray&) = delete;
    VramArray(VramArray&& o) noexcept : vram_(o.vram_), vram_count_(o.vram_count_), ram_(std::move(o.ram_)) {
        o.vram_ = nullptr;
        o.vram_count_ = 0;
    }
    VramArray& operator=(VramArray&& o) noexcept {
        if (this != &o) {
            clear();
            vram_ = o.vram_;
            vram_count_ = o.vram_count_;
            ram_ = std::move(o.ram_);
            o.vram_ = nullptr;
            o.vram_count_ = 0;
        }
        return *this;
    }

    void clear() {
        if (vram_) {
            DcVramMeshPool::instance().free(vram_);
            vram_ = nullptr;
            vram_count_ = 0;
        }
        ram_.clear();
    }

    [[nodiscard]] bool assign(const T* src, size_t count) {
        clear();
        if (count == 0)
            return true;
        const size_t bytes = count * sizeof(T);
        // Offload larger static 3D geometry arrays (> 2 KiB) into the 832 KiB PowerVR2 VRAM mesh pool so 16 MB Main
        // RAM retains headroom for PSO's unified heap, lazy models, and VMU saves; keep tiny arrays in cached RAM.
        if (bytes <= 2048u) {
            const struct mallinfo mi = mallinfo();
            const uintptr_t brk = reinterpret_cast<uintptr_t>(sbrk(0));
            constexpr uintptr_t top = 0x8cfef000u;
            const uint32_t unmapped = brk < top ? static_cast<uint32_t>(top - brk) : 0u;
            const uint32_t free_ram = static_cast<uint32_t>(mi.fordblks) + unmapped;
            if (free_ram >= (768u << 10) && ram_.assign(src, count))
                return true;
        }
        if (void* p = DcVramMeshPool::instance().alloc(bytes)) {
            const auto* sb = reinterpret_cast<const uint8_t*>(src);
            auto* dst = static_cast<volatile uint32_t*>(p);
            const size_t words = bytes / 4u;
            for (size_t i = 0; i < words; ++i) {
                uint32_t w;
                std::memcpy(&w, sb + i * 4u, 4);
                dst[i] = w;
            }
            const size_t rem = bytes & 3u;
            if (rem != 0) {
                uint32_t tail = 0;
                std::memcpy(&tail, sb + words * 4u, rem);
                dst[words] = tail;
            }
            vram_ = static_cast<T*>(p);
            vram_count_ = count;
            return true;
        }
        return ram_.assign(src, count);
    }

    const T* data() const { return vram_ ? vram_ : ram_.data(); }
    size_t size() const { return vram_ ? vram_count_ : ram_.size(); }
    bool empty() const { return size() == 0; }
    const T& operator[](size_t i) const { return vram_ ? vram_[i] : ram_[i]; }

  private:
    T* vram_ = nullptr;
    size_t vram_count_ = 0;
    Vector<T> ram_;
};
#else
template <typename T>
using VramArray = Vector<T>;
#endif

// Draw pass buckets matching PowerVR2 TA hardware lists and maximizing early-Z on legacy GPUs.
constexpr uint8_t bucket_opaque = 0;
constexpr uint8_t bucket_punch_through = 1;
constexpr uint8_t bucket_translucent = 2;

gpu::Primitive to_gpu_primitive(sl_primitive p) {
    switch (p) {
    case SL_PRIMITIVE_TRIANGLES: return gpu::Primitive::triangle_list;
    case SL_PRIMITIVE_TRIANGLE_STRIP: return gpu::Primitive::triangle_strip;
    case SL_PRIMITIVE_LINES: return gpu::Primitive::line_list;
    case SL_PRIMITIVE_POINTS: return gpu::Primitive::point_list;
    default: return gpu::Primitive::triangle_list;
    }
}

gpu::CullMode to_gpu_cull(sl_cull c) {
    switch (c) {
    case SL_CULL_BACK: return gpu::CullMode::back;
    case SL_CULL_FRONT: return gpu::CullMode::front;
    case SL_CULL_NONE: return gpu::CullMode::none;
    }
    return gpu::CullMode::back;
}

gpu::CompareOp to_gpu_depth_compare(sl_depth_compare c) {
    switch (c) {
    case SL_DEPTH_LEQUAL: return gpu::CompareOp::less_equal;
    case SL_DEPTH_LESS: return gpu::CompareOp::less;
    case SL_DEPTH_EQUAL: return gpu::CompareOp::equal;
    case SL_DEPTH_GEQUAL: return gpu::CompareOp::greater_equal;
    case SL_DEPTH_GREATER: return gpu::CompareOp::greater;
    case SL_DEPTH_NEQUAL: return gpu::CompareOp::not_equal;
    case SL_DEPTH_NEVER: return gpu::CompareOp::never;
    }
    return gpu::CompareOp::less_equal;
}

gpu::CompareOp to_gpu_alpha_compare(uint8_t c) {
    switch (c) {
    case SL_ALPHA_COMPARE_NEVER: return gpu::CompareOp::never;
    case SL_ALPHA_COMPARE_LESS: return gpu::CompareOp::less;
    case SL_ALPHA_COMPARE_EQUAL: return gpu::CompareOp::equal;
    case SL_ALPHA_COMPARE_LEQUAL: return gpu::CompareOp::less_equal;
    case SL_ALPHA_COMPARE_GREATER: return gpu::CompareOp::greater;
    case SL_ALPHA_COMPARE_NEQUAL: return gpu::CompareOp::not_equal;
    case SL_ALPHA_COMPARE_GEQUAL: return gpu::CompareOp::greater_equal;
    case SL_ALPHA_COMPARE_ALWAYS: return gpu::CompareOp::always;
    default: return gpu::CompareOp::always;
    }
}

gpu::BlendFactor to_gpu_blend_factor(uint8_t f) {
    switch (f) {
    case SL_BLEND_FACTOR_ZERO: return gpu::BlendFactor::zero;
    case SL_BLEND_FACTOR_ONE: return gpu::BlendFactor::one;
    case SL_BLEND_FACTOR_SRC_COLOR: return gpu::BlendFactor::src_color;
    case SL_BLEND_FACTOR_INV_SRC_COLOR: return gpu::BlendFactor::one_minus_src_color;
    case SL_BLEND_FACTOR_DST_COLOR: return gpu::BlendFactor::dst_color;
    case SL_BLEND_FACTOR_INV_DST_COLOR: return gpu::BlendFactor::one_minus_dst_color;
    case SL_BLEND_FACTOR_SRC_ALPHA: return gpu::BlendFactor::src_alpha;
    case SL_BLEND_FACTOR_INV_SRC_ALPHA: return gpu::BlendFactor::one_minus_src_alpha;
    case SL_BLEND_FACTOR_DST_ALPHA: return gpu::BlendFactor::dst_alpha;
    case SL_BLEND_FACTOR_INV_DST_ALPHA: return gpu::BlendFactor::one_minus_dst_alpha;
    default: return gpu::BlendFactor::one;
    }
}

gpu::AddressMode to_gpu_wrap(sl_wrap w) {
    switch (w) {
    case SL_WRAP_REPEAT: return gpu::AddressMode::repeat;
    case SL_WRAP_CLAMP: return gpu::AddressMode::clamp_to_edge;
    case SL_WRAP_MIRROR: return gpu::AddressMode::mirrored_repeat;
    }
    return gpu::AddressMode::repeat;
}

gpu::Filter to_gpu_filter(sl_filter f) { return f == SL_FILTER_NEAREST ? gpu::Filter::nearest : gpu::Filter::linear; }

uint32_t pack_rgba_u8(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) | (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

uint32_t pack_rgba_f(float r, float g, float b, float a) {
    const auto c = [](float v) -> uint8_t {
        return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return pack_rgba_u8(c(r), c(g), c(b), c(a));
}

uint32_t modulate_rgba8(uint32_t a, uint32_t b) {
    if (b == 0xFFFFFFFFu)
        return a;
    if (a == 0xFFFFFFFFu)
        return b;
    const uint32_t r = ((a & 0xFFu) * (b & 0xFFu) + 127u) / 255u;
    const uint32_t g = (((a >> 8) & 0xFFu) * ((b >> 8) & 0xFFu) + 127u) / 255u;
    const uint32_t bl = (((a >> 16) & 0xFFu) * ((b >> 16) & 0xFFu) + 127u) / 255u;
    const uint32_t al = (((a >> 24) & 0xFFu) * ((b >> 24) & 0xFFu) + 127u) / 255u;
    return r | (g << 8) | (bl << 16) | (al << 24);
}

// Decodes a vertex attribute into up to 4 floats.
void read_attr(const uint8_t* ptr, sl_vertex_format fmt, float out[4]) {
    out[0] = out[1] = out[2] = 0.0f;
    out[3] = 1.0f;
    switch (fmt) {
    case SL_VERTEX_FLOAT1: std::memcpy(out, ptr, 4); break;
    case SL_VERTEX_FLOAT2: std::memcpy(out, ptr, 8); break;
    case SL_VERTEX_FLOAT3: std::memcpy(out, ptr, 12); break;
    case SL_VERTEX_FLOAT4: std::memcpy(out, ptr, 16); break;
    case SL_VERTEX_UNORM8X4:
        for (int i = 0; i < 4; ++i)
            out[i] = static_cast<float>(ptr[i]) / 255.0f;
        break;
    case SL_VERTEX_UINT8X4:
        for (int i = 0; i < 4; ++i)
            out[i] = static_cast<float>(ptr[i]);
        break;
    case SL_VERTEX_SNORM16X2: {
        int16_t v[2];
        std::memcpy(v, ptr, 4);
        out[0] = std::max(-1.0f, static_cast<float>(v[0]) / 32767.0f);
        out[1] = std::max(-1.0f, static_cast<float>(v[1]) / 32767.0f);
        break;
    }
    case SL_VERTEX_SNORM16X4: {
        int16_t v[4];
        std::memcpy(v, ptr, 8);
        for (int i = 0; i < 4; ++i)
            out[i] = std::max(-1.0f, static_cast<float>(v[i]) / 32767.0f);
        break;
    }
    }
}

uint32_t read_color_attr(const uint8_t* ptr, sl_vertex_format fmt) {
    if (fmt == SL_VERTEX_UNORM8X4) {
        uint32_t c;
        std::memcpy(&c, ptr, 4);
        return c;
    }
    float f[4];
    read_attr(ptr, fmt, f);
    return pack_rgba_f(f[0], f[1], f[2], f[3]);
}

// Converts sonarlib's row-major sl_mat34 (3 rows x 4 cols) to OpenGL column-major 4x4.
void mat34_to_gl(const sl_mat34& m, float out[16]) {
    out[0] = m.m[0][0];
    out[1] = m.m[1][0];
    out[2] = m.m[2][0];
    out[3] = 0.0f;
    out[4] = m.m[0][1];
    out[5] = m.m[1][1];
    out[6] = m.m[2][1];
    out[7] = 0.0f;
    out[8] = m.m[0][2];
    out[9] = m.m[1][2];
    out[10] = m.m[2][2];
    out[11] = 0.0f;
    out[12] = m.m[0][3];
    out[13] = m.m[1][3];
    out[14] = m.m[2][3];
    out[15] = 1.0f;
}

// Multiplies two row-major sl_mat34 transforms (view * model) and writes OpenGL column-major 4x4.
void mul_view_model_to_gl(const sl_mat34& view, const sl_mat34& model, float out[16]) {
    sl_mat34 r{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            r.m[row][col] =
                view.m[row][0] * model.m[0][col] + view.m[row][1] * model.m[1][col] + view.m[row][2] * model.m[2][col];
        }
        r.m[row][3] = view.m[row][0] * model.m[0][3] + view.m[row][1] * model.m[1][3] + view.m[row][2] * model.m[2][3] +
                      view.m[row][3];
    }
    mat34_to_gl(r, out);
}

// Converts sonarlib's row-major sl_mat44 (clip Z in [0, w]) to OpenGL column-major 4x4 (clip Z in [-w, w]).
void projection_to_gl(const sl_mat44& p, float out[16]) {
    for (int col = 0; col < 4; ++col) {
        const float r0 = p.m[0][col];
        const float r1 = p.m[1][col];
        const float r2 = p.m[2][col];
        const float r3 = p.m[3][col];
        out[col * 4 + 0] = r0;
        out[col * 4 + 1] = r1;
        out[col * 4 + 2] = 2.0f * r2 - r3; // remap z from [0, w] to [-w, w]
        out[col * 4 + 3] = r3;
    }
}

void transform_point(const sl_mat34& m, const float in[3], float out[3]) {
    out[0] = m.m[0][0] * in[0] + m.m[0][1] * in[1] + m.m[0][2] * in[2] + m.m[0][3];
    out[1] = m.m[1][0] * in[0] + m.m[1][1] * in[1] + m.m[1][2] * in[2] + m.m[1][3];
    out[2] = m.m[2][0] * in[0] + m.m[2][1] * in[1] + m.m[2][2] * in[2] + m.m[2][3];
}

void transform_vector(const sl_mat34& m, const float in[3], float out[3]) {
    out[0] = m.m[0][0] * in[0] + m.m[0][1] * in[1] + m.m[0][2] * in[2];
    out[1] = m.m[1][0] * in[0] + m.m[1][1] * in[1] + m.m[1][2] * in[2];
    out[2] = m.m[2][0] * in[0] + m.m[2][1] * in[1] + m.m[2][2] * in[2];
}

// Decodes a generic vertex buffer into 32-byte aligned FixedVertex + optional normals.
bool pack_vertices(const uint8_t* raw_verts, uint32_t vertex_count, uint32_t stride, const sl_vertex_attribute* attrs,
                   uint32_t attr_count, Vector<gpu::FixedVertex>& out_verts, Vector<float>& out_normals,
                   bool& has_normals, bool& has_tex0, bool& has_tex1, bool& all_white_colors) {
    const sl_vertex_attribute* a_pos = mesh_attribute(attrs, attr_count, SL_VERTEX_POSITION);
    const sl_vertex_attribute* a_nrm = mesh_attribute(attrs, attr_count, SL_VERTEX_NORMAL);
    const sl_vertex_attribute* a_col = mesh_attribute(attrs, attr_count, SL_VERTEX_COLOR);
    const sl_vertex_attribute* a_uv0 = mesh_attribute(attrs, attr_count, SL_VERTEX_TEXCOORD);
    const sl_vertex_attribute* a_uv1 = mesh_attribute(attrs, attr_count, SL_VERTEX_TEXCOORD1);

    has_normals = a_nrm != nullptr;
    has_tex0 = a_uv0 != nullptr;
    has_tex1 = a_uv1 != nullptr;
    all_white_colors = true;

    if (!out_verts.resize(vertex_count))
        return false;
    if (has_normals) {
        if (!out_normals.resize(size_t{vertex_count} * 3u))
            return false;
    } else {
        out_normals.clear();
    }

    // Fast path for the common interleaved 2D/3D layout: FLOAT3 position, optional UNORM8X4 color, optional FLOAT2 uv0.
    if (raw_verts && !a_nrm && !a_uv1 && (!a_pos || a_pos->format == SL_VERTEX_FLOAT3) &&
        (!a_col || a_col->format == SL_VERTEX_UNORM8X4) && (!a_uv0 || a_uv0->format == SL_VERTEX_FLOAT2)) {
        const uint32_t pos_off = a_pos ? a_pos->offset : 0;
        const uint32_t col_off = a_col ? a_col->offset : 0;
        const uint32_t uv0_off = a_uv0 ? a_uv0->offset : 0;
        gpu::FixedVertex* dst = out_verts.data();
        const uint8_t* v = raw_verts;
        for (uint32_t i = 0; i < vertex_count; ++i, v += stride) {
            gpu::FixedVertex& fv = dst[i];
            if (a_pos) {
                std::memcpy(&fv.x, v + pos_off, 12);
            } else {
                fv.x = fv.y = fv.z = 0.0f;
            }
            if (a_uv0) {
                std::memcpy(&fv.u, v + uv0_off, 8);
            } else {
                fv.u = fv.v = 0.0f;
            }
            if (a_col) {
                std::memcpy(&fv.color, v + col_off, 4);
                if (fv.color != 0xFFFFFFFFu)
                    all_white_colors = false;
            } else {
                fv.color = 0xFFFFFFFFu;
            }
            fv.u1 = fv.v1 = 0.0f;
        }
        return true;
    }

    for (uint32_t i = 0; i < vertex_count; ++i) {
        const uint8_t* v = raw_verts ? raw_verts + size_t{i} * stride : nullptr;
        gpu::FixedVertex fv{};
        fv.color = 0xFFFFFFFFu;
        if (v) {
            if (a_pos) {
                float p[4];
                read_attr(v + a_pos->offset, a_pos->format, p);
                fv.x = p[0];
                fv.y = p[1];
                fv.z = p[2];
            }
            if (a_uv0) {
                float t[4];
                read_attr(v + a_uv0->offset, a_uv0->format, t);
                fv.u = t[0];
                fv.v = t[1];
            }
            if (a_uv1) {
                float t[4];
                read_attr(v + a_uv1->offset, a_uv1->format, t);
                fv.u1 = t[0];
                fv.v1 = t[1];
            }
            if (a_col) {
                fv.color = read_color_attr(v + a_col->offset, a_col->format);
                if (fv.color != 0xFFFFFFFFu)
                    all_white_colors = false;
            }
            if (a_nrm) {
                float n[4];
                read_attr(v + a_nrm->offset, a_nrm->format, n);
                out_normals[size_t{i} * 3u + 0] = n[0];
                out_normals[size_t{i} * 3u + 1] = n[1];
                out_normals[size_t{i} * 3u + 2] = n[2];
            }
        }
        out_verts[i] = fv;
    }
    return true;
}

// Lowers an sl_material_desc (+ optional GX combiner) into fixed-function raster state, texenv, and pass bucket.
struct LoweredMaterial {
    gpu::FixedRasterState raster{};
    gpu::FixedTexEnv tex_env = gpu::FixedTexEnv::modulate;
    uint8_t bucket = bucket_opaque;
    bool lit = false;
    bool has_fog = false;
    bool fog_exp = false;
    bool fog_exp2 = false;
    bool uses_texture0 = true;
    bool alive = false;
};

LoweredMaterial lower_material(const Material& m) {
    LoweredMaterial out{};
    out.alive = true;
    out.raster.cull = to_gpu_cull(m.cull);
    out.raster.front_face = gpu::FrontFace::counter_clockwise;
    out.raster.depth_test = (m.flags & SL_MATERIAL_NO_DEPTH_TEST) == 0;
    out.raster.depth_write = (m.flags & SL_MATERIAL_NO_DEPTH_WRITE) == 0;
    out.raster.depth_compare = out.raster.depth_test ? to_gpu_depth_compare(m.depth_compare) : gpu::CompareOp::always;
    out.raster.depth_offset = m.depth_offset;
    out.raster.multisample = true;

    uint8_t mask = 0x0Fu;
    if (m.flags & SL_MATERIAL_NO_COLOR_WRITE)
        mask &= 0x08u;
    if (m.flags & SL_MATERIAL_NO_ALPHA_WRITE)
        mask &= 0x07u;
    out.raster.color_mask = mask;

    switch (m.blend) {
    case SL_BLEND_OPAQUE: out.raster.blend = false; break;
    case SL_BLEND_ALPHA:
        out.raster.blend = true;
        out.raster.src_color = gpu::BlendFactor::src_alpha;
        out.raster.dst_color = gpu::BlendFactor::one_minus_src_alpha;
        out.raster.src_alpha = gpu::BlendFactor::one;
        out.raster.dst_alpha = gpu::BlendFactor::one_minus_src_alpha;
        break;
    case SL_BLEND_ADD:
        out.raster.blend = true;
        out.raster.src_color = gpu::BlendFactor::src_alpha;
        out.raster.dst_color = gpu::BlendFactor::one;
        out.raster.src_alpha = gpu::BlendFactor::one;
        out.raster.dst_alpha = gpu::BlendFactor::one;
        break;
    case SL_BLEND_MULTIPLY:
        out.raster.blend = true;
        out.raster.src_color = gpu::BlendFactor::dst_color;
        out.raster.dst_color = gpu::BlendFactor::zero;
        out.raster.src_alpha = gpu::BlendFactor::dst_alpha;
        out.raster.dst_alpha = gpu::BlendFactor::zero;
        break;
    case SL_BLEND_CUSTOM:
        out.raster.blend = true;
        out.raster.src_color = to_gpu_blend_factor(m.blend_equation.color_src);
        out.raster.dst_color = to_gpu_blend_factor(m.blend_equation.color_dst);
        out.raster.src_alpha = to_gpu_blend_factor(m.blend_equation.alpha_src);
        out.raster.dst_alpha = to_gpu_blend_factor(m.blend_equation.alpha_dst);
        out.raster.color_op =
            m.blend_equation.color_op == SL_BLEND_OP_SUBTRACT ? gpu::BlendOp::reverse_subtract : gpu::BlendOp::add;
        out.raster.alpha_op =
            m.blend_equation.alpha_op == SL_BLEND_OP_SUBTRACT ? gpu::BlendOp::reverse_subtract : gpu::BlendOp::add;
        break;
    }

    if (m.alpha_cutoff > 0.0f) {
        out.raster.alpha_test = true;
        out.raster.alpha_compare = gpu::CompareOp::greater_equal;
        out.raster.alpha_ref = m.alpha_cutoff;
    }

    if (m.has_combiner) {
        const sl_combiner_desc& c = m.combiner;
        // Stage 0 lowering: inspect texture usage and color operation.
        if (c.stage_count > 0) {
            const sl_combiner_stage& s0 = c.stages[0];
            out.uses_texture0 = s0.texture != SL_COMBINER_NO_TEXTURE;
            if (s0.color.op == SL_TEV_ADD && s0.color.a == SL_CC_ZERO && s0.color.b == SL_CC_ZERO &&
                s0.color.c == SL_CC_ZERO && s0.color.d == SL_CC_TEXC) {
                out.tex_env = gpu::FixedTexEnv::replace;
            } else if (s0.color.op == SL_TEV_ADD && (s0.color.d == SL_CC_TEXC || s0.color.d == SL_CC_RASC) &&
                       (s0.color.b == SL_CC_TEXC || s0.color.b == SL_CC_RASC)) {
                out.tex_env = gpu::FixedTexEnv::add;
            } else {
                out.tex_env = gpu::FixedTexEnv::modulate;
            }
        }
        // Alpha test from combiner (maps cleanly to PowerVR2 punch-through list!).
        if (c.alpha_test) {
            const uint8_t comp = c.alpha_comp[0];
            if (comp != SL_ALPHA_COMPARE_ALWAYS) {
                out.raster.alpha_test = true;
                out.raster.alpha_compare = to_gpu_alpha_compare(comp);
                out.raster.alpha_ref = static_cast<float>(c.alpha_ref[0]) / 255.0f;
            }
        }
        const uint8_t fog_fn = c.fog & ~uint8_t{SL_FOG_ORTHO};
        if (fog_fn != SL_FOG_NONE) {
            out.has_fog = true;
            out.fog_exp = (fog_fn == SL_FOG_EXP || fog_fn == SL_FOG_REVEXP);
            out.fog_exp2 = (fog_fn == SL_FOG_EXP2 || fog_fn == SL_FOG_REVEXP2);
        }
        out.lit = c.channel_count > 0 && c.lighting[0].lit != 0;
    }

    if (out.raster.blend)
        out.bucket = bucket_translucent;
    else if (out.raster.alpha_test)
        out.bucket = bucket_punch_through;
    else
        out.bucket = bucket_opaque;

    return out;
}

class FixedSink final : public RenderSink, public PresentTarget {
  public:
    FixedSink(bool hash, uint32_t width, uint32_t height, gpu::FixedDriver* driver)
        : checker_(hash, width, height), driver_(driver), logical_width_(width ? width : 640),
          logical_height_(height ? height : 480) {}

    ~FixedSink() override { cleanup(); }

    sl_result init(uint32_t max_meshes, uint32_t max_materials, uint32_t max_textures, uint32_t samples) {
        if (!driver_)
            return SL_ERROR_UNSUPPORTED;
        if (!meshes_.resize(max_meshes, nullptr) || !materials_.resize(max_materials) ||
            !textures_.resize(max_textures))
            return SL_ERROR_OUT_OF_MEMORY;

        samples_ = std::min<uint32_t>(std::max<uint32_t>(samples, 1u), driver_->caps().max_samples);
        (void)driver_->set_samples(samples_);

#if defined(SONAR_WITH_UI)
        ui_renderer_ = mem_new<FixedUiRenderer>(*driver_);
        if (!ui_renderer_ || !ui_renderer_->init()) {
            mem_delete(ui_renderer_);
            ui_renderer_ = nullptr;
            return SL_ERROR_OUT_OF_MEMORY;
        }
        ui_set_default_renderer(ui_renderer_);
#endif

        if (WindowSystem* ws = window_system()) {
            ws->set_custom_present_target(this);
            attached_ws_ = true;
        }
        return SL_OK;
    }

    void destroy() override { mem_delete(this); }
    void release_driver_ownership() { driver_ = nullptr; }

    // ---- PresentTarget (direct-to-backbuffer presentation + RmlUi overlay) ----
    uint32_t swap_modes() const override {
        return Pacer::swap_immediate | (driver_->caps().has_vsync ? Pacer::swap_fifo : 0u);
    }

    bool set_swap(uint32_t swap) override {
        const bool vsync = (swap & Pacer::swap_fifo) != 0;
        return driver_->set_vsync(vsync);
    }

    bool present() override {
        uint32_t w = logical_width_, h = logical_height_;
        (void)driver_->window_size(w, h);
#if defined(SONAR_WITH_UI)
        if (ui_renderer_)
            ui_renderer_->draw_over(w, h);
#endif
        return driver_->swap_buffers();
    }

    // ---- RenderSink resource lifecycle (game thread) ----
    void mesh_created(uint32_t id, const Mesh& mesh, const void* vertices, const void* indices,
                      const uint32_t* term_starts, const sl_mesh_term* terms, const float* morph_positions,
                      const float* morph_normals) override {
        const uint32_t idx = handle_index(id);
        if (idx >= meshes_.size())
            return;
        if (!meshes_[idx]) {
            meshes_[idx] = mem_new<MeshEntry>();
            if (!meshes_[idx])
                return;
        }
        MeshEntry& e = *meshes_[idx];
        e = MeshEntry{};
        e.alive = true;
        e.vertex_count = mesh.vertex_count;
        e.vertex_stride = mesh.vertex_stride;
        e.index_count = mesh.index_count;
        e.index_format = mesh.index_format;
        e.primitive = mesh.primitive;
        e.attribute_count = mesh.attribute_count;
        std::memcpy(e.attributes, mesh.attributes, sizeof e.attributes);
        e.has_joints = mesh.has_joints;
        e.has_terms = mesh.terms;
        e.morph_target_count = mesh.morph_target_count;
        e.morph_flags = mesh.morph_flags;
        e.has_morph_normals = mesh.morph_normals;

        const auto* vbytes = static_cast<const uint8_t*>(vertices);
#if defined(SL_PLATFORM_DREAMCAST)
        {
            Vector<gpu::FixedVertex> tmp_verts;
            Vector<float> tmp_nrms;
            if (!pack_vertices(vbytes, mesh.vertex_count, mesh.vertex_stride, mesh.attributes, mesh.attribute_count,
                               tmp_verts, tmp_nrms, e.has_normals, e.has_tex0, e.has_tex1, e.all_white_colors) ||
                !e.packed.assign(tmp_verts.data(), tmp_verts.size()) ||
                (e.has_normals && !e.normals.assign(tmp_nrms.data(), tmp_nrms.size()))) {
                e.alive = false;
                return;
            }
        }
#else
        if (!pack_vertices(vbytes, mesh.vertex_count, mesh.vertex_stride, mesh.attributes, mesh.attribute_count,
                           e.packed, e.normals, e.has_normals, e.has_tex0, e.has_tex1, e.all_white_colors)) {
            e.alive = false;
            return;
        }
#endif
        if (mesh.index_format == SL_INDEX_U16 && indices) {
            if (!e.indices_u16.assign(static_cast<const uint16_t*>(indices), mesh.index_count)) {
                e.alive = false;
                return;
            }
        } else if (mesh.index_format == SL_INDEX_U32 && indices) {
            // Narrow 32-bit indices to 16-bit once at creation whenever vertex_count fits, halving index memory and
            // avoiding per-draw conversion on 16-bit console GPUs (PowerVR2, PSP GU, etc.).
            if (mesh.vertex_count <= 65536u) {
#if defined(SL_PLATFORM_DREAMCAST)
                Vector<uint16_t> tmp_idx;
                if (!tmp_idx.resize(mesh.index_count)) {
                    e.alive = false;
                    return;
                }
                const auto* src32 = static_cast<const uint32_t*>(indices);
                for (uint32_t i = 0; i < mesh.index_count; ++i)
                    tmp_idx[i] = static_cast<uint16_t>(src32[i]);
                if (!e.indices_u16.assign(tmp_idx.data(), tmp_idx.size())) {
                    e.alive = false;
                    return;
                }
#else
                if (!e.indices_u16.resize(mesh.index_count)) {
                    e.alive = false;
                    return;
                }
                const auto* src32 = static_cast<const uint32_t*>(indices);
                uint16_t* dst16 = e.indices_u16.data();
                for (uint32_t i = 0; i < mesh.index_count; ++i)
                    dst16[i] = static_cast<uint16_t>(src32[i]);
#endif
                e.index_format = SL_INDEX_U16;
            } else if (!e.indices_u32.assign(static_cast<const uint32_t*>(indices), mesh.index_count)) {
                e.alive = false;
                return;
            }
        }

        // Keep raw joints/weights, terms, or morph deltas for CPU skinning/morphing.
        // For rigid-joint meshes (no weights attribute), store 1 byte/vertex in e.joints and leave e.weights empty,
        // saving 19 bytes/vertex and enabling a single-matrix skinning fast path on fixed-function consoles.
        if (mesh.has_joints && vbytes) {
            const sl_vertex_attribute* a_j = mesh_attribute(mesh.attributes, mesh.attribute_count, SL_VERTEX_JOINTS);
            const sl_vertex_attribute* a_w = mesh_attribute(mesh.attributes, mesh.attribute_count, SL_VERTEX_WEIGHTS);
            if (a_j && !a_w) {
                if (e.joints.resize(mesh.vertex_count)) {
                    for (uint32_t i = 0; i < mesh.vertex_count; ++i) {
                        const uint8_t* v = vbytes + size_t{i} * mesh.vertex_stride;
                        e.joints[i] = v[a_j->offset];
                    }
                }
            } else if (a_j && e.joints.resize(size_t{mesh.vertex_count} * 4u) &&
                       e.weights.resize(size_t{mesh.vertex_count} * 4u)) {
                for (uint32_t i = 0; i < mesh.vertex_count; ++i) {
                    const uint8_t* v = vbytes + size_t{i} * mesh.vertex_stride;
                    std::memcpy(e.joints.data() + size_t{i} * 4u, v + a_j->offset, 4);
                    vertex_weights(v + a_w->offset, raw(a_w->format), e.weights.data() + size_t{i} * 4u);
                }
            }
        }
        if (mesh.terms && term_starts) {
            (void)e.term_starts.assign(term_starts, mesh.vertex_count + 1);
            if (terms && mesh.term_count)
                (void)e.terms.assign(terms, mesh.term_count);
        }
        if (mesh.morph_target_count && morph_positions) {
            const size_t count =
                size_t{mesh.morph_target_count} * (mesh.terms ? mesh.term_count : mesh.vertex_count) * 3u;
            (void)e.morph_positions.assign(morph_positions, count);
            if (mesh.morph_normals && morph_normals)
                (void)e.morph_normals.assign(morph_normals, count);
        }
    }

    void mesh_destroyed(uint32_t id) override {
        const uint32_t idx = handle_index(id);
        if (idx < meshes_.size() && meshes_[idx]) {
            mem_delete(meshes_[idx]);
            meshes_[idx] = nullptr;
        }
    }

    void material_created(uint32_t id, const Material& material) override {
        const uint32_t idx = handle_index(id);
        if (idx < materials_.size())
            materials_[idx] = lower_material(material);
    }

    void material_destroyed(uint32_t id) override {
        const uint32_t idx = handle_index(id);
        if (idx < materials_.size())
            materials_[idx] = LoweredMaterial{};
    }

    void texture_created(uint32_t id, const Texture& texture, const void* data) override {
        const uint32_t idx = handle_index(id);
        if (idx >= textures_.size())
            return;
        PendingTex op{};
        op.kind = PendingTex::Kind::create;
        op.slot = idx;
        op.width = texture.width;
        op.height = texture.height;
        op.mip_count = std::max<uint32_t>(texture.mip_count, 1u);
        op.src_format = texture.format;
#if defined(SL_PLATFORM_DREAMCAST)
        if (!data && (texture.flags & SL_TEXTURE_DYNAMIC) != 0 && driver_ && driver_->caps().prefer_16bit_textures &&
            texture.format == SL_TEXTURE_RGBA8) {
            op.src_format = SL_TEXTURE_RGBA4444;
            op.mip_count = 1;
        }
#endif
        if (data) {
#if defined(SL_PLATFORM_DREAMCAST)
            // On low-RAM consoles, keep only level 0, clamp to <= 8,192 texels (16 KiB at 16-bit, matching GLdc's
            // PowerVR2 VRAM budget), and pack RGBA8 directly into op.bytes without a 512 KiB intermediate vector.
            uint32_t dst_w = texture.width;
            uint32_t dst_h = texture.height;
            if ((texture.flags & SL_TEXTURE_DYNAMIC) == 0) {
                while (uint64_t{dst_w} * dst_h > 8192u && (dst_w > 8u || dst_h > 8u)) {
                    if (dst_w >= dst_h && dst_w > 8u)
                        dst_w = (dst_w + 1u) >> 1;
                    else if (dst_h > 8u)
                        dst_h = (dst_h + 1u) >> 1;
                }
            }
            const bool resized = (dst_w != texture.width || dst_h != texture.height);
            op.width = dst_w;
            op.height = dst_h;
            op.mip_count = 1;
            if (driver_ && driver_->caps().prefer_16bit_textures && texture.format == SL_TEXTURE_RGBA8) {
                const auto* src = static_cast<const uint8_t*>(data);
                const size_t n = size_t{dst_w} * dst_h;
                if (!op.bytes.resize(n * sizeof(uint16_t)))
                    return;
                auto* dst16 = reinterpret_cast<uint16_t*>(op.bytes.data());
                const uint32_t step_x = resized ? ((texture.width << 16) / dst_w) : (1u << 16);
                const uint32_t step_y = resized ? ((texture.height << 16) / dst_h) : (1u << 16);
                bool has_alpha = false;
                bool has_partial = false;
                for (uint32_t y = 0, sy_fp = 0; y < dst_h; ++y, sy_fp += step_y) {
                    const uint32_t sy = resized ? (sy_fp >> 16) : y;
                    const uint8_t* srow = src + size_t{sy} * texture.width * 4u;
                    for (uint32_t x = 0, sx_fp = 0; x < dst_w; ++x, sx_fp += step_x) {
                        const uint32_t sx = resized ? (sx_fp >> 16) : x;
                        const uint8_t a = srow[size_t{sx} * 4u + 3u];
                        if (a < 255u) {
                            has_alpha = true;
                            if (a > 0u) {
                                has_partial = true;
                                break;
                            }
                        }
                    }
                    if (has_partial)
                        break;
                }
                const sl_texture_format dst_fmt =
                    !has_alpha ? SL_TEXTURE_RGB565 : (!has_partial ? SL_TEXTURE_RGB5A1 : SL_TEXTURE_RGBA4444);
                for (uint32_t y = 0, sy_fp = 0; y < dst_h; ++y, sy_fp += step_y) {
                    const uint32_t sy = resized ? (sy_fp >> 16) : y;
                    const uint8_t* srow = src + size_t{sy} * texture.width * 4u;
                    uint16_t* drow = dst16 + size_t{y} * dst_w;
                    if (dst_fmt == SL_TEXTURE_RGB565) {
                        for (uint32_t x = 0, sx_fp = 0; x < dst_w; ++x, sx_fp += step_x) {
                            const uint8_t* px = srow + size_t{resized ? (sx_fp >> 16) : x} * 4u;
                            drow[x] = static_cast<uint16_t>(((px[0] >> 3) << 11) | ((px[1] >> 2) << 5) | (px[2] >> 3));
                        }
                    } else if (dst_fmt == SL_TEXTURE_RGB5A1) {
                        for (uint32_t x = 0, sx_fp = 0; x < dst_w; ++x, sx_fp += step_x) {
                            const uint8_t* px = srow + size_t{resized ? (sx_fp >> 16) : x} * 4u;
                            drow[x] = static_cast<uint16_t>(((px[0] >> 3) << 11) | ((px[1] >> 3) << 6) |
                                                            ((px[2] >> 3) << 1) | (px[3] >= 128u ? 1u : 0u));
                        }
                    } else {
                        for (uint32_t x = 0, sx_fp = 0; x < dst_w; ++x, sx_fp += step_x) {
                            const uint8_t* px = srow + size_t{resized ? (sx_fp >> 16) : x} * 4u;
                            drow[x] = static_cast<uint16_t>(((px[0] >> 4) << 12) | ((px[1] >> 4) << 8) |
                                                            ((px[2] >> 4) << 4) | (px[3] >> 4));
                        }
                    }
                }
                op.src_format = dst_fmt;
                std::lock_guard lock(tex_mutex_);
                (void)pending_tex_.push_back(std::move(op));
                return;
            }
            if (resized && (texture.format == SL_TEXTURE_RGB565 || texture.format == SL_TEXTURE_RGB5A1 ||
                            texture.format == SL_TEXTURE_RGBA4444)) {
                const auto* src16 = static_cast<const uint16_t*>(data);
                const size_t n = size_t{dst_w} * dst_h;
                if (!op.bytes.resize(n * sizeof(uint16_t)))
                    return;
                auto* dst16 = reinterpret_cast<uint16_t*>(op.bytes.data());
                const uint32_t step_x = (texture.width << 16) / dst_w;
                const uint32_t step_y = (texture.height << 16) / dst_h;
                for (uint32_t y = 0, sy_fp = 0; y < dst_h; ++y, sy_fp += step_y) {
                    const uint16_t* srow = src16 + size_t{sy_fp >> 16} * texture.width;
                    uint16_t* drow = dst16 + size_t{y} * dst_w;
                    for (uint32_t x = 0, sx_fp = 0; x < dst_w; ++x, sx_fp += step_x)
                        drow[x] = srow[sx_fp >> 16];
                }
                enqueue_pending_tex(std::move(op));
                return;
            }
            const size_t bytes =
                static_cast<size_t>(texture_level_bytes(texture.format, texture.width, texture.height));
            op.width = texture.width;
            op.height = texture.height;
#else
            const size_t bytes = static_cast<size_t>(texture.data_bytes());
#endif
            if (bytes && !op.bytes.assign(static_cast<const uint8_t*>(data), bytes))
                return;
        }
        enqueue_pending_tex(std::move(op));
    }

    void texture_updated(uint32_t id, const Texture& texture, const void* data) override {
        const uint32_t idx = handle_index(id);
        if (idx >= textures_.size() || !data)
            return;
        PendingTex op{};
        op.kind = PendingTex::Kind::update;
        op.slot = idx;
        op.width = texture.width;
        op.height = texture.height;
        op.mip_count = 1;
        op.src_format = texture.format;
#if defined(SL_PLATFORM_DREAMCAST)
        // Pack dynamic RGBA8 updates (such as PSO's 256x256 menu font pages) directly to 16-bit RGBA4444 so they
        // consume half the RAM in pending_tex_ and upload natively into GL_ARGB4444_TWID_KOS.
        if (driver_ && driver_->caps().prefer_16bit_textures && texture.format == SL_TEXTURE_RGBA8) {
            const size_t n = size_t{texture.width} * texture.height;
            if (!n || !op.bytes.resize(n * sizeof(uint16_t)))
                return;
            const auto* src = static_cast<const uint8_t*>(data);
            auto* dst16 = reinterpret_cast<uint16_t*>(op.bytes.data());
            for (size_t i = 0; i < n; ++i) {
                const uint8_t* px = src + i * 4u;
                dst16[i] = static_cast<uint16_t>(((px[0] >> 4) << 12) | ((px[1] >> 4) << 8) | ((px[2] >> 4) << 4) |
                                                 (px[3] >> 4));
            }
            op.src_format = SL_TEXTURE_RGBA4444;
            enqueue_pending_tex(std::move(op));
            return;
        }
#endif
        const size_t bytes = static_cast<size_t>(texture_level_bytes(texture.format, texture.width, texture.height));
        if (!bytes || !op.bytes.assign(static_cast<const uint8_t*>(data), bytes))
            return;
        enqueue_pending_tex(std::move(op));
    }

    void texture_destroyed(uint32_t id) override {
        const uint32_t idx = handle_index(id);
        if (idx >= textures_.size())
            return;
        PendingTex op{};
        op.kind = PendingTex::Kind::destroy;
        op.slot = idx;
        enqueue_pending_tex(std::move(op));
    }

    bool can_sample(sl_texture_format format) const override {
        return raw(format) <= SL_TEXTURE_RGB5A1 && format != SL_TEXTURE_BC7;
    }

    void submitted(Frame& frame, const Resources& resources) override { checker_.submitted(frame, resources); }

    void present(const sl_resolved_frame& frame, const Frame& current, const Frame*, const Pairing*) override {
        if (!window_attached_) {
            if (WindowSystem* ws = window_system()) {
                if (void* nw = ws->primary_native_window())
                    window_attached_ = driver_->attach_window(nw, logical_width_, logical_height_);
            }
        }
        drain_pending_textures();
        if (!driver_->begin_frame())
            return;

        uint32_t fb_w = logical_width_, fb_h = logical_height_;
        (void)driver_->window_size(fb_w, fb_h);
        if (!fb_w || !fb_h) {
            driver_->end_frame();
            return;
        }

        // Start each frame with a clean backbuffer.
        fog_active_ = true;      // force reset on first un-fogged draw of the frame
        lighting_active_ = true; // force reset on first unlit draw of the frame
        dyn_cache_valid_ = false;
        const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        driver_->set_scissor(false, 0, 0, 0, 0);
        driver_->set_viewport(0, 0, static_cast<int32_t>(fb_w), static_cast<int32_t>(fb_h));
        driver_->clear(true, black, true, 1.0f);

        const float scale_x = static_cast<float>(fb_w) / static_cast<float>(logical_width_);
        const float scale_y = static_cast<float>(fb_h) / static_cast<float>(logical_height_);

        auto setup_view = [&](const sl_view_desc& vd) {
            const float vx = vd.viewport.width > 0.0f ? vd.viewport.x * scale_x : 0.0f;
            const float vy_top = vd.viewport.height > 0.0f ? vd.viewport.y * scale_y : 0.0f;
            const float vw = vd.viewport.width > 0.0f ? vd.viewport.width * scale_x : static_cast<float>(fb_w);
            const float vh = vd.viewport.height > 0.0f ? vd.viewport.height * scale_y : static_cast<float>(fb_h);
            const int32_t ivx = static_cast<int32_t>(std::lround(vx));
            const int32_t ivw = std::max<int32_t>(1, static_cast<int32_t>(std::lround(vw)));
            const int32_t ivh = std::max<int32_t>(1, static_cast<int32_t>(std::lround(vh)));
            const int32_t ivy = static_cast<int32_t>(fb_h) - (static_cast<int32_t>(std::lround(vy_top)) + ivh);
            driver_->set_viewport(ivx, ivy, ivw, ivh);

            const bool has_sc = vd.scissor.width > 0;
            if (has_sc && driver_->caps().has_scissor) {
                const int32_t sx = static_cast<int32_t>(std::lround(static_cast<float>(vd.scissor.x) * scale_x));
                const int32_t sw = static_cast<int32_t>(std::lround(static_cast<float>(vd.scissor.width) * scale_x));
                const int32_t sy_top = static_cast<int32_t>(std::lround(static_cast<float>(vd.scissor.y) * scale_y));
                const int32_t sh = static_cast<int32_t>(std::lround(static_cast<float>(vd.scissor.height) * scale_y));
                const int32_t sy_gl = static_cast<int32_t>(fb_h) - (sy_top + sh);
                driver_->set_scissor(true, sx, std::max<int32_t>(0, sy_gl), std::max<int32_t>(0, sw),
                                     std::max<int32_t>(0, sh));
            } else {
                driver_->set_scissor(false, 0, 0, 0, 0);
            }

            float proj[16];
            projection_to_gl(vd.camera.projection, proj);
            driver_->set_projection(proj);
        };

        if (driver_->caps().tiled_lists) {
            for (uint32_t v = 0; v < frame.view_count; ++v) {
                const sl_view_desc& vd = frame.views[v];
                if (vd.target == SL_TARGET_MAIN && (vd.flags & SL_VIEW_CLEAR_COLOR)) {
                    const float cc[4] = {vd.clear_color.x, vd.clear_color.y, vd.clear_color.z, vd.clear_color.w};
                    driver_->clear(true, cc, false, 1.0f);
                    break;
                }
            }
            for (uint32_t b = 0; b < 3; ++b) {
                driver_->begin_pass(b);
                for (uint32_t v = 0; v < frame.view_count; ++v) {
                    const sl_view_desc& vd = frame.views[v];
                    if (vd.target != SL_TARGET_MAIN && vd.target != SL_TARGET_LAYER)
                        continue;
                    const bool is_layer = vd.target == SL_TARGET_LAYER;
                    if (is_layer && b != bucket_translucent)
                        continue;
                    buckets_[0].clear();
                    const uint32_t start = v < current.view_first.size() ? current.view_first[v] : 0;
                    const uint32_t end = v + 1 < current.view_first.size() ? current.view_first[v + 1] : 0;
                    for (uint32_t oi = start; oi < end; ++oi) {
                        const uint32_t di = current.order[oi];
                        if (di >= frame.draw_count || !current.draw_ok[di])
                            continue;
                        if (di < current.unseen.size() && current.unseen[di])
                            continue;
                        const sl_draw_desc& dd = frame.draws[di].desc;
                        const uint32_t midx = handle_index(dd.material.id);
                        if (midx >= materials_.size() || !materials_[midx].alive)
                            continue;
                        const uint8_t db = is_layer ? bucket_translucent : materials_[midx].bucket;
                        if (db == b)
                            (void)buckets_[0].push_back(di);
                    }
                    if (buckets_[0].empty())
                        continue;
                    setup_view(vd);
                    for (const uint32_t di : buckets_[0])
                        draw_one(frame, current, vd, is_layer, frame.draws[di].desc);
                }
            }
        } else {
            for (uint32_t v = 0; v < frame.view_count; ++v) {
                const sl_view_desc& vd = frame.views[v];
                if (vd.target != SL_TARGET_MAIN && vd.target != SL_TARGET_LAYER)
                    continue;
                const bool is_layer = vd.target == SL_TARGET_LAYER;

                setup_view(vd);

                // Per-view clear.
                const bool clear_col = (vd.flags & SL_VIEW_CLEAR_COLOR) != 0;
                const bool clear_dep = !is_layer && (vd.flags & SL_VIEW_CLEAR_DEPTH) != 0;
                if (clear_col || clear_dep) {
                    const float cc[4] = {vd.clear_color.x, vd.clear_color.y, vd.clear_color.z, vd.clear_color.w};
                    const float cd = std::isfinite(vd.clear_depth) ? std::clamp(vd.clear_depth, 0.0f, 1.0f) : 1.0f;
                    driver_->clear(clear_col, cc, clear_dep, cd);
                }

                // Bucket draws for this view into Opaque -> Punch-Through -> Translucent.
                buckets_[0].clear();
                buckets_[1].clear();
                buckets_[2].clear();
                const uint32_t start = v < current.view_first.size() ? current.view_first[v] : 0;
                const uint32_t end = v + 1 < current.view_first.size() ? current.view_first[v + 1] : 0;
                for (uint32_t oi = start; oi < end; ++oi) {
                    const uint32_t di = current.order[oi];
                    if (di >= frame.draw_count || !current.draw_ok[di])
                        continue;
                    if (di < current.unseen.size() && current.unseen[di])
                        continue;
                    const sl_draw_desc& dd = frame.draws[di].desc;
                    const uint32_t midx = handle_index(dd.material.id);
                    if (midx >= materials_.size() || !materials_[midx].alive)
                        continue;
                    const uint8_t b = is_layer ? bucket_translucent : materials_[midx].bucket;
                    (void)buckets_[b].push_back(di);
                }

                for (uint32_t b = 0; b < 3; ++b) {
                    for (const uint32_t di : buckets_[b])
                        draw_one(frame, current, vd, is_layer, frame.draws[di].desc);
                }
            }
        }

        driver_->set_constant_color(false, 0xFFFFFFFFu);
        driver_->set_scissor(false, 0, 0, 0, 0);
        driver_->end_frame();
    }

    // ---- Queries & settings ----
    bool target_size(uint32_t& width, uint32_t& height) const override { return driver_->window_size(width, height); }

    bool target_layout(sl_target_layout& layout) const override {
        uint32_t w = logical_width_, h = logical_height_;
        (void)driver_->window_size(w, h);
        layout = sl_target_layout{};
        layout.width = logical_width_;
        layout.height = logical_height_;
        layout.scale = 1;
        layout.ui_scale = 100;
        layout.target_width = w;
        layout.target_height = h;
        layout.drawn_width = w;
        layout.drawn_height = h;
        layout.draw_scale = 16;
        return true;
    }

    uint32_t samples() const override { return driver_->active_samples(); }

    uint32_t features() const override {
        uint32_t f = SL_RENDER_FEATURE_MORPH;
        if (driver_->caps().max_samples > 1)
            f |= SL_RENDER_FEATURE_MSAA;
        return f;
    }

    sl_result set_samples(uint32_t samples) override {
        if (!valid_samples(samples))
            return SL_ERROR_INVALID_ARGUMENT;
        const uint32_t want = samples == 0 ? 1u : samples;
        samples_ = std::min(want, driver_->caps().max_samples);
        (void)driver_->set_samples(samples_);
        return SL_OK;
    }

    void stats(sl_render_stats& out) const override {
        out.draws = stat_draws_.load(std::memory_order_relaxed);
        out.draw_calls = stat_draw_calls_.load(std::memory_order_relaxed);
        out.texture_binds = stat_tex_binds_.load(std::memory_order_relaxed);
        out.draw_scale = 16;
    }

    void save_state(SinkState& out) const override { out.samples = samples_; }
    void restore_state(const SinkState& in) override { (void)set_samples(in.samples); }

    const char* backend_driver() const override { return driver_->caps().driver; }
    sl_gpu_backend active_backend() const override { return SL_GPU_BACKEND_GL1; }

  private:
    struct MeshEntry {
        bool alive = false;
        uint32_t vertex_count = 0;
        uint32_t vertex_stride = 0;
        uint32_t index_count = 0;
        sl_index_format index_format = SL_INDEX_NONE;
        sl_primitive primitive = SL_PRIMITIVE_TRIANGLES;
        uint32_t attribute_count = 0;
        sl_vertex_attribute attributes[SL_MESH_MAX_ATTRIBUTES] = {};
        bool has_normals = false;
        bool has_tex0 = false;
        bool has_tex1 = false;
        bool all_white_colors = true;
        bool has_joints = false;
        bool has_terms = false;
        uint32_t morph_target_count = 0;
        uint32_t morph_flags = 0;
        bool has_morph_normals = false;
        VramArray<gpu::FixedVertex> packed;
        VramArray<float> normals;
        VramArray<uint16_t> indices_u16;
        Vector<uint32_t> indices_u32;
        Vector<uint8_t> joints;
        Vector<float> weights;
        Vector<uint32_t> term_starts;
        VramArray<sl_mesh_term> terms;
        VramArray<float> morph_positions;
        VramArray<float> morph_normals;
    };

    struct TextureSlot {
        uint32_t handle = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        gpu::FixedTexFormat format = gpu::FixedTexFormat::rgba8;
        bool has_mips = false;
    };

    struct PendingTex {
        enum class Kind : uint8_t { create, update, destroy };
        Kind kind = Kind::create;
        uint32_t slot = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mip_count = 1;
        sl_texture_format src_format = SL_TEXTURE_RGBA8;
        Vector<uint8_t> bytes;
    };

    void cleanup() {
        if (attached_ws_) {
            if (WindowSystem* ws = window_system())
                ws->set_custom_present_target(nullptr);
            attached_ws_ = false;
        }
#if defined(SONAR_WITH_UI)
        if (ui_renderer_) {
            ui_set_default_renderer(nullptr);
            mem_delete(ui_renderer_);
            ui_renderer_ = nullptr;
        }
#endif
        for (MeshEntry*& m : meshes_) {
            if (m) {
                mem_delete(m);
                m = nullptr;
            }
        }
        if (driver_) {
            for (const TextureSlot& t : textures_)
                if (t.handle)
                    driver_->destroy_texture(t.handle);
            driver_->destroy();
            driver_ = nullptr;
        }
    }

    // Converts source texture bytes into the driver's optimal FixedTexFormat (16-bit on low-VRAM consoles).
    bool prepare_texture_upload(sl_texture_format src_fmt, uint32_t width, uint32_t height, uint32_t mip_count,
                                const uint8_t* src, size_t src_bytes, gpu::FixedTexFormat& out_fmt,
                                const void*& out_ptr, size_t& out_bytes, uint32_t& out_mips) {
        out_mips = 1;
        // Handle native 16-bit & single/dual-channel formats directly.
        if (src_fmt == SL_TEXTURE_RGB565) {
            out_fmt = gpu::FixedTexFormat::rgb565;
            out_ptr = src;
            out_bytes = src_bytes;
            out_mips = mip_count;
            return true;
        }
        if (src_fmt == SL_TEXTURE_RGBA4444) {
            out_fmt = gpu::FixedTexFormat::rgba4444;
            out_ptr = src;
            out_bytes = src_bytes;
            out_mips = mip_count;
            return true;
        }
        if (src_fmt == SL_TEXTURE_RGB5A1) {
            out_fmt = gpu::FixedTexFormat::rgb5a1;
            out_ptr = src;
            out_bytes = src_bytes;
            out_mips = mip_count;
            return true;
        }
        if (src_fmt == SL_TEXTURE_R8) {
            out_fmt = gpu::FixedTexFormat::r8;
            out_ptr = src;
            out_bytes = src_bytes;
            out_mips = mip_count;
            return true;
        }
        if (src_fmt == SL_TEXTURE_RG8) {
            out_fmt = gpu::FixedTexFormat::rg8;
            out_ptr = src;
            out_bytes = src_bytes;
            out_mips = mip_count;
            return true;
        }

        const uint8_t* rgba = src;
        size_t rgba_bytes = src_bytes;
        uint32_t rgba_mips = mip_count;

        // Decode BC1/BC2/BC3 level 0 to RGBA8 for fixed-function GPUs without S3TC.
        if (src_fmt == SL_TEXTURE_BC1 || src_fmt == SL_TEXTURE_BC2 || src_fmt == SL_TEXTURE_BC3) {
            if (!src)
                return false;
            const size_t decoded_bytes = size_t{width} * height * 4u;
            if (!tex_rgba_scratch_.resize(decoded_bytes))
                return false;
            if (src_fmt == SL_TEXTURE_BC1)
                bc1_to_rgba8(src, width, height, tex_rgba_scratch_.data());
            else if (src_fmt == SL_TEXTURE_BC2)
                bc2_to_rgba8(src, width, height, tex_rgba_scratch_.data());
            else
                bc3_to_rgba8(src, width, height, tex_rgba_scratch_.data());
            rgba = tex_rgba_scratch_.data();
            rgba_bytes = decoded_bytes;
            rgba_mips = 1;
        } else if (src_fmt != SL_TEXTURE_RGBA8) {
            return false;
        }

        if (driver_->caps().prefer_16bit_textures && rgba) {
            out_fmt = pack_rgba8_smart_16bit(rgba, width, height, tex_16_scratch_);
            out_ptr = tex_16_scratch_.data();
            out_bytes = tex_16_scratch_.size() * sizeof(uint16_t);
            out_mips = 1;
            return !tex_16_scratch_.empty();
        }
        out_fmt = gpu::FixedTexFormat::rgba8;
        out_ptr = rgba;
        out_bytes = rgba_bytes;
        out_mips = rgba_mips;
        return true;
    }

    void enqueue_pending_tex(PendingTex&& op) {
        std::lock_guard lock(tex_mutex_);
        (void)pending_tex_.push_back(std::move(op));
    }

    void drain_pending_textures() {
        Vector<PendingTex> ops;
        {
            std::lock_guard lock(tex_mutex_);
            if (pending_tex_.empty())
                return;
            ops.swap(pending_tex_);
        }
        for (PendingTex& op : ops) {
            if (op.slot >= textures_.size()) {
                op.bytes = Vector<uint8_t>();
                continue;
            }
            TextureSlot& slot = textures_[op.slot];
            if (op.kind == PendingTex::Kind::destroy) {
                if (slot.handle) {
                    driver_->destroy_texture(slot.handle);
                    slot = TextureSlot{};
                }
                op.bytes = Vector<uint8_t>();
                continue;
            }
            gpu::FixedTexFormat fmt = gpu::FixedTexFormat::rgba8;
            const void* ptr = nullptr;
            size_t bytes = 0;
            uint32_t mips = 1;
            const uint8_t* raw_ptr = op.bytes.empty() ? nullptr : op.bytes.data();
            if (!prepare_texture_upload(op.src_format, op.width, op.height, op.mip_count, raw_ptr, op.bytes.size(), fmt,
                                        ptr, bytes, mips)) {
                op.bytes = Vector<uint8_t>();
                continue;
            }

            if (op.kind == PendingTex::Kind::create || !slot.handle || slot.width != op.width ||
                slot.height != op.height || slot.format != fmt) {
                if (slot.handle)
                    driver_->destroy_texture(slot.handle);
                gpu::FixedSamplerState s{};
                s.mipmaps = mips > 1;
                slot.handle = driver_->create_texture(op.width, op.height, fmt, mips, ptr, bytes, s);
                slot.width = op.width;
                slot.height = op.height;
                slot.format = fmt;
                slot.has_mips = mips > 1;
            } else if (ptr) {
                driver_->update_texture(slot.handle, 0, 0, op.width, op.height, slot.format, ptr);
            }
            // Free queued pixel copy immediately rather than holding the whole batch until the loop ends.
            Vector<uint8_t>{}.swap(op.bytes);
        }
#if defined(SL_PLATFORM_DREAMCAST)
        if (tex_rgba_scratch_.capacity() > 16384u)
            Vector<uint8_t>{}.swap(tex_rgba_scratch_);
        if (tex_16_scratch_.capacity() > 8192u)
            Vector<uint16_t>{}.swap(tex_16_scratch_);
#endif
    }

    void configure_draw_fog(const LoweredMaterial& mat, const sl_draw_desc& dd) {
        const bool want = mat.has_fog && dd.combiner_params != nullptr;
        if (!want && !fog_active_)
            return;
        gpu::FixedFogState fog{};
        if (want) {
            const sl_combiner_params& cp = *dd.combiner_params;
            fog.enabled = true;
            fog.exp = mat.fog_exp;
            fog.exp2 = mat.fog_exp2;
            fog.start = std::max(0.0f, cp.fog_c);
            fog.end = cp.fog_a > 1e-5f ? fog.start + (1.0f / cp.fog_a) : fog.start + 1.0f;
            fog.density = std::max(0.0f, cp.fog_a);
            fog.color[0] = static_cast<float>(cp.fog_color[0]) / 255.0f;
            fog.color[1] = static_cast<float>(cp.fog_color[1]) / 255.0f;
            fog.color[2] = static_cast<float>(cp.fog_color[2]) / 255.0f;
            fog.color[3] = 1.0f;
        }
        fog_active_ = want;
        driver_->set_fog(fog);
    }

    void configure_draw_lighting(const LoweredMaterial& mat, const sl_resolved_frame& frame, const sl_view_desc& vd,
                                 const sl_draw_desc& dd, bool mesh_has_normals) {
        const bool want = mat.lit && mesh_has_normals && dd.light_count > 0 && dd.lights != nullptr;
        if (!want && !lighting_active_)
            return;
        gpu::FixedLightingState ls{};
        if (want) {
            ls.enabled = true;
            if (dd.combiner_params) {
                for (int c = 0; c < 4; ++c)
                    ls.ambient[c] = static_cast<float>(dd.combiner_params->ambient[0][c]) / 255.0f;
            }
            const uint32_t count = std::min<uint32_t>(dd.light_count, 8u);
            ls.light_count = count;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t lnum = sl_frame_number(dd.lights[i].id);
                if (!lnum || lnum > frame.light_count)
                    continue;
                const sl_light_desc& ld = frame.lights[lnum - 1];
                const uint32_t xnum = sl_frame_number(ld.xform.id);
                if (!xnum || xnum > frame.xform_count)
                    continue;
                const sl_mat34& xm = frame.xforms[xnum - 1];
                const float world_pos[3] = {xm.m[0][3], xm.m[1][3], xm.m[2][3]};
                float eye_pos[3];
                transform_point(vd.camera.view, world_pos, eye_pos);

                gpu::FixedLight& fl = ls.lights[i];
                fl.enabled = true;
                fl.positional = true;
                fl.position[0] = eye_pos[0];
                fl.position[1] = eye_pos[1];
                fl.position[2] = eye_pos[2];
                fl.position[3] = 1.0f;
                for (int c = 0; c < 4; ++c)
                    fl.diffuse[c] = static_cast<float>(ld.color[c]) / 255.0f;
                fl.constant_att = std::max(0.0f, ld.distance_attenuation[0]);
                fl.linear_att = std::max(0.0f, ld.distance_attenuation[1]);
                fl.quad_att = std::max(0.0f, ld.distance_attenuation[2]);
            }
        }
        lighting_active_ = want;
        driver_->set_lighting(ls);
    }

    static uint64_t hash_dynamic_key(const sl_draw_desc& dd, uint32_t draw_tint) {
        uint64_t h = 14695981039346656037ull;
        auto mix = [&h](uint64_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        mix(dd.mesh.id);
        mix(draw_tint);
        mix(dd.xform_count);
        for (uint32_t i = 0; i < dd.xform_count; ++i)
            mix(dd.xforms[i].id);
        mix(dd.morph_weight_count);
        for (uint32_t i = 0; i < dd.morph_weight_count; ++i) {
            uint32_t bits = 0;
            std::memcpy(&bits, &dd.morph_weights[i], 4);
            mix(bits);
        }
        return h;
    }

    // Evaluates CPU morphing + linear-blend skinning (joints/weights or terms) + draw color tint into scratch buffers.
    bool build_dynamic_vertices(const MeshEntry& m, const sl_resolved_frame& frame, const sl_draw_desc& dd,
                                uint32_t draw_tint, const gpu::FixedVertex*& out_verts, const float*& out_normals) {
        const bool need_morph = m.morph_target_count > 0 && dd.morph_weight_count > 0 && dd.morph_weights != nullptr;
        const bool need_skin = (m.has_joints || m.has_terms) && dd.xform_count > 0 && dd.xforms != nullptr;
        const bool need_tint = draw_tint != 0xFFFFFFFFu;

        if (!need_morph && !need_skin && !need_tint) {
            out_verts = m.packed.data();
            out_normals = m.has_normals ? m.normals.data() : nullptr;
            return true;
        }
        const bool want_nrm = (need_morph || need_skin) && (m.has_normals || m.has_terms);
        const uint64_t key = hash_dynamic_key(dd, draw_tint);
        if (dyn_cache_valid_ && dyn_cache_key_ == key && dyn_cache_mesh_id_ == dd.mesh.id &&
            dyn_cache_tint_ == draw_tint && dyn_cache_xform_count_ == dd.xform_count &&
            dyn_cache_morph_count_ == dd.morph_weight_count && vert_scratch_.size() >= m.vertex_count) {
            out_verts = vert_scratch_.data();
            out_normals = want_nrm ? nrm_scratch_.data() : (m.has_normals ? m.normals.data() : nullptr);
            return true;
        }
        dyn_cache_valid_ = false;
        if (!vert_scratch_.resize(m.vertex_count))
            return false;
        if (want_nrm) {
            if (!nrm_scratch_.resize(size_t{m.vertex_count} * 3u))
                return false;
        }

        if (!need_morph && !need_skin) {
            const gpu::FixedVertex* src = m.packed.data();
            gpu::FixedVertex* dst = vert_scratch_.data();
            for (uint32_t vi = 0; vi < m.vertex_count; ++vi) {
                gpu::FixedVertex fv = src[vi];
                fv.color = modulate_rgba8(fv.color, draw_tint);
                dst[vi] = fv;
            }
            dyn_cache_valid_ = true;
            dyn_cache_key_ = key;
            dyn_cache_mesh_id_ = dd.mesh.id;
            dyn_cache_tint_ = draw_tint;
            dyn_cache_xform_count_ = dd.xform_count;
            dyn_cache_morph_count_ = dd.morph_weight_count;
            out_verts = dst;
            out_normals = m.has_normals ? m.normals.data() : nullptr;
            return true;
        }

        const uint32_t target_count = std::min(m.morph_target_count, dd.morph_weight_count);

        if (m.has_terms && need_skin) {
            for (uint32_t vi = 0; vi < m.vertex_count; ++vi) {
                gpu::FixedVertex fv = m.packed[vi];
                float px = 0.0f, py = 0.0f, pz = 0.0f;
                float nx = 0.0f, ny = 0.0f, nz = 0.0f;
                const uint32_t ts = vi < m.term_starts.size() ? m.term_starts[vi] : 0;
                const uint32_t te = vi + 1 < m.term_starts.size() ? m.term_starts[vi + 1] : ts;
                for (uint32_t ti = ts; ti < te && ti < m.terms.size(); ++ti) {
                    const sl_mesh_term& term = m.terms[ti];
                    if (term.weight == 0.0f || term.joint >= dd.xform_count)
                        continue;
                    const uint32_t xnum = sl_frame_number(dd.xforms[term.joint].id);
                    if (!xnum || xnum > frame.xform_count)
                        continue;
                    float tp[3] = {term.position[0], term.position[1], term.position[2]};
                    float tn[3] = {term.normal[0], term.normal[1], term.normal[2]};
                    if (need_morph) {
                        bool n_moved = false;
                        for (uint32_t mt = 0; mt < target_count; ++mt) {
                            const float w = dd.morph_weights[mt];
                            if (w == 0.0f)
                                continue;
                            const size_t base = (size_t{mt} * m.terms.size() + ti) * 3u;
                            if (base + 2 < m.morph_positions.size()) {
                                tp[0] += w * m.morph_positions[base + 0];
                                tp[1] += w * m.morph_positions[base + 1];
                                tp[2] += w * m.morph_positions[base + 2];
                            }
                            if (m.has_morph_normals && base + 2 < m.morph_normals.size()) {
                                const float dx = m.morph_normals[base + 0];
                                const float dy = m.morph_normals[base + 1];
                                const float dz = m.morph_normals[base + 2];
                                if (dx != 0.0f || dy != 0.0f || dz != 0.0f) {
                                    tn[0] += w * dx;
                                    tn[1] += w * dy;
                                    tn[2] += w * dz;
                                    n_moved = true;
                                }
                            }
                        }
                        if (n_moved && (m.morph_flags & SL_MESH_MORPH_NORMALIZE)) {
                            const float len = std::sqrt(tn[0] * tn[0] + tn[1] * tn[1] + tn[2] * tn[2]);
                            if (len > 1e-6f) {
                                tn[0] /= len;
                                tn[1] /= len;
                                tn[2] /= len;
                            }
                        }
                    }
                    float wp[3], wn[3];
                    transform_point(frame.xforms[xnum - 1], tp, wp);
                    const sl_mat34& nm = frame.normal_xforms ? frame.normal_xforms[xnum - 1] : frame.xforms[xnum - 1];
                    transform_vector(nm, tn, wn);
                    px += term.weight * wp[0];
                    py += term.weight * wp[1];
                    pz += term.weight * wp[2];
                    nx += term.weight * wn[0];
                    ny += term.weight * wn[1];
                    nz += term.weight * wn[2];
                }
                fv.x = px;
                fv.y = py;
                fv.z = pz;
                fv.color = modulate_rgba8(fv.color, draw_tint);
                vert_scratch_[vi] = fv;
                if (want_nrm) {
                    nrm_scratch_[size_t{vi} * 3u + 0] = nx;
                    nrm_scratch_[size_t{vi} * 3u + 1] = ny;
                    nrm_scratch_[size_t{vi} * 3u + 2] = nz;
                }
            }
        } else {
            for (uint32_t vi = 0; vi < m.vertex_count; ++vi) {
                gpu::FixedVertex fv = m.packed[vi];
                float p[3] = {fv.x, fv.y, fv.z};
                float n[3] = {0.0f, 0.0f, 1.0f};
                if (m.has_normals) {
                    n[0] = m.normals[size_t{vi} * 3u + 0];
                    n[1] = m.normals[size_t{vi} * 3u + 1];
                    n[2] = m.normals[size_t{vi} * 3u + 2];
                }
                if (need_morph) {
                    bool n_moved = false;
                    for (uint32_t mt = 0; mt < target_count; ++mt) {
                        const float w = dd.morph_weights[mt];
                        if (w == 0.0f)
                            continue;
                        const size_t base = (size_t{mt} * m.vertex_count + vi) * 3u;
                        if (base + 2 < m.morph_positions.size()) {
                            p[0] += w * m.morph_positions[base + 0];
                            p[1] += w * m.morph_positions[base + 1];
                            p[2] += w * m.morph_positions[base + 2];
                        }
                        if (m.has_normals && m.has_morph_normals && base + 2 < m.morph_normals.size()) {
                            const float dx = m.morph_normals[base + 0];
                            const float dy = m.morph_normals[base + 1];
                            const float dz = m.morph_normals[base + 2];
                            if (dx != 0.0f || dy != 0.0f || dz != 0.0f) {
                                n[0] += w * dx;
                                n[1] += w * dy;
                                n[2] += w * dz;
                                n_moved = true;
                            }
                        }
                    }
                    if (n_moved && (m.morph_flags & SL_MESH_MORPH_NORMALIZE)) {
                        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                        if (len > 1e-6f) {
                            n[0] /= len;
                            n[1] /= len;
                            n[2] /= len;
                        }
                    }
                }
                if (need_skin && m.has_joints) {
                    if (m.weights.empty() && vi < m.joints.size()) {
                        const uint8_t j = m.joints[vi];
                        const uint32_t xnum = j < dd.xform_count ? sl_frame_number(dd.xforms[j].id) : 0u;
                        if (xnum && xnum <= frame.xform_count) {
                            float wp[3];
                            transform_point(frame.xforms[xnum - 1], p, wp);
                            p[0] = wp[0];
                            p[1] = wp[1];
                            p[2] = wp[2];
                            if (m.has_normals) {
                                const sl_mat34& nm =
                                    frame.normal_xforms ? frame.normal_xforms[xnum - 1] : frame.xforms[xnum - 1];
                                float wn[3];
                                transform_vector(nm, n, wn);
                                n[0] = wn[0];
                                n[1] = wn[1];
                                n[2] = wn[2];
                            }
                        } else {
                            p[0] = p[1] = p[2] = 0.0f;
                            n[0] = n[1] = n[2] = 0.0f;
                        }
                    } else if (size_t{vi} * 4u + 3 < m.joints.size()) {
                        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                        float snx = 0.0f, sny = 0.0f, snz = 0.0f;
                        for (uint32_t k = 0; k < 4; ++k) {
                            const float w = m.weights[size_t{vi} * 4u + k];
                            if (w == 0.0f)
                                continue;
                            const uint8_t j = m.joints[size_t{vi} * 4u + k];
                            if (j >= dd.xform_count)
                                continue;
                            const uint32_t xnum = sl_frame_number(dd.xforms[j].id);
                            if (!xnum || xnum > frame.xform_count)
                                continue;
                            float wp[3];
                            transform_point(frame.xforms[xnum - 1], p, wp);
                            sx += w * wp[0];
                            sy += w * wp[1];
                            sz += w * wp[2];
                            if (m.has_normals) {
                                const sl_mat34& nm =
                                    frame.normal_xforms ? frame.normal_xforms[xnum - 1] : frame.xforms[xnum - 1];
                                float wn[3];
                                transform_vector(nm, n, wn);
                                snx += w * wn[0];
                                sny += w * wn[1];
                                snz += w * wn[2];
                            }
                        }
                        p[0] = sx;
                        p[1] = sy;
                        p[2] = sz;
                        n[0] = snx;
                        n[1] = sny;
                        n[2] = snz;
                    }
                }
                fv.x = p[0];
                fv.y = p[1];
                fv.z = p[2];
                fv.color = modulate_rgba8(fv.color, draw_tint);
                vert_scratch_[vi] = fv;
                if (want_nrm) {
                    nrm_scratch_[size_t{vi} * 3u + 0] = n[0];
                    nrm_scratch_[size_t{vi} * 3u + 1] = n[1];
                    nrm_scratch_[size_t{vi} * 3u + 2] = n[2];
                }
            }
        }
        dyn_cache_valid_ = true;
        dyn_cache_key_ = key;
        dyn_cache_mesh_id_ = dd.mesh.id;
        dyn_cache_tint_ = draw_tint;
        dyn_cache_xform_count_ = dd.xform_count;
        dyn_cache_morph_count_ = dd.morph_weight_count;
        out_verts = vert_scratch_.data();
        out_normals = want_nrm ? nrm_scratch_.data() : nullptr;
        return true;
    }

    void draw_one(const sl_resolved_frame& frame, const Frame& current, const sl_view_desc& vd, bool is_layer,
                  const sl_draw_desc& dd) {
        (void)current;
        const uint32_t midx = handle_index(dd.material.id);
        if (midx >= materials_.size() || !materials_[midx].alive)
            return;
        const LoweredMaterial& mat = materials_[midx];

        // Resolve mesh: either a persistent mesh or a per-frame mesh (handle_generation == 0).
        const bool is_frame_mesh = handle_generation(dd.mesh.id) == 0 && dd.mesh.id > 0;
        const MeshEntry* mesh = nullptr;
        MeshEntry frame_mesh_tmp{};
        if (is_frame_mesh) {
            const uint32_t fm_idx = dd.mesh.id - 1;
            if (fm_idx >= frame.frame_mesh_count)
                return;
            const sl_mesh_desc& fmd = frame.frame_meshes[fm_idx];
            if (fmd.primitive == SL_PRIMITIVE_PARTICLES) {
                draw_particles(frame, vd, is_layer, dd, fmd, mat);
                return;
            }
            frame_mesh_tmp.alive = true;
            frame_mesh_tmp.vertex_count = fmd.vertex_count;
            frame_mesh_tmp.vertex_stride = fmd.vertex_stride;
            frame_mesh_tmp.index_count = fmd.index_count;
            frame_mesh_tmp.index_format = fmd.index_format;
            frame_mesh_tmp.primitive = fmd.primitive;
            if (!pack_vertices(static_cast<const uint8_t*>(fmd.vertices), fmd.vertex_count, fmd.vertex_stride,
                               fmd.attributes, fmd.attribute_count, frame_vert_scratch_, frame_nrm_scratch_,
                               frame_mesh_tmp.has_normals, frame_mesh_tmp.has_tex0, frame_mesh_tmp.has_tex1,
                               frame_mesh_tmp.all_white_colors))
                return;
            mesh = &frame_mesh_tmp;
        } else {
            const uint32_t idx = handle_index(dd.mesh.id);
            if (idx >= meshes_.size() || !meshes_[idx] || !meshes_[idx]->alive)
                return;
            mesh = meshes_[idx];
        }

        // Raster state.
        gpu::FixedRasterState rs = mat.raster;
        if (is_layer) {
            rs.depth_test = false;
            rs.depth_write = false;
        }
        if (mesh->primitive == SL_PRIMITIVE_LINES || mesh->primitive == SL_PRIMITIVE_POINTS)
            rs.cull = gpu::CullMode::none;
        driver_->set_raster_state(rs);

        // Modelview matrix: skinned meshes are already transformed into world space.
        const bool skinned = (mesh->has_joints || mesh->has_terms) && dd.xform_count > 0;
        float mv[16];
        if (!skinned && dd.xform_count > 0 && dd.xforms) {
            const uint32_t xnum = sl_frame_number(dd.xforms[0].id);
            if (xnum && xnum <= frame.xform_count)
                mul_view_model_to_gl(vd.camera.view, frame.xforms[xnum - 1], mv);
            else
                mat34_to_gl(vd.camera.view, mv);
        } else {
            mat34_to_gl(vd.camera.view, mv);
        }
        driver_->set_modelview(mv);

        configure_draw_fog(mat, dd);
        configure_draw_lighting(mat, frame, vd, dd, mesh->has_normals || mesh->has_terms);

        // Bind texture unit 0 (and disable unit 1 unless bound).
        uint32_t tex0 = 0;
        gpu::FixedSamplerState samp0{};
        if (mat.uses_texture0 && dd.texture_count > 0 && dd.textures && dd.textures[0].texture.id) {
            const uint32_t tidx = handle_index(dd.textures[0].texture.id);
            if (tidx < textures_.size() && textures_[tidx].handle) {
                tex0 = textures_[tidx].handle;
                samp0.wrap_u = to_gpu_wrap(dd.textures[0].sampler.wrap_u);
                samp0.wrap_v = to_gpu_wrap(dd.textures[0].sampler.wrap_v);
                samp0.min_filter = to_gpu_filter(dd.textures[0].sampler.min_filter);
                samp0.mag_filter = to_gpu_filter(dd.textures[0].sampler.mag_filter);
                samp0.mipmaps = textures_[tidx].has_mips;
                stat_tex_binds_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        driver_->bind_texture(0, tex0, tex0 ? &samp0 : nullptr, mat.tex_env);
        if (driver_->caps().max_texture_units > 1)
            driver_->bind_texture(1, 0, nullptr, gpu::FixedTexEnv::modulate);

        const uint32_t draw_tint =
            (dd.color.x == 1.0f && dd.color.y == 1.0f && dd.color.z == 1.0f && dd.color.w == 1.0f)
                ? 0xFFFFFFFFu
                : pack_rgba_f(dd.color.x, dd.color.y, dd.color.z, dd.color.w);
        const gpu::Primitive prim = to_gpu_primitive(mesh->primitive);
        const uint32_t total = mesh->index_format == SL_INDEX_NONE ? mesh->vertex_count : mesh->index_count;
        const uint32_t first = dd.range.first;
        const uint32_t count = dd.range.count ? dd.range.count : (first < total ? total - first : 0u);
        if (!count || first + count > total)
            return;

        const gpu::FixedVertex* verts = nullptr;
        const float* normals = nullptr;
        uint32_t draw_first = first;
        bool use_rebased_u16 = false;
        if (is_frame_mesh) {
            driver_->set_constant_color(false, 0xFFFFFFFFu);
            driver_->set_vertex_tint(0xFFFFFFFFu);
            if (draw_tint != 0xFFFFFFFFu) {
                for (gpu::FixedVertex& fv : frame_vert_scratch_)
                    fv.color = modulate_rgba8(fv.color, draw_tint);
            }
            verts = frame_vert_scratch_.data();
            normals = frame_mesh_tmp.has_normals ? frame_nrm_scratch_.data() : nullptr;
        } else {
            const bool need_morph =
                mesh->morph_target_count > 0 && dd.morph_weight_count > 0 && dd.morph_weights != nullptr;
            const bool need_skin = (mesh->has_joints || mesh->has_terms) && dd.xform_count > 0 && dd.xforms != nullptr;
            const bool need_tint = draw_tint != 0xFFFFFFFFu;
            if (!need_morph && !need_skin && need_tint && mesh->all_white_colors &&
                driver_->supports_constant_color()) {
                // Zero-copy constant color tint directly through the fixed-function driver.
                driver_->set_constant_color(true, draw_tint);
                driver_->set_vertex_tint(0xFFFFFFFFu);
                verts = mesh->packed.data();
                normals = mesh->has_normals ? mesh->normals.data() : nullptr;
            } else if (!need_morph && !need_skin && need_tint && driver_->supports_vertex_tint()) {
                // Zero-copy per-vertex color modulation directly in the fixed-function driver.
                driver_->set_constant_color(false, 0xFFFFFFFFu);
                driver_->set_vertex_tint(draw_tint);
                verts = mesh->packed.data();
                normals = mesh->has_normals ? mesh->normals.data() : nullptr;
            } else if (!need_morph && !need_skin && need_tint && mesh->index_format == SL_INDEX_NONE &&
                       count < mesh->vertex_count) {
                // Range-scoped tint for non-indexed sub-ranges: avoid copying the full mesh.
                driver_->set_constant_color(false, 0xFFFFFFFFu);
                driver_->set_vertex_tint(0xFFFFFFFFu);
                dyn_cache_valid_ = false;
                if (!vert_scratch_.resize(count))
                    return;
                const gpu::FixedVertex* src = mesh->packed.data() + first;
                gpu::FixedVertex* dst = vert_scratch_.data();
                for (uint32_t i = 0; i < count; ++i) {
                    gpu::FixedVertex fv = src[i];
                    fv.color = modulate_rgba8(fv.color, draw_tint);
                    dst[i] = fv;
                }
                verts = dst;
                normals = mesh->has_normals ? (mesh->normals.data() + size_t{first} * 3u) : nullptr;
                draw_first = 0;
            } else if (!need_morph && !need_skin && need_tint && mesh->index_format == SL_INDEX_U16 &&
                       mesh->vertex_count > 256u && count < mesh->vertex_count) {
                // Range-scoped tint for indexed sub-ranges of large static meshes (e.g. stage maps).
                const uint16_t* idx_ptr = mesh->indices_u16.data() + first;
                uint32_t min_v = mesh->vertex_count;
                uint32_t max_v = 0;
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t vi = idx_ptr[i];
                    if (vi < min_v)
                        min_v = vi;
                    if (vi > max_v)
                        max_v = vi;
                }
                const uint32_t span = (min_v <= max_v && max_v < mesh->vertex_count) ? (max_v - min_v + 1u) : 0u;
                if (span > 0 && span * 2u <= mesh->vertex_count) {
                    driver_->set_constant_color(false, 0xFFFFFFFFu);
                    driver_->set_vertex_tint(0xFFFFFFFFu);
                    dyn_cache_valid_ = false;
                    if (!vert_scratch_.resize(span) || !idx_rebase_scratch_.resize(count))
                        return;
                    const gpu::FixedVertex* src = mesh->packed.data() + min_v;
                    gpu::FixedVertex* dst = vert_scratch_.data();
                    for (uint32_t i = 0; i < span; ++i) {
                        gpu::FixedVertex fv = src[i];
                        fv.color = modulate_rgba8(fv.color, draw_tint);
                        dst[i] = fv;
                    }
                    uint16_t* ridx = idx_rebase_scratch_.data();
                    for (uint32_t i = 0; i < count; ++i)
                        ridx[i] = static_cast<uint16_t>(idx_ptr[i] - min_v);
                    verts = dst;
                    normals = mesh->has_normals ? (mesh->normals.data() + size_t{min_v} * 3u) : nullptr;
                    use_rebased_u16 = true;
                } else {
                    driver_->set_constant_color(false, 0xFFFFFFFFu);
                    driver_->set_vertex_tint(0xFFFFFFFFu);
                    if (!build_dynamic_vertices(*mesh, frame, dd, draw_tint, verts, normals))
                        return;
                }
            } else {
                driver_->set_constant_color(false, 0xFFFFFFFFu);
                driver_->set_vertex_tint(0xFFFFFFFFu);
                if (!build_dynamic_vertices(*mesh, frame, dd, draw_tint, verts, normals))
                    return;
            }
        }

        if (mesh->index_format == SL_INDEX_NONE) {
            if (draw_first + count > mesh->vertex_count)
                return;
            driver_->draw_arrays(prim, verts + draw_first, normals ? normals + size_t{draw_first} * 3u : nullptr,
                                 count);
        } else if (mesh->index_format == SL_INDEX_U16) {
            if (use_rebased_u16) {
                driver_->draw_indexed_u16(prim, verts, normals, static_cast<uint32_t>(vert_scratch_.size()),
                                          idx_rebase_scratch_.data(), count);
            } else {
                const uint16_t* idx_ptr = is_frame_mesh
                                              ? static_cast<const uint16_t*>(frame.frame_meshes[dd.mesh.id - 1].indices)
                                              : mesh->indices_u16.data();
                if (!idx_ptr || first + count > mesh->index_count)
                    return;
                driver_->draw_indexed_u16(prim, verts, normals, mesh->vertex_count, idx_ptr + first, count);
            }
        } else {
            const uint32_t* idx_ptr = is_frame_mesh
                                          ? static_cast<const uint32_t*>(frame.frame_meshes[dd.mesh.id - 1].indices)
                                          : mesh->indices_u32.data();
            if (!idx_ptr || first + count > mesh->index_count)
                return;
            driver_->draw_indexed_u32(prim, verts, normals, mesh->vertex_count, idx_ptr + first, count);
        }

        stat_draws_.fetch_add(1, std::memory_order_relaxed);
        stat_draw_calls_.fetch_add(1, std::memory_order_relaxed);
    }

    void draw_particles(const sl_resolved_frame& frame, const sl_view_desc& vd, bool is_layer, const sl_draw_desc& dd,
                        const sl_mesh_desc& fmd, const LoweredMaterial& mat) {
        const auto* particles = static_cast<const sl_particle*>(fmd.vertices);
        const uint32_t pcount = dd.range.count
                                    ? dd.range.count
                                    : (dd.range.first < fmd.vertex_count ? fmd.vertex_count - dd.range.first : 0u);
        if (!particles || !pcount || dd.range.first + pcount > fmd.vertex_count)
            return;
        dyn_cache_valid_ = false;
        driver_->set_constant_color(false, 0xFFFFFFFFu);
        driver_->set_vertex_tint(0xFFFFFFFFu);
        if (!vert_scratch_.resize(size_t{pcount} * 4u) || !particle_idx_scratch_.resize(size_t{pcount} * 6u))
            return;

        // Camera right and up vectors in world space from view matrix rows 0 and 1.
        const float rx = vd.camera.view.m[0][0], ry = vd.camera.view.m[0][1], rz = vd.camera.view.m[0][2];
        const float ux = vd.camera.view.m[1][0], uy = vd.camera.view.m[1][1], uz = vd.camera.view.m[1][2];

        const bool has_xform = dd.xform_count > 0 && dd.xforms && sl_frame_number(dd.xforms[0].id) > 0 &&
                               sl_frame_number(dd.xforms[0].id) <= frame.xform_count;
        const sl_mat34* xm = has_xform ? &frame.xforms[sl_frame_number(dd.xforms[0].id) - 1] : nullptr;
        const uint32_t draw_tint =
            (dd.color.x == 1.0f && dd.color.y == 1.0f && dd.color.z == 1.0f && dd.color.w == 1.0f)
                ? 0xFFFFFFFFu
                : pack_rgba_f(dd.color.x, dd.color.y, dd.color.z, dd.color.w);

        for (uint32_t i = 0; i < pcount; ++i) {
            const sl_particle& pt = particles[dd.range.first + i];
            const float local_pos[3] = {pt.position.x, pt.position.y, pt.position.z};
            float center[3] = {local_pos[0], local_pos[1], local_pos[2]};
            if (xm)
                transform_point(*xm, local_pos, center);
            const float c = std::cos(pt.rotation), s = std::sin(pt.rotation);
            const float hw = pt.size.x * 0.5f, hh = pt.size.y * 0.5f;
            const float ax = (c * rx + s * ux) * hw, ay = (c * ry + s * uy) * hw, az = (c * rz + s * uz) * hw;
            const float bx = (-s * rx + c * ux) * hh, by = (-s * ry + c * uy) * hh, bz = (-s * rz + c * uz) * hh;
            const uint32_t col = modulate_rgba8(pack_rgba_f(pt.color.x, pt.color.y, pt.color.z, pt.color.w), draw_tint);
            const size_t vb = size_t{i} * 4u;
            vert_scratch_[vb + 0] = gpu::FixedVertex{
                center[0] - ax - bx, center[1] - ay - by, center[2] - az - bz, 0.0f, 1.0f, col, 0.0f, 0.0f};
            vert_scratch_[vb + 1] = gpu::FixedVertex{
                center[0] + ax - bx, center[1] + ay - by, center[2] + az - bz, 1.0f, 1.0f, col, 0.0f, 0.0f};
            vert_scratch_[vb + 2] = gpu::FixedVertex{
                center[0] + ax + bx, center[1] + ay + by, center[2] + az + bz, 1.0f, 0.0f, col, 0.0f, 0.0f};
            vert_scratch_[vb + 3] = gpu::FixedVertex{
                center[0] - ax + bx, center[1] - ay + by, center[2] - az + bz, 0.0f, 0.0f, col, 0.0f, 0.0f};
            const size_t ib = size_t{i} * 6u;
            const uint32_t v0 = static_cast<uint32_t>(vb);
            particle_idx_scratch_[ib + 0] = v0 + 0;
            particle_idx_scratch_[ib + 1] = v0 + 1;
            particle_idx_scratch_[ib + 2] = v0 + 2;
            particle_idx_scratch_[ib + 3] = v0 + 0;
            particle_idx_scratch_[ib + 4] = v0 + 2;
            particle_idx_scratch_[ib + 5] = v0 + 3;
        }

        gpu::FixedRasterState rs = mat.raster;
        rs.cull = gpu::CullMode::none;
        if (is_layer) {
            rs.depth_test = false;
            rs.depth_write = false;
        }
        driver_->set_raster_state(rs);

        float mv[16];
        mat34_to_gl(vd.camera.view, mv);
        driver_->set_modelview(mv);
        configure_draw_fog(mat, dd);
        if (lighting_active_) {
            gpu::FixedLightingState no_light{};
            driver_->set_lighting(no_light);
            lighting_active_ = false;
        }

        uint32_t tex0 = 0;
        gpu::FixedSamplerState samp0{};
        if (dd.texture_count > 0 && dd.textures && dd.textures[0].texture.id) {
            const uint32_t tidx = handle_index(dd.textures[0].texture.id);
            if (tidx < textures_.size() && textures_[tidx].handle) {
                tex0 = textures_[tidx].handle;
                samp0.wrap_u = to_gpu_wrap(dd.textures[0].sampler.wrap_u);
                samp0.wrap_v = to_gpu_wrap(dd.textures[0].sampler.wrap_v);
                samp0.min_filter = to_gpu_filter(dd.textures[0].sampler.min_filter);
                samp0.mag_filter = to_gpu_filter(dd.textures[0].sampler.mag_filter);
            }
        }
        driver_->bind_texture(0, tex0, tex0 ? &samp0 : nullptr, mat.tex_env);
        driver_->draw_indexed_u32(gpu::Primitive::triangle_list, vert_scratch_.data(), nullptr, pcount * 4u,
                                  particle_idx_scratch_.data(), pcount * 6u);
        stat_draws_.fetch_add(1, std::memory_order_relaxed);
        stat_draw_calls_.fetch_add(1, std::memory_order_relaxed);
    }

    NullSink checker_;
    gpu::FixedDriver* driver_ = nullptr;
#if defined(SONAR_WITH_UI)
    FixedUiRenderer* ui_renderer_ = nullptr;
#endif
    bool attached_ws_ = false;
    bool window_attached_ = false;
    bool fog_active_ = true;
    bool lighting_active_ = true;
    uint32_t logical_width_ = 640;
    uint32_t logical_height_ = 480;
    uint32_t samples_ = 1;

    Vector<MeshEntry*> meshes_;
    Vector<LoweredMaterial> materials_;
    Vector<TextureSlot> textures_;

    std::mutex tex_mutex_;
    Vector<PendingTex> pending_tex_;
    Vector<uint8_t> tex_rgba_scratch_;
    Vector<uint16_t> tex_16_scratch_;

    Vector<uint32_t> buckets_[3];
    Vector<gpu::FixedVertex> vert_scratch_;
    Vector<float> nrm_scratch_;
    Vector<uint16_t> idx_rebase_scratch_;
    Vector<gpu::FixedVertex> frame_vert_scratch_;
    Vector<float> frame_nrm_scratch_;
    Vector<uint32_t> particle_idx_scratch_;
    bool dyn_cache_valid_ = false;
    uint64_t dyn_cache_key_ = 0;
    uint32_t dyn_cache_mesh_id_ = 0;
    uint32_t dyn_cache_tint_ = 0;
    uint32_t dyn_cache_xform_count_ = 0;
    uint32_t dyn_cache_morph_count_ = 0;

    std::atomic<uint64_t> stat_draws_{0};
    std::atomic<uint64_t> stat_draw_calls_{0};
    std::atomic<uint64_t> stat_tex_binds_{0};
};

} // namespace

gpu::FixedTexFormat pack_rgba8_smart_16bit(const uint8_t* rgba, uint32_t width, uint32_t height,
                                           Vector<uint16_t>& out_pixels) {
    const size_t count = size_t{width} * height;
    if (!rgba || !count || !out_pixels.resize(count))
        return gpu::FixedTexFormat::rgba4444;

    bool has_zero_alpha = false;
    bool has_mid_alpha = false;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t a = rgba[i * 4u + 3];
        if (a == 0)
            has_zero_alpha = true;
        else if (a < 255) {
            has_mid_alpha = true;
            break;
        }
    }

    if (!has_zero_alpha && !has_mid_alpha) {
        // Fully opaque -> RGB565 (maximum color precision, 2x VRAM savings).
        for (size_t i = 0; i < count; ++i) {
            const uint16_t r = static_cast<uint16_t>(rgba[i * 4u + 0] >> 3);
            const uint16_t g = static_cast<uint16_t>(rgba[i * 4u + 1] >> 2);
            const uint16_t b = static_cast<uint16_t>(rgba[i * 4u + 2] >> 3);
            out_pixels[i] = static_cast<uint16_t>((r << 11) | (g << 5) | b);
        }
        return gpu::FixedTexFormat::rgb565;
    }
    if (!has_mid_alpha) {
        // 1-bit punch-through alpha -> RGB5A1 (maps to PowerVR2 PT list, 5 bits/channel color!).
        for (size_t i = 0; i < count; ++i) {
            const uint16_t r = static_cast<uint16_t>(rgba[i * 4u + 0] >> 3);
            const uint16_t g = static_cast<uint16_t>(rgba[i * 4u + 1] >> 3);
            const uint16_t b = static_cast<uint16_t>(rgba[i * 4u + 2] >> 3);
            const uint16_t a = rgba[i * 4u + 3] >= 128 ? 1u : 0u;
            out_pixels[i] = static_cast<uint16_t>((r << 11) | (g << 6) | (b << 1) | a);
        }
        return gpu::FixedTexFormat::rgb5a1;
    }
    // Smooth alpha -> RGBA4444.
    for (size_t i = 0; i < count; ++i) {
        const uint16_t r = static_cast<uint16_t>(rgba[i * 4u + 0] >> 4);
        const uint16_t g = static_cast<uint16_t>(rgba[i * 4u + 1] >> 4);
        const uint16_t b = static_cast<uint16_t>(rgba[i * 4u + 2] >> 4);
        const uint16_t a = static_cast<uint16_t>(rgba[i * 4u + 3] >> 4);
        out_pixels[i] = static_cast<uint16_t>((r << 12) | (g << 8) | (b << 4) | a);
    }
    return gpu::FixedTexFormat::rgba4444;
}

sl_result create_fixed_sink_with_driver(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials,
                                        uint32_t max_textures, bool hash, gpu::FixedDriver* driver, RenderSink** out) {
    if (!out || !driver)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    const uint32_t w = desc.width ? desc.width : 640;
    const uint32_t h = desc.height ? desc.height : 480;
    FixedSink* sink = mem_new<FixedSink>(hash, w, h, driver);
    if (!sink)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result res = sink->init(max_meshes, max_materials, max_textures, desc.samples);
    if (res != SL_OK) {
        sink->release_driver_ownership();
        mem_delete(sink);
        return res;
    }
    *out = sink;
    return SL_OK;
}

sl_result create_fixed_sink(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials,
                            uint32_t max_textures, bool hash, RenderSink** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    gpu::FixedDriverDesc ddesc{};
    ddesc.width = desc.width ? desc.width : 640;
    ddesc.height = desc.height ? desc.height : 480;
    ddesc.samples = desc.samples > 1 ? desc.samples : 1;
    if (WindowSystem* ws = window_system())
        ddesc.native_window = ws->primary_native_window();
    gpu::FixedDriver* driver = nullptr;
    const sl_result dres = gpu::create_gl1_driver(ddesc, &driver);
    if (dres != SL_OK)
        return dres;
    const sl_result sres =
        create_fixed_sink_with_driver(desc, max_meshes, max_materials, max_textures, hash, driver, out);
    if (sres != SL_OK) {
        driver->destroy();
        SL_ERROR(log_module, "failed to initialize fixed-function sink (%s)", sl_result_string(sres));
        return sres;
    }
    SL_INFO(log_module, "fixed-function console sink active: %s (%ux%u, %ux AA)", driver->caps().device_name,
            static_cast<unsigned>(driver->caps().width), static_cast<unsigned>(driver->caps().height),
            static_cast<unsigned>(driver->active_samples()));
    return SL_OK;
}

} // namespace sonar::render
