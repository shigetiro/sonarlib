// SPDX-License-Identifier: GPL-3.0-or-later
// Native Sega Dreamcast KallistiOS PowerVR2 (CLX2) FixedDriver backend.
//
// Implements sonar::gpu::FixedDriver directly on KOS's PowerVR2 Tile Accelerator APIs (<dc/pvr.h>, <dc/matrix.h>,
// <dc/sq.h>) underneath FixedSink, completely bypassing GLdc's Main-RAM vertex array staging and GL state layer.
// Streams 32-byte vertices directly into PowerVR2 Store Queues using SH-4 XMTRX hardware matrix transforms (ftrv),
// fast per-triangle frustum rejection, minimal near-plane clipping, and direct pvr_mem_malloc VRAM management with
// twiddled 16-bit and PowerVR2 VQ texture compression.
#include <gpu/fixed_driver.hpp>
#include <gpu/pvr_vq.hpp>

#include <sonar/base/config.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/log.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(SL_PLATFORM_DREAMCAST) && (defined(_arch_dreamcast) || defined(__DREAMCAST__))
#include <dc/matrix.h>
#include <dc/pvr.h>
#include <dc/sq.h>
#include <dc/video.h>
#include <kos.h>

namespace sonar::gpu {
namespace {

constexpr const char* log_module = "gpu.pvr";

constexpr uint32_t kMaxTextures = 1024u;
constexpr uint32_t kVertCacheSize = 128u;
constexpr uint32_t kVertCacheMask = kVertCacheSize - 1u;
constexpr uint32_t kMaxPendingFrees = 256u;
constexpr float kNearWEps = 1e-4f;
constexpr float kZClip = 1e-6f;

enum OutCode : uint8_t {
    OUT_NONE = 0,
    OUT_NEAR = 1u << 0,
    OUT_LEFT = 1u << 1,
    OUT_RIGHT = 1u << 2,
    OUT_TOP = 1u << 3,
    OUT_BOTTOM = 1u << 4,
};

__attribute__((always_inline)) inline uint32_t rgba_to_pvr_argb(uint32_t c) {
    return (c & 0xFF00FF00u) | ((c & 0x000000FFu) << 16) | ((c & 0x00FF0000u) >> 16);
}

__attribute__((always_inline)) inline uint32_t mul_u8_exact(uint32_t a, uint32_t b) {
    const uint32_t t = a * b + 128u;
    return (t + (t >> 8)) >> 8;
}

__attribute__((always_inline)) inline uint32_t modulate_rgba_to_pvr_argb(uint32_t c, uint32_t tint_rgba) {
    if (tint_rgba == 0xFFFFFFFFu)
        return rgba_to_pvr_argb(c);
    const uint32_t r = mul_u8_exact(c & 0xFFu, tint_rgba & 0xFFu);
    const uint32_t g = mul_u8_exact((c >> 8) & 0xFFu, (tint_rgba >> 8) & 0xFFu);
    const uint32_t b = mul_u8_exact((c >> 16) & 0xFFu, (tint_rgba >> 16) & 0xFFu);
    const uint32_t a = mul_u8_exact((c >> 24) & 0xFFu, (tint_rgba >> 24) & 0xFFu);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

inline uint32_t lerp_argb(uint32_t a, uint32_t b, float t) {
    if (a == b)
        return a;
    const int32_t ti = static_cast<int32_t>(t * 256.0f + 0.5f);
    const int32_t iti = 256 - ti;
    const uint32_t c0 =
        (((a & 0x00FF00FFu) * static_cast<uint32_t>(iti) + (b & 0x00FF00FFu) * static_cast<uint32_t>(ti)) >> 8) &
        0x00FF00FFu;
    const uint32_t c1 = ((((a >> 8) & 0x00FF00FFu) * static_cast<uint32_t>(iti) +
                          ((b >> 8) & 0x00FF00FFu) * static_cast<uint32_t>(ti)) &
                         0xFF00FF00u);
    return c0 | c1;
}

inline uint32_t next_pvr_dim(uint32_t n) {
    uint32_t p = 8u;
    while (p < n && p < 1024u)
        p <<= 1;
    return p;
}

inline uint16_t* alloc_dc_aligned16(Vector<uint16_t>& buf, size_t count) {
    if (!buf.resize_uninitialized(count + 16u))
        return nullptr;
    const uintptr_t raw = reinterpret_cast<uintptr_t>(buf.data());
    return reinterpret_cast<uint16_t*>((raw + 31u) & ~uintptr_t{31u});
}

inline void pvr_twiddle_masks(uint32_t w, uint32_t h, uint32_t& x_mask, uint32_t& y_mask) {
    x_mask = 0;
    y_mask = 0;
    uint32_t shift = 0;
    uint32_t rw = w;
    uint32_t rh = h;
    while (rw > 1u && rh > 1u) {
        y_mask |= 1u << shift;
        x_mask |= 2u << shift;
        shift += 2u;
        rw >>= 1;
        rh >>= 1;
    }
    while (rw > 1u) {
        x_mask |= 1u << shift;
        ++shift;
        rw >>= 1;
    }
    while (rh > 1u) {
        y_mask |= 1u << shift;
        ++shift;
        rh >>= 1;
    }
}

inline uint32_t pvr_twiddle_coord(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t out = 0;
    uint32_t bit = 1u;
    uint32_t sx = x;
    uint32_t sy = y;
    uint32_t mw = w;
    uint32_t mh = h;
    while (mw > 1u || mh > 1u) {
        if (mh > 1u) {
            if (sy & 1u)
                out |= bit;
            sy >>= 1;
            mh >>= 1;
            bit <<= 1;
        }
        if (mw > 1u) {
            if (sx & 1u)
                out |= bit;
            sx >>= 1;
            mw >>= 1;
            bit <<= 1;
        }
    }
    return out;
}

bool pack_and_twiddle_pvr(FixedTexFormat format, uint32_t width, uint32_t height, uint32_t pvr_w, uint32_t pvr_h,
                          const void* src, uint16_t* dst, uint32_t& out_pvr_fmt, Pvr16Format& out_vq_fmt) {
    const size_t total = size_t{pvr_w} * pvr_h;
    if (!src) {
        std::memset(dst, 0, total * sizeof(uint16_t));
        if (format == FixedTexFormat::rgb565) {
            out_pvr_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED;
            out_vq_fmt = Pvr16Format::rgb565;
        } else if (format == FixedTexFormat::rgb5a1) {
            out_pvr_fmt = PVR_TXRFMT_ARGB1555 | PVR_TXRFMT_TWIDDLED;
            out_vq_fmt = Pvr16Format::argb1555;
        } else {
            out_pvr_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED;
            out_vq_fmt = Pvr16Format::argb4444;
        }
        return true;
    }

    uint32_t x_mask = 0;
    uint32_t y_mask = 0;
    pvr_twiddle_masks(pvr_w, pvr_h, x_mask, y_mask);
    const bool need_resize = (pvr_w != width || pvr_h != height);
    const uint32_t step_x = need_resize ? ((width << 16) / pvr_w) : (1u << 16);
    const uint32_t step_y = need_resize ? ((height << 16) / pvr_h) : (1u << 16);

    if (format == FixedTexFormat::rgb565) {
        out_pvr_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED;
        out_vq_fmt = Pvr16Format::rgb565;
        const auto* s16 = static_cast<const uint16_t*>(src);
        uint32_t ty = 0;
        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
            const uint16_t* srow = s16 + size_t{need_resize ? (sy_fp >> 16) : y} * width;
            uint32_t tx = 0;
            if (!need_resize) {
                for (uint32_t x = 0; x < pvr_w; ++x) {
                    dst[ty | tx] = srow[x];
                    tx = (tx - x_mask) & x_mask;
                }
            } else {
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                    dst[ty | tx] = srow[sx_fp >> 16];
                    tx = (tx - x_mask) & x_mask;
                }
            }
            ty = (ty - y_mask) & y_mask;
        }
        return true;
    }

    if (format == FixedTexFormat::rgba4444) {
        out_pvr_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED;
        out_vq_fmt = Pvr16Format::argb4444;
        const auto* s16 = static_cast<const uint16_t*>(src);
        uint32_t ty = 0;
        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
            const uint16_t* srow = s16 + size_t{need_resize ? (sy_fp >> 16) : y} * width;
            uint32_t tx = 0;
            if (!need_resize) {
                for (uint32_t x = 0; x < pvr_w; ++x) {
                    const uint16_t px = srow[x];
                    dst[ty | tx] = static_cast<uint16_t>((px >> 4) | ((px & 0xFu) << 12));
                    tx = (tx - x_mask) & x_mask;
                }
            } else {
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                    const uint16_t px = srow[sx_fp >> 16];
                    dst[ty | tx] = static_cast<uint16_t>((px >> 4) | ((px & 0xFu) << 12));
                    tx = (tx - x_mask) & x_mask;
                }
            }
            ty = (ty - y_mask) & y_mask;
        }
        return true;
    }

    if (format == FixedTexFormat::rgb5a1) {
        out_pvr_fmt = PVR_TXRFMT_ARGB1555 | PVR_TXRFMT_TWIDDLED;
        out_vq_fmt = Pvr16Format::argb1555;
        const auto* s16 = static_cast<const uint16_t*>(src);
        uint32_t ty = 0;
        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
            const uint16_t* srow = s16 + size_t{need_resize ? (sy_fp >> 16) : y} * width;
            uint32_t tx = 0;
            if (!need_resize) {
                for (uint32_t x = 0; x < pvr_w; ++x) {
                    const uint16_t px = srow[x];
                    dst[ty | tx] = static_cast<uint16_t>((px >> 1) | ((px & 1u) << 15));
                    tx = (tx - x_mask) & x_mask;
                }
            } else {
                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                    const uint16_t px = srow[sx_fp >> 16];
                    dst[ty | tx] = static_cast<uint16_t>((px >> 1) | ((px & 1u) << 15));
                    tx = (tx - x_mask) & x_mask;
                }
            }
            ty = (ty - y_mask) & y_mask;
        }
        return true;
    }

    if (format == FixedTexFormat::r8 || format == FixedTexFormat::rg8) {
        out_pvr_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED;
        out_vq_fmt = Pvr16Format::argb4444;
        const auto* s8 = static_cast<const uint8_t*>(src);
        const bool is_r8 = (format == FixedTexFormat::r8);
        uint32_t ty = 0;
        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
            const uint32_t sy = need_resize ? (sy_fp >> 16) : y;
            uint32_t tx = 0;
            for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                const size_t si = size_t{sy} * width + (need_resize ? (sx_fp >> 16) : x);
                const uint32_t l = (is_r8 ? s8[si] : s8[si * 2u]) >> 4;
                const uint32_t a = is_r8 ? l : (s8[si * 2u + 1u] >> 4);
                dst[ty | tx] = static_cast<uint16_t>((a << 12) | (l << 8) | (l << 4) | l);
                tx = (tx - x_mask) & x_mask;
            }
            ty = (ty - y_mask) & y_mask;
        }
        return true;
    }

    // RGBA8 -> sharpest native 16-bit PowerVR2 twiddled format (RGB565 / ARGB1555 / ARGB4444).
    const auto* s8 = static_cast<const uint8_t*>(src);
    bool has_alpha = false;
    bool has_partial = false;
    for (uint32_t y = 0, sy_fp = 0; y < pvr_h && !has_partial; ++y, sy_fp += step_y) {
        const uint8_t* srow = s8 + size_t{need_resize ? (sy_fp >> 16) : y} * width * 4u;
        for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
            const uint8_t a = srow[size_t{need_resize ? (sx_fp >> 16) : x} * 4u + 3u];
            if (a < 255u) {
                has_alpha = true;
                if (a > 0u) {
                    has_partial = true;
                    break;
                }
            }
        }
    }

    uint32_t ty = 0;
    if (!has_alpha) {
        out_pvr_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED;
        out_vq_fmt = Pvr16Format::rgb565;
        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
            const uint8_t* srow = s8 + size_t{need_resize ? (sy_fp >> 16) : y} * width * 4u;
            uint32_t tx = 0;
            for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                const uint8_t* p = srow + size_t{need_resize ? (sx_fp >> 16) : x} * 4u;
                dst[ty | tx] = static_cast<uint16_t>(((uint32_t(p[0]) & 0xF8u) << 8) | ((uint32_t(p[1]) & 0xFCu) << 3) |
                                                     (uint32_t(p[2]) >> 3));
                tx = (tx - x_mask) & x_mask;
            }
            ty = (ty - y_mask) & y_mask;
        }
    } else if (!has_partial) {
        out_pvr_fmt = PVR_TXRFMT_ARGB1555 | PVR_TXRFMT_TWIDDLED;
        out_vq_fmt = Pvr16Format::argb1555;
        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
            const uint8_t* srow = s8 + size_t{need_resize ? (sy_fp >> 16) : y} * width * 4u;
            uint32_t tx = 0;
            for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                const uint8_t* p = srow + size_t{need_resize ? (sx_fp >> 16) : x} * 4u;
                dst[ty | tx] = static_cast<uint16_t>(((uint32_t(p[3]) & 0x80u) << 8) | ((uint32_t(p[0]) & 0xF8u) << 7) |
                                                     ((uint32_t(p[1]) & 0xF8u) << 2) | (uint32_t(p[2]) >> 3));
                tx = (tx - x_mask) & x_mask;
            }
            ty = (ty - y_mask) & y_mask;
        }
    } else {
        out_pvr_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED;
        out_vq_fmt = Pvr16Format::argb4444;
        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
            const uint8_t* srow = s8 + size_t{need_resize ? (sy_fp >> 16) : y} * width * 4u;
            uint32_t tx = 0;
            for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                const uint8_t* p = srow + size_t{need_resize ? (sx_fp >> 16) : x} * 4u;
                dst[ty | tx] = static_cast<uint16_t>(((uint32_t(p[3]) & 0xF0u) << 8) | ((uint32_t(p[0]) & 0xF0u) << 4) |
                                                     (uint32_t(p[1]) & 0xF0u) | (uint32_t(p[2]) >> 4));
                tx = (tx - x_mask) & x_mask;
            }
            ty = (ty - y_mask) & y_mask;
        }
    }
    return true;
}

inline int map_depth_compare(CompareOp op) {
    // PowerVR2 compares 1/w where larger = closer, inverted from OpenGL NDC Z where smaller = closer.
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

inline int map_blend_factor(BlendFactor f) {
    switch (f) {
    case BlendFactor::zero: return PVR_BLEND_ZERO;
    case BlendFactor::one: return PVR_BLEND_ONE;
    case BlendFactor::src_color: return PVR_BLEND_SRCALPHA;
    case BlendFactor::one_minus_src_color: return PVR_BLEND_INVSRCALPHA;
    case BlendFactor::dst_color: return PVR_BLEND_DESTCOLOR;
    case BlendFactor::one_minus_dst_color: return PVR_BLEND_INVDESTCOLOR;
    case BlendFactor::src_alpha: return PVR_BLEND_SRCALPHA;
    case BlendFactor::one_minus_src_alpha: return PVR_BLEND_INVSRCALPHA;
    case BlendFactor::dst_alpha: return PVR_BLEND_DESTALPHA;
    case BlendFactor::one_minus_dst_alpha: return PVR_BLEND_INVDESTALPHA;
    case BlendFactor::constant_color: return PVR_BLEND_ONE;
    case BlendFactor::one_minus_constant_color: return PVR_BLEND_ZERO;
    case BlendFactor::src_alpha_saturate: return PVR_BLEND_SRCALPHA;
    }
    return PVR_BLEND_ONE;
}

inline int map_cull(CullMode cull, FrontFace ff) {
    if (cull == CullMode::none)
        return PVR_CULLING_NONE;
    const bool ccw_front = (ff == FrontFace::counter_clockwise);
    if (cull == CullMode::back)
        return ccw_front ? PVR_CULLING_CW : PVR_CULLING_CCW;
    return ccw_front ? PVR_CULLING_CCW : PVR_CULLING_CW;
}

inline int map_tex_env(FixedTexEnv env) {
    switch (env) {
    case FixedTexEnv::replace: return PVR_TXRENV_REPLACE;
    case FixedTexEnv::modulate: return PVR_TXRENV_MODULATEALPHA;
    case FixedTexEnv::decal: return PVR_TXRENV_DECAL;
    case FixedTexEnv::add: return PVR_TXRENV_MODULATEALPHA;
    }
    return PVR_TXRENV_MODULATEALPHA;
}

struct ClipVert {
    float cx, cy, cz, cw; // homogeneous screen-space coords (cz = cz_near for perspective, ndc_z for ortho)
    float sx, sy, sz;     // pre-divided PowerVR2 screen coords (valid when !(outcode & OUT_NEAR))
    float u, v;
    uint32_t argb;
    uint8_t outcode;
};

struct PvrTex {
    pvr_ptr_t ptr = nullptr;
    uint16_t w = 0;
    uint16_t h = 0;
    uint32_t pvr_fmt = 0;
    size_t vram_bytes = 0;
    bool alive = false;
    bool is_vq = false;
};

inline void sh4_ftrv(float x, float y, float z, float& ox, float& oy, float& oz, float& ow) {
    register float r0 __asm__("fr0") = x;
    register float r1 __asm__("fr1") = y;
    register float r2 __asm__("fr2") = z;
    register float r3 __asm__("fr3");
    __asm__ __volatile__("fldi1 fr3\n\t"
                         "ftrv xmtrx, fv0"
                         : "+f"(r0), "+f"(r1), "+f"(r2), "=f"(r3));
    ox = r0;
    oy = r1;
    oz = r2;
    ow = r3;
}

class PvrDriver final : public FixedDriver {
  public:
    PvrDriver() = default;
    ~PvrDriver() override { shutdown(); }

    sl_result init(const FixedDriverDesc& desc) {
        const uint32_t w = desc.width ? desc.width : 640u;
        const uint32_t h = desc.height ? desc.height : 480u;
        fsaa_ = desc.samples > 1u;

        pvr_init_params_t params{};
        params.opb_sizes[0] = PVR_BINSIZE_16; // Opaque polygons
        params.opb_sizes[1] = PVR_BINSIZE_0;  // Opaque modifiers (unused)
        params.opb_sizes[2] = PVR_BINSIZE_16; // Translucent polygons
        params.opb_sizes[3] = PVR_BINSIZE_0;  // Translucent modifiers (unused)
        params.opb_sizes[4] = PVR_BINSIZE_8;  // Punch-through polygons
        params.vertex_buf_size = 768 * 1024;
        params.dma_enabled = 0;
        params.fsaa_enabled = fsaa_ ? 1 : 0;
        params.autosort_disabled = 1; // Exact submission-order Z-tested translucency (matches GX / FixedSink)
        params.opb_overflow_count = 4;
        params.vbuf_doublebuf_disabled = 0;

        if (pvr_init(&params) != 0) {
            SL_ERROR(log_module, "pvr_init failed");
            return SL_ERROR_UNSUPPORTED;
        }
        pvr_set_zclip(kZClip);
        pvr_set_bg_color(0.0f, 0.0f, 0.0f);
        PVR_SET(0x011c, 0x80u); // Default punch-through alpha ref (0.5)

        fb_w_ = w;
        fb_h_ = h;
        vp_x_ = 0;
        vp_y_ = 0;
        vp_w_ = static_cast<int32_t>(w);
        vp_h_ = static_cast<int32_t>(h);
        update_vp_params();

        std::snprintf(caps_.driver, sizeof caps_.driver, "pvr");
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "PowerVR2 CLX2 (KOS PvrDriver)");
        caps_.width = w;
        caps_.height = h;
        caps_.max_samples = 2;
        caps_.max_texture_units = 1;
        caps_.min_texture_size = 8;
        caps_.max_texture_size = 1024;
        caps_.max_texture_texels = 65536;
        caps_.prefer_16bit_textures = true;
        caps_.compact_scratch = true;
        caps_.has_scissor = true;
        caps_.has_fog = true;
        caps_.has_tex_env_combine = false;
        caps_.has_texture_matrix = true;
        caps_.has_native_strips = true;
        caps_.has_pvr_vq = true;
        caps_.has_vsync = true;
        caps_.has_split_translucent_list = true;
        caps_.has_framebuffer_copy = false;
        caps_.software_lighting = true;

        // Allocate twiddle scratch on demand and release >32 KiB buffers after uploads to preserve Main RAM.

        SL_INFO(log_module, "PowerVR2 PvrDriver ready: %ux%u (FSAA=%u, free VRAM=%u KiB)", static_cast<unsigned>(w),
                static_cast<unsigned>(h), fsaa_ ? 2u : 1u, static_cast<unsigned>(pvr_mem_available() >> 10));
        initialized_ = true;
        return SL_OK;
    }

    void destroy() override {
        shutdown();
        mem_delete(this);
    }

    const FixedCaps& caps() const override { return caps_; }

    bool set_vsync(bool enabled) override {
        vsync_ = enabled;
        return true;
    }

    bool set_samples(uint32_t samples) override {
        const uint32_t clamped = samples > 1u ? 2u : 1u;
        return clamped == (fsaa_ ? 2u : 1u);
    }

    uint32_t active_samples() const override { return fsaa_ ? 2u : 1u; }

    bool window_size(uint32_t& width, uint32_t& height) const override {
        width = fb_w_;
        height = fb_h_;
        return true;
    }

    bool begin_frame() override {
        if (!initialized_)
            return false;
        if (in_scene_)
            return true;
        pvr_wait_ready();
        flush_pending_frees();
        pvr_scene_begin();
        in_scene_ = true;
        list_phase_ = -1;
        hdr_dirty_ = true;
        userclip_dirty_ = false;
        mvp_dirty_ = true;
        smvp_loaded_ = false;
        pt_alpha_ref_ = 0x80u;
        return true;
    }

    void end_frame() override {
        if (tex16_scratch_.capacity() > 16384u + 16u)
            Vector<uint16_t>{}.swap(tex16_scratch_);
        if (vq_out_scratch_.capacity() > 8192u)
            Vector<uint8_t>{}.swap(vq_out_scratch_);
    }

    bool swap_buffers() override {
        if (!initialized_)
            return false;
        if (!in_scene_)
            return false;
        if (list_phase_ >= 0) {
            pvr_list_finish();
            list_phase_ = -1;
        }
        pvr_scene_finish();
        in_scene_ = false;
        return true;
    }

    void set_viewport(int32_t x, int32_t y, int32_t width, int32_t height) override {
        if (vp_x_ == x && vp_y_ == y && vp_w_ == width && vp_h_ == height)
            return;
        vp_x_ = x;
        vp_y_ = y;
        vp_w_ = width > 0 ? width : 1;
        vp_h_ = height > 0 ? height : 1;
        update_vp_params();
        mvp_dirty_ = true;
    }

    void set_scissor(bool enabled, int32_t x, int32_t y, int32_t width, int32_t height) override {
        const bool changed =
            scissor_enabled_ != enabled || (enabled && (sc_x_ != x || sc_y_ != y || sc_w_ != width || sc_h_ != height));
        if (!changed)
            return;
        scissor_enabled_ = enabled;
        sc_x_ = x;
        sc_y_ = y;
        sc_w_ = width;
        sc_h_ = height;
        hdr_dirty_ = true;
        userclip_dirty_ = enabled;
    }

    void clear(bool color, const float rgba[4], bool depth, float depth_value) override {
        (void)depth;
        (void)depth_value;
        if (color && rgba)
            pvr_set_bg_color(rgba[0], rgba[1], rgba[2]);
    }

    void set_projection(const float matrix[16]) override {
        if (!matrix)
            return;
        std::memcpy(proj_, matrix, sizeof proj_);
        mvp_dirty_ = true;
    }

    void set_modelview(const float matrix[16]) override {
        if (!matrix)
            return;
        std::memcpy(mv_, matrix, sizeof mv_);
        mvp_dirty_ = true;
    }

    void set_texture_matrix(const float matrix[16]) override {
        if (!matrix) {
            tex_mtx_identity_ = true;
            return;
        }
        tex_mtx_identity_ = (matrix[0] == 1.0f && matrix[1] == 0.0f && matrix[4] == 0.0f && matrix[5] == 1.0f &&
                             matrix[12] == 0.0f && matrix[13] == 0.0f);
        if (!tex_mtx_identity_) {
            tm00_ = matrix[0];
            tm10_ = matrix[1];
            tm01_ = matrix[4];
            tm11_ = matrix[5];
            tm03_ = matrix[12];
            tm13_ = matrix[13];
        }
    }

    static inline bool same_raster(const FixedRasterState& a, const FixedRasterState& b) {
        return a.cull == b.cull && a.front_face == b.front_face && a.depth_test == b.depth_test &&
               a.depth_write == b.depth_write && a.depth_compare == b.depth_compare && a.blend == b.blend &&
               a.src_color == b.src_color && a.dst_color == b.dst_color && a.src_alpha == b.src_alpha &&
               a.dst_alpha == b.dst_alpha && a.color_op == b.color_op && a.alpha_op == b.alpha_op &&
               a.alpha_test == b.alpha_test && a.alpha_compare == b.alpha_compare && a.alpha_ref == b.alpha_ref &&
               a.color_mask == b.color_mask && a.multisample == b.multisample && a.depth_offset == b.depth_offset;
    }

    void set_raster_state(const FixedRasterState& state) override {
        if (same_raster(raster_, state)) {
            ++avoided_;
            return;
        }
        ++issued_;
        raster_ = state;
        hdr_dirty_ = true;
        if (state.alpha_test && !state.blend) {
            uint32_t ref = static_cast<uint32_t>(std::clamp(state.alpha_ref, 0.0f, 1.0f) * 255.0f + 0.5f);
            if (state.alpha_compare == CompareOp::greater && ref < 255u)
                ++ref;
            if (ref == 0u)
                ref = 1u;
            if (ref != pt_alpha_ref_) {
                pt_alpha_ref_ = ref;
                PVR_SET(0x011c, ref);
            }
        }
    }

    void set_fog(const FixedFogState& fog) override {
        if (fog.enabled != fog_.enabled)
            hdr_dirty_ = true;
        if (fog.enabled) {
            const bool params_changed = !fog_table_valid_ || fog.exp != fog_.exp || fog.exp2 != fog_.exp2 ||
                                        std::fabs(fog.start - fog_.start) > 1e-3f ||
                                        std::fabs(fog.end - fog_.end) > 1e-3f ||
                                        std::fabs(fog.density - fog_.density) > 1e-6f;
            const bool color_changed = !fog_table_valid_ || std::fabs(fog.color[0] - fog_.color[0]) > 1e-3f ||
                                       std::fabs(fog.color[1] - fog_.color[1]) > 1e-3f ||
                                       std::fabs(fog.color[2] - fog_.color[2]) > 1e-3f ||
                                       std::fabs(fog.color[3] - fog_.color[3]) > 1e-3f;
            if (color_changed)
                pvr_fog_table_color(fog.color[3], fog.color[0], fog.color[1], fog.color[2]);
            if (params_changed) {
                if (fog.exp2) {
                    pvr_fog_table_exp2(std::max(1e-5f, fog.density));
                } else if (fog.exp) {
                    pvr_fog_table_exp(std::max(1e-5f, fog.density));
                } else {
                    const float s = std::max(0.01f, fog.start);
                    const float e = std::max(s + 0.01f, fog.end);
                    pvr_fog_table_linear(s, e);
                }
            }
            fog_table_valid_ = true;
        }
        fog_ = fog;
    }

    void set_lighting(const FixedLightingState& lighting) override {
        // Software lighting is evaluated in FixedSink (caps_.software_lighting = true).
        (void)lighting;
    }

    bool supports_constant_color() const override { return true; }
    void set_constant_color(bool enabled, uint32_t rgba8) override {
        const_color_enabled_ = enabled;
        const_color_argb_ = rgba_to_pvr_argb(rgba8);
    }

    bool supports_vertex_tint() const override { return true; }
    void set_vertex_tint(uint32_t rgba8) override { vertex_tint_rgba_ = rgba8; }

    uint32_t create_texture(uint32_t width, uint32_t height, FixedTexFormat format, uint32_t mip_count,
                            const void* data, size_t data_bytes, const FixedSamplerState& sampler) override {
        (void)mip_count;
        (void)sampler;
        if (!initialized_ || !width || !height)
            return 0;

        const uint32_t handle = alloc_tex_handle();
        if (!handle) {
            SL_WARN(log_module, "texture table full (max=%u)", static_cast<unsigned>(kMaxTextures));
            return 0;
        }

        // Pre-compressed PowerVR2 VQ payload path.
        if (format == FixedTexFormat::pvr_rgb565_vq || format == FixedTexFormat::pvr_argb4444_vq ||
            format == FixedTexFormat::pvr_argb1555_vq) {
            if (!data || !data_bytes) {
                free_tex_handle(handle);
                return 0;
            }
            pvr_ptr_t ptr = alloc_vram(data_bytes);
            if (!ptr) {
                free_tex_handle(handle);
                return 0;
            }
            pvr_txr_load(data, ptr, static_cast<uint32_t>(data_bytes));
            PvrTex& t = textures_[handle];
            t.ptr = ptr;
            t.w = static_cast<uint16_t>(next_pvr_dim(width));
            t.h = static_cast<uint16_t>(next_pvr_dim(height));
            t.vram_bytes = data_bytes;
            t.is_vq = true;
            t.alive = true;
            if (format == FixedTexFormat::pvr_rgb565_vq)
                t.pvr_fmt = PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_VQ_ENABLE;
            else if (format == FixedTexFormat::pvr_argb1555_vq)
                t.pvr_fmt = PVR_TXRFMT_ARGB1555 | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_VQ_ENABLE;
            else
                t.pvr_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_VQ_ENABLE;
            return handle;
        }

        size_t bpp = 4u;
        switch (format) {
        case FixedTexFormat::rgb565:
        case FixedTexFormat::rgba4444:
        case FixedTexFormat::rgb5a1:
        case FixedTexFormat::rg8: bpp = 2u; break;
        case FixedTexFormat::r8: bpp = 1u; break;
        default: bpp = 4u; break;
        }

        const bool is_dynamic = (data == nullptr);
        const size_t free_vram = pvr_mem_available();
        uint32_t pvr_w = next_pvr_dim(width);
        uint32_t pvr_h = next_pvr_dim(height);
        while (pvr_w * pvr_h > 65536u) {
            if (pvr_w >= pvr_h && pvr_w > 8u)
                pvr_w >>= 1;
            else if (pvr_h > 8u)
                pvr_h >>= 1;
            else
                break;
        }
        if (!is_dynamic && pvr_w != pvr_h && free_vram < 2097152u && pvr_w * pvr_h > 16384u) {
            if (pvr_w > pvr_h)
                pvr_w >>= 1;
            else
                pvr_h >>= 1;
        }

        const bool allow_small_vq = format != FixedTexFormat::r8 && format != FixedTexFormat::rg8;
        auto vram_bytes_for = [&](uint32_t tw, uint32_t th, bool& use_vq) -> size_t {
            use_vq = !is_dynamic && tw == th &&
                     (tw >= 256u || (allow_small_vq && tw == 128u && free_vram < 2621440u) ||
                      (allow_small_vq && tw == 64u && free_vram < 1048576u));
            return use_vq ? pvr_vq_bytes(tw) : (size_t{tw} * th * 2u);
        };

        bool use_vq = false;
        size_t need_bytes = vram_bytes_for(pvr_w, pvr_h, use_vq);
        const size_t margin = is_dynamic ? 16384u : 65536u;
        while ((need_bytes + margin) > free_vram && (pvr_w > 8u || pvr_h > 8u)) {
            if (pvr_w >= pvr_h && pvr_w > 8u)
                pvr_w >>= 1;
            else if (pvr_h > 8u)
                pvr_h >>= 1;
            need_bytes = vram_bytes_for(pvr_w, pvr_h, use_vq);
        }

        const size_t level_bytes = size_t{width} * height * bpp;
        const void* level_ptr = (data && level_bytes <= data_bytes) ? data : nullptr;
        uint16_t* twiddled = alloc_dc_aligned16(tex16_scratch_, size_t{pvr_w} * pvr_h);
        while (!twiddled && pvr_w >= 16u && pvr_h >= 16u) {
            pvr_w >>= 1;
            pvr_h >>= 1;
            use_vq = false;
            need_bytes = size_t{pvr_w} * pvr_h * 2u;
            twiddled = alloc_dc_aligned16(tex16_scratch_, size_t{pvr_w} * pvr_h);
        }
        uint32_t pvr_fmt = PVR_TXRFMT_ARGB4444 | PVR_TXRFMT_TWIDDLED;
        Pvr16Format vq_fmt = Pvr16Format::argb4444;
        if (!twiddled ||
            !pack_and_twiddle_pvr(format, width, height, pvr_w, pvr_h, level_ptr, twiddled, pvr_fmt, vq_fmt)) {
            free_tex_handle(handle);
            return 0;
        }

        pvr_ptr_t ptr = nullptr;
        bool uploaded_vq = false;
        if (use_vq) {
            const size_t vq_bytes = pvr_vq_bytes(pvr_w);
            if (vq_out_scratch_.resize_uninitialized(vq_bytes + 32u)) {
                const uintptr_t raw = reinterpret_cast<uintptr_t>(vq_out_scratch_.data());
                auto* vq_out = reinterpret_cast<uint8_t*>((raw + 31u) & ~uintptr_t{31u});
                if (encode_pvr_vq_twiddled(twiddled, pvr_w, vq_fmt, nullptr, vq_out)) {
                    ptr = alloc_vram(vq_bytes);
                    if (ptr) {
                        pvr_txr_load(vq_out, ptr, static_cast<uint32_t>(vq_bytes));
                        need_bytes = vq_bytes;
                        pvr_fmt |= PVR_TXRFMT_VQ_ENABLE;
                        uploaded_vq = true;
                    }
                }
            }
        }
        if (!uploaded_vq) {
            need_bytes = size_t{pvr_w} * pvr_h * 2u;
            ptr = alloc_vram(need_bytes);
            if (!ptr) {
                SL_WARN(log_module, "PowerVR2 VRAM OOM allocating %ux%u (%u KiB, free=%u KiB)",
                        static_cast<unsigned>(pvr_w), static_cast<unsigned>(pvr_h),
                        static_cast<unsigned>(need_bytes >> 10), static_cast<unsigned>(pvr_mem_available() >> 10));
                free_tex_handle(handle);
                return 0;
            }
            pvr_txr_load(twiddled, ptr, static_cast<uint32_t>(need_bytes));
        }

        if (tex16_scratch_.capacity() > 16384u + 16u)
            Vector<uint16_t>{}.swap(tex16_scratch_);
        if (vq_out_scratch_.capacity() > 8192u)
            Vector<uint8_t>{}.swap(vq_out_scratch_);

        PvrTex& t = textures_[handle];
        t.ptr = ptr;
        t.w = static_cast<uint16_t>(pvr_w);
        t.h = static_cast<uint16_t>(pvr_h);
        t.pvr_fmt = pvr_fmt;
        t.vram_bytes = need_bytes;
        t.is_vq = uploaded_vq;
        t.alive = true;
        return handle;
    }

    void update_texture(uint32_t handle, uint32_t x, uint32_t y, uint32_t width, uint32_t height, FixedTexFormat format,
                        const void* data) override {
        if (!initialized_ || !handle || handle >= kMaxTextures || !data || !width || !height)
            return;
        PvrTex& t = textures_[handle];
        if (!t.alive || !t.ptr)
            return;

        if (x == 0 && y == 0 && !t.is_vq) {
            uint32_t pvr_w = t.w ? t.w : next_pvr_dim(width);
            uint32_t pvr_h = t.h ? t.h : next_pvr_dim(height);
            uint16_t* twiddled = alloc_dc_aligned16(tex16_scratch_, size_t{pvr_w} * pvr_h);
            if (!twiddled)
                return;
            uint32_t pvr_fmt = t.pvr_fmt;
            Pvr16Format vq_fmt = Pvr16Format::argb4444;
            if (!pack_and_twiddle_pvr(format, width, height, pvr_w, pvr_h, data, twiddled, pvr_fmt, vq_fmt))
                return;
            const size_t need_bytes = size_t{pvr_w} * pvr_h * 2u;
            if (need_bytes == t.vram_bytes) {
                pvr_txr_load(twiddled, t.ptr, static_cast<uint32_t>(need_bytes));
                t.pvr_fmt = pvr_fmt;
            } else {
                pvr_ptr_t new_ptr = alloc_vram(need_bytes);
                if (!new_ptr)
                    return;
                pvr_txr_load(twiddled, new_ptr, static_cast<uint32_t>(need_bytes));
                defer_free_vram(t.ptr);
                t.ptr = new_ptr;
                t.w = static_cast<uint16_t>(pvr_w);
                t.h = static_cast<uint16_t>(pvr_h);
                t.pvr_fmt = pvr_fmt;
                t.vram_bytes = need_bytes;
            }
            if (bound_tex_ == handle)
                hdr_dirty_ = true;
            if (tex16_scratch_.capacity() > 65536u + 16u)
                Vector<uint16_t>{}.swap(tex16_scratch_);
            return;
        }

        // Sub-rect update on uncompressed twiddled texture (e.g. RmlUi glyph atlas).
        if (t.is_vq)
            return;
        auto* vram = static_cast<uint16_t*>(t.ptr);
        const uint32_t tw = t.w;
        const uint32_t th = t.h;
        const uint32_t copy_w = std::min(width, tw > x ? tw - x : 0u);
        const uint32_t copy_h = std::min(height, th > y ? th - y : 0u);
        if (!copy_w || !copy_h)
            return;

        if (format == FixedTexFormat::rgba8) {
            const auto* s8 = static_cast<const uint8_t*>(data);
            for (uint32_t row = 0; row < copy_h; ++row) {
                for (uint32_t col = 0; col < copy_w; ++col) {
                    const uint8_t* p = s8 + (size_t{row} * width + col) * 4u;
                    const uint16_t px =
                        static_cast<uint16_t>(((uint32_t(p[3]) & 0xF0u) << 8) | ((uint32_t(p[0]) & 0xF0u) << 4) |
                                              (uint32_t(p[1]) & 0xF0u) | (uint32_t(p[2]) >> 4));
                    vram[pvr_twiddle_coord(x + col, y + row, tw, th)] = px;
                }
            }
        } else if (format == FixedTexFormat::r8 || format == FixedTexFormat::rg8) {
            const auto* s8 = static_cast<const uint8_t*>(data);
            const bool is_r8 = (format == FixedTexFormat::r8);
            for (uint32_t row = 0; row < copy_h; ++row) {
                for (uint32_t col = 0; col < copy_w; ++col) {
                    const size_t si = size_t{row} * width + col;
                    const uint32_t l = (is_r8 ? s8[si] : s8[si * 2u]) >> 4;
                    const uint32_t a = is_r8 ? l : (s8[si * 2u + 1u] >> 4);
                    vram[pvr_twiddle_coord(x + col, y + row, tw, th)] =
                        static_cast<uint16_t>((a << 12) | (l << 8) | (l << 4) | l);
                }
            }
        } else if (format == FixedTexFormat::rgba4444) {
            const auto* s16 = static_cast<const uint16_t*>(data);
            for (uint32_t row = 0; row < copy_h; ++row) {
                for (uint32_t col = 0; col < copy_w; ++col) {
                    const uint16_t px = s16[size_t{row} * width + col];
                    vram[pvr_twiddle_coord(x + col, y + row, tw, th)] =
                        static_cast<uint16_t>((px >> 4) | ((px & 0xFu) << 12));
                }
            }
        } else if (format == FixedTexFormat::rgb5a1) {
            const auto* s16 = static_cast<const uint16_t*>(data);
            for (uint32_t row = 0; row < copy_h; ++row) {
                for (uint32_t col = 0; col < copy_w; ++col) {
                    const uint16_t px = s16[size_t{row} * width + col];
                    vram[pvr_twiddle_coord(x + col, y + row, tw, th)] =
                        static_cast<uint16_t>((px >> 1) | ((px & 1u) << 15));
                }
            }
        } else if (format == FixedTexFormat::rgb565) {
            const auto* s16 = static_cast<const uint16_t*>(data);
            for (uint32_t row = 0; row < copy_h; ++row) {
                for (uint32_t col = 0; col < copy_w; ++col) {
                    vram[pvr_twiddle_coord(x + col, y + row, tw, th)] = s16[size_t{row} * width + col];
                }
            }
        }
    }

    void destroy_texture(uint32_t handle) override {
        if (!handle || handle >= kMaxTextures)
            return;
        PvrTex& t = textures_[handle];
        if (!t.alive)
            return;
        if (t.ptr)
            defer_free_vram(t.ptr);
        t = PvrTex{};
        if (bound_tex_ == handle) {
            bound_tex_ = 0;
            hdr_dirty_ = true;
        }
        free_tex_handle(handle);
    }

    void bind_texture(uint32_t unit, uint32_t handle, const FixedSamplerState* sampler, FixedTexEnv env) override {
        if (unit != 0)
            return;
        const uint32_t valid_handle = (handle < kMaxTextures && textures_[handle].alive) ? handle : 0u;
        const FixedSamplerState want_samp = sampler ? *sampler : FixedSamplerState{};
        if (bound_tex_ == valid_handle && tex_env_ == env &&
            (!valid_handle || (sampler_.wrap_u == want_samp.wrap_u && sampler_.wrap_v == want_samp.wrap_v &&
                               sampler_.min_filter == want_samp.min_filter &&
                               sampler_.mag_filter == want_samp.mag_filter && sampler_.mipmaps == want_samp.mipmaps))) {
            ++avoided_;
            return;
        }
        ++issued_;
        bound_tex_ = valid_handle;
        sampler_ = want_samp;
        tex_env_ = env;
        hdr_dirty_ = true;
    }

    void draw_arrays(Primitive primitive, const FixedVertex* vertices, const float* normals,
                     uint32_t vertex_count) override {
        (void)normals;
        if (!in_scene_ || !vertices || !vertex_count)
            return;
        if (primitive == Primitive::triangle_list && vertex_count < 3u)
            return;
        if (primitive == Primitive::triangle_strip && vertex_count < 3u)
            return;
        if ((primitive == Primitive::line_list || primitive == Primitive::line_strip) && vertex_count < 2u)
            return;

        pvr_dr_state_t dr{};
        if (!prepare_draw(dr))
            return;

        if (primitive == Primitive::triangle_strip) {
            submit_strip_arrays(dr, vertices, vertex_count);
        } else if (primitive == Primitive::triangle_list) {
            submit_tri_list_arrays(dr, vertices, vertex_count);
        } else if (primitive == Primitive::line_list) {
            submit_lines(dr, vertices, vertex_count, false);
        } else if (primitive == Primitive::line_strip) {
            submit_lines(dr, vertices, vertex_count, true);
        } else if (primitive == Primitive::point_list) {
            submit_points(dr, vertices, vertex_count);
        }
        pvr_dr_finish();
    }

    void draw_indexed_u16(Primitive primitive, const FixedVertex* vertices, const float* normals, uint32_t vertex_count,
                          const uint16_t* indices, uint32_t index_count) override {
        (void)normals;
        if (!in_scene_ || !vertices || !indices || !index_count)
            return;
        draw_indexed_impl(primitive, vertices, vertex_count, indices, index_count);
    }

    void draw_indexed_u32(Primitive primitive, const FixedVertex* vertices, const float* normals, uint32_t vertex_count,
                          const uint32_t* indices, uint32_t index_count) override {
        (void)normals;
        if (!in_scene_ || !vertices || !indices || !index_count)
            return;
        draw_indexed_impl(primitive, vertices, vertex_count, indices, index_count);
    }

    uint64_t state_changes_avoided() const override { return avoided_; }
    uint64_t state_changes_issued() const override { return issued_; }

  private:
    void shutdown() {
        if (!initialized_)
            return;
        if (in_scene_) {
            if (list_phase_ >= 0) {
                pvr_list_finish();
                list_phase_ = -1;
            }
            pvr_scene_finish();
            in_scene_ = false;
        }
        pvr_wait_ready();
        flush_pending_frees();
        for (uint32_t i = 1; i < kMaxTextures; ++i) {
            if (textures_[i].alive && textures_[i].ptr)
                pvr_mem_free(textures_[i].ptr);
            textures_[i] = PvrTex{};
        }
        pvr_shutdown();
        initialized_ = false;
    }

    uint32_t alloc_tex_handle() {
        if (free_handle_count_ > 0)
            return free_handles_[--free_handle_count_];
        if (next_handle_ < kMaxTextures)
            return next_handle_++;
        return 0;
    }

    void free_tex_handle(uint32_t h) {
        if (h > 0 && h < kMaxTextures && free_handle_count_ < kMaxTextures)
            free_handles_[free_handle_count_++] = static_cast<uint16_t>(h);
    }

    void defer_free_vram(pvr_ptr_t ptr) {
        if (!ptr)
            return;
        if (!in_scene_) {
            // Even between frames, wait until PVR finishes scanning out the previous TA scene before freeing.
            if (pending_free_count_ < kMaxPendingFrees) {
                pending_frees_[pending_free_count_++] = ptr;
                return;
            }
            pvr_wait_ready();
            flush_pending_frees();
            pvr_mem_free(ptr);
            return;
        }
        if (pending_free_count_ < kMaxPendingFrees)
            pending_frees_[pending_free_count_++] = ptr;
        else
            pvr_mem_free(ptr);
    }

    void flush_pending_frees() {
        for (uint32_t i = 0; i < pending_free_count_; ++i) {
            if (pending_frees_[i])
                pvr_mem_free(pending_frees_[i]);
        }
        pending_free_count_ = 0;
    }

    pvr_ptr_t alloc_vram(size_t bytes) {
        pvr_ptr_t ptr = pvr_mem_malloc(bytes);
        if (!ptr && pending_free_count_ > 0 && !in_scene_) {
            pvr_wait_ready();
            flush_pending_frees();
            ptr = pvr_mem_malloc(bytes);
        }
        return ptr;
    }

    void update_vp_params() {
        vp_x0_ = static_cast<float>(vp_x_);
        vp_x1_ = static_cast<float>(vp_x_ + vp_w_);
        vp_y0_ = static_cast<float>(static_cast<int32_t>(fb_h_) - (vp_y_ + vp_h_));
        vp_y1_ = vp_y0_ + static_cast<float>(vp_h_);
        vp_hw_ = static_cast<float>(vp_w_) * 0.5f;
        vp_hh_ = static_cast<float>(vp_h_) * 0.5f;
        vp_cx_ = vp_x0_ + vp_hw_;
        vp_cy_ = vp_y0_ + vp_hh_;
    }

    void rebuild_smvp() {
        // Compute MVP = proj_ * mv_ using SH-4 hardware XMTRX (16 ftrv ops vs 64 scalar FMAs), then fold viewport
        // into rows 0/1 and (cz + cw) into row 2 for single-ftrv perspective clipping.
        mat_load(reinterpret_cast<const matrix_t*>(proj_));
        mat_apply(reinterpret_cast<const matrix_t*>(mv_));
        mat_store(&mvp_scratch_);
        is_ortho_ = (std::fabs(proj_[11]) < 1e-6f && std::fabs(proj_[15]) > 1e-6f);
        const float* const mvp = &mvp_scratch_[0][0];
        for (int c = 0; c < 4; ++c) {
            const float cx = mvp[c * 4 + 0];
            const float cy = mvp[c * 4 + 1];
            const float cz = mvp[c * 4 + 2];
            const float cw = mvp[c * 4 + 3];
            smvp_[c][0] = vp_hw_ * cx + vp_cx_ * cw;
            smvp_[c][1] = -vp_hh_ * cy + vp_cy_ * cw;
            smvp_[c][2] = is_ortho_ ? cz : (cz + cw);
            smvp_[c][3] = cw;
        }
        mvp_dirty_ = false;
        smvp_loaded_ = false;
    }

    bool prepare_draw(pvr_dr_state_t& dr) {
        const bool depth_only = (raster_.color_mask & 0x07u) == 0;
        int want_phase = 0; // 0=OP, 1=PT, 2=TR
        if (raster_.blend || depth_only)
            want_phase = 2;
        else if (raster_.alpha_test)
            want_phase = 1;

        bool promoted_to_tr = false;
        if (want_phase < list_phase_) {
            want_phase = list_phase_;
            if (want_phase == 2)
                promoted_to_tr = true;
        }

        if (want_phase != list_phase_) {
            if (list_phase_ >= 0)
                pvr_list_finish();
            const pvr_list_t pvr_list =
                (want_phase == 0) ? PVR_LIST_OP_POLY : (want_phase == 1 ? PVR_LIST_PT_POLY : PVR_LIST_TR_POLY);
            if (pvr_list_begin(pvr_list) != 0)
                return false;
            list_phase_ = want_phase;
            hdr_dirty_ = true;
            smvp_loaded_ = false;
            if (scissor_enabled_)
                userclip_dirty_ = true;
        }

        if (mvp_dirty_)
            rebuild_smvp();
        if (!smvp_loaded_) {
            mat_load(&smvp_);
            smvp_loaded_ = true;
        }

        depth_bias_scale_ =
            (raster_.depth_offset != 0.0f) ? std::clamp(1.0f - raster_.depth_offset * 4.0f, 0.5f, 2.0f) : 1.0f;
        const int hw_cull = map_cull(raster_.cull, raster_.front_face);
        cull_sign_ = (hw_cull == PVR_CULLING_CW) ? 1.0f : (hw_cull == PVR_CULLING_CCW ? -1.0f : 0.0f);

        pvr_dr_init(&dr);

        if (userclip_dirty_) {
            userclip_dirty_ = false;
            const int32_t sx0 = std::clamp<int32_t>(sc_x_, 0, static_cast<int32_t>(fb_w_) - 1);
            const int32_t sy_top = static_cast<int32_t>(fb_h_) - (sc_y_ + sc_h_);
            const int32_t sy0 = std::clamp<int32_t>(sy_top, 0, static_cast<int32_t>(fb_h_) - 1);
            const int32_t sx1 = std::clamp<int32_t>(sc_x_ + sc_w_ - 1, sx0, static_cast<int32_t>(fb_w_) - 1);
            const int32_t sy1 = std::clamp<int32_t>(sy_top + sc_h_ - 1, sy0, static_cast<int32_t>(fb_h_) - 1);
            auto* uc = reinterpret_cast<uint32_t*>(pvr_dr_target(dr));
            uc[0] = PVR_CMD_USERCLIP;
            uc[1] = 0;
            uc[2] = 0;
            uc[3] = 0;
            uc[4] = static_cast<uint32_t>(sx0 >> 5);
            uc[5] = static_cast<uint32_t>(sy0 >> 5);
            uc[6] = static_cast<uint32_t>(sx1 >> 5);
            uc[7] = static_cast<uint32_t>(sy1 >> 5);
            pvr_dr_commit(uc);
        }

        if (hdr_dirty_ || promoted_to_tr != last_promoted_) {
            hdr_dirty_ = false;
            last_promoted_ = promoted_to_tr;
            const pvr_list_t pvr_list =
                (list_phase_ == 0) ? PVR_LIST_OP_POLY : (list_phase_ == 1 ? PVR_LIST_PT_POLY : PVR_LIST_TR_POLY);
            pvr_poly_cxt_t cxt;
            if (bound_tex_ != 0 && textures_[bound_tex_].alive && textures_[bound_tex_].ptr) {
                const PvrTex& t = textures_[bound_tex_];
                pvr_poly_cxt_txr(&cxt, pvr_list, static_cast<int>(t.pvr_fmt), t.w, t.h, t.ptr,
                                 (sampler_.min_filter == Filter::nearest && sampler_.mag_filter == Filter::nearest)
                                     ? PVR_FILTER_NEAREST
                                     : PVR_FILTER_BILINEAR);
                cxt.txr.env = map_tex_env(tex_env_);
                int clamp = PVR_UVCLAMP_NONE;
                if (sampler_.wrap_u == AddressMode::clamp_to_edge)
                    clamp |= PVR_UVCLAMP_U;
                if (sampler_.wrap_v == AddressMode::clamp_to_edge)
                    clamp |= PVR_UVCLAMP_V;
                cxt.txr.uv_clamp = clamp;
                int flip = PVR_UVFLIP_NONE;
                if (sampler_.wrap_u == AddressMode::mirrored_repeat)
                    flip |= PVR_UVFLIP_U;
                if (sampler_.wrap_v == AddressMode::mirrored_repeat)
                    flip |= PVR_UVFLIP_V;
                cxt.txr.uv_flip = flip;
                cxt.txr.alpha = (list_phase_ == 0) ? PVR_TXRALPHA_DISABLE : PVR_TXRALPHA_ENABLE;
            } else {
                pvr_poly_cxt_col(&cxt, pvr_list);
            }

            cxt.gen.shading = PVR_SHADE_GOURAUD;
            cxt.gen.culling = map_cull(raster_.cull, raster_.front_face);
            cxt.gen.fog_type = fog_.enabled ? PVR_FOG_TABLE : PVR_FOG_DISABLE;
            cxt.gen.clip_mode = scissor_enabled_ ? PVR_USERCLIP_INSIDE : PVR_USERCLIP_DISABLE;
            cxt.gen.alpha = (list_phase_ == 0) ? PVR_ALPHA_DISABLE : PVR_ALPHA_ENABLE;

            cxt.depth.comparison = raster_.depth_test ? map_depth_compare(raster_.depth_compare) : PVR_DEPTHCMP_ALWAYS;
            cxt.depth.write = raster_.depth_write ? PVR_DEPTHWRITE_ENABLE : PVR_DEPTHWRITE_DISABLE;

            if (list_phase_ == 2) {
                if (depth_only) {
                    cxt.blend.src = PVR_BLEND_ZERO;
                    cxt.blend.dst = PVR_BLEND_ONE;
                } else if (promoted_to_tr || !raster_.blend) {
                    cxt.blend.src = PVR_BLEND_ONE;
                    cxt.blend.dst = PVR_BLEND_ZERO;
                } else {
                    cxt.blend.src = map_blend_factor(raster_.src_color);
                    cxt.blend.dst = map_blend_factor(raster_.dst_color);
                }
            }

            pvr_poly_hdr_t hdr;
            pvr_poly_compile(&hdr, &cxt);
            auto* dst = reinterpret_cast<pvr_poly_hdr_t*>(pvr_dr_target(dr));
            *dst = hdr;
            pvr_dr_commit(dst);
        }
        return true;
    }

    __attribute__((always_inline)) inline void transform_vertex_fast3d(const FixedVertex& src, ClipVert& dst) const {
        float cx, cy, cz, cw;
        sh4_ftrv(src.x, src.y, src.z, cx, cy, cz, cw);
        if (cz < 0.0f || cw <= kNearWEps) {
            dst.cx = cx;
            dst.cy = cy;
            dst.cz = cz;
            dst.cw = cw;
            dst.u = src.u;
            dst.v = src.v;
            dst.argb = rgba_to_pvr_argb(src.color);
            dst.outcode = OUT_NEAR;
            return;
        }
        // Start hardware fdiv early so SH-4 overlaps division latency with integer color swap & stores.
        const float inv_w = 1.0f / cw;
        dst.cx = cx;
        dst.cy = cy;
        dst.cz = cz;
        dst.cw = cw;
        dst.u = src.u;
        dst.v = src.v;
        dst.argb = rgba_to_pvr_argb(src.color);
        const float sx = cx * inv_w;
        const float sy = cy * inv_w;
        dst.sx = sx;
        dst.sy = sy;
        dst.sz = inv_w;
        uint8_t oc = OUT_NONE;
        if (sx < vp_x0_)
            oc |= OUT_LEFT;
        else if (sx > vp_x1_)
            oc |= OUT_RIGHT;
        if (sy < vp_y0_)
            oc |= OUT_TOP;
        else if (sy > vp_y1_)
            oc |= OUT_BOTTOM;
        dst.outcode = oc;
    }

    inline void transform_vertex(const FixedVertex& src, ClipVert& dst) const {
        float cx, cy, cz, cw;
        sh4_ftrv(src.x, src.y, src.z, cx, cy, cz, cw);
        dst.cx = cx;
        dst.cy = cy;
        dst.cz = cz;
        dst.cw = cw;

        if (tex_mtx_identity_) {
            dst.u = src.u;
            dst.v = src.v;
        } else {
            dst.u = tm00_ * src.u + tm01_ * src.v + tm03_;
            dst.v = tm10_ * src.u + tm11_ * src.v + tm13_;
        }

        dst.argb = const_color_enabled_ ? const_color_argb_ : modulate_rgba_to_pvr_argb(src.color, vertex_tint_rgba_);

        if (is_ortho_) {
            const float inv_w = (cw != 1.0f && cw != 0.0f) ? (1.0f / cw) : 1.0f;
            dst.sx = cx * inv_w;
            dst.sy = cy * inv_w;
            const float ndc_z = std::clamp(cz * inv_w, -1.5f, 1.5f);
            dst.sz = 0.5f - 0.25f * ndc_z;
            uint8_t oc = OUT_NONE;
            if (dst.sx < vp_x0_)
                oc |= OUT_LEFT;
            else if (dst.sx > vp_x1_)
                oc |= OUT_RIGHT;
            if (dst.sy < vp_y0_)
                oc |= OUT_TOP;
            else if (dst.sy > vp_y1_)
                oc |= OUT_BOTTOM;
            dst.outcode = oc;
            return;
        }

        if (cz < 0.0f || cw <= kNearWEps) {
            dst.outcode = OUT_NEAR;
            return;
        }

        const float inv_w = 1.0f / cw;
        const float sx = cx * inv_w;
        const float sy = cy * inv_w;
        dst.sx = sx;
        dst.sy = sy;
        dst.sz = inv_w * depth_bias_scale_;
        uint8_t oc = OUT_NONE;
        if (sx < vp_x0_)
            oc |= OUT_LEFT;
        else if (sx > vp_x1_)
            oc |= OUT_RIGHT;
        if (sy < vp_y0_)
            oc |= OUT_TOP;
        else if (sy > vp_y1_)
            oc |= OUT_BOTTOM;
        dst.outcode = oc;
    }

    __attribute__((always_inline)) inline void emit_pvr_vert(pvr_dr_state_t& dr, uint32_t cmd, float x, float y,
                                                             float z, float u, float v, uint32_t argb) const {
        pvr_vertex_t* out = pvr_dr_target(dr);
        out->flags = cmd;
        out->x = x;
        out->y = y;
        out->z = z;
        out->u = u;
        out->v = v;
        out->argb = argb;
        out->oargb = 0;
        pvr_dr_commit(out);
    }

    __attribute__((always_inline)) inline void emit_cv(pvr_dr_state_t& dr, uint32_t cmd, const ClipVert& v) const {
        emit_pvr_vert(dr, cmd, v.sx, v.sy, v.sz, v.u, v.v, v.argb);
    }

    inline void clip_edge(const ClipVert& a, const ClipVert& b, ClipVert& out) const {
        const float denom = a.cz - b.cz;
        const float t = (std::fabs(denom) > 1e-8f) ? std::clamp(a.cz / denom, 0.0f, 1.0f) : 0.5f;
        const float cx = a.cx + (b.cx - a.cx) * t;
        const float cy = a.cy + (b.cy - a.cy) * t;
        const float cw = std::max(kNearWEps, a.cw + (b.cw - a.cw) * t);
        const float inv_w = 1.0f / cw;
        out.cx = cx;
        out.cy = cy;
        out.cz = 0.0f;
        out.cw = cw;
        out.sx = cx * inv_w;
        out.sy = cy * inv_w;
        out.sz = inv_w * depth_bias_scale_;
        out.u = a.u + (b.u - a.u) * t;
        out.v = a.v + (b.v - a.v) * t;
        out.argb = lerp_argb(a.argb, b.argb, t);
        out.outcode = OUT_NONE;
    }

    __attribute__((noinline)) void emit_clipped_triangle(pvr_dr_state_t& dr, const ClipVert& v0, const ClipVert& v1,
                                                         const ClipVert& v2) const {
        // Clip triangle against near plane (cz >= 0). Preserve winding order.
        const ClipVert* in[3] = {&v0, &v1, &v2};
        const bool ins[3] = {(v0.outcode & OUT_NEAR) == 0, (v1.outcode & OUT_NEAR) == 0, (v2.outcode & OUT_NEAR) == 0};
        ClipVert poly[4];
        uint32_t n = 0;
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3;
            if (ins[i])
                poly[n++] = *in[i];
            if (ins[i] != ins[j])
                clip_edge(*in[i], *in[j], poly[n++]);
        }
        if (n < 3u)
            return;
        emit_cv(dr, PVR_CMD_VERTEX, poly[0]);
        emit_cv(dr, PVR_CMD_VERTEX, poly[1]);
        if (n == 3u) {
            emit_cv(dr, PVR_CMD_VERTEX_EOL, poly[2]);
        } else {
            // Emit quad as a 4-vertex strip: poly[0], poly[1], poly[3], poly[2].
            emit_cv(dr, PVR_CMD_VERTEX, poly[3]);
            emit_cv(dr, PVR_CMD_VERTEX_EOL, poly[2]);
        }
    }

    __attribute__((always_inline)) inline void emit_triangle(pvr_dr_state_t& dr, const ClipVert& v0, const ClipVert& v1,
                                                             const ClipVert& v2) const {
        if ((v0.outcode & v1.outcode & v2.outcode) != 0)
            return;
        if (((v0.outcode | v1.outcode | v2.outcode) & OUT_NEAR) == 0) {
            if (cull_sign_ != 0.0f) {
                const float cross = (v1.sx - v0.sx) * (v2.sy - v0.sy) - (v1.sy - v0.sy) * (v2.sx - v0.sx);
                if (cross * cull_sign_ >= 0.0f)
                    return;
            }
            emit_cv(dr, PVR_CMD_VERTEX, v0);
            emit_cv(dr, PVR_CMD_VERTEX, v1);
            emit_cv(dr, PVR_CMD_VERTEX_EOL, v2);
            return;
        }
        emit_clipped_triangle(dr, v0, v1, v2);
    }

    void submit_tri_list_arrays(pvr_dr_state_t& dr, const FixedVertex* verts, uint32_t count) const {
        if (is_ortho_ && tex_mtx_identity_ && !const_color_enabled_ && vertex_tint_rgba_ == 0xFFFFFFFFu) {
            // Fast 2D HUD / UI path: direct ftrv -> Store Queue with zero fdiv, zero ClipVert copies, zero near clip.
            for (uint32_t i = 0; i + 2u < count; i += 3u) {
                for (uint32_t k = 0; k < 3u; ++k) {
                    const FixedVertex& src = verts[i + k];
                    float sx, sy, cz, cw;
                    sh4_ftrv(src.x, src.y, src.z, sx, sy, cz, cw);
                    pvr_vertex_t* out = pvr_dr_target(dr);
                    out->flags = (k == 2u) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
                    out->x = sx;
                    out->y = sy;
                    out->z = 0.5f - 0.25f * cz;
                    out->u = src.u;
                    out->v = src.v;
                    out->argb = rgba_to_pvr_argb(src.color);
                    out->oargb = 0;
                    pvr_dr_commit(out);
                }
            }
            return;
        }
        for (uint32_t i = 0; i + 2u < count; i += 3u) {
            ClipVert v0, v1, v2;
            transform_vertex(verts[i + 0u], v0);
            transform_vertex(verts[i + 1u], v1);
            transform_vertex(verts[i + 2u], v2);
            emit_triangle(dr, v0, v1, v2);
        }
    }

    void submit_strip_arrays(pvr_dr_state_t& dr, const FixedVertex* verts, uint32_t count) const {
        // Streaming 3-vertex sliding window: emits unbroken native PowerVR2 strips whenever vertices are in front of
        // the near plane, and seamlessly falls back to clipped triangles only when straddling near plane.
        ClipVert ring[3];
        const bool fast_3d = !is_ortho_ && tex_mtx_identity_ && !const_color_enabled_ &&
                             vertex_tint_rgba_ == 0xFFFFFFFFu && depth_bias_scale_ == 1.0f;
        if (fast_3d) {
            transform_vertex_fast3d(verts[0], ring[0]);
            transform_vertex_fast3d(verts[1], ring[1]);
        } else {
            transform_vertex(verts[0], ring[0]);
            transform_vertex(verts[1], ring[1]);
        }
        bool in_strip = false;
        uint32_t idx_p2 = 0u, idx_p1 = 1u, idx_cur = 2u;
        for (uint32_t i = 2u; i < count; ++i) {
            ClipVert& cur = ring[idx_cur];
            if (fast_3d)
                transform_vertex_fast3d(verts[i], cur);
            else
                transform_vertex(verts[i], cur);
            const ClipVert& p2 = ring[idx_p2];
            const ClipVert& p1 = ring[idx_p1];
            const uint8_t all_oc = static_cast<uint8_t>(p2.outcode & p1.outcode & cur.outcode);
            const uint8_t any_near = static_cast<uint8_t>((p2.outcode | p1.outcode | cur.outcode) & OUT_NEAR);
            if (all_oc != 0 || any_near != 0) {
                if (in_strip) {
                    // Close previous strip cleanly with degenerate EOL vertex matching last emitted vertex.
                    emit_cv(dr, PVR_CMD_VERTEX_EOL, p1);
                    in_strip = false;
                }
                if (all_oc == 0) {
                    if ((i & 1u) == 0u)
                        emit_triangle(dr, p2, p1, cur);
                    else
                        emit_triangle(dr, p1, p2, cur);
                }
            } else {
                const bool is_last = (i + 1u == count);
                if (!in_strip) {
                    if ((i & 1u) == 0u) {
                        emit_cv(dr, PVR_CMD_VERTEX, p2);
                        emit_cv(dr, PVR_CMD_VERTEX, p1);
                    } else {
                        // Preserve odd-triangle winding when starting a fresh strip mid-stream.
                        emit_cv(dr, PVR_CMD_VERTEX, p2);
                        emit_cv(dr, PVR_CMD_VERTEX, p2);
                        emit_cv(dr, PVR_CMD_VERTEX, p1);
                    }
                    emit_cv(dr, is_last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX, cur);
                    in_strip = !is_last;
                } else {
                    emit_cv(dr, is_last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX, cur);
                    if (is_last)
                        in_strip = false;
                }
            }
            const uint32_t next_p2 = idx_p1;
            idx_p1 = idx_cur;
            idx_cur = idx_p2;
            idx_p2 = next_p2;
        }
    }

    template <typename IndexT>
    void draw_indexed_impl(Primitive primitive, const FixedVertex* vertices, uint32_t vertex_count,
                           const IndexT* indices, uint32_t index_count) {
        if ((primitive == Primitive::triangle_list || primitive == Primitive::triangle_strip) && index_count < 3u)
            return;
        if ((primitive == Primitive::line_list || primitive == Primitive::line_strip) && index_count < 2u)
            return;

        pvr_dr_state_t dr{};
        if (!prepare_draw(dr))
            return;

        // Direct-mapped 128-entry L1-resident transform cache: works for any vertex_count, transforms only
        // referenced vertices, and fits inside SH-4's 16 KiB data cache (~6 KiB).
        ++vcache_gen_;
        if (vcache_gen_ == 0u) {
            std::memset(vcache_slot_gen_, 0, sizeof vcache_slot_gen_);
            vcache_gen_ = 1u;
        }
        const uint16_t gen = vcache_gen_;
        auto get_vert = [&](uint32_t idx) -> const ClipVert& {
            const uint32_t slot = idx & kVertCacheMask;
            if (vcache_slot_gen_[slot] != gen || vcache_tag_[slot] != idx) {
                transform_vertex(vertices[idx], vcache_[slot]);
                vcache_tag_[slot] = idx;
                vcache_slot_gen_[slot] = gen;
            }
            return vcache_[slot];
        };
        (void)vertex_count;

        if (primitive == Primitive::triangle_list) {
            const bool fast_3d = !is_ortho_ && tex_mtx_identity_ && !const_color_enabled_ &&
                                 vertex_tint_rgba_ == 0xFFFFFFFFu && depth_bias_scale_ == 1.0f;
            if (fast_3d) {
                auto get_fast = [&](uint32_t idx, uint32_t slot) -> const ClipVert& {
                    if (vcache_slot_gen_[slot] != gen || vcache_tag_[slot] != idx) {
                        transform_vertex_fast3d(vertices[idx], vcache_[slot]);
                        vcache_tag_[slot] = idx;
                        vcache_slot_gen_[slot] = gen;
                    }
                    return vcache_[slot];
                };
                for (uint32_t i = 0; i + 2u < index_count; i += 3u) {
                    const uint32_t i0 = indices[i + 0u];
                    const uint32_t i1 = indices[i + 1u];
                    const uint32_t i2 = indices[i + 2u];
                    const uint32_t s0 = i0 & kVertCacheMask;
                    const uint32_t s1 = i1 & kVertCacheMask;
                    const uint32_t s2 = i2 & kVertCacheMask;
                    if (s0 != s1 && s1 != s2 && s0 != s2) {
                        const ClipVert& v0 = get_fast(i0, s0);
                        const ClipVert& v1 = get_fast(i1, s1);
                        const ClipVert& v2 = get_fast(i2, s2);
                        emit_triangle(dr, v0, v1, v2);
                    } else {
                        const ClipVert v0 = get_fast(i0, s0);
                        const ClipVert v1 = get_fast(i1, s1);
                        const ClipVert& v2 = get_fast(i2, s2);
                        emit_triangle(dr, v0, v1, v2);
                    }
                }
            } else {
                for (uint32_t i = 0; i + 2u < index_count; i += 3u) {
                    const uint32_t i0 = indices[i + 0u];
                    const uint32_t i1 = indices[i + 1u];
                    const uint32_t i2 = indices[i + 2u];
                    const uint32_t s0 = i0 & kVertCacheMask;
                    const uint32_t s1 = i1 & kVertCacheMask;
                    const uint32_t s2 = i2 & kVertCacheMask;
                    if (s0 != s1 && s1 != s2 && s0 != s2) {
                        const ClipVert& v0 = get_vert(i0);
                        const ClipVert& v1 = get_vert(i1);
                        const ClipVert& v2 = get_vert(i2);
                        emit_triangle(dr, v0, v1, v2);
                    } else {
                        const ClipVert v0 = get_vert(i0);
                        const ClipVert v1 = get_vert(i1);
                        const ClipVert& v2 = get_vert(i2);
                        emit_triangle(dr, v0, v1, v2);
                    }
                }
            }
        } else if (primitive == Primitive::triangle_strip) {
            // Pointer ring avoids 44-byte ClipVert copies whenever consecutive strip vertices occupy distinct cache
            // slots; falls back to a tiny 3-slot spill buffer only on a 128-stride hash collision. Zero % 3u divides.
            const bool fast_3d = !is_ortho_ && tex_mtx_identity_ && !const_color_enabled_ &&
                                 vertex_tint_rgba_ == 0xFFFFFFFFu && depth_bias_scale_ == 1.0f;
            auto get_fast = [&](uint32_t idx, uint32_t slot) -> const ClipVert& {
                if (vcache_slot_gen_[slot] != gen || vcache_tag_[slot] != idx) {
                    transform_vertex_fast3d(vertices[idx], vcache_[slot]);
                    vcache_tag_[slot] = idx;
                    vcache_slot_gen_[slot] = gen;
                }
                return vcache_[slot];
            };
            ClipVert spill[3];
            const ClipVert* ring[3] = {nullptr, nullptr, nullptr};
            uint32_t ring_slot[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
            auto load_strip_slot = [&](uint32_t pos, uint32_t prev_a, uint32_t prev_b, uint32_t idx) {
                const uint32_t slot = idx & kVertCacheMask;
                if (ring_slot[prev_a] == slot && ring[prev_a] == &vcache_[slot]) {
                    spill[prev_a] = *ring[prev_a];
                    ring[prev_a] = &spill[prev_a];
                }
                if (ring_slot[prev_b] == slot && ring[prev_b] == &vcache_[slot]) {
                    spill[prev_b] = *ring[prev_b];
                    ring[prev_b] = &spill[prev_b];
                }
                ring[pos] = fast_3d ? &get_fast(idx, slot) : &get_vert(idx);
                ring_slot[pos] = slot;
            };
            load_strip_slot(0u, 1u, 2u, indices[0]);
            load_strip_slot(1u, 2u, 0u, indices[1]);
            bool in_strip = false;
            uint32_t idx_p2 = 0u, idx_p1 = 1u, idx_cur = 2u;
            for (uint32_t i = 2u; i < index_count; ++i) {
                const uint32_t i0 = indices[i - 2u];
                const uint32_t i1 = indices[i - 1u];
                const uint32_t i2 = indices[i];
                load_strip_slot(idx_cur, idx_p2, idx_p1, i2);
                const ClipVert& cur = *ring[idx_cur];
                const ClipVert& p2 = *ring[idx_p2];
                const ClipVert& p1 = *ring[idx_p1];
                if (i0 == i1 || i1 == i2 || i0 == i2) {
                    if (in_strip) {
                        emit_cv(dr, PVR_CMD_VERTEX_EOL, p1);
                        in_strip = false;
                    }
                } else {
                    const uint8_t all_oc = static_cast<uint8_t>(p2.outcode & p1.outcode & cur.outcode);
                    const uint8_t any_near = static_cast<uint8_t>((p2.outcode | p1.outcode | cur.outcode) & OUT_NEAR);
                    if (all_oc != 0 || any_near != 0) {
                        if (in_strip) {
                            emit_cv(dr, PVR_CMD_VERTEX_EOL, p1);
                            in_strip = false;
                        }
                        if (all_oc == 0) {
                            if ((i & 1u) == 0u)
                                emit_triangle(dr, p2, p1, cur);
                            else
                                emit_triangle(dr, p1, p2, cur);
                        }
                    } else {
                        const bool is_last = (i + 1u == index_count);
                        if (!in_strip) {
                            if ((i & 1u) == 0u) {
                                emit_cv(dr, PVR_CMD_VERTEX, p2);
                                emit_cv(dr, PVR_CMD_VERTEX, p1);
                            } else {
                                emit_cv(dr, PVR_CMD_VERTEX, p2);
                                emit_cv(dr, PVR_CMD_VERTEX, p2);
                                emit_cv(dr, PVR_CMD_VERTEX, p1);
                            }
                            emit_cv(dr, is_last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX, cur);
                            in_strip = !is_last;
                        } else {
                            emit_cv(dr, is_last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX, cur);
                            if (is_last)
                                in_strip = false;
                        }
                    }
                }
                const uint32_t next_p2 = idx_p1;
                idx_p1 = idx_cur;
                idx_cur = idx_p2;
                idx_p2 = next_p2;
            }
        } else if (primitive == Primitive::line_list || primitive == Primitive::line_strip) {
            const uint32_t step = (primitive == Primitive::line_list) ? 2u : 1u;
            for (uint32_t i = 0; i + 1u < index_count; i += step) {
                const ClipVert v0 = get_vert(indices[i]);
                const ClipVert& v1 = get_vert(indices[i + 1u]);
                emit_line_quad(dr, v0, v1);
            }
        } else if (primitive == Primitive::point_list) {
            for (uint32_t i = 0; i < index_count; ++i)
                emit_point_quad(dr, get_vert(indices[i]));
        }
        pvr_dr_finish();
    }

    void emit_line_quad(pvr_dr_state_t& dr, const ClipVert& a_in, const ClipVert& b_in) const {
        if ((a_in.outcode & b_in.outcode) != 0)
            return;
        ClipVert a = a_in;
        ClipVert b = b_in;
        if (a.outcode & OUT_NEAR)
            clip_edge(a, b, a);
        else if (b.outcode & OUT_NEAR)
            clip_edge(a, b, b);
        const float dx = b.sx - a.sx;
        const float dy = b.sy - a.sy;
        const float len2 = dx * dx + dy * dy;
        float nx = 0.0f;
        float ny = 0.75f;
        if (len2 > 1e-6f) {
            const float inv = 0.75f / std::sqrt(len2);
            nx = -dy * inv;
            ny = dx * inv;
        }
        emit_pvr_vert(dr, PVR_CMD_VERTEX, a.sx - nx, a.sy - ny, a.sz, a.u, a.v, a.argb);
        emit_pvr_vert(dr, PVR_CMD_VERTEX, a.sx + nx, a.sy + ny, a.sz, a.u, a.v, a.argb);
        emit_pvr_vert(dr, PVR_CMD_VERTEX, b.sx - nx, b.sy - ny, b.sz, b.u, b.v, b.argb);
        emit_pvr_vert(dr, PVR_CMD_VERTEX_EOL, b.sx + nx, b.sy + ny, b.sz, b.u, b.v, b.argb);
    }

    void emit_point_quad(pvr_dr_state_t& dr, const ClipVert& p) const {
        if (p.outcode != OUT_NONE)
            return;
        emit_pvr_vert(dr, PVR_CMD_VERTEX, p.sx - 1.0f, p.sy - 1.0f, p.sz, p.u, p.v, p.argb);
        emit_pvr_vert(dr, PVR_CMD_VERTEX, p.sx + 1.0f, p.sy - 1.0f, p.sz, p.u, p.v, p.argb);
        emit_pvr_vert(dr, PVR_CMD_VERTEX, p.sx - 1.0f, p.sy + 1.0f, p.sz, p.u, p.v, p.argb);
        emit_pvr_vert(dr, PVR_CMD_VERTEX_EOL, p.sx + 1.0f, p.sy + 1.0f, p.sz, p.u, p.v, p.argb);
    }

    void submit_lines(pvr_dr_state_t& dr, const FixedVertex* verts, uint32_t count, bool strip) const {
        const uint32_t step = strip ? 1u : 2u;
        for (uint32_t i = 0; i + 1u < count; i += step) {
            ClipVert a, b;
            transform_vertex(verts[i], a);
            transform_vertex(verts[i + 1u], b);
            emit_line_quad(dr, a, b);
        }
    }

    void submit_points(pvr_dr_state_t& dr, const FixedVertex* verts, uint32_t count) const {
        for (uint32_t i = 0; i < count; ++i) {
            ClipVert p;
            transform_vertex(verts[i], p);
            emit_point_quad(dr, p);
        }
    }

    FixedCaps caps_{};
    bool initialized_ = false;
    bool in_scene_ = false;
    bool fsaa_ = false;
    bool vsync_ = true;
    int list_phase_ = -1; // -1=none, 0=OP, 1=PT, 2=TR
    bool hdr_dirty_ = true;
    bool last_promoted_ = false;
    bool userclip_dirty_ = false;
    bool mvp_dirty_ = true;
    bool is_ortho_ = false;
    bool fog_table_valid_ = false;
    uint32_t pt_alpha_ref_ = 0x80u;

    uint32_t fb_w_ = 640;
    uint32_t fb_h_ = 480;
    int32_t vp_x_ = 0, vp_y_ = 0, vp_w_ = 640, vp_h_ = 480;
    float vp_x0_ = 0.0f, vp_x1_ = 640.0f, vp_y0_ = 0.0f, vp_y1_ = 480.0f;
    float vp_hw_ = 320.0f, vp_hh_ = 240.0f, vp_cx_ = 320.0f, vp_cy_ = 240.0f;

    bool scissor_enabled_ = false;
    int32_t sc_x_ = 0, sc_y_ = 0, sc_w_ = 0, sc_h_ = 0;

    alignas(32) float proj_[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    alignas(32) float mv_[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    alignas(32) matrix_t mvp_scratch_{};
    alignas(32) matrix_t smvp_{};
    float depth_bias_scale_ = 1.0f;
    float cull_sign_ = 0.0f;

    bool tex_mtx_identity_ = true;
    float tm00_ = 1.0f, tm10_ = 0.0f, tm01_ = 0.0f, tm11_ = 1.0f, tm03_ = 0.0f, tm13_ = 0.0f;

    FixedRasterState raster_{};
    FixedFogState fog_{};
    uint32_t bound_tex_ = 0;
    FixedSamplerState sampler_{};
    FixedTexEnv tex_env_ = FixedTexEnv::modulate;

    bool const_color_enabled_ = false;
    uint32_t const_color_argb_ = 0xFFFFFFFFu;
    uint32_t vertex_tint_rgba_ = 0xFFFFFFFFu;

    uint64_t avoided_ = 0;
    uint64_t issued_ = 0;

    PvrTex textures_[kMaxTextures]{};
    uint16_t free_handles_[kMaxTextures]{};
    uint32_t free_handle_count_ = 0;
    uint32_t next_handle_ = 1;

    pvr_ptr_t pending_frees_[kMaxPendingFrees]{};
    uint32_t pending_free_count_ = 0;

    Vector<uint16_t> tex16_scratch_;
    Vector<uint8_t> vq_out_scratch_;
    ClipVert vcache_[kVertCacheSize]{};
    uint32_t vcache_tag_[kVertCacheSize]{};
    uint16_t vcache_slot_gen_[kVertCacheSize]{};
    uint16_t vcache_gen_ = 0;
    bool smvp_loaded_ = false;
};

} // namespace

bool has_pvr_driver() { return true; }

sl_result create_pvr_driver(const FixedDriverDesc& desc, FixedDriver** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    auto* drv = mem_new<PvrDriver>();
    if (!drv)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result res = drv->init(desc);
    if (res != SL_OK) {
        mem_delete(drv);
        return res;
    }
    *out = drv;
    return SL_OK;
}

bool has_gl1_driver() { return false; }

sl_result create_gl1_driver(const FixedDriverDesc& desc, FixedDriver** out) {
    (void)desc;
    if (out)
        *out = nullptr;
    return SL_ERROR_UNSUPPORTED;
}

} // namespace sonar::gpu

#else

namespace sonar::gpu {

bool has_pvr_driver() { return false; }

sl_result create_pvr_driver(const FixedDriverDesc& desc, FixedDriver** out) {
    (void)desc;
    if (out)
        *out = nullptr;
    return SL_ERROR_UNSUPPORTED;
}

} // namespace sonar::gpu

#endif
