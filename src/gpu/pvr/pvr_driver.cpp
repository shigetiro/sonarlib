// SPDX-License-Identifier: GPL-3.0-or-later
// Native Sega Dreamcast PowerVR2 CLX2 Tile Accelerator backend implementing sonar::gpu::FixedDriver.
//
// Replaces GLdc with direct SH-4 XMTRX vertex transformation and 32-byte Store Queue (pvr_dr) submission straight
// into PowerVR2 hardware lists (OP_POLY, PT_POLY, TR_POLY):
//   - Zero CPU-side frame vertex buffers in 16 MB Main RAM (reclaims >1 MiB vs GLdc aligned_vector lists)
//   - SH-4 hardware XMTRX (`ftrv`) + early frustum culling + exact near-plane Sutherland-Hodgman clipping
//   - Direct 32-byte Store Queue bursts (`pvr_dr_target` / `pvr_dr_commit`) to the PowerVR2 TA
//   - Native 16-bit twiddled PowerVR2 textures (`pvr_txr_load_ex`) with zero GLdc defragmenter asserts
//   - Hardware fog tables, hardware punch-through alpha test, hardware blending, hardware UV mirror/clamp, and 2x FSAA
//   - Clean 8 MB PowerVR2 VRAM partition: 4032 KiB direct MusyX ARAM + 512 KiB overflow mesh pool + ~1.2 MiB textures.
#include "gpu/fixed_driver.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/log.h>

#include <dc/fmath.h>
#include <dc/matrix.h>
#include <dc/pvr.h>
#include <kos.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace sonar::gpu {
namespace {

constexpr const char* log_module = "pvr";
constexpr uint32_t max_textures = 1024u;

pvr_ptr_t g_dc_vram_aux_base = nullptr;
uint32_t g_dc_vram_aux_size = 0;
pvr_ptr_t g_dc_vram_mesh_base = nullptr;
uint32_t g_dc_vram_mesh_size = 0;

struct ClipVert {
    float x, y, z, w;
    float u, v;
    uint32_t argb;
};

static inline uint32_t rgba_to_argb(uint32_t c) {
    return (c & 0xFF00FF00u) | ((c & 0x00FF0000u) >> 16) | ((c & 0x000000FFu) << 16);
}

static inline uint32_t lerp_argb(uint32_t a, uint32_t b, float t) {
    const uint32_t f = static_cast<uint32_t>(t * 256.0f);
    const uint32_t inv = 256u - f;
    const uint32_t rb = (((a & 0x00FF00FFu) * inv + (b & 0x00FF00FFu) * f) >> 8) & 0x00FF00FFu;
    const uint32_t ag = ((((a >> 8) & 0x00FF00FFu) * inv + ((b >> 8) & 0x00FF00FFu) * f) & 0xFF00FF00u);
    return rb | ag;
}

static inline int pvr_depth_cmp(CompareOp op) {
    // PowerVR2 compares 1/W (larger Z is closer), inverting OpenGL's depth sense.
    switch (op) {
    case CompareOp::never: return PVR_DEPTHCMP_NEVER;
    case CompareOp::less: return PVR_DEPTHCMP_GREATER;
    case CompareOp::equal: return PVR_DEPTHCMP_EQUAL;
    case CompareOp::less_equal: return PVR_DEPTHCMP_GEQUAL;
    case CompareOp::greater: return PVR_DEPTHCMP_LESS;
    case CompareOp::not_equal: return PVR_DEPTHCMP_NOTEQUAL;
    case CompareOp::greater_equal: return PVR_DEPTHCMP_LEQUAL;
    case CompareOp::always: return PVR_DEPTHCMP_ALWAYS;
    }
    return PVR_DEPTHCMP_GEQUAL;
}

static inline int pvr_blend(BlendFactor f) {
    switch (f) {
    case BlendFactor::zero: return PVR_BLEND_ZERO;
    case BlendFactor::one: return PVR_BLEND_ONE;
    case BlendFactor::src_color:
    case BlendFactor::dst_color: return PVR_BLEND_DESTCOLOR;
    case BlendFactor::one_minus_src_color:
    case BlendFactor::one_minus_dst_color: return PVR_BLEND_INVDESTCOLOR;
    case BlendFactor::src_alpha: return PVR_BLEND_SRCALPHA;
    case BlendFactor::one_minus_src_alpha: return PVR_BLEND_INVSRCALPHA;
    case BlendFactor::dst_alpha: return PVR_BLEND_DESTALPHA;
    case BlendFactor::one_minus_dst_alpha: return PVR_BLEND_INVDESTALPHA;
    case BlendFactor::src_alpha_saturate: return PVR_BLEND_SRCALPHA;
    default: return PVR_BLEND_ONE;
    }
}

static inline int pvr_tex_env(FixedTexEnv e) {
    switch (e) {
    case FixedTexEnv::replace: return PVR_TXRENV_REPLACE;
    case FixedTexEnv::modulate: return PVR_TXRENV_MODULATEALPHA;
    case FixedTexEnv::decal: return PVR_TXRENV_DECAL;
    case FixedTexEnv::add: return PVR_TXRENV_MODULATEALPHA;
    }
    return PVR_TXRENV_MODULATEALPHA;
}

static inline uint32_t next_pvr_dim(uint32_t d) {
    uint32_t p = 8u;
    while (p < d && p < 512u)
        p <<= 1;
    return p > 512u ? 512u : p;
}

// Pure-float non-inlined SH-4 XMTRX loader guarantees FPSCR.PR == 0 on entry under -m4-single.
__attribute__((noinline)) void load_xmtrx(const float m[16]) {
    alignas(32) matrix_t tmp;
    std::memcpy(&tmp, m, sizeof tmp);
    mat_load(&tmp);
}

// Inline SH-4 ftrv helper; MUST only be called from pure-float __attribute__((noinline)) routines where FPSCR.PR == 0.
static inline void xmtrx_ftrv_inline(float x, float y, float z, float& ox, float& oy, float& oz, float& ow) {
    register float fr0 __asm__("fr0") = x;
    register float fr1 __asm__("fr1") = y;
    register float fr2 __asm__("fr2") = z;
    register float fr3 __asm__("fr3") = 1.0f;
    __asm__ __volatile__("ftrv xmtrx, fv0" : "+f"(fr0), "+f"(fr1), "+f"(fr2), "+f"(fr3));
    ox = fr0;
    oy = fr1;
    oz = fr2;
    ow = fr3;
}

void mul_mat4_col(const float a[16], const float b[16], float out[16]) {
    for (int col = 0; col < 4; ++col) {
        const float b0 = b[col * 4 + 0];
        const float b1 = b[col * 4 + 1];
        const float b2 = b[col * 4 + 2];
        const float b3 = b[col * 4 + 3];
        out[col * 4 + 0] = a[0] * b0 + a[4] * b1 + a[8] * b2 + a[12] * b3;
        out[col * 4 + 1] = a[1] * b0 + a[5] * b1 + a[9] * b2 + a[13] * b3;
        out[col * 4 + 2] = a[2] * b0 + a[6] * b1 + a[10] * b2 + a[14] * b3;
        out[col * 4 + 3] = a[3] * b0 + a[7] * b1 + a[11] * b2 + a[15] * b3;
    }
}

struct PvrTexture {
    pvr_ptr_t vram = nullptr;
    uint32_t w = 0;
    uint32_t h = 0;
    uint32_t pvr_fmt = 0;
    uint32_t bytes = 0;
    bool alive = false;
};

class PvrDriver final : public FixedDriver {
  public:
    PvrDriver() = default;
    ~PvrDriver() override { shutdown(); }

    sl_result init(const FixedDriverDesc& desc) {
        std::snprintf(caps_.driver, sizeof caps_.driver, "pvr2");
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "PowerVR2 CLX2 (Dreamcast Direct TA)");
        caps_.width = 640;
        caps_.height = 480;
        caps_.max_samples = 2;
        caps_.max_texture_units = 1;
        caps_.max_texture_size = 512;
        caps_.prefer_16bit_textures = true;
        caps_.has_scissor = true;
        caps_.has_fog = true;
        caps_.has_tex_env_combine = false;
        caps_.has_native_strips = true;
        caps_.has_pvr_vq = true;
        caps_.has_vsync = true;
        caps_.tiled_lists = true;
        samples_ = desc.samples >= 2 ? 2u : 1u;

        if (!g_dc_vram_aux_base) {
            pvr_init_params_t pvr_params{};
            pvr_params.opb_sizes[PVR_LIST_OP_POLY] = PVR_BINSIZE_16;
            pvr_params.opb_sizes[PVR_LIST_OP_MOD] = PVR_BINSIZE_0;
            pvr_params.opb_sizes[PVR_LIST_TR_POLY] = PVR_BINSIZE_16;
            pvr_params.opb_sizes[PVR_LIST_TR_MOD] = PVR_BINSIZE_0;
            pvr_params.opb_sizes[PVR_LIST_PT_POLY] = PVR_BINSIZE_8;
            pvr_params.vertex_buf_size = 512u * 1024u;
            pvr_params.dma_enabled = 0;
            pvr_params.fsaa_enabled = samples_ >= 2 ? 1 : 0;
            pvr_params.autosort_disabled = 1;
            pvr_params.opb_overflow_count = 1;
            pvr_params.vbuf_doublebuf_disabled = 1;
            if (pvr_init(&pvr_params) != 0)
                return SL_ERROR_UNSUPPORTED;

            pvr_set_zclip(0.0001f);
            pvr_set_bg_color(0.0f, 0.0f, 0.0f);

            const uint32_t avail = pvr_mem_available();
            // Partition 8 MB PowerVR2 VRAM across three hardware pools:
            //   1) 832 KiB dedicated 3D mesh pool for FixedSink (keeps Pioneer 2 and Episode 1 stage/character
            //      geometry out of 16 MB Main RAM so game heap, audio, and VMU saves retain ample headroom)
            //   2) 4032 KiB direct MusyX audio ARAM pool (paired with ~1.7 MiB AICA SPU paged ARAM)
            //   3) ~902 KiB remaining in KOS pvr_mem_malloc for native 16-bit twiddled textures
            if (avail > (4864u * 1024u)) {
                const uint32_t mesh_want = 832u * 1024u;
                g_dc_vram_mesh_base = pvr_mem_malloc(mesh_want);
                if (g_dc_vram_mesh_base)
                    g_dc_vram_mesh_size = mesh_want;
            }
            const uint32_t avail_after_mesh = pvr_mem_available();
            const uint32_t want_aux = 4032u * 1024u;
            if (avail_after_mesh > want_aux + (512u * 1024u)) {
                g_dc_vram_aux_base = pvr_mem_malloc(want_aux);
                if (g_dc_vram_aux_base)
                    g_dc_vram_aux_size = want_aux;
            }
            SL_INFO(log_module, "PowerVR2 VRAM partitioned: %u KiB aux pool, %u KiB mesh pool, %u KiB for textures",
                    (unsigned)(g_dc_vram_aux_size >> 10), (unsigned)(g_dc_vram_mesh_size >> 10),
                    (unsigned)(pvr_mem_available() >> 10));
        }

        // Default identity matrices and full-screen viewport.
        set_identity(proj_);
        set_identity(mv_);
        set_identity(mvp_);
        set_viewport(0, 0, 640, 480);
        initialized_ = true;
        return SL_OK;
    }

    void destroy() override { mem_delete(this); }

    const FixedCaps& caps() const override { return caps_; }

    bool begin_frame() override {
        if (!initialized_)
            return false;
        pvr_wait_ready();
        pvr_scene_begin();
        in_scene_ = true;
        active_list_ = -1;
        hdr_dirty_ = true;
        mvp_dirty_ = true;
        light_cache_dirty_ = true;
        use_const_color_ = false;
        const_argb_ = 0xFFFFFFFFu;
        tint_rgba_ = 0xFFFFFFFFu;
        scissor_enabled_ = false;
        scissor_applied_ = false;
        pt_alpha_ref_ = 0xFFu;
        return true;
    }

    void begin_pass(uint32_t bucket) override {
        if (!in_scene_)
            return;
        const int target_list = bucket == 0 ? PVR_LIST_OP_POLY : (bucket == 1 ? PVR_LIST_PT_POLY : PVR_LIST_TR_POLY);
        if (active_list_ == target_list)
            return;
        if (active_list_ >= 0) {
            pvr_dr_finish();
            pvr_list_finish();
        }
        pvr_list_begin(static_cast<pvr_list_t>(target_list));
        pvr_dr_init(&dr_state_);
        active_list_ = target_list;
        hdr_dirty_ = true;
        scissor_applied_ = false;
    }

    void end_frame() override {
        if (!in_scene_)
            return;
        if (active_list_ >= 0) {
            pvr_dr_finish();
            pvr_list_finish();
            active_list_ = -1;
        }
    }

    bool swap_buffers() override {
        if (!in_scene_)
            return true;
        if (active_list_ >= 0) {
            pvr_dr_finish();
            pvr_list_finish();
            active_list_ = -1;
        }
        pvr_scene_finish();
        in_scene_ = false;
        return true;
    }

    bool set_samples(uint32_t samples) override {
        samples_ = samples >= 2 ? 2u : 1u;
        return true;
    }

    uint32_t active_samples() const override { return samples_; }

    void set_viewport(int32_t x, int32_t y, int32_t width, int32_t height) override {
        vp_x_ = static_cast<float>(x);
        const int32_t y_top = static_cast<int32_t>(caps_.height) - (y + height);
        vp_y_ = static_cast<float>(y_top);
        vp_half_w_ = static_cast<float>(width) * 0.5f;
        vp_half_h_ = static_cast<float>(height) * 0.5f;
        vp_cx_ = vp_x_ + vp_half_w_;
        vp_cy_ = vp_y_ + vp_half_h_;
        vp_max_x_ = vp_x_ + static_cast<float>(width);
        vp_max_y_ = vp_y_ + static_cast<float>(height);
    }

    void set_scissor(bool enabled, int32_t x, int32_t y, int32_t width, int32_t height) override {
        if (!enabled) {
            if (scissor_enabled_) {
                scissor_enabled_ = false;
                hdr_dirty_ = true;
            }
            return;
        }
        const int32_t y_top = static_cast<int32_t>(caps_.height) - (y + height);
        const uint32_t tx0 = static_cast<uint32_t>(std::clamp<int32_t>(x >> 5, 0, 19));
        const uint32_t ty0 = static_cast<uint32_t>(std::clamp<int32_t>(y_top >> 5, 0, 14));
        const uint32_t tx1 = static_cast<uint32_t>(std::clamp<int32_t>((x + width - 1) >> 5, 0, 19));
        const uint32_t ty1 = static_cast<uint32_t>(std::clamp<int32_t>((y_top + height - 1) >> 5, 0, 14));
        if (!scissor_enabled_ || tx0 != sc_x0_ || ty0 != sc_y0_ || tx1 != sc_x1_ || ty1 != sc_y1_) {
            scissor_enabled_ = true;
            sc_x0_ = tx0;
            sc_y0_ = ty0;
            sc_x1_ = tx1;
            sc_y1_ = ty1;
            scissor_applied_ = false;
            hdr_dirty_ = true;
        }
    }

    void clear(bool color, const float rgba[4], bool depth, float depth_value) override {
        (void)depth;
        (void)depth_value;
        if (color && rgba)
            pvr_set_bg_color(rgba[0], rgba[1], rgba[2]);
    }

    void set_projection(const float matrix[16]) override {
        std::memcpy(proj_, matrix, sizeof proj_);
        is_ortho_ = (proj_[3] == 0.0f && proj_[7] == 0.0f && proj_[11] == 0.0f && std::fabs(proj_[15] - 1.0f) < 1e-4f);
        mvp_dirty_ = true;
    }

    void set_modelview(const float matrix[16]) override {
        std::memcpy(mv_, matrix, sizeof mv_);
        mvp_dirty_ = true;
        light_cache_dirty_ = true;
    }

    void set_raster_state(const FixedRasterState& state) override {
        if (std::memcmp(&raster_, &state, sizeof state) != 0) {
            raster_ = state;
            hdr_dirty_ = true;
            if (state.alpha_test) {
                const uint32_t ref = static_cast<uint32_t>(std::clamp(state.alpha_ref, 0.0f, 1.0f) * 255.0f);
                const uint32_t clamped = ref == 0u ? 1u : (ref > 255u ? 255u : ref);
                if (clamped != pt_alpha_ref_) {
                    pt_alpha_ref_ = clamped;
                    PVR_SET(0x011c, clamped);
                }
            }
        } else {
            ++avoided_;
        }
    }

    void set_fog(const FixedFogState& fog) override {
        if (fog_valid_ && std::memcmp(&fog_, &fog, sizeof fog) == 0) {
            ++avoided_;
            return;
        }
        const bool enable_changed = !fog_valid_ || (fog_.enabled != fog.enabled);
        fog_ = fog;
        fog_valid_ = true;
        if (enable_changed)
            hdr_dirty_ = true;
        if (!fog.enabled)
            return;
        pvr_fog_table_color(fog.color[3], fog.color[0], fog.color[1], fog.color[2]);
        if (fog.exp2) {
            pvr_fog_table_exp2(std::max(1e-5f, fog.density));
        } else if (fog.exp) {
            pvr_fog_table_exp(std::max(1e-5f, fog.density));
        } else {
            const float start = std::max(0.01f, fog.start);
            const float end = std::max(start + 0.01f, fog.end);
            pvr_fog_table_linear(start, end);
        }
    }

    void set_lighting(const FixedLightingState& lighting) override {
        if (lighting_valid_ && std::memcmp(&lighting_, &lighting, sizeof lighting) == 0) {
            ++avoided_;
            return;
        }
        lighting_ = lighting;
        lighting_valid_ = true;
        light_cache_dirty_ = true;
    }

    bool supports_constant_color() const override { return true; }

    void set_constant_color(bool enabled, uint32_t rgba8) override {
        use_const_color_ = enabled;
        const_argb_ = rgba_to_argb(rgba8);
    }

    bool supports_vertex_tint() const override { return true; }

    void set_vertex_tint(uint32_t rgba8) override { tint_rgba_ = rgba8; }

    uint32_t create_texture(uint32_t width, uint32_t height, FixedTexFormat format, uint32_t mip_count,
                            const void* data, size_t data_bytes, const FixedSamplerState& sampler) override {
        (void)mip_count;
        (void)sampler;
        if (!width || !height)
            return 0;

        uint32_t slot = 0;
        for (uint32_t i = 1; i < max_textures; ++i) {
            if (!textures_[i].alive) {
                slot = i;
                break;
            }
        }
        if (!slot)
            return 0;

        if (format == FixedTexFormat::pvr_rgb565_vq || format == FixedTexFormat::pvr_argb4444_vq ||
            format == FixedTexFormat::pvr_argb1555_vq) {
            if (!data || !data_bytes)
                return 0;
            const uint32_t avail = pvr_mem_available();
            if (avail < data_bytes + 32768u)
                return 0;
            pvr_ptr_t mem = pvr_mem_malloc(data_bytes);
            if (!mem)
                return 0;
            pvr_txr_load(const_cast<void*>(data), mem, data_bytes);
            PvrTexture& t = textures_[slot];
            t.vram = mem;
            t.w = width;
            t.h = height;
            t.pvr_fmt = (format == FixedTexFormat::pvr_rgb565_vq     ? PVR_TXRFMT_RGB565
                         : format == FixedTexFormat::pvr_argb4444_vq ? PVR_TXRFMT_ARGB4444
                                                                     : PVR_TXRFMT_ARGB1555) |
                        PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_VQ_ENABLE;
            t.bytes = static_cast<uint32_t>(data_bytes);
            t.alive = true;
            return slot;
        }

        const bool is_font_or_dyn = (format == FixedTexFormat::r8 || format == FixedTexFormat::rg8 || !data);
        const uint32_t avail = pvr_mem_available();
        uint32_t max_texels = is_font_or_dyn ? 32768u : 8192u;
        if (!is_font_or_dyn && avail < 524288u)
            max_texels = 4096u; // 64x64 (8 KiB)
        if (!is_font_or_dyn && avail < 262144u)
            max_texels = 1024u; // 32x32 (2 KiB)
        if (!is_font_or_dyn && avail < 98304u)
            max_texels = 256u; // 16x16 (512 B)
        if (!is_font_or_dyn && avail < 40960u)
            max_texels = 64u; // 8x8 (128 B)

        uint32_t pvr_w = next_pvr_dim(width);
        uint32_t pvr_h = next_pvr_dim(height);
        while (pvr_w * pvr_h > max_texels) {
            if (pvr_w >= pvr_h && pvr_w > 8u)
                pvr_w >>= 1;
            else if (pvr_h > 8u)
                pvr_h >>= 1;
            else
                break;
        }
        while ((size_t{pvr_w} * pvr_h * 2u + 8192u) > avail && (pvr_w > 8u || pvr_h > 8u)) {
            if (pvr_w >= pvr_h && pvr_w > 8u)
                pvr_w >>= 1;
            else if (pvr_h > 8u)
                pvr_h >>= 1;
        }
        const uint32_t alloc_bytes = pvr_w * pvr_h * 2u;
        if (avail < alloc_bytes + 4096u)
            return 0;
        pvr_ptr_t mem = pvr_mem_malloc(alloc_bytes);
        if (!mem)
            return 0;

        uint32_t pvr_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED;
        if (format == FixedTexFormat::rgb565)
            pvr_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED;
        else if (format == FixedTexFormat::rgb5a1)
            pvr_fmt = PVR_TXRFMT_ARGB1555 | PVR_TXRFMT_TWIDDLED;

        PvrTexture& t = textures_[slot];
        t.vram = mem;
        t.w = pvr_w;
        t.h = pvr_h;
        t.pvr_fmt = pvr_fmt;
        t.bytes = alloc_bytes;
        t.alive = true;

        if (data && data_bytes > 0)
            upload_16bit_twiddled(t, width, height, format, data);
        return slot;
    }

    void update_texture(uint32_t handle, uint32_t x, uint32_t y, uint32_t width, uint32_t height, FixedTexFormat format,
                        const void* data) override {
        (void)x;
        (void)y;
        if (!handle || handle >= max_textures || !textures_[handle].alive || !data || !width || !height)
            return;
        upload_16bit_twiddled(textures_[handle], width, height, format, data);
    }

    void destroy_texture(uint32_t handle) override {
        if (!handle || handle >= max_textures || !textures_[handle].alive)
            return;
        if (textures_[handle].vram)
            pvr_mem_free(textures_[handle].vram);
        textures_[handle] = PvrTexture{};
        if (bound_tex_ == handle) {
            bound_tex_ = 0;
            hdr_dirty_ = true;
        }
    }

    void bind_texture(uint32_t unit, uint32_t handle, const FixedSamplerState* sampler, FixedTexEnv env) override {
        if (unit != 0)
            return;
        const FixedSamplerState samp = sampler ? *sampler : FixedSamplerState{};
        if (bound_tex_ == handle && tex_env_ == env &&
            (!handle || std::memcmp(&bound_sampler_, &samp, sizeof samp) == 0)) {
            ++avoided_;
            return;
        }
        bound_tex_ = handle;
        tex_env_ = env;
        if (handle)
            bound_sampler_ = samp;
        hdr_dirty_ = true;
    }

    __attribute__((noinline)) void draw_arrays(Primitive primitive, const FixedVertex* vertices, const float* normals,
                                               uint32_t vertex_count) override {
        if (!vertices || !vertex_count || active_list_ < 0)
            return;
        prepare_draw();
        const float* nrms = (lighting_valid_ && lighting_.enabled) ? normals : nullptr;
        if (primitive == Primitive::triangle_list) {
            const uint32_t tris = vertex_count / 3u;
            for (uint32_t t = 0; t < tris; ++t) {
                const uint32_t base = t * 3u;
                submit_triangle(
                    vertices[base], vertices[base + 1], vertices[base + 2], nrms ? nrms + size_t{base} * 3u : nullptr,
                    nrms ? nrms + size_t{base + 1} * 3u : nullptr, nrms ? nrms + size_t{base + 2} * 3u : nullptr);
            }
        } else if (primitive == Primitive::triangle_strip && vertex_count >= 3u) {
            submit_strip(vertices, nrms, vertex_count, [](uint32_t idx) { return idx; });
        } else if (primitive == Primitive::line_list) {
            const uint32_t lines = vertex_count / 2u;
            for (uint32_t l = 0; l < lines; ++l)
                submit_line(vertices[l * 2u], vertices[l * 2u + 1u]);
        } else if (primitive == Primitive::line_strip && vertex_count >= 2u) {
            for (uint32_t i = 1u; i < vertex_count; ++i)
                submit_line(vertices[i - 1u], vertices[i]);
        }
    }

    __attribute__((noinline)) void draw_indexed_u16(Primitive primitive, const FixedVertex* vertices,
                                                    const float* normals, uint32_t vertex_count,
                                                    const uint16_t* indices, uint32_t index_count) override {
        (void)vertex_count;
        if (!vertices || !indices || !index_count || active_list_ < 0)
            return;
        prepare_draw();
        const float* nrms = (lighting_valid_ && lighting_.enabled) ? normals : nullptr;
        if (primitive == Primitive::triangle_list) {
            const uint32_t tris = index_count / 3u;
            for (uint32_t t = 0; t < tris; ++t) {
                const uint32_t i0 = indices[t * 3u + 0u];
                const uint32_t i1 = indices[t * 3u + 1u];
                const uint32_t i2 = indices[t * 3u + 2u];
                submit_triangle(vertices[i0], vertices[i1], vertices[i2], nrms ? nrms + size_t{i0} * 3u : nullptr,
                                nrms ? nrms + size_t{i1} * 3u : nullptr, nrms ? nrms + size_t{i2} * 3u : nullptr);
            }
        } else if (primitive == Primitive::triangle_strip && index_count >= 3u) {
            submit_strip(vertices, nrms, index_count, [indices](uint32_t idx) -> uint32_t { return indices[idx]; });
        } else if (primitive == Primitive::line_list) {
            const uint32_t lines = index_count / 2u;
            for (uint32_t l = 0; l < lines; ++l)
                submit_line(vertices[indices[l * 2u]], vertices[indices[l * 2u + 1u]]);
        }
    }

    __attribute__((noinline)) void draw_indexed_u32(Primitive primitive, const FixedVertex* vertices,
                                                    const float* normals, uint32_t vertex_count,
                                                    const uint32_t* indices, uint32_t index_count) override {
        (void)vertex_count;
        if (!vertices || !indices || !index_count || active_list_ < 0)
            return;
        prepare_draw();
        const float* nrms = (lighting_valid_ && lighting_.enabled) ? normals : nullptr;
        if (primitive == Primitive::triangle_list) {
            const uint32_t tris = index_count / 3u;
            for (uint32_t t = 0; t < tris; ++t) {
                const uint32_t i0 = indices[t * 3u + 0u];
                const uint32_t i1 = indices[t * 3u + 1u];
                const uint32_t i2 = indices[t * 3u + 2u];
                submit_triangle(vertices[i0], vertices[i1], vertices[i2], nrms ? nrms + size_t{i0} * 3u : nullptr,
                                nrms ? nrms + size_t{i1} * 3u : nullptr, nrms ? nrms + size_t{i2} * 3u : nullptr);
            }
        } else if (primitive == Primitive::triangle_strip && index_count >= 3u) {
            submit_strip(vertices, nrms, index_count, [indices](uint32_t idx) -> uint32_t { return indices[idx]; });
        } else if (primitive == Primitive::line_list) {
            const uint32_t lines = index_count / 2u;
            for (uint32_t l = 0; l < lines; ++l)
                submit_line(vertices[indices[l * 2u]], vertices[indices[l * 2u + 1u]]);
        }
    }

    uint64_t state_changes_avoided() const override { return avoided_; }
    uint64_t state_changes_issued() const override { return issued_; }

  private:
    static void set_identity(float m[16]) {
        std::memset(m, 0, 16 * sizeof(float));
        m[0] = m[5] = m[10] = m[15] = 1.0f;
    }

    void shutdown() {
        if (!initialized_)
            return;
        for (uint32_t i = 1; i < max_textures; ++i) {
            if (textures_[i].alive && textures_[i].vram)
                pvr_mem_free(textures_[i].vram);
            textures_[i] = PvrTexture{};
        }
        initialized_ = false;
    }

    void upload_16bit_twiddled(const PvrTexture& t, uint32_t src_w, uint32_t src_h, FixedTexFormat format,
                               const void* data) {
        const uint32_t pvr_w = t.w;
        const uint32_t pvr_h = t.h;
        const bool need_resize = (pvr_w != src_w || pvr_h != src_h);
        const uint32_t step_x = need_resize ? ((src_w << 16) / pvr_w) : (1u << 16);
        const uint32_t step_y = need_resize ? ((src_h << 16) / pvr_h) : (1u << 16);

        // Fast direct upload when RGB565 already matches target POT dimensions.
        if (format == FixedTexFormat::rgb565 && !need_resize) {
            pvr_txr_load_ex(const_cast<void*>(data), t.vram, pvr_w, pvr_h, PVR_TXRLOAD_16BPP);
            return;
        }

        const size_t count = size_t{pvr_w} * pvr_h;
        if (!tex_scratch_.resize(count))
            return;
        uint16_t* dst = tex_scratch_.data();

        if (format == FixedTexFormat::rgb565) {
            const auto* s16 = static_cast<const uint16_t*>(data);
            for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                const uint16_t* srow = s16 + size_t{sy_fp >> 16} * src_w;
                uint16_t* drow = dst + size_t{y} * pvr_w;
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x)
                    drow[x] = srow[sx_fp >> 16];
            }
        } else if (format == FixedTexFormat::rgba4444) {
            const auto* s16 = static_cast<const uint16_t*>(data);
            for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                const uint16_t* srow = s16 + size_t{need_resize ? (sy_fp >> 16) : y} * src_w;
                uint16_t* drow = dst + size_t{y} * pvr_w;
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                    const uint16_t px = srow[need_resize ? (sx_fp >> 16) : x];
                    // RGBA4444 (R:15..12, G:11..8, B:7..4, A:3..0) -> PVR2 ARGB4444 (A:15..12, R:11..8, G:7..4,
                    // B:3..0).
                    drow[x] = static_cast<uint16_t>(((px >> 4) & 0x0FFFu) | ((px & 0x000Fu) << 12));
                }
            }
        } else if (format == FixedTexFormat::rgb5a1) {
            const auto* s16 = static_cast<const uint16_t*>(data);
            for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                const uint16_t* srow = s16 + size_t{need_resize ? (sy_fp >> 16) : y} * src_w;
                uint16_t* drow = dst + size_t{y} * pvr_w;
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                    const uint16_t px = srow[need_resize ? (sx_fp >> 16) : x];
                    // RGBA5551 -> PVR2 ARGB1555.
                    drow[x] = static_cast<uint16_t>((px >> 1) | ((px & 1u) << 15));
                }
            }
        } else if (format == FixedTexFormat::r8 || format == FixedTexFormat::rg8) {
            const auto* s8 = static_cast<const uint8_t*>(data);
            for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                const uint32_t sy = need_resize ? (sy_fp >> 16) : y;
                uint16_t* drow = dst + size_t{y} * pvr_w;
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                    const size_t si = size_t{sy} * src_w + (need_resize ? (sx_fp >> 16) : x);
                    const uint16_t l =
                        static_cast<uint16_t>((format == FixedTexFormat::r8 ? s8[si] : s8[si * 2u]) >> 4);
                    const uint16_t a =
                        static_cast<uint16_t>((format == FixedTexFormat::r8 ? 255u : s8[si * 2u + 1u]) >> 4);
                    drow[x] = static_cast<uint16_t>((a << 12) | (l << 8) | (l << 4) | l);
                }
            }
        } else {
            const auto* s8 = static_cast<const uint8_t*>(data);
            for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                const uint8_t* srow = s8 + size_t{need_resize ? (sy_fp >> 16) : y} * src_w * 4u;
                uint16_t* drow = dst + size_t{y} * pvr_w;
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                    const size_t si = size_t{need_resize ? (sx_fp >> 16) : x} * 4u;
                    const uint16_t r = static_cast<uint16_t>(srow[si + 0u] >> 4);
                    const uint16_t g = static_cast<uint16_t>(srow[si + 1u] >> 4);
                    const uint16_t b = static_cast<uint16_t>(srow[si + 2u] >> 4);
                    const uint16_t a = static_cast<uint16_t>(srow[si + 3u] >> 4);
                    drow[x] = static_cast<uint16_t>((a << 12) | (r << 8) | (g << 4) | b);
                }
            }
        }
        pvr_txr_load_ex(dst, t.vram, pvr_w, pvr_h, PVR_TXRLOAD_16BPP);
        if (tex_scratch_.capacity() > 4096u)
            Vector<uint16_t>{}.swap(tex_scratch_);
    }

    void prepare_draw() {
        if (mvp_dirty_) {
            mul_mat4_col(proj_, mv_, mvp_);
            load_xmtrx(mvp_);
            mvp_dirty_ = false;
        }
        if (light_cache_dirty_ && lighting_valid_ && lighting_.enabled) {
            prepare_lighting_cache();
            light_cache_dirty_ = false;
        }
        if (scissor_enabled_ && !scissor_applied_) {
            auto* clip = reinterpret_cast<uint32_t*>(pvr_dr_target(dr_state_));
            clip[0] = PVR_CMD_USERCLIP;
            clip[1] = 0;
            clip[2] = 0;
            clip[3] = 0;
            clip[4] = sc_x0_;
            clip[5] = sc_y0_;
            clip[6] = sc_x1_;
            clip[7] = sc_y1_;
            pvr_dr_commit(clip);
            scissor_applied_ = true;
        }
        if (hdr_dirty_) {
            emit_poly_header();
            hdr_dirty_ = false;
        }
    }

    void emit_poly_header() {
        ++issued_;
        const auto list = static_cast<pvr_list_t>(active_list_);
        pvr_poly_cxt_t cxt;
        const bool has_tex = bound_tex_ > 0 && bound_tex_ < max_textures && textures_[bound_tex_].alive &&
                             textures_[bound_tex_].vram != nullptr;
        if (has_tex) {
            const PvrTexture& t = textures_[bound_tex_];
            const int filter =
                (bound_sampler_.min_filter == Filter::nearest && bound_sampler_.mag_filter == Filter::nearest)
                    ? PVR_FILTER_NEAREST
                    : PVR_FILTER_BILINEAR;
            pvr_poly_cxt_txr(&cxt, list, static_cast<int>(t.pvr_fmt), static_cast<int>(t.w), static_cast<int>(t.h),
                             t.vram, filter);
            cxt.txr.env = pvr_tex_env(tex_env_);
            cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
            int clamp = PVR_UVCLAMP_NONE;
            int flip = PVR_UVFLIP_NONE;
            if (bound_sampler_.wrap_u == AddressMode::clamp_to_edge)
                clamp |= PVR_UVCLAMP_U;
            else if (bound_sampler_.wrap_u == AddressMode::mirrored_repeat)
                flip |= PVR_UVFLIP_U;
            if (bound_sampler_.wrap_v == AddressMode::clamp_to_edge)
                clamp |= PVR_UVCLAMP_V;
            else if (bound_sampler_.wrap_v == AddressMode::mirrored_repeat)
                flip |= PVR_UVFLIP_V;
            cxt.txr.uv_clamp = clamp;
            cxt.txr.uv_flip = flip;
        } else {
            pvr_poly_cxt_col(&cxt, list);
        }

        cxt.gen.shading = PVR_SHADE_GOURAUD;
        cxt.gen.fog_type = (fog_valid_ && fog_.enabled) ? PVR_FOG_TABLE : PVR_FOG_DISABLE;
        cxt.gen.clip_mode = scissor_enabled_ ? PVR_USERCLIP_INSIDE : PVR_USERCLIP_DISABLE;
        if (raster_.cull == CullMode::none) {
            cxt.gen.culling = PVR_CULLING_NONE;
        } else {
            const bool front_ccw = (raster_.front_face == FrontFace::counter_clockwise);
            const bool cull_back = (raster_.cull == CullMode::back);
            // Screen Y-down preserves CCW visual orientation for OpenGL front faces; PVR_CULLING_CW culls backfaces.
            cxt.gen.culling = (front_ccw == cull_back) ? PVR_CULLING_CW : PVR_CULLING_CCW;
        }
        cxt.depth.comparison = raster_.depth_test ? pvr_depth_cmp(raster_.depth_compare) : PVR_DEPTHCMP_ALWAYS;
        cxt.depth.write = raster_.depth_write ? PVR_DEPTHWRITE_ENABLE : PVR_DEPTHWRITE_DISABLE;

        if (active_list_ == PVR_LIST_TR_POLY) {
            cxt.gen.alpha = PVR_ALPHA_ENABLE;
            cxt.blend.src = raster_.blend ? pvr_blend(raster_.src_color) : PVR_BLEND_ONE;
            cxt.blend.dst = raster_.blend ? pvr_blend(raster_.dst_color) : PVR_BLEND_ZERO;
            cxt.blend.src_enable = PVR_BLEND_DISABLE;
            cxt.blend.dst_enable = PVR_BLEND_DISABLE;
        } else if (active_list_ == PVR_LIST_PT_POLY) {
            cxt.gen.alpha = PVR_ALPHA_ENABLE;
        } else {
            cxt.gen.alpha = PVR_ALPHA_DISABLE;
        }

        auto* dst = reinterpret_cast<pvr_poly_hdr_t*>(pvr_dr_target(dr_state_));
        pvr_poly_compile(dst, &cxt);
        pvr_dr_commit(dst);
    }

    inline uint32_t resolve_vtx_color(uint32_t rgba) const {
        if (use_const_color_)
            return const_argb_;
        if (tint_rgba_ == 0xFFFFFFFFu)
            return rgba_to_argb(rgba);
        const uint32_t rt = (rgba & 0xFFu) * (tint_rgba_ & 0xFFu) + 128u;
        const uint32_t gt = ((rgba >> 8) & 0xFFu) * ((tint_rgba_ >> 8) & 0xFFu) + 128u;
        const uint32_t bt = ((rgba >> 16) & 0xFFu) * ((tint_rgba_ >> 16) & 0xFFu) + 128u;
        const uint32_t at = ((rgba >> 24) & 0xFFu) * ((tint_rgba_ >> 24) & 0xFFu) + 128u;
        const uint32_t r = (rt + (rt >> 8)) >> 8;
        const uint32_t g = (gt + (gt >> 8)) >> 8;
        const uint32_t b = (bt + (bt >> 8)) >> 8;
        const uint32_t a = (at + (at >> 8)) >> 8;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }

    struct ActiveLight {
        float dx, dy, dz; // object-space directional (or eye-space dir/pos when eye-space path active)
        float r, g, b;
        float c_att, l_att, q_att;
        bool positional;
    };

    void prepare_lighting_cache() {
        active_light_count_ = 0;
        any_positional_ = false;
        // Check if upper 3x3 of mv_ has uniform scale so directional lights can be evaluated directly in object space.
        const float s0 = mv_[0] * mv_[0] + mv_[1] * mv_[1] + mv_[2] * mv_[2];
        const float s1 = mv_[4] * mv_[4] + mv_[5] * mv_[5] + mv_[6] * mv_[6];
        const float s2 = mv_[8] * mv_[8] + mv_[9] * mv_[9] + mv_[10] * mv_[10];
        const bool uniform = s0 > 1e-6f && std::fabs(s0 - s1) < s0 * 0.02f && std::fabs(s0 - s2) < s0 * 0.02f;
        const uint32_t count = std::min<uint32_t>(lighting_.light_count, 8u);
        for (uint32_t i = 0; i < count; ++i) {
            const FixedLight& fl = lighting_.lights[i];
            if (!fl.enabled)
                continue;
            ActiveLight& al = active_lights_[active_light_count_];
            al.r = fl.diffuse[0];
            al.g = fl.diffuse[1];
            al.b = fl.diffuse[2];
            al.c_att = fl.constant_att;
            al.l_att = fl.linear_att;
            al.q_att = fl.quad_att;
            al.positional = fl.positional;
            if (fl.positional) {
                al.dx = fl.position[0];
                al.dy = fl.position[1];
                al.dz = fl.position[2];
                any_positional_ = true;
            } else {
                const float d2 =
                    fl.position[0] * fl.position[0] + fl.position[1] * fl.position[1] + fl.position[2] * fl.position[2];
                if (d2 <= 1e-8f)
                    continue;
                const float inv_d = frsqrt(d2);
                al.dx = fl.position[0] * inv_d;
                al.dy = fl.position[1] * inv_d;
                al.dz = fl.position[2] * inv_d;
            }
            ++active_light_count_;
        }
        obj_space_lighting_ = uniform && !any_positional_;
        if (obj_space_lighting_) {
            for (uint32_t i = 0; i < active_light_count_; ++i) {
                ActiveLight& al = active_lights_[i];
                const float ex = al.dx, ey = al.dy, ez = al.dz;
                const float ox = mv_[0] * ex + mv_[1] * ey + mv_[2] * ez;
                const float oy = mv_[4] * ex + mv_[5] * ey + mv_[6] * ez;
                const float oz = mv_[8] * ex + mv_[9] * ey + mv_[10] * ez;
                const float olen2 = ox * ox + oy * oy + oz * oz;
                const float inv_o = olen2 > 1e-8f ? frsqrt(olen2) : 0.0f;
                al.dx = ox * inv_o;
                al.dy = oy * inv_o;
                al.dz = oz * inv_o;
            }
        }
    }

    uint32_t shade_vertex(const FixedVertex& v, const float* nrm) const {
        const uint32_t base = resolve_vtx_color(v.color);
        if (!lighting_valid_ || !lighting_.enabled || !nrm)
            return base;

        float lr = lighting_.ambient[0];
        float lg = lighting_.ambient[1];
        float lb = lighting_.ambient[2];

        if (obj_space_lighting_) {
            const float nx = nrm[0], ny = nrm[1], nz = nrm[2];
            for (uint32_t i = 0; i < active_light_count_; ++i) {
                const ActiveLight& al = active_lights_[i];
                const float ndl = nx * al.dx + ny * al.dy + nz * al.dz;
                if (ndl > 0.0f) {
                    lr += al.r * ndl;
                    lg += al.g * ndl;
                    lb += al.b * ndl;
                }
            }
        } else {
            const float nx = mv_[0] * nrm[0] + mv_[4] * nrm[1] + mv_[8] * nrm[2];
            const float ny = mv_[1] * nrm[0] + mv_[5] * nrm[1] + mv_[9] * nrm[2];
            const float nz = mv_[2] * nrm[0] + mv_[6] * nrm[1] + mv_[10] * nrm[2];
            const float nlen2 = nx * nx + ny * ny + nz * nz;
            const float inv_n = nlen2 > 1e-8f ? frsqrt(nlen2) : 0.0f;
            const float enx = nx * inv_n, eny = ny * inv_n, enz = nz * inv_n;

            float ex = 0.0f, ey = 0.0f, ez = 0.0f;
            if (any_positional_) {
                ex = mv_[0] * v.x + mv_[4] * v.y + mv_[8] * v.z + mv_[12];
                ey = mv_[1] * v.x + mv_[5] * v.y + mv_[9] * v.z + mv_[13];
                ez = mv_[2] * v.x + mv_[6] * v.y + mv_[10] * v.z + mv_[14];
            }
            for (uint32_t i = 0; i < active_light_count_; ++i) {
                const ActiveLight& al = active_lights_[i];
                if (!al.positional) {
                    const float ndl = enx * al.dx + eny * al.dy + enz * al.dz;
                    if (ndl > 0.0f) {
                        lr += al.r * ndl;
                        lg += al.g * ndl;
                        lb += al.b * ndl;
                    }
                    continue;
                }
                const float lx = al.dx - ex;
                const float ly = al.dy - ey;
                const float lz = al.dz - ez;
                const float d2 = lx * lx + ly * ly + lz * lz;
                if (d2 <= 1e-8f)
                    continue;
                const float inv_d = frsqrt(d2);
                const float ndl = (enx * lx + eny * ly + enz * lz) * inv_d;
                if (ndl <= 0.0f)
                    continue;
                const float dist = d2 * inv_d;
                const float denom = al.c_att + al.l_att * dist + al.q_att * d2;
                const float f = denom > 1e-6f ? (ndl / denom) : ndl;
                lr += al.r * f;
                lg += al.g * f;
                lb += al.b * f;
            }
        }
        const float mr = lr > 1.0f ? 1.0f : lr;
        const float mg = lg > 1.0f ? 1.0f : lg;
        const float mb = lb > 1.0f ? 1.0f : lb;
        const uint32_t a = (base >> 24) & 0xFFu;
        const uint32_t r = static_cast<uint32_t>(static_cast<float>((base >> 16) & 0xFFu) * mr);
        const uint32_t g = static_cast<uint32_t>(static_cast<float>((base >> 8) & 0xFFu) * mg);
        const uint32_t b = static_cast<uint32_t>(static_cast<float>(base & 0xFFu) * mb);
        return (a << 24) | (r << 16) | (g << 8) | b;
    }

    inline void emit_screen_tri(float x0, float y0, float z0, float u0, float v0, uint32_t c0, float x1, float y1,
                                float z1, float u1, float v1, uint32_t c1, float x2, float y2, float z2, float u2,
                                float v2, uint32_t c2) {
        // Quick screen-space bounding-box reject.
        if ((x0 < vp_x_ && x1 < vp_x_ && x2 < vp_x_) || (x0 > vp_max_x_ && x1 > vp_max_x_ && x2 > vp_max_x_) ||
            (y0 < vp_y_ && y1 < vp_y_ && y2 < vp_y_) || (y0 > vp_max_y_ && y1 > vp_max_y_ && y2 > vp_max_y_))
            return;

        auto* v = reinterpret_cast<pvr_vertex_t*>(pvr_dr_target(dr_state_));
        v->flags = PVR_CMD_VERTEX;
        v->x = x0;
        v->y = y0;
        v->z = z0;
        v->u = u0;
        v->v = v0;
        v->argb = c0;
        v->oargb = 0;
        pvr_dr_commit(v);

        v = reinterpret_cast<pvr_vertex_t*>(pvr_dr_target(dr_state_));
        v->flags = PVR_CMD_VERTEX;
        v->x = x1;
        v->y = y1;
        v->z = z1;
        v->u = u1;
        v->v = v1;
        v->argb = c1;
        v->oargb = 0;
        pvr_dr_commit(v);

        v = reinterpret_cast<pvr_vertex_t*>(pvr_dr_target(dr_state_));
        v->flags = PVR_CMD_VERTEX_EOL;
        v->x = x2;
        v->y = y2;
        v->z = z2;
        v->u = u2;
        v->v = v2;
        v->argb = c2;
        v->oargb = 0;
        pvr_dr_commit(v);
    }

    inline void emit_clip_tri(const ClipVert& a, const ClipVert& b, const ClipVert& c) {
        if (is_ortho_) {
            const float za = raster_.depth_test ? (0.51f - 0.25f * (a.z + 1.0f)) : 1.0f;
            const float zb = raster_.depth_test ? (0.51f - 0.25f * (b.z + 1.0f)) : 1.0f;
            const float zc = raster_.depth_test ? (0.51f - 0.25f * (c.z + 1.0f)) : 1.0f;
            emit_screen_tri(vp_cx_ + a.x * vp_half_w_, vp_cy_ - a.y * vp_half_h_, za, a.u, a.v, a.argb,
                            vp_cx_ + b.x * vp_half_w_, vp_cy_ - b.y * vp_half_h_, zb, b.u, b.v, b.argb,
                            vp_cx_ + c.x * vp_half_w_, vp_cy_ - c.y * vp_half_h_, zc, c.u, c.v, c.argb);
            return;
        }
        const float iw0 = 1.0f / a.w;
        const float iw1 = 1.0f / b.w;
        const float iw2 = 1.0f / c.w;
        emit_screen_tri(vp_cx_ + a.x * iw0 * vp_half_w_, vp_cy_ - a.y * iw0 * vp_half_h_, iw0, a.u, a.v, a.argb,
                        vp_cx_ + b.x * iw1 * vp_half_w_, vp_cy_ - b.y * iw1 * vp_half_h_, iw1, b.u, b.v, b.argb,
                        vp_cx_ + c.x * iw2 * vp_half_w_, vp_cy_ - c.y * iw2 * vp_half_h_, iw2, c.u, c.v, c.argb);
    }

    static inline ClipVert lerp_clip_vert(const ClipVert& a, const ClipVert& b, float t) {
        ClipVert r;
        r.x = a.x + (b.x - a.x) * t;
        r.y = a.y + (b.y - a.y) * t;
        r.z = a.z + (b.z - a.z) * t;
        r.w = a.w + (b.w - a.w) * t;
        r.u = a.u + (b.u - a.u) * t;
        r.v = a.v + (b.v - a.v) * t;
        r.argb = lerp_argb(a.argb, b.argb, t);
        return r;
    }

    inline void submit_triangle(const FixedVertex& v0, const FixedVertex& v1, const FixedVertex& v2, const float* n0,
                                const float* n1, const float* n2) {
        float c0x, c0y, c0z, c0w;
        float c1x, c1y, c1z, c1w;
        float c2x, c2y, c2z, c2w;
        xmtrx_ftrv_inline(v0.x, v0.y, v0.z, c0x, c0y, c0z, c0w);
        xmtrx_ftrv_inline(v1.x, v1.y, v1.z, c1x, c1y, c1z, c1w);
        xmtrx_ftrv_inline(v2.x, v2.y, v2.z, c2x, c2y, c2z, c2w);

        if (is_ortho_) {
            const uint32_t col0 = n0 ? shade_vertex(v0, n0) : resolve_vtx_color(v0.color);
            const uint32_t col1 = n1 ? shade_vertex(v1, n1) : resolve_vtx_color(v1.color);
            const uint32_t col2 = n2 ? shade_vertex(v2, n2) : resolve_vtx_color(v2.color);
            const float z0 = raster_.depth_test ? (0.51f - 0.25f * (c0z + 1.0f)) : 1.0f;
            const float z1 = raster_.depth_test ? (0.51f - 0.25f * (c1z + 1.0f)) : 1.0f;
            const float z2 = raster_.depth_test ? (0.51f - 0.25f * (c2z + 1.0f)) : 1.0f;
            emit_screen_tri(vp_cx_ + c0x * vp_half_w_, vp_cy_ - c0y * vp_half_h_, z0, v0.u, v0.v, col0,
                            vp_cx_ + c1x * vp_half_w_, vp_cy_ - c1y * vp_half_h_, z1, v1.u, v1.v, col1,
                            vp_cx_ + c2x * vp_half_w_, vp_cy_ - c2y * vp_half_h_, z2, v2.u, v2.v, col2);
            return;
        }

        // Near plane in OpenGL clip space: z + w >= 0 (with w > 0.01f guard).
        const float d0 = c0z + c0w;
        const float d1 = c1z + c1w;
        const float d2 = c2z + c2w;
        const uint32_t mask = (d0 < 0.0f || c0w < 0.01f ? 1u : 0u) | (d1 < 0.0f || c1w < 0.01f ? 2u : 0u) |
                              (d2 < 0.0f || c2w < 0.01f ? 4u : 0u);
        if (mask == 7u)
            return;

        // Early clip-space frustum reject (all 3 outside left, right, bottom, top, or far).
        if ((c0x < -c0w && c1x < -c1w && c2x < -c2w) || (c0x > c0w && c1x > c1w && c2x > c2w) ||
            (c0y < -c0w && c1y < -c1w && c2y < -c2w) || (c0y > c0w && c1y > c1w && c2y > c2w) ||
            (c0z > c0w && c1z > c1w && c2z > c2w))
            return;

        const uint32_t col0 = n0 ? shade_vertex(v0, n0) : resolve_vtx_color(v0.color);
        const uint32_t col1 = n1 ? shade_vertex(v1, n1) : resolve_vtx_color(v1.color);
        const uint32_t col2 = n2 ? shade_vertex(v2, n2) : resolve_vtx_color(v2.color);

        if (mask == 0u) {
            const float iw0 = 1.0f / c0w;
            const float iw1 = 1.0f / c1w;
            const float iw2 = 1.0f / c2w;
            emit_screen_tri(vp_cx_ + c0x * iw0 * vp_half_w_, vp_cy_ - c0y * iw0 * vp_half_h_, iw0, v0.u, v0.v, col0,
                            vp_cx_ + c1x * iw1 * vp_half_w_, vp_cy_ - c1y * iw1 * vp_half_h_, iw1, v1.u, v1.v, col1,
                            vp_cx_ + c2x * iw2 * vp_half_w_, vp_cy_ - c2y * iw2 * vp_half_h_, iw2, v2.u, v2.v, col2);
            return;
        }

        // Sutherland-Hodgman clip against near plane (z + w = 0, w >= 0.01f).
        const ClipVert in[3] = {
            {c0x, c0y, c0z, c0w, v0.u, v0.v, col0},
            {c1x, c1y, c1z, c1w, v1.u, v1.v, col1},
            {c2x, c2y, c2z, c2w, v2.u, v2.v, col2},
        };
        const float dist[3] = {std::min(d0, c0w - 0.01f), std::min(d1, c1w - 0.01f), std::min(d2, c2w - 0.01f)};
        ClipVert out[4];
        uint32_t n_out = 0;
        for (uint32_t i = 0; i < 3; ++i) {
            const uint32_t j = (i + 1u) % 3u;
            const bool a_in = dist[i] >= 0.0f;
            const bool b_in = dist[j] >= 0.0f;
            if (a_in)
                out[n_out++] = in[i];
            if (a_in != b_in) {
                const float denom = dist[i] - dist[j];
                const float t = std::fabs(denom) > 1e-6f ? std::clamp(dist[i] / denom, 0.0f, 1.0f) : 0.5f;
                ClipVert mid = lerp_clip_vert(in[i], in[j], t);
                if (mid.w < 0.01f)
                    mid.w = 0.01f;
                out[n_out++] = mid;
            }
        }
        if (n_out >= 3u)
            emit_clip_tri(out[0], out[1], out[2]);
        if (n_out == 4u)
            emit_clip_tri(out[0], out[2], out[3]);
    }

    struct StripVert {
        float cx, cy, cz, cw;
        float sx, sy, sz;
        float u, v;
        uint32_t argb;
        uint8_t outcode;
        bool near_clip;
        bool projected;
    };

    inline void emit_pvr_vert(const StripVert& sv, uint32_t flags) {
        auto* v = reinterpret_cast<pvr_vertex_t*>(pvr_dr_target(dr_state_));
        v->flags = flags;
        v->x = sv.sx;
        v->y = sv.sy;
        v->z = sv.sz;
        v->u = sv.u;
        v->v = sv.v;
        v->argb = sv.argb;
        v->oargb = 0;
        pvr_dr_commit(v);
    }

    inline void transform_strip_vert(const FixedVertex& v, const float* nrm, StripVert& out) const {
        xmtrx_ftrv_inline(v.x, v.y, v.z, out.cx, out.cy, out.cz, out.cw);
        out.u = v.u;
        out.v = v.v;
        out.argb = nrm ? shade_vertex(v, nrm) : resolve_vtx_color(v.color);
        if (is_ortho_) {
            out.sx = vp_cx_ + out.cx * vp_half_w_;
            out.sy = vp_cy_ - out.cy * vp_half_h_;
            out.sz = raster_.depth_test ? (0.51f - 0.25f * (out.cz + 1.0f)) : 1.0f;
            out.outcode = 0;
            out.near_clip = false;
            out.projected = true;
            return;
        }
        const float w = out.cw;
        uint8_t oc = 0;
        if (out.cx < -w)
            oc |= 1u;
        if (out.cx > w)
            oc |= 2u;
        if (out.cy < -w)
            oc |= 4u;
        if (out.cy > w)
            oc |= 8u;
        if (out.cz > w)
            oc |= 16u;
        out.near_clip = (out.cz + w < 0.0f) || (w < 0.01f);
        if (out.near_clip)
            oc |= 32u;
        out.outcode = oc;
        out.projected = false;
    }

    inline void project_strip_vert(StripVert& sv) const {
        if (sv.projected)
            return;
        const float iw = 1.0f / sv.cw;
        sv.sx = vp_cx_ + sv.cx * iw * vp_half_w_;
        sv.sy = vp_cy_ - sv.cy * iw * vp_half_h_;
        sv.sz = iw;
        sv.projected = true;
    }

    inline void clip_and_emit_strip_tri(const StripVert& a, const StripVert& b, const StripVert& c) {
        const ClipVert in[3] = {
            {a.cx, a.cy, a.cz, a.cw, a.u, a.v, a.argb},
            {b.cx, b.cy, b.cz, b.cw, b.u, b.v, b.argb},
            {c.cx, c.cy, c.cz, c.cw, c.u, c.v, c.argb},
        };
        const float dist[3] = {std::min(a.cz + a.cw, a.cw - 0.01f), std::min(b.cz + b.cw, b.cw - 0.01f),
                               std::min(c.cz + c.cw, c.cw - 0.01f)};
        ClipVert out[4];
        uint32_t n_out = 0;
        for (uint32_t i = 0; i < 3; ++i) {
            const uint32_t j = (i + 1u) % 3u;
            const bool a_in = dist[i] >= 0.0f;
            const bool b_in = dist[j] >= 0.0f;
            if (a_in)
                out[n_out++] = in[i];
            if (a_in != b_in) {
                const float denom = dist[i] - dist[j];
                const float t = std::fabs(denom) > 1e-6f ? std::clamp(dist[i] / denom, 0.0f, 1.0f) : 0.5f;
                ClipVert mid = lerp_clip_vert(in[i], in[j], t);
                if (mid.w < 0.01f)
                    mid.w = 0.01f;
                out[n_out++] = mid;
            }
        }
        if (n_out >= 3u)
            emit_clip_tri(out[0], out[1], out[2]);
        if (n_out == 4u)
            emit_clip_tri(out[0], out[2], out[3]);
    }

    template <typename IndexFn>
    void submit_strip(const FixedVertex* vertices, const float* nrms, uint32_t count, IndexFn index_at) {
        StripVert ring[3];
        uint32_t ridx[3];
        ridx[0] = index_at(0);
        ridx[1] = index_at(1);
        transform_strip_vert(vertices[ridx[0]], nrms ? nrms + size_t{ridx[0]} * 3u : nullptr, ring[0]);
        if (ridx[1] == ridx[0])
            ring[1] = ring[0];
        else
            transform_strip_vert(vertices[ridx[1]], nrms ? nrms + size_t{ridx[1]} * 3u : nullptr, ring[1]);

        bool strip_open = false;
        StripVert strip_pending{};
        auto close_strip = [&]() {
            if (strip_open) {
                emit_pvr_vert(strip_pending, PVR_CMD_VERTEX_EOL);
                strip_open = false;
            }
        };

        uint32_t s0 = 0u, s1 = 1u, s2 = 2u;
        for (uint32_t i = 2u; i < count; ++i) {
            const uint32_t idx2 = index_at(i);
            ridx[s2] = idx2;
            if (idx2 == ridx[s1]) {
                ring[s2] = ring[s1];
                close_strip();
                const uint32_t next_s2 = s0;
                s0 = s1;
                s1 = s2;
                s2 = next_s2;
                continue;
            }
            if (idx2 == ridx[s0]) {
                ring[s2] = ring[s0];
                close_strip();
                const uint32_t next_s2 = s0;
                s0 = s1;
                s1 = s2;
                s2 = next_s2;
                continue;
            }
            transform_strip_vert(vertices[idx2], nrms ? nrms + size_t{idx2} * 3u : nullptr, ring[s2]);
            if (ridx[s0] == ridx[s1]) {
                close_strip();
                const uint32_t next_s2 = s0;
                s0 = s1;
                s1 = s2;
                s2 = next_s2;
                continue;
            }
            StripVert& v0 = ring[(i & 1u) ? s1 : s0];
            StripVert& v1 = ring[(i & 1u) ? s0 : s1];
            StripVert& v2 = ring[s2];

            if ((v0.outcode & v1.outcode & v2.outcode) != 0) {
                close_strip();
            } else if (v0.near_clip || v1.near_clip || v2.near_clip) {
                close_strip();
                clip_and_emit_strip_tri(v0, v1, v2);
            } else {
                project_strip_vert(v0);
                project_strip_vert(v1);
                project_strip_vert(v2);
                if ((v0.sx < vp_x_ && v1.sx < vp_x_ && v2.sx < vp_x_) ||
                    (v0.sx > vp_max_x_ && v1.sx > vp_max_x_ && v2.sx > vp_max_x_) ||
                    (v0.sy < vp_y_ && v1.sy < vp_y_ && v2.sy < vp_y_) ||
                    (v0.sy > vp_max_y_ && v1.sy > vp_max_y_ && v2.sy > vp_max_y_)) {
                    close_strip();
                } else if (strip_open) {
                    emit_pvr_vert(strip_pending, PVR_CMD_VERTEX);
                    strip_pending = v2;
                } else if ((i & 1u) == 0u) {
                    emit_pvr_vert(v0, PVR_CMD_VERTEX);
                    emit_pvr_vert(v1, PVR_CMD_VERTEX);
                    strip_pending = v2;
                    strip_open = true;
                } else {
                    emit_screen_tri(v0.sx, v0.sy, v0.sz, v0.u, v0.v, v0.argb, v1.sx, v1.sy, v1.sz, v1.u, v1.v, v1.argb,
                                    v2.sx, v2.sy, v2.sz, v2.u, v2.v, v2.argb);
                }
            }
            const uint32_t next_s2 = s0;
            s0 = s1;
            s1 = s2;
            s2 = next_s2;
        }
        close_strip();
    }

    inline void submit_line(const FixedVertex& a, const FixedVertex& b) {
        float cax, cay, caz, caw;
        float cbx, cby, cbz, cbw;
        xmtrx_ftrv_inline(a.x, a.y, a.z, cax, cay, caz, caw);
        xmtrx_ftrv_inline(b.x, b.y, b.z, cbx, cby, cbz, cbw);
        (void)caz;
        (void)cbz;
        if (!is_ortho_ && (caw < 0.01f || cbw < 0.01f))
            return;
        const float iwa = is_ortho_ ? 1.0f : (1.0f / caw);
        const float iwb = is_ortho_ ? 1.0f : (1.0f / cbw);
        const float x0 = vp_cx_ + cax * iwa * vp_half_w_;
        const float y0 = vp_cy_ - cay * iwa * vp_half_h_;
        const float z0 = is_ortho_ ? 1.0f : iwa;
        const float x1 = vp_cx_ + cbx * iwb * vp_half_w_;
        const float y1 = vp_cy_ - cby * iwb * vp_half_h_;
        const float z1 = is_ortho_ ? 1.0f : iwb;
        const float dx = x1 - x0;
        const float dy = y1 - y0;
        const float len2 = dx * dx + dy * dy;
        const float inv = len2 > 1e-4f ? (0.75f * frsqrt(len2)) : 0.75f;
        const float px = -dy * inv;
        const float py = dx * inv;
        const uint32_t col0 = resolve_vtx_color(a.color);
        const uint32_t col1 = resolve_vtx_color(b.color);
        emit_screen_tri(x0 - px, y0 - py, z0, a.u, a.v, col0, x1 - px, y1 - py, z1, b.u, b.v, col1, x1 + px, y1 + py,
                        z1, b.u, b.v, col1);
        emit_screen_tri(x0 - px, y0 - py, z0, a.u, a.v, col0, x1 + px, y1 + py, z1, b.u, b.v, col1, x0 + px, y0 + py,
                        z0, a.u, a.v, col0);
    }

    FixedCaps caps_{};
    uint32_t samples_ = 1;
    bool initialized_ = false;
    bool in_scene_ = false;
    int active_list_ = -1;
    pvr_dr_state_t dr_state_ = 0;

    float proj_[16] = {};
    float mv_[16] = {};
    alignas(32) float mvp_[16] = {};
    bool is_ortho_ = false;
    bool mvp_dirty_ = true;

    float vp_x_ = 0.0f, vp_y_ = 0.0f, vp_half_w_ = 320.0f, vp_half_h_ = 240.0f;
    float vp_cx_ = 320.0f, vp_cy_ = 240.0f, vp_max_x_ = 640.0f, vp_max_y_ = 480.0f;

    bool scissor_enabled_ = false;
    bool scissor_applied_ = false;
    uint32_t sc_x0_ = 0, sc_y0_ = 0, sc_x1_ = 19, sc_y1_ = 14;

    FixedRasterState raster_{};
    FixedFogState fog_{};
    bool fog_valid_ = false;
    FixedLightingState lighting_{};
    bool lighting_valid_ = false;
    bool light_cache_dirty_ = true;
    ActiveLight active_lights_[8] = {};
    uint32_t active_light_count_ = 0;
    bool any_positional_ = false;
    bool obj_space_lighting_ = false;
    uint32_t pt_alpha_ref_ = 0xFFu;

    bool use_const_color_ = false;
    uint32_t const_argb_ = 0xFFFFFFFFu;
    uint32_t tint_rgba_ = 0xFFFFFFFFu;

    uint32_t bound_tex_ = 0;
    FixedSamplerState bound_sampler_{};
    FixedTexEnv tex_env_ = FixedTexEnv::modulate;
    bool hdr_dirty_ = true;

    PvrTexture textures_[max_textures] = {};
    Vector<uint16_t> tex_scratch_;

    uint64_t avoided_ = 0;
    uint64_t issued_ = 0;
};

} // namespace

bool has_gl1_driver() { return true; }

sl_result create_gl1_driver(const FixedDriverDesc& desc, FixedDriver** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    PvrDriver* driver = mem_new<PvrDriver>();
    if (!driver)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result res = driver->init(desc);
    if (res != SL_OK) {
        mem_delete(driver);
        return res;
    }
    *out = driver;
    return SL_OK;
}

} // namespace sonar::gpu

extern "C" void sl_dc_vram_aux_pool(void** base, uint32_t* size) {
    if (base)
        *base = sonar::gpu::g_dc_vram_aux_base;
    if (size)
        *size = sonar::gpu::g_dc_vram_aux_size;
}

extern "C" void sl_dc_vram_mesh_pool(void** base, uint32_t* size) {
    if (base)
        *base = sonar::gpu::g_dc_vram_mesh_base;
    if (size)
        *size = sonar::gpu::g_dc_vram_mesh_size;
}
