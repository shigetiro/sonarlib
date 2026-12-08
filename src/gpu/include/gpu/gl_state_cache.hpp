// SPDX-License-Identifier: GPL-3.0-or-later
// Shared OpenGL state-shadow cache usable by both the modern GL 3.3+/GLES 3.0+ backend (src/gpu/gl/gl_device.cpp)
// and the legacy fixed-function GL 1.2 console driver (src/core/render/gl1_driver.cpp, targeting GLdc, opengx,
// pspgl, picaGL, ps2gl, vitaGL, and desktop OpenGL compatibility contexts).
//
// Zero GL header dependencies: stores raw enum/object IDs as uint32_t so callers in both src/gpu and src/core can
// include it without pulling in platform GL headers. Every should_set_* helper updates the cached state and returns
// true only when the underlying GL state must actually be issued, avoiding expensive redundant driver/hardware calls
// on CPU-constrained consoles (e.g. Dreamcast SH-4, PSP MIPS, 3DS ARM11, GameCube Gekko).
#pragma once

#include <cstdint>
#include <cstring>

namespace sonar::gpu {

struct GlStateCache {
    static constexpr uint32_t max_tex_units = 32;

    bool valid = false;

    // Rasterizer state.
    bool cull_enabled = false;
    uint32_t cull_mode = 0;
    uint32_t front_face = 0;
    bool poly_offset_enabled = false;
    bool poly_offset_valid = false;
    float poly_slope = 0.0f;
    float poly_const = 0.0f;

    // Depth state.
    bool depth_test_enabled = false;
    uint32_t depth_func = 0;
    bool depth_write = true;
    bool depth_range_known = false;
    float depth_min = 0.0f;
    float depth_max = 1.0f;

    // Viewport & scissor.
    bool vp_known = false;
    int32_t vp_x = 0, vp_y = 0, vp_w = 0, vp_h = 0;
    bool scissor_known = false;
    bool scissor_enabled = false;
    bool sc_rect_known = false;
    int32_t sc_x = 0, sc_y = 0, sc_w = 0, sc_h = 0;

    // Blend & color write mask (single target for GL 1.x / common target 0).
    bool blend_known = false;
    bool blend_enabled = false;
    bool blend_func_known = false;
    uint32_t blend_src_rgb = 0;
    uint32_t blend_dst_rgb = 0;
    uint32_t blend_src_a = 0;
    uint32_t blend_dst_a = 0;
    bool blend_eq_known = false;
    uint32_t blend_eq_rgb = 0;
    uint32_t blend_eq_a = 0;
    bool color_mask_known = false;
    uint8_t color_mask = 0x0Fu; // bits: 0=R, 1=G, 2=B, 3=A

    // Fixed-function alpha test, fog, lighting, antialiasing.
    bool alpha_test_known = false;
    bool alpha_test_enabled = false;
    uint32_t alpha_func = 0;
    float alpha_ref = -1.0f;

    bool fog_known = false;
    bool fog_enabled = false;
    uint32_t fog_mode = 0;
    float fog_start = 0.0f;
    float fog_end = 0.0f;
    float fog_density = 0.0f;
    float fog_color[4] = {};

    bool lighting_known = false;
    bool lighting_enabled = false;
    bool multisample_known = false;
    bool multisample_enabled = false;

    // Texture unit bindings & fixed-function 2D enable / texenv state.
    uint32_t active_tex_unit = 0;
    bool active_tex_unit_known = false;
    uint32_t bound_tex_id[max_tex_units] = {};
    uint32_t bound_tex_target[max_tex_units] = {};
    bool tex2d_known[max_tex_units] = {};
    bool tex2d_enabled[max_tex_units] = {};
    uint32_t tex_env_mode[max_tex_units] = {};

    // Telemetry counters for profiling state-cache effectiveness.
    uint64_t issued = 0;
    uint64_t avoided = 0;

    void invalidate() {
        const uint64_t kept_issued = issued;
        const uint64_t kept_avoided = avoided;
        *this = GlStateCache{};
        issued = kept_issued;
        avoided = kept_avoided;
    }

    void reset_counters() {
        issued = 0;
        avoided = 0;
    }

    bool should_set_cull_enabled(bool enable) {
        if (valid && cull_enabled == enable) {
            ++avoided;
            return false;
        }
        cull_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_cull_mode(uint32_t mode) {
        if (valid && cull_mode == mode) {
            ++avoided;
            return false;
        }
        cull_mode = mode;
        ++issued;
        return true;
    }

    bool should_set_front_face(uint32_t face) {
        if (valid && front_face == face) {
            ++avoided;
            return false;
        }
        front_face = face;
        ++issued;
        return true;
    }

    bool should_set_depth_test(bool enable) {
        if (valid && depth_test_enabled == enable) {
            ++avoided;
            return false;
        }
        depth_test_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_depth_func(uint32_t func) {
        if (valid && depth_func == func) {
            ++avoided;
            return false;
        }
        depth_func = func;
        ++issued;
        return true;
    }

    bool should_set_depth_write(bool enable) {
        if (valid && depth_write == enable) {
            ++avoided;
            return false;
        }
        depth_write = enable;
        ++issued;
        return true;
    }

    bool should_set_viewport(int32_t x, int32_t y, int32_t w, int32_t h) {
        if (vp_known && vp_x == x && vp_y == y && vp_w == w && vp_h == h) {
            ++avoided;
            return false;
        }
        vp_known = true;
        vp_x = x;
        vp_y = y;
        vp_w = w;
        vp_h = h;
        ++issued;
        return true;
    }

    bool should_set_scissor_enabled(bool enable) {
        if (scissor_known && scissor_enabled == enable) {
            ++avoided;
            return false;
        }
        scissor_known = true;
        scissor_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_scissor_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
        if (sc_rect_known && sc_x == x && sc_y == y && sc_w == w && sc_h == h) {
            ++avoided;
            return false;
        }
        sc_rect_known = true;
        sc_x = x;
        sc_y = y;
        sc_w = w;
        sc_h = h;
        ++issued;
        return true;
    }

    bool should_set_blend_enabled(bool enable) {
        if (blend_known && blend_enabled == enable) {
            ++avoided;
            return false;
        }
        blend_known = true;
        blend_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_blend_func(uint32_t src_rgb, uint32_t dst_rgb, uint32_t src_a, uint32_t dst_a) {
        if (blend_func_known && blend_src_rgb == src_rgb && blend_dst_rgb == dst_rgb && blend_src_a == src_a &&
            blend_dst_a == dst_a) {
            ++avoided;
            return false;
        }
        blend_func_known = true;
        blend_src_rgb = src_rgb;
        blend_dst_rgb = dst_rgb;
        blend_src_a = src_a;
        blend_dst_a = dst_a;
        ++issued;
        return true;
    }

    bool should_set_blend_eq(uint32_t eq_rgb, uint32_t eq_a) {
        if (blend_eq_known && blend_eq_rgb == eq_rgb && blend_eq_a == eq_a) {
            ++avoided;
            return false;
        }
        blend_eq_known = true;
        blend_eq_rgb = eq_rgb;
        blend_eq_a = eq_a;
        ++issued;
        return true;
    }

    bool should_set_color_mask(uint8_t mask) {
        if (color_mask_known && color_mask == mask) {
            ++avoided;
            return false;
        }
        color_mask_known = true;
        color_mask = mask;
        ++issued;
        return true;
    }

    bool should_set_alpha_test(bool enable) {
        if (alpha_test_known && alpha_test_enabled == enable) {
            ++avoided;
            return false;
        }
        alpha_test_known = true;
        alpha_test_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_alpha_func(uint32_t func, float ref) {
        if (alpha_test_known && alpha_func == func && alpha_ref == ref) {
            ++avoided;
            return false;
        }
        alpha_func = func;
        alpha_ref = ref;
        ++issued;
        return true;
    }

    bool should_set_fog_enabled(bool enable) {
        if (fog_known && fog_enabled == enable) {
            ++avoided;
            return false;
        }
        fog_known = true;
        fog_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_lighting(bool enable) {
        if (lighting_known && lighting_enabled == enable) {
            ++avoided;
            return false;
        }
        lighting_known = true;
        lighting_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_multisample(bool enable) {
        if (multisample_known && multisample_enabled == enable) {
            ++avoided;
            return false;
        }
        multisample_known = true;
        multisample_enabled = enable;
        ++issued;
        return true;
    }

    bool should_set_active_tex_unit(uint32_t unit) {
        if (active_tex_unit_known && active_tex_unit == unit) {
            ++avoided;
            return false;
        }
        active_tex_unit_known = true;
        active_tex_unit = unit;
        ++issued;
        return true;
    }

    bool should_bind_texture(uint32_t unit, uint32_t target, uint32_t id) {
        if (unit < max_tex_units && bound_tex_target[unit] == target && bound_tex_id[unit] == id) {
            ++avoided;
            return false;
        }
        if (unit < max_tex_units) {
            bound_tex_target[unit] = target;
            bound_tex_id[unit] = id;
        }
        ++issued;
        return true;
    }

    bool should_set_tex2d(uint32_t unit, bool enable) {
        if (unit < max_tex_units && tex2d_known[unit] && tex2d_enabled[unit] == enable) {
            ++avoided;
            return false;
        }
        if (unit < max_tex_units) {
            tex2d_known[unit] = true;
            tex2d_enabled[unit] = enable;
        }
        ++issued;
        return true;
    }

    bool should_set_tex_env(uint32_t unit, uint32_t mode) {
        if (unit < max_tex_units && tex_env_mode[unit] == mode) {
            ++avoided;
            return false;
        }
        if (unit < max_tex_units)
            tex_env_mode[unit] = mode;
        ++issued;
        return true;
    }

    void forget_texture(uint32_t id) {
        if (!id)
            return;
        for (uint32_t i = 0; i < max_tex_units; ++i) {
            if (bound_tex_id[i] == id) {
                bound_tex_id[i] = 0;
                bound_tex_target[i] = 0;
            }
        }
    }
};

} // namespace sonar::gpu
