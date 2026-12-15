// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's render state (render_mode.hpp): emu64::zmode, blend_mode, alpha_compare and cullmode, dirty_check's fog, and
// the render state of emu64_init2 and emu64_init, from src/static/libforest/emu64/emu64.c in the Animal Crossing
// decompilation (ac-decomp), with guMtxXFM1F_dol3 from emu64_utility.c and GXSetFog from dolphin/gx/GXPixel.c. Each
// GX call becomes the material, combiner and parameter fields GX's state maps to.
#include "render_mode.hpp"

#include <sonar/legacy/fp.h>

#include <cmath>
#include <cstdint>
#include <cstring>

namespace {

// gbi.h's render mode bits in othermode low and geometry mode bits, and gbi_extensions.h's decal modes.
constexpr uint32_t G_AC_THRESHOLD = 1, G_AC_DITHER = 3;
constexpr uint32_t AA_EN = 0x8, Z_CMP = 0x10, Z_UPD = 0x20, IM_RD = 0x40, CVG_DST_SAVE = 0x300, ZMODE_XLU = 0x800,
                   ZMODE_DEC = 0xC00, CVG_X_ALPHA = 0x1000, ALPHA_CVG_SEL = 0x2000, FORCE_BL = 0x4000;
constexpr uint32_t G_DECAL_LEQUAL = 0x00, G_DECAL_GEQUAL = 0x10, G_DECAL_EQUAL = 0x20, G_DECAL_ALWAYS = 0x30,
                   G_DECAL_SPECIAL = 0x40, G_DECAL_ALL = G_DECAL_ALWAYS | G_DECAL_SPECIAL;
constexpr uint32_t G_CULL_FRONT = 0x200, G_CULL_BACK = 0x400, G_FOG = 0x10000;
// The blender's fog color, as the first cycle's color in othermode low's top two bits.
constexpr uint32_t G_BL_CLR_FOG = 3;

// GX's cull modes and fog types.
constexpr uint32_t GX_CULL_FRONT = 1, GX_CULL_BACK = 2, GX_CULL_ALL = 3;
constexpr uint32_t GX_FOG_NONE = 0, GX_FOG_PERSP_LIN = 2;

constexpr uint32_t depth_flags = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;
constexpr uint32_t write_flags = SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE;

// GXSetZMode: a test that always passes, or none, which writes no depth either.
void set_depth(sl_material_desc& m, bool test, sl_alpha_compare compare, bool write) {
    m.flags &= ~depth_flags;
    m.depth_compare = SL_DEPTH_LEQUAL;
    if (!test)
        m.flags |= depth_flags;
    else if (compare == SL_ALPHA_COMPARE_ALWAYS)
        m.flags |= SL_MATERIAL_NO_DEPTH_TEST;
    else if (compare == SL_ALPHA_COMPARE_LESS)
        m.depth_compare = SL_DEPTH_LESS;
    else if (compare == SL_ALPHA_COMPARE_EQUAL)
        m.depth_compare = SL_DEPTH_EQUAL;
    else if (compare == SL_ALPHA_COMPARE_GEQUAL)
        m.depth_compare = SL_DEPTH_GEQUAL;
    if (!write)
        m.flags |= SL_MATERIAL_NO_DEPTH_WRITE;
}

// GXSetColorUpdate and GXSetAlphaUpdate.
void set_writes(sl_material_desc& m, bool color, bool alpha) {
    m.flags &= ~write_flags;
    if (!color)
        m.flags |= SL_MATERIAL_NO_COLOR_WRITE;
    if (!alpha)
        m.flags |= SL_MATERIAL_NO_ALPHA_WRITE;
}

// GXSetBlendMode with GX_BM_NONE, or GX_BM_BLEND with a factor and its inverse, for color and alpha alike.
void set_opaque(sl_material_desc& m) {
    m.blend = SL_BLEND_OPAQUE;
    m.blend_equation = sl_blend_equation{};
}
void set_blend(sl_material_desc& m, sl_blend_factor src, sl_blend_factor dst) {
    const auto s = static_cast<uint8_t>(src), d = static_cast<uint8_t>(dst), add = uint8_t{SL_BLEND_OP_ADD};
    m.blend = SL_BLEND_CUSTOM;
    m.blend_equation = sl_blend_equation{s, d, add, s, d, add};
}

// GXSetAlphaCompare with GX_AOP_AND.
void set_alpha_test(sl_combiner_desc& c, sl_alpha_compare comp0, uint8_t ref0, sl_alpha_compare comp1, uint8_t ref1) {
    // GEQUAL 0 passes every alpha, as ALWAYS does.
    const bool test0 = comp0 != SL_ALPHA_COMPARE_ALWAYS && ref0 != 0,
               test1 = comp1 != SL_ALPHA_COMPARE_ALWAYS && ref1 != 0;
    c.alpha_test = test0 || test1;
    c.alpha_op = SL_AOP_AND;
    c.alpha_comp[0] = static_cast<uint8_t>(test0 ? comp0 : SL_ALPHA_COMPARE_ALWAYS);
    c.alpha_ref[0] = test0 ? ref0 : 0;
    c.alpha_comp[1] = static_cast<uint8_t>(test1 ? comp1 : SL_ALPHA_COMPARE_ALWAYS);
    c.alpha_ref[1] = test1 ? ref1 : 0;
    if (!c.alpha_test)
        c.alpha_comp[0] = c.alpha_comp[1] = 0;
}

// The console's 1 << n as an int (slw), whose count is taken mod 64, giving 0 from 32.
int32_t shift_one(uint32_t n) {
    n &= 63;
    return n < 32 ? static_cast<int32_t>(1u << n) : 0;
}

// A fog register's A or C: the float's sign, exponent and top 11 mantissa bits.
float fog_register(float x) {
    uint32_t bits;
    std::memcpy(&bits, &x, sizeof bits);
    bits &= 0xFFFFF000u;
    std::memcpy(&x, &bits, sizeof x);
    return x;
}

// GXSetFog, each operation the single-precision one the console's object makes, in its order (sonar/legacy/fp.h).
void set_fog(sl_combiner_desc* combiner, sl_combiner_params* params, uint32_t type, float startz, float endz,
             float nearz, float farz, uint32_t color) {
    float a = 0.0f, b = 0.5f, c = 0.0f;
    if (farz != nearz && endz != startz) {
        const float depth = sl_fp_subs(farz, nearz), span = sl_fp_subs(endz, startz);
        const float product = sl_fp_muls(farz, nearz);
        b = sl_fp_divs(farz, depth);
        c = sl_fp_divs(startz, span);
        a = sl_fp_divs(product, sl_fp_muls(depth, span));
    }
    // B's mantissa, from 0.5 to 1, and exponent, unless B is not positive; the exponent wraps as an unsigned.
    uint32_t exponent = 0;
    while (b > 1.0) {
        b = sl_fp_muls(b, 0.5f);
        ++exponent;
    }
    while (b > 0.0f && b < 0.5) {
        b = sl_fp_muls(b, 2.0f);
        --exponent;
    }
    if (combiner)
        combiner->fog = type == GX_FOG_PERSP_LIN ? SL_FOG_LINEAR : SL_FOG_NONE;
    if (params) {
        params->fog_a = fog_register(sl_fp_divs(a, static_cast<float>(shift_one(exponent + 1))));
        params->fog_c = fog_register(c);
        // Below 2^24 from a mantissa. The runtime's conversion to unsigned (__cvt_fp2unsigned) gives 0 below 0 and
        // all ones for a NaN, of which GXSetFog keeps the register's 24 bits.
        const float magnitude = sl_fp_muls(8.388638e6f, b);
        params->fog_b_magnitude = magnitude > 0.0f        ? static_cast<uint32_t>(magnitude)
                                  : std::isnan(magnitude) ? 0xFFFFFFu
                                                          : 0u;
        params->fog_b_shift = static_cast<uint8_t>((exponent + 1) & 31);
        params->fog_color[0] = static_cast<uint8_t>(color >> 24);
        params->fog_color[1] = static_cast<uint8_t>(color >> 16);
        params->fog_color[2] = static_cast<uint8_t>(color >> 8);
    }
}

// guMtxXFM1F_dol3: the depth before the projection that it takes to z.
float unproject(const sl_emu64_projection& p, float z) {
    if (p.type == 0)
        return sl_fp_divs(-p.mtx[2][3], sl_fp_adds(z, p.mtx[2][2]));
    return sl_fp_divs(sl_fp_subs(z, p.mtx[2][3]), p.mtx[2][2]);
}

} // namespace

namespace sonar::emu64 {

void render_init(RenderState* state, sl_combiner_desc* combiner) {
    if (state) {
        sl_material_desc& m = state->material;
        // emu64_init2: GX_CULL_BACK, GX_BM_NONE, both writes, GX_LEQUAL with depth writes; emu64_init: no alpha
        // writes.
        m.cull = SL_CULL_FRONT;
        state->cull_all = 0;
        set_opaque(m);
        set_writes(m, true, false);
        set_depth(m, true, SL_ALPHA_COMPARE_LEQUAL, true);
    }
    if (combiner) {
        // emu64_init2: an alpha test of ALWAYS and ALWAYS, early depth, GX_ZT_DISABLE, GX_FOG_NONE without range
        // adjustment, GX_BM_NONE (no logic op) and no destination alpha; emu64_init: GX_PF_RGBA6_Z24, dithered.
        set_alpha_test(*combiner, SL_ALPHA_COMPARE_ALWAYS, 0, SL_ALPHA_COMPARE_ALWAYS, 0);
        combiner->early_depth = 0;
        combiner->depth_texture = SL_COMBINER_DEPTH_TEXTURE_OFF;
        combiner->depth_format = SL_COMBINER_DEPTH_Z8;
        combiner->fog = SL_FOG_NONE;
        combiner->fog_range = 0;
        combiner->write = SL_COMBINER_WRITE_VALUE;
        combiner->constant_alpha = 0;
        combiner->constant_alpha_value = 0;
        combiner->output = SL_COMBINER_OUTPUT_RGBA6_DITHER;
    }
}

void zmode(RenderState* state, uint32_t othermode_low, uint32_t geometry_mode) {
    if (!state)
        return;
    sl_material_desc& m = state->material;
    if (othermode_low & Z_CMP) {
        sl_alpha_compare compare = SL_ALPHA_COMPARE_LESS;
        if ((othermode_low & ZMODE_DEC) == ZMODE_DEC) {
            const uint32_t decal = geometry_mode & G_DECAL_ALWAYS;
            compare = decal == G_DECAL_LEQUAL   ? SL_ALPHA_COMPARE_LEQUAL
                      : decal == G_DECAL_GEQUAL ? SL_ALPHA_COMPARE_GEQUAL
                      : decal == G_DECAL_EQUAL  ? SL_ALPHA_COMPARE_EQUAL
                                                : SL_ALPHA_COMPARE_ALWAYS;
            // The special GEQUAL decal writes alpha alone, which the special LEQUAL one then blends by.
            const bool alpha_only = (geometry_mode & G_DECAL_SPECIAL) != 0 && decal == G_DECAL_GEQUAL;
            set_writes(m, !alpha_only, alpha_only);
        }
        set_depth(m, true, compare, (othermode_low & Z_UPD) != 0);
    } else if (othermode_low & Z_UPD) {
        set_depth(m, true, SL_ALPHA_COMPARE_ALWAYS, true);
    } else {
        set_depth(m, false, SL_ALPHA_COMPARE_ALWAYS, false);
    }
}

void blend_mode(RenderState* state, uint32_t othermode_low, uint32_t geometry_mode) {
    if (!state)
        return;
    sl_material_desc& m = state->material;
    const bool decal = (othermode_low & ZMODE_DEC) == ZMODE_DEC;
    const uint32_t decal_mode = geometry_mode & G_DECAL_ALL;
    if (decal && decal_mode == (G_DECAL_GEQUAL | G_DECAL_SPECIAL))
        set_opaque(m);
    else if (decal && decal_mode == G_DECAL_SPECIAL)
        set_blend(m, SL_BLEND_FACTOR_DST_ALPHA, SL_BLEND_FACTOR_INV_DST_ALPHA);
    else if ((othermode_low & (IM_RD | FORCE_BL)) == (IM_RD | FORCE_BL))
        set_blend(m, SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA);
    else
        set_opaque(m);
}

void alpha_compare(sl_combiner_desc* combiner, uint32_t othermode_low, uint8_t blend_alpha, uint8_t tex_edge_alpha) {
    if (!combiner)
        return;
    // Coverage times alpha, read as alpha, on an opaque or interpenetrating surface that clamps coverage.
    const bool gequal =
        (othermode_low & (AA_EN | CVG_X_ALPHA | ALPHA_CVG_SEL)) == (AA_EN | CVG_X_ALPHA | ALPHA_CVG_SEL) &&
        (othermode_low & (CVG_DST_SAVE | ZMODE_XLU)) == 0;
    const bool threshold = (othermode_low & G_AC_DITHER) == G_AC_THRESHOLD;
    set_alpha_test(*combiner, threshold ? SL_ALPHA_COMPARE_GEQUAL : SL_ALPHA_COMPARE_ALWAYS, blend_alpha,
                   gequal ? SL_ALPHA_COMPARE_GEQUAL : SL_ALPHA_COMPARE_ALWAYS, tex_edge_alpha);
    combiner->early_depth = 0;
}

void cullmode(RenderState* state, uint32_t geometry_mode) {
    if (!state)
        return;
    const uint32_t cull = (geometry_mode >> 8 & G_CULL_FRONT >> 8) | (geometry_mode >> 10 & G_CULL_BACK >> 10);
    state->cull_all = cull == GX_CULL_ALL;
    state->material.cull = cull == GX_CULL_BACK ? SL_CULL_FRONT : cull == GX_CULL_FRONT ? SL_CULL_BACK : SL_CULL_NONE;
}

int fog(sl_combiner_desc* combiner, sl_combiner_params* params, uint32_t othermode_low, uint32_t geometry_mode,
        int16_t zmult, int16_t zoffset, const sl_emu64_projection* projection, uint32_t color) {
    if (othermode_low >> 30 != G_BL_CLR_FOG || (geometry_mode & G_FOG) == 0 || zmult == 0) {
        set_fog(combiner, params, GX_FOG_NONE, 0.0f, 0.0f, 0.0f, 0.0f, color);
        return 0;
    }
    // gsSPFogPosition's range back from the factors, 0 to 1000 between the near and far planes; emu64 converts it as
    // unsigned, so a negative one becomes a large one.
    const int32_t min = 500 - zoffset * 500 / zmult;
    const int32_t max = 128000 / zmult + min;
    const float near_z = sl_fp_divs(sl_fp_subs(static_cast<float>(static_cast<uint32_t>(min)), 1000.0f), 1064.0f);
    const float far_z = sl_fp_divs(sl_fp_subs(static_cast<float>(static_cast<uint32_t>(max)), 1000.0f), 1016.0f);
    set_fog(combiner, params, GX_FOG_PERSP_LIN, -unproject(*projection, near_z), -unproject(*projection, far_z),
            projection->nearz, projection->farz, color);
    return 1;
}

} // namespace sonar::emu64
