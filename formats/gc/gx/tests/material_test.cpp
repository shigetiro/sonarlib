// SPDX-License-Identifier: GPL-3.0-or-later
// GX materials from register state (material.h): BP writes and their mask, the combiner registers and konst colors
// sharing their addresses, XF register writes, and decoding the combiner, indirect, fog, pixel-engine,
// texture-coordinate and lighting-channel state GX's own register-writing functions set. The BP writes are encoded as
// the SDK's GD library encodes them, the XF writes as GXSetTexCoordGen2 and GXSetChanCtrl do.
#include <sonar/fmt/gx/material.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>

extern "C" int sl_test_gx_material_c(void);

namespace {

uint32_t bp(uint32_t reg, uint32_t value) { return reg << 24 | value; }

// GD's TEV encodings: inputs from the least significant end, then bias, op, clamp, scale and the output register.
uint32_t tev_color(uint32_t stage, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t bias, uint32_t op,
                   uint32_t clamp, uint32_t scale, uint32_t out) {
    return bp(0xC0 + 2 * stage,
              d | c << 4 | b << 8 | a << 12 | bias << 16 | op << 18 | clamp << 19 | scale << 20 | out << 22);
}

uint32_t tev_alpha(uint32_t stage, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t bias, uint32_t op,
                   uint32_t clamp, uint32_t scale, uint32_t out, uint32_t ras_swap, uint32_t tex_swap) {
    return bp(0xC1 + 2 * stage, ras_swap | tex_swap << 2 | d << 4 | c << 7 | b << 10 | a << 13 | bias << 16 | op << 18 |
                                    clamp << 19 | scale << 20 | out << 22);
}

// GDSetTevOrder's, with the GPU's rasterized-color numbers: 0 color 0, 1 color 1, 5 bump alpha, 6 normalized, 7 zero.
uint32_t tev_order(uint32_t even_stage, uint32_t map0, uint32_t coord0, uint32_t enable0, uint32_t color0,
                   uint32_t map1, uint32_t coord1, uint32_t enable1, uint32_t color1) {
    return bp(0x28 + even_stage / 2, map0 | coord0 << 3 | enable0 << 6 | color0 << 7 | map1 << 12 | coord1 << 15 |
                                         enable1 << 18 | color1 << 19);
}

uint32_t gen_mode(uint32_t texgens, uint32_t channels, uint32_t stages, uint32_t hw_cull, uint32_t indirect) {
    return bp(0x00, texgens | channels << 4 | (stages - 1) << 10 | hw_cull << 14 | indirect << 16);
}

// GXSetTevIndirect's.
uint32_t tev_indirect(uint32_t stage, uint32_t ind_stage, uint32_t format, uint32_t bias, uint32_t matrix,
                      uint32_t wrap_s, uint32_t wrap_t, uint32_t add_prev, uint32_t utc_lod, uint32_t alpha) {
    return bp(0x10 + stage, ind_stage | format << 2 | bias << 4 | alpha << 7 | matrix << 9 | wrap_s << 13 |
                                wrap_t << 16 | utc_lod << 19 | add_prev << 20);
}

// GXSetIndTexMtx's three writes.
void ind_matrix(sl_gx_register_state& s, uint32_t id, const float (&offset)[2][3], int scale_exp) {
    const auto scale = static_cast<uint32_t>(scale_exp + 17);
    for (uint32_t col = 0; col < 3; ++col) {
        const uint32_t m0 = static_cast<uint32_t>(static_cast<int>(1024.0f * offset[0][col])) & 0x7FF;
        const uint32_t m1 = static_cast<uint32_t>(static_cast<int>(1024.0f * offset[1][col])) & 0x7FF;
        sl_gx_register_bp_write(&s, bp(0x06 + 3 * id + col, m0 | m1 << 11 | (scale >> (2 * col) & 3) << 22));
    }
}

// A float as GXSetFog writes it: sign, exponent and the top 11 mantissa bits.
uint32_t fog_float(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return (u >> 12 & 0x7FF) | (u >> 23 & 0xFF) << 11 | (u >> 31) << 19;
}

float truncated(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    u &= ~0xFFFu;
    std::memcpy(&f, &u, sizeof f);
    return f;
}

struct fog_written {
    float a, c;
    uint32_t b_magnitude, b_shift;
};

// GXSetFog's, with the projection in bit 20 as the later SDKs write it.
fog_written set_fog(sl_gx_register_state& s, uint32_t type, float startz, float endz, float nearz, float farz,
                    uint32_t r, uint32_t g, uint32_t b) {
    const float A = (farz * nearz) / ((farz - nearz) * (endz - startz));
    const float B = farz / (farz - nearz);
    const float C = startz / (endz - startz);
    float b_mant = B;
    int b_expn = 0;
    while (b_mant > 1.0f) {
        b_mant *= 0.5f;
        ++b_expn;
    }
    while (b_mant > 0.0f && b_mant < 0.5f) {
        b_mant *= 2.0f;
        --b_expn;
    }
    fog_written w{};
    w.a = A / static_cast<float>(1 << (b_expn + 1));
    w.c = C;
    w.b_magnitude = static_cast<uint32_t>(8.388638e6f * b_mant);
    w.b_shift = static_cast<uint32_t>(b_expn + 1);
    sl_gx_register_bp_write(&s, bp(0xEE, fog_float(w.a)));
    sl_gx_register_bp_write(&s, bp(0xEF, w.b_magnitude & 0xFFFFFF));
    sl_gx_register_bp_write(&s, bp(0xF0, w.b_shift & 0x1F));
    sl_gx_register_bp_write(&s, bp(0xF1, fog_float(w.c) | (type >> 3) << 20 | (type & 7) << 21));
    sl_gx_register_bp_write(&s, bp(0xF2, b | g << 8 | r << 16));
    return w;
}

// GXSetChanCtrl's: the diffuse function is dropped for specular attenuation, and the attenuation bits say not NONE
// and not SPEC.
uint32_t chan_ctrl(uint32_t enable, uint32_t amb_src, uint32_t mat_src, uint32_t light_mask, uint32_t diff_fn,
                   uint32_t attn_fn) {
    const uint32_t diffuse = attn_fn == SL_GX_AF_SPEC ? 0u : diff_fn;
    const uint32_t not_none = attn_fn != SL_GX_AF_NONE ? 1u : 0u;
    const uint32_t not_spec = attn_fn != SL_GX_AF_SPEC ? 1u : 0u;
    return mat_src | enable << 1 | (light_mask & 0xF) << 2 | amb_src << 6 | diffuse << 7 | not_none << 9 |
           not_spec << 10 | (light_mask >> 4 & 0xF) << 11;
}

// GXSetTexCoordGen2's generator word.
uint32_t texgen_info(uint32_t projected, uint32_t abc1, uint32_t type, uint32_t row, uint32_t emboss_source,
                     uint32_t emboss_light) {
    return projected << 1 | abc1 << 2 | type << 4 | row << 7 | emboss_source << 12 | emboss_light << 15;
}

void xf(sl_gx_register_state& s, uint32_t address, uint32_t value) {
    const unsigned char be[] = {static_cast<unsigned char>(value >> 24), static_cast<unsigned char>(value >> 16),
                                static_cast<unsigned char>(value >> 8), static_cast<unsigned char>(value)};
    sl_gx_register_xf_write(&s, address, be, 1);
}

sl_gx_register_state fresh() {
    sl_gx_register_state s;
    sl_gx_register_state_init(&s);
    return s;
}

sl_gx_material decode(const sl_gx_register_state& s) {
    sl_gx_material m;
    std::memset(&m, 0xCD, sizeof m);
    sl_gx_material_decode(&s, &m);
    return m;
}

bool same(const sl_gx_material& a, const sl_gx_material& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

} // namespace

TEST_CASE("gx material: the starting state is all zero, without a mask") {
    const sl_gx_register_state s = fresh();
    CHECK_EQ(s.bp[0xFE], 0xFFFFFFu);
    for (uint32_t r = 0; r < 0xFE; ++r)
        CHECK_EQ(s.bp[r], 0u);
    const sl_gx_material m = decode(s);
    CHECK_EQ(m.stage_count, 1);
    CHECK_EQ(m.stages[0].texmap, SL_GX_TEXMAP_NULL);
    CHECK_EQ(m.stages[0].channel, SL_GX_COLOR0A0);
    CHECK_EQ(m.cull, SL_GX_CULL_NONE);
    CHECK_EQ(m.blend_mode, SL_GX_BM_NONE);
    CHECK_EQ(m.alpha_comp0, SL_GX_NEVER);
}

TEST_CASE("gx material: a BP mask limits the next write, then clears") {
    sl_gx_register_state s = fresh();
    sl_gx_register_bp_write(&s, bp(0xF6, 0xABCDEF));
    sl_gx_register_bp_write(&s, bp(0xFE, 0x00000F));
    sl_gx_register_bp_write(&s, bp(0xF6, 0x123456));
    CHECK_EQ(s.bp[0xF6], 0xABCDE6u);
    CHECK_EQ(s.bp[0xFE], 0xFFFFFFu);
    sl_gx_register_bp_write(&s, bp(0xF6, 0x123456));
    CHECK_EQ(s.bp[0xF6], 0x123456u);

    // A mask is itself written through the mask before it, and a write to another register clears it.
    sl_gx_register_bp_write(&s, bp(0xFE, 0x0000FF));
    sl_gx_register_bp_write(&s, bp(0xFE, 0x00F0F0));
    CHECK_EQ(s.bp[0xFE], 0x0000F0u);
    sl_gx_register_bp_write(&s, bp(0x41, 0xFFFFFF));
    CHECK_EQ(s.bp[0x41], 0x0000F0u);
    CHECK_EQ(s.bp[0xFE], 0xFFFFFFu);
}

TEST_CASE("gx material: combiner registers and konst colors share their addresses") {
    sl_gx_register_state s = fresh();
    // GDSetTevColor(GX_TEVREG1, ...) and GDSetTevKColor(GX_KCOLOR1, ...) both write 0xE4 and 0xE5.
    sl_gx_register_bp_write(&s, bp(0xE4, 0x7FF << 12 | 0x400));          // red -1024, alpha -1
    sl_gx_register_bp_write(&s, bp(0xE5, 0x3FF << 12 | 0x010));          // green 1023, blue 16
    sl_gx_register_bp_write(&s, bp(0xE4, 1u << 23 | 0x0C << 12 | 0x0A)); // konst red 10, alpha 12
    sl_gx_register_bp_write(&s, bp(0xE5, 1u << 23 | 0xFF << 12 | 0x0B)); // konst green 255, blue 11
    CHECK_EQ(s.bp[0xE4], 1u << 23 | 0x0C << 12 | 0x0Au);

    sl_gx_material_params c;
    std::memset(&c, 0x55, sizeof c);
    sl_gx_material_params_decode(&s, &c);
    CHECK_EQ(c.tev[2][0], -1024);
    CHECK_EQ(c.tev[2][1], 1023);
    CHECK_EQ(c.tev[2][2], 16);
    CHECK_EQ(c.tev[2][3], -1);
    CHECK_EQ(c.konst[2][0], 10);
    CHECK_EQ(c.konst[2][1], 255);
    CHECK_EQ(c.konst[2][2], 11);
    CHECK_EQ(c.konst[2][3], 12);
    for (int i : {0, 1, 3}) {
        for (int ch = 0; ch < 4; ++ch) {
            CHECK_EQ(c.tev[i][ch], 0);
            CHECK_EQ(c.konst[i][ch], 0);
        }
    }

    // A masked write keeps the bits outside the mask from the register's last value, of either kind, and goes
    // where its type bit then says.
    sl_gx_register_bp_write(&s, bp(0xFE, 0x0007FF));
    sl_gx_register_bp_write(&s, bp(0xE6, 0x000123));
    sl_gx_register_bp_write(&s, bp(0xFE, 0x0007FF));
    sl_gx_register_bp_write(&s, bp(0xE4, 0x000005));
    sl_gx_material_params_decode(&s, &c);
    CHECK_EQ(c.tev[3][0], 0x123);
    CHECK_EQ(c.konst[2][0], 5);
    CHECK_EQ(c.konst[2][3], 12);
    CHECK_EQ(c.tev[2][0], -1024);
}

TEST_CASE("gx material: XF writes land in the registers, and skip XF memory") {
    sl_gx_register_state s = fresh();
    const unsigned char values[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x01, 0x02, 0x03, 0x04};
    sl_gx_register_xf_write(&s, 0x0FFF, values, 3);
    CHECK_EQ(s.xf[0], 0x55667788u);
    CHECK_EQ(s.xf[1], 0x01020304u);
    sl_gx_register_xf_write(&s, 0x1056, values, 3);
    CHECK_EQ(s.xf[86], 0x11223344u);
    CHECK_EQ(s.xf[87], 0x55667788u);
    CHECK_EQ(s.xf[2], 0u);
    sl_gx_register_xf_write(&s, 0xFFFFFFFF, values, 3); // no wrap to address 0
    sl_gx_register_xf_write(&s, 0x1000, nullptr, 2);
    CHECK_EQ(s.xf[0], 0x55667788u);
}

TEST_CASE("gx material: TEV stages decode as GX set them") {
    sl_gx_register_state s = fresh();
    const uint32_t writes[] = {
        gen_mode(2, 1, 4, 2, 1),
        // Stage 0, GX_MODULATE: TEXC times RASC, and TEXA times RASA.
        tev_color(0, SL_GX_CC_ZERO, SL_GX_CC_TEXC, SL_GX_CC_RASC, SL_GX_CC_ZERO, 0, 0, 1, 0, 0),
        tev_alpha(0, SL_GX_CA_ZERO, SL_GX_CA_TEXA, SL_GX_CA_RASA, SL_GX_CA_ZERO, 0, 0, 1, 0, 0, 1, 2),
        // Stage 1: subtract with a bias and a scale, unclamped, into REG2.
        tev_color(1, SL_GX_CC_C0, SL_GX_CC_A1, SL_GX_CC_HALF, SL_GX_CC_KONST, 2, 1, 0, 3, 3),
        tev_alpha(1, SL_GX_CA_A0, SL_GX_CA_KONST, SL_GX_CA_APREV, SL_GX_CA_A2, 1, 1, 0, 1, 2, 3, 0),
        // Stage 3: GX_TEV_COMP_GR16_EQ in color, GX_TEV_COMP_A8_GT in alpha.
        tev_color(3, SL_GX_CC_TEXC, SL_GX_CC_CPREV, SL_GX_CC_ONE, SL_GX_CC_ZERO, 3, 1, 1, 1, 1),
        tev_alpha(3, SL_GX_CA_TEXA, SL_GX_CA_APREV, SL_GX_CA_ZERO, SL_GX_CA_RASA, 3, 0, 1, 3, 1, 0, 0),
        // Stages 0 and 1: map 3 by coordinate 1 with color 0; no texture, coordinate 2, bump alpha.
        tev_order(0, 3, 1, 1, 0, 3, 2, 0, 5),
        // Stages 2 and 3: map 7 by coordinate 7 with zero; map 0 by coordinate 0 with a reserved color.
        tev_order(2, 7, 7, 1, 7, 0, 0, 1, 3),
        // GDSetTevKonstantSel for stages 0 and 1, then GDSetTevSwapModeTable for table 0 (A, B, G, R): the masks
        // keep each other's fields.
        bp(0xFE, 0xFFFFF0),
        bp(0xF6, SL_GX_KCSEL_K0_R << 4 | SL_GX_KCSEL_K1_A << 9 | SL_GX_KCSEL_3_8 << 14 | SL_GX_KCSEL_K3_G << 19),
        bp(0xFE, 0x00000F),
        bp(0xF6, 3 | 2 << 2),
        bp(0xFE, 0x00000F),
        bp(0xF7, 1 | 0 << 2),
        // Stage 3's konst selection, and table 3 (B, R, A, G).
        bp(0xF7, SL_GX_KCSEL_K2 << 14 | SL_GX_KCSEL_K0_B << 19 | 1),
        bp(0xFC, 2 | 0 << 2),
        bp(0xFD, 3 | 1 << 2),
    };
    for (uint32_t w : writes)
        sl_gx_register_bp_write(&s, w);

    const sl_gx_material m = decode(s);
    CHECK_EQ(m.stage_count, 4);
    CHECK_EQ(m.texgen_count, 2);
    CHECK_EQ(m.channel_count, 1);
    CHECK_EQ(m.indirect_count, 1);
    CHECK_EQ(m.cull, SL_GX_CULL_FRONT); // the GPU's 2

    const sl_gx_tev_stage& s0 = m.stages[0];
    CHECK_EQ(s0.color.a, SL_GX_CC_ZERO);
    CHECK_EQ(s0.color.b, SL_GX_CC_TEXC);
    CHECK_EQ(s0.color.c, SL_GX_CC_RASC);
    CHECK_EQ(s0.color.d, SL_GX_CC_ZERO);
    CHECK_EQ(s0.color.op, SL_GX_TEV_ADD);
    CHECK_EQ(s0.color.clamp, 1);
    CHECK_EQ(s0.color.dest, SL_GX_TEVPREV);
    CHECK_EQ(s0.alpha.b, SL_GX_CA_TEXA);
    CHECK_EQ(s0.alpha.c, SL_GX_CA_RASA);
    CHECK_EQ(s0.ras_swap, 1);
    CHECK_EQ(s0.tex_swap, 2);
    CHECK_EQ(s0.texmap, 3);
    CHECK_EQ(s0.texcoord, 1);
    CHECK_EQ(s0.channel, SL_GX_COLOR0A0);
    CHECK_EQ(s0.konst_color, SL_GX_KCSEL_K0_R);
    CHECK_EQ(s0.konst_alpha, SL_GX_KCSEL_K1_A);

    const sl_gx_tev_stage& s1 = m.stages[1];
    CHECK_EQ(s1.color.a, SL_GX_CC_C0);
    CHECK_EQ(s1.color.b, SL_GX_CC_A1);
    CHECK_EQ(s1.color.c, SL_GX_CC_HALF);
    CHECK_EQ(s1.color.d, SL_GX_CC_KONST);
    CHECK_EQ(s1.color.op, SL_GX_TEV_SUB);
    CHECK_EQ(s1.color.bias, SL_GX_TB_SUBHALF);
    CHECK_EQ(s1.color.scale, SL_GX_CS_DIVIDE_2);
    CHECK_EQ(s1.color.clamp, 0);
    CHECK_EQ(s1.color.dest, SL_GX_TEVREG2);
    CHECK_EQ(s1.alpha.a, SL_GX_CA_A0);
    CHECK_EQ(s1.alpha.b, SL_GX_CA_KONST);
    CHECK_EQ(s1.alpha.c, SL_GX_CA_APREV);
    CHECK_EQ(s1.alpha.d, SL_GX_CA_A2);
    CHECK_EQ(s1.alpha.bias, SL_GX_TB_ADDHALF);
    CHECK_EQ(s1.alpha.scale, SL_GX_CS_SCALE_2);
    CHECK_EQ(s1.alpha.dest, SL_GX_TEVREG1);
    CHECK_EQ(s1.ras_swap, 3);
    CHECK_EQ(s1.texmap, SL_GX_TEXMAP_NULL);
    CHECK_EQ(s1.texcoord, 2);
    CHECK_EQ(s1.channel, SL_GX_ALPHA_BUMP);
    CHECK_EQ(s1.konst_color, SL_GX_KCSEL_3_8);
    CHECK_EQ(s1.konst_alpha, SL_GX_KCSEL_K3_G);

    CHECK_EQ(m.stages[2].texmap, 7);
    CHECK_EQ(m.stages[2].texcoord, 7);
    CHECK_EQ(m.stages[2].channel, SL_GX_COLOR_ZERO);
    CHECK_EQ(m.stages[2].color.d, SL_GX_CC_CPREV);

    const sl_gx_tev_stage& s3 = m.stages[3];
    CHECK_EQ(s3.color.op, SL_GX_TEV_COMP_GR16_EQ);
    CHECK_EQ(s3.color.bias, 0);
    CHECK_EQ(s3.color.scale, 0);
    CHECK_EQ(s3.color.dest, SL_GX_TEVREG0);
    CHECK_EQ(s3.alpha.op, SL_GX_TEV_COMP_RGB8_GT);
    CHECK_EQ(s3.alpha.d, SL_GX_CA_RASA);
    CHECK_EQ(s3.texmap, 0);
    CHECK_EQ(s3.channel, SL_GX_COLOR_ZERO);
    CHECK_EQ(s3.konst_color, SL_GX_KCSEL_K2);
    CHECK_EQ(s3.konst_alpha, SL_GX_KCSEL_K0_B);

    const uint8_t swap0[4] = {3, 2, 1, 0}, swap1[4] = {0, 0, 0, 0}, swap3[4] = {2, 0, 3, 1};
    CHECK(std::memcmp(m.swap[0], swap0, 4) == 0);
    CHECK(std::memcmp(m.swap[1], swap1, 4) == 0);
    CHECK(std::memcmp(m.swap[3], swap3, 4) == 0);
}

TEST_CASE("gx material: stages past the count do not tell materials apart") {
    sl_gx_register_state a = fresh();
    sl_gx_register_bp_write(&a, gen_mode(0, 0, 2, 0, 0));
    sl_gx_register_state b = a;
    sl_gx_register_bp_write(&b, tev_color(2, 1, 2, 3, 4, 0, 1, 1, 0, 1));
    sl_gx_register_bp_write(&b, tev_order(2, 1, 1, 1, 1, 2, 2, 1, 1));
    sl_gx_register_bp_write(&b, bp(0xF7, 0xFFFFF0));
    const sl_gx_material ma = decode(a), mb = decode(b);
    CHECK(same(ma, mb));
    const sl_gx_tev_stage zero{};
    CHECK(std::memcmp(&mb.stages[2], &zero, sizeof zero) == 0);

    sl_gx_register_bp_write(&b, gen_mode(0, 0, 3, 0, 0));
    const sl_gx_material mc = decode(b);
    CHECK(!same(ma, mc));
    CHECK_EQ(mc.stages[2].color.dest, SL_GX_TEVREG0);
    CHECK_EQ(mc.stages[2].konst_color, 0x1F);
}

TEST_CASE("gx material: the pixel engine's state decodes") {
    sl_gx_register_state s = fresh();
    const uint32_t writes[] = {
        gen_mode(8, 2, 16, 3, 4) | 1u << 19,
        // GDSetAlphaCompare(GX_GEQUAL, 0x40, GX_AOP_XOR, GX_LESS, 0xC0)
        bp(0xF3, 0x40 | 0xC0 << 8 | SL_GX_GEQUAL << 16 | SL_GX_LESS << 19 | SL_GX_AOP_XOR << 22),
        // Blend on, dither, color written, alpha not: source alpha over inverse source alpha.
        bp(0x41, 1 | 1 << 2 | 1 << 3 | SL_GX_BL_INVSRCALPHA << 5 | SL_GX_BL_SRCALPHA << 8 | SL_GX_LO_NOR << 12),
        bp(0x42, 0x80 | 1 << 8),
        bp(0x40, 1 | SL_GX_LEQUAL << 1),
        bp(0x43, SL_GX_PF_RGB565_Z16 | 2 << 3 | 1 << 6),
        bp(0xF4, 0xABCDEF),
        bp(0xF5, SL_GX_ZTF_Z16 | SL_GX_ZT_ADD << 2),
    };
    for (uint32_t w : writes)
        sl_gx_register_bp_write(&s, w);
    sl_gx_material m = decode(s);
    CHECK_EQ(m.stage_count, 16);
    CHECK_EQ(m.texgen_count, 8);
    CHECK_EQ(m.channel_count, 2);
    CHECK_EQ(m.indirect_count, 4);
    CHECK_EQ(m.cull, SL_GX_CULL_ALL);
    CHECK_EQ(m.depth_freeze, 1);
    CHECK_EQ(m.alpha_ref0, 0x40);
    CHECK_EQ(m.alpha_ref1, 0xC0);
    CHECK_EQ(m.alpha_comp0, SL_GX_GEQUAL);
    CHECK_EQ(m.alpha_comp1, SL_GX_LESS);
    CHECK_EQ(m.alpha_op, SL_GX_AOP_XOR);
    CHECK_EQ(m.blend_mode, SL_GX_BM_BLEND);
    CHECK_EQ(m.blend_src, SL_GX_BL_SRCALPHA);
    CHECK_EQ(m.blend_dst, SL_GX_BL_INVSRCALPHA);
    CHECK_EQ(m.logic_op, SL_GX_LO_NOR);
    CHECK_EQ(m.dither, 1);
    CHECK_EQ(m.color_write, 1);
    CHECK_EQ(m.alpha_write, 0);
    CHECK_EQ(m.dst_alpha, 0x80);
    CHECK_EQ(m.dst_alpha_enable, 1);
    CHECK_EQ(m.depth_test, 1);
    CHECK_EQ(m.depth_func, SL_GX_LEQUAL);
    CHECK_EQ(m.depth_write, 0);
    CHECK_EQ(m.pixel_format, SL_GX_PF_RGB565_Z16);
    CHECK_EQ(m.depth_format, 2);
    CHECK_EQ(m.early_depth, 1);
    CHECK_EQ(m.ztex_bias, 0xABCDEFu);
    CHECK_EQ(m.ztex_format, SL_GX_ZTF_Z16);
    CHECK_EQ(m.ztex_op, SL_GX_ZT_ADD);

    // Blending wins over the logic operation; subtracting is blending's.
    sl_gx_register_bp_write(&s, bp(0x41, 1 | 1 << 1 | 1 << 4));
    m = decode(s);
    CHECK_EQ(m.blend_mode, SL_GX_BM_BLEND);
    CHECK_EQ(m.alpha_write, 1);
    sl_gx_register_bp_write(&s, bp(0x41, 1 | 1 << 1 | 1 << 11));
    CHECK_EQ(decode(s).blend_mode, SL_GX_BM_SUBTRACT);
    sl_gx_register_bp_write(&s, bp(0x41, 1 << 1 | 1 << 11 | SL_GX_LO_INVCOPY << 12));
    m = decode(s);
    CHECK_EQ(m.blend_mode, SL_GX_BM_LOGIC);
    CHECK_EQ(m.logic_op, SL_GX_LO_INVCOPY);
    sl_gx_register_bp_write(&s, bp(0x00, 1 << 14));
    CHECK_EQ(decode(s).cull, SL_GX_CULL_BACK); // the GPU's 1
}

TEST_CASE("gx material: texture coordinate generators decode as GX set them") {
    sl_gx_register_state s = fresh();
    xf(s, 0x103F, 5);
    xf(s, 0x1012, 1);
    // GX_TG_MTX3x4 of GX_TG_POS, normalized, through GX_PTTEXMTX3 (73).
    xf(s, 0x1040, texgen_info(1, 1, SL_GX_TEXGEN_REGULAR, SL_GX_ROW_POSITION, 0, 0));
    xf(s, 0x1050, (73 - 64) | 1u << 8);
    // GX_TG_MTX2x4 of GX_TG_TEX7, through GX_PTIDENTITY (125).
    xf(s, 0x1041, texgen_info(0, 0, SL_GX_TEXGEN_REGULAR, SL_GX_ROW_TEX0 + 7, 0, 0));
    xf(s, 0x1051, 125 - 64);
    // GX_TG_BUMP5 of GX_TG_TEXCOORD1: the row is left at the first texture coordinate.
    xf(s, 0x1042, texgen_info(0, 0, SL_GX_TEXGEN_EMBOSS, SL_GX_ROW_TEX0, 1, 5));
    // GX_TG_SRTG of GX_TG_COLOR1.
    xf(s, 0x1043, texgen_info(0, 0, SL_GX_TEXGEN_COLOR1, SL_GX_ROW_COLORS, 0, 0));
    // The fifth generator's fields at their widest; the sixth is past the count.
    xf(s, 0x1044, 0xFFFFFFFF);
    xf(s, 0x1054, 0xFFFFFFFF);
    xf(s, 0x1045, texgen_info(1, 1, 1, 9, 0, 0));
    xf(s, 0x1055, 7);

    const sl_gx_material m = decode(s);
    CHECK_EQ(m.xf_texgen_count, 5);
    CHECK_EQ(m.dual_texture, 1);
    CHECK_EQ(m.reserved[0] | m.reserved[1] | m.reserved[2], 0);
    const sl_gx_texgen* t = m.texgens;
    CHECK_EQ(t[0].type, SL_GX_TEXGEN_REGULAR);
    CHECK_EQ(t[0].projected, 1);
    CHECK_EQ(t[0].abc1, 1);
    CHECK_EQ(t[0].row, SL_GX_ROW_POSITION);
    CHECK_EQ(t[0].post_matrix, 9);
    CHECK_EQ(t[0].post_normalize, 1);
    CHECK_EQ(t[1].projected, 0);
    CHECK_EQ(t[1].abc1, 0);
    CHECK_EQ(t[1].row, SL_GX_ROW_TEX0 + 7);
    CHECK_EQ(t[1].post_matrix, 61);
    CHECK_EQ(t[1].post_normalize, 0);
    CHECK_EQ(t[2].type, SL_GX_TEXGEN_EMBOSS);
    CHECK_EQ(t[2].emboss_source, 1);
    CHECK_EQ(t[2].emboss_light, 5);
    CHECK_EQ(t[3].type, SL_GX_TEXGEN_COLOR1);
    CHECK_EQ(t[3].row, SL_GX_ROW_COLORS);
    CHECK_EQ(t[4].type, 7);
    CHECK_EQ(t[4].row, 31);
    CHECK_EQ(t[4].emboss_source, 7);
    CHECK_EQ(t[4].emboss_light, 7);
    CHECK_EQ(t[4].post_matrix, 63);
    CHECK_EQ(t[4].post_normalize, 1);
    const sl_gx_texgen zero{};
    for (int i = 5; i < 8; ++i)
        CHECK(std::memcmp(&t[i], &zero, sizeof zero) == 0);

    // A count past eight decodes the eight there are.
    xf(s, 0x103F, 0xFFFFFFFF);
    xf(s, 0x1047, texgen_info(0, 1, 0, 3, 0, 0));
    const sl_gx_material all = decode(s);
    CHECK_EQ(all.xf_texgen_count, 15);
    CHECK_EQ(all.texgens[5].row, 9);
    CHECK_EQ(all.texgens[7].row, SL_GX_ROW_BINORMAL);
    CHECK_EQ(all.texgens[7].abc1, 1);
}

TEST_CASE("gx material: lighting channels decode as GX set them") {
    sl_gx_register_state s = fresh();
    xf(s, 0x1009, 2);
    // GXSetChanCtrl(GX_COLOR0A0, ...) writes the color and the alpha control.
    const uint32_t lit = chan_ctrl(1, SL_GX_SRC_VTX, SL_GX_SRC_REG, 0x81, SL_GX_DF_CLAMP, SL_GX_AF_SPOT);
    xf(s, 0x100E, lit);
    xf(s, 0x1010, lit);
    xf(s, 0x100F, chan_ctrl(1, SL_GX_SRC_REG, SL_GX_SRC_VTX, 0x7E, SL_GX_DF_SIGN, SL_GX_AF_SPEC));
    xf(s, 0x1011, chan_ctrl(0, SL_GX_SRC_REG, SL_GX_SRC_VTX, 0, SL_GX_DF_SIGN, SL_GX_AF_NONE));

    sl_gx_material m = decode(s);
    CHECK_EQ(m.xf_channel_count, 2);
    const sl_gx_channel_ctrl* c = m.channels;
    CHECK_EQ(c[0].lighting, 1);
    CHECK_EQ(c[0].ambient_src, SL_GX_SRC_VTX);
    CHECK_EQ(c[0].material_src, SL_GX_SRC_REG);
    CHECK_EQ(c[0].lights, 0x81);
    CHECK_EQ(c[0].diffuse, SL_GX_DF_CLAMP);
    CHECK_EQ(c[0].attenuation, SL_GX_AF_SPOT);
    CHECK(std::memcmp(&c[0], &c[2], sizeof c[0]) == 0);
    CHECK_EQ(c[1].ambient_src, SL_GX_SRC_REG);
    CHECK_EQ(c[1].material_src, SL_GX_SRC_VTX);
    CHECK_EQ(c[1].lights, 0x7E);
    CHECK_EQ(c[1].diffuse, SL_GX_DF_NONE);
    CHECK_EQ(c[1].attenuation, SL_GX_AF_SPEC);
    CHECK_EQ(c[3].lighting, 0);
    CHECK_EQ(c[3].material_src, SL_GX_SRC_VTX);
    CHECK_EQ(c[3].diffuse, SL_GX_DF_SIGN);
    CHECK_EQ(c[3].attenuation, SL_GX_AF_NONE);

    // The GPU's fourth attenuation setting, both bits clear, attenuates as NONE; a diffuse of 3 is kept.
    xf(s, 0x1011, 3u << 7 | 1u << 9 | 1u << 10);
    CHECK_EQ(decode(s).channels[3].attenuation, SL_GX_AF_SPOT);
    xf(s, 0x1011, 3u << 7);
    m = decode(s);
    CHECK_EQ(m.channels[3].attenuation, SL_GX_AF_NONE);
    CHECK_EQ(m.channels[3].diffuse, 3);

    // One channel: the second color and alpha are past the count.
    xf(s, 0x1009, 1);
    m = decode(s);
    const sl_gx_channel_ctrl zero{};
    CHECK(std::memcmp(&m.channels[1], &zero, sizeof zero) == 0);
    CHECK(std::memcmp(&m.channels[3], &zero, sizeof zero) == 0);
    CHECK_EQ(m.channels[2].lights, 0x81);
    xf(s, 0x1009, 0);
    m = decode(s);
    CHECK(std::memcmp(&m.channels[0], &zero, sizeof zero) == 0);
    CHECK(std::memcmp(&m.channels[2], &zero, sizeof zero) == 0);
    xf(s, 0x1009, 3);
    CHECK_EQ(decode(s).xf_channel_count, 3);
}

TEST_CASE("gx material: ambient and material colors decode as RGBA8") {
    sl_gx_register_state s = fresh();
    xf(s, 0x100A, 0x11223344);
    xf(s, 0x100B, 0x55667788);
    xf(s, 0x100C, 0x99AABBCC);
    xf(s, 0x100D, 0xDDEEFF01);
    sl_gx_material_params c;
    std::memset(&c, 0xCD, sizeof c);
    sl_gx_material_params_decode(&s, &c);
    const uint8_t ambient[2][4] = {{0x11, 0x22, 0x33, 0x44}, {0x55, 0x66, 0x77, 0x88}};
    const uint8_t material[2][4] = {{0x99, 0xAA, 0xBB, 0xCC}, {0xDD, 0xEE, 0xFF, 0x01}};
    CHECK(std::memcmp(c.ambient, ambient, sizeof ambient) == 0);
    CHECK(std::memcmp(c.material, material, sizeof material) == 0);
    CHECK_EQ(c.tev[0][0], 0);
}

TEST_CASE("gx material: indirect stages decode as GX set them") {
    sl_gx_register_state s = fresh();
    const uint32_t writes[] = {
        gen_mode(2, 1, 3, 0, 3),
        // GXSetIndTexOrder for the four stages, the last past the count, then GXSetIndTexCoordScale.
        bp(0x27, 3 | 1 << 3 | 7 << 6 | 6 << 9 | 2 << 12 | 0 << 15 | 5 << 18 | 4 << 21),
        bp(0x25, SL_GX_ITS_2 | SL_GX_ITS_4 << 4 | SL_GX_ITS_256 << 8 | 15 << 12),
        bp(0x26, SL_GX_ITS_8 | SL_GX_ITS_1 << 4 | SL_GX_ITS_16 << 8 | SL_GX_ITS_32 << 12),
        // GXSetTevIndBumpST(0, GX_INDTEXSTAGE1, GX_ITM_1): stages 0 to 2.
        tev_indirect(0, 1, SL_GX_ITF_8, SL_GX_ITB_ST, SL_GX_ITM_S1, SL_GX_ITW_0, SL_GX_ITW_0, 0, 0, SL_GX_ITBA_OFF),
        tev_indirect(1, 1, SL_GX_ITF_8, SL_GX_ITB_ST, SL_GX_ITM_T1, SL_GX_ITW_0, SL_GX_ITW_0, 1, 0, SL_GX_ITBA_OFF),
        tev_indirect(2, 0, SL_GX_ITF_3, SL_GX_ITB_STU, SL_GX_ITM_2, SL_GX_ITW_16, SL_GX_ITW_256, 1, 1, SL_GX_ITBA_U),
        // Past the stage count.
        tev_indirect(3, 2, SL_GX_ITF_5, SL_GX_ITB_U, SL_GX_ITM_0, SL_GX_ITW_64, SL_GX_ITW_32, 1, 1, SL_GX_ITBA_T),
    };
    for (uint32_t w : writes)
        sl_gx_register_bp_write(&s, w);

    sl_gx_material m = decode(s);
    CHECK_EQ(m.indirect_count, 3);
    const sl_gx_ind_stage* ind = m.ind_stages;
    CHECK_EQ(ind[0].texmap, 3);
    CHECK_EQ(ind[0].texcoord, 1);
    CHECK_EQ(ind[0].scale_s, SL_GX_ITS_2);
    CHECK_EQ(ind[0].scale_t, SL_GX_ITS_4);
    CHECK_EQ(ind[1].texmap, 7);
    CHECK_EQ(ind[1].texcoord, 6);
    CHECK_EQ(ind[1].scale_s, SL_GX_ITS_256);
    CHECK_EQ(ind[1].scale_t, 15);
    CHECK_EQ(ind[2].texmap, 2);
    CHECK_EQ(ind[2].texcoord, 0);
    CHECK_EQ(ind[2].scale_s, SL_GX_ITS_8);
    CHECK_EQ(ind[2].scale_t, SL_GX_ITS_1);
    const sl_gx_ind_stage no_stage{};
    CHECK(std::memcmp(&ind[3], &no_stage, sizeof no_stage) == 0);

    const sl_gx_tev_indirect* t0 = &m.stages[0].indirect;
    CHECK_EQ(t0->ind_stage, 1);
    CHECK_EQ(t0->format, SL_GX_ITF_8);
    CHECK_EQ(t0->bias, SL_GX_ITB_ST);
    CHECK_EQ(t0->matrix, SL_GX_ITM_S1);
    CHECK_EQ(t0->wrap_s, SL_GX_ITW_0);
    CHECK_EQ(t0->wrap_t, SL_GX_ITW_0);
    CHECK_EQ(t0->add_prev, 0);
    CHECK_EQ(m.stages[1].indirect.matrix, SL_GX_ITM_T1);
    CHECK_EQ(m.stages[1].indirect.add_prev, 1);
    CHECK_EQ(m.stages[1].indirect.utc_lod, 0);
    const sl_gx_tev_indirect* t2 = &m.stages[2].indirect;
    CHECK_EQ(t2->ind_stage, 0);
    CHECK_EQ(t2->format, SL_GX_ITF_3);
    CHECK_EQ(t2->bias, SL_GX_ITB_STU);
    CHECK_EQ(t2->bump_alpha, SL_GX_ITBA_U);
    CHECK_EQ(t2->matrix, SL_GX_ITM_2);
    CHECK_EQ(t2->wrap_s, SL_GX_ITW_16);
    CHECK_EQ(t2->wrap_t, SL_GX_ITW_256);
    CHECK_EQ(t2->add_prev, 1);
    CHECK_EQ(t2->utc_lod, 1);
    const sl_gx_tev_indirect no_lookup{};
    CHECK(std::memcmp(&m.stages[3].indirect, &no_lookup, sizeof no_lookup) == 0);

    // All four stages, and every field at its widest.
    sl_gx_register_bp_write(&s, gen_mode(2, 1, 4, 0, 7));
    sl_gx_register_bp_write(&s, bp(0x13, 0xFFFFFF));
    m = decode(s);
    CHECK_EQ(m.indirect_count, 7);
    CHECK_EQ(m.ind_stages[3].texmap, 5);
    CHECK_EQ(m.ind_stages[3].texcoord, 4);
    CHECK_EQ(m.ind_stages[3].scale_s, SL_GX_ITS_16);
    CHECK_EQ(m.ind_stages[3].scale_t, SL_GX_ITS_32);
    const sl_gx_tev_indirect* t3 = &m.stages[3].indirect;
    CHECK_EQ(t3->ind_stage, 3);
    CHECK_EQ(t3->format, 3);
    CHECK_EQ(t3->bias, 7);
    CHECK_EQ(t3->bump_alpha, 3);
    CHECK_EQ(t3->matrix, 15);
    CHECK_EQ(t3->wrap_s, 7);
    CHECK_EQ(t3->wrap_t, 7);
    CHECK_EQ(t3->utc_lod, 1);
    CHECK_EQ(t3->add_prev, 1);
}

TEST_CASE("gx material: indirect matrices decode with their scales") {
    sl_gx_register_state s = fresh();
    const float m0[2][3] = {{0.5f, -0.25f, 1023.0f / 1024}, {-1.0f, 0.0f, 0.125f}};
    const float m2[2][3] = {{-0.5f, 1.0f / 1024, 0.0f}, {0.75f, -1.0f / 1024, -0.375f}};
    ind_matrix(s, 0, m0, -3);
    ind_matrix(s, 1, m2, 14);
    ind_matrix(s, 2, m2, -17);
    sl_gx_material_params p;
    std::memset(&p, 0xCD, sizeof p);
    sl_gx_material_params_decode(&s, &p);
    const int16_t e0[2][3] = {{512, -256, 1023}, {-1024, 0, 128}};
    const int16_t e2[2][3] = {{-512, 1, 0}, {768, -1, -384}};
    CHECK(std::memcmp(p.ind_matrix[0], e0, sizeof e0) == 0);
    CHECK(std::memcmp(p.ind_matrix[1], e2, sizeof e2) == 0);
    CHECK(std::memcmp(p.ind_matrix[2], e2, sizeof e2) == 0);
    CHECK_EQ(p.ind_scale_exp[0], -3);
    CHECK_EQ(p.ind_scale_exp[1], 14);
    CHECK_EQ(p.ind_scale_exp[2], -17);
    CHECK_EQ(p.reserved[0] | p.reserved[1] | p.reserved[2], 0);

    // The GPU reads five bits of the exponent: GX's 6-bit field loses its top bit.
    sl_gx_register_bp_write(&s, bp(0x0E, 3u << 22));
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.ind_scale_exp[2], 16 - 17);
    CHECK_EQ(p.ind_matrix[2][0][2], 0);
}

TEST_CASE("gx material: coordinate scales decode as the texels each coordinate spans") {
    sl_gx_register_state s = fresh();
    // The scale minus one in bits 0 to 15; the bias, wrap and offset bits above it are not the size.
    sl_gx_register_bp_write(&s, bp(0x30, 63 | 0xFu << 16));
    sl_gx_register_bp_write(&s, bp(0x31, 31));
    sl_gx_register_bp_write(&s, bp(0x3F, 0xFFFF));
    sl_gx_material_params p;
    std::memset(&p, 0xCD, sizeof p);
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.texcoord_size[0][0], 64u);
    CHECK_EQ(p.texcoord_size[0][1], 32u);
    CHECK_EQ(p.texcoord_size[3][0], 1u);
    CHECK_EQ(p.texcoord_size[7][1], 65536u);
}

TEST_CASE("gx material: line width, point size and their coordinate offsets decode as GX sets them") {
    sl_gx_register_state s = fresh();
    sl_gx_material_params p;
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.line_width, 0);
    CHECK_EQ(p.point_texcoords, 0);
    // GXSetLineWidth(18, GX_TO_EIGHTH) and GXSetPointSize(255, GX_TO_ONE), with the aspect-ratio bit; 0x22
    // writes both, as GX keeps them in one register.
    sl_gx_register_bp_write(&s, bp(0x22, 18 | 255u << 8 | 2u << 16 | 5u << 19 | 1u << 22));
    // GXEnableTexOffsets: coordinates 1 take the line's offset, 2 and 7 the point's, 4 both. The odd registers
    // are T's, whose bits 18 and 19 mean nothing.
    sl_gx_register_bp_write(&s, bp(0x32, 1u << 18 | 15));
    sl_gx_register_bp_write(&s, bp(0x34, 1u << 19));
    sl_gx_register_bp_write(&s, bp(0x38, 3u << 18));
    sl_gx_register_bp_write(&s, bp(0x3E, 1u << 19));
    sl_gx_register_bp_write(&s, bp(0x33, 3u << 18));
    std::memset(&p, 0xCD, sizeof p);
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.line_width, 18);
    CHECK_EQ(p.point_size, 255);
    CHECK_EQ(p.line_tex_offset, SL_GX_TO_EIGHTH);
    CHECK_EQ(p.point_tex_offset, SL_GX_TO_ONE);
    CHECK_EQ(p.line_aspect, 1);
    CHECK_EQ(p.line_texcoords, 0x12);
    CHECK_EQ(p.point_texcoords, 0x94);
    CHECK_EQ(p.reserved2, 0);
    CHECK_EQ(p.texcoord_size[1][0], 16u);
}

TEST_CASE("gx material: fog decodes as GXSetFog and GXSetFogRangeAdj set it") {
    sl_gx_register_state s = fresh();
    const fog_written w = set_fog(s, SL_GX_FOG_PERSP_EXP2, 10.0f, 300.0f, 0.5f, 1000.0f, 0x12, 0x34, 0x56);
    // GXSetFogRangeAdj(GX_TRUE, 320, table)
    const uint16_t k[10] = {0x100, 0x123, 0x456, 0x789, 0xABC, 0xDEF, 0xFFF, 0x001, 0x800, 0x7FF};
    for (uint32_t i = 0; i < 10; i += 2)
        sl_gx_register_bp_write(&s, bp(0xE9 + i / 2, k[i] | uint32_t{k[i + 1]} << 12));
    sl_gx_register_bp_write(&s, bp(0xE8, (320 + 342) | 1 << 10));

    sl_gx_material m = decode(s);
    CHECK_EQ(m.fog_type, SL_GX_FOG_PERSP_EXP2);
    CHECK_EQ(m.fog_range, 1);
    sl_gx_material_params p;
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.fog_a, truncated(w.a));
    CHECK_EQ(p.fog_c, truncated(w.c));
    CHECK(p.fog_a > 0.0f && p.fog_c > 0.0f);
    CHECK_EQ(p.fog_b_magnitude, w.b_magnitude);
    CHECK_EQ(p.fog_b_shift, w.b_shift);
    // B is the far plane over the planes' distance.
    const double b = std::ldexp(static_cast<double>(p.fog_b_magnitude) / 8388638.0, p.fog_b_shift - 1);
    CHECK(std::fabs(b - 1000.0 / 999.5) < 1e-6);
    const uint8_t color[3] = {0x12, 0x34, 0x56};
    CHECK(std::memcmp(p.fog_color, color, sizeof color) == 0);
    CHECK_EQ(p.fog_range_center, 320);
    CHECK(std::memcmp(p.fog_range_k, k, sizeof k) == 0);

    // Orthographic fog sets bit 3 of the type; a negative C keeps its sign; the range adjustment turns off.
    set_fog(s, SL_GX_FOG_ORTHO_REVEXP, -50.0f, 50.0f, 1.0f, 100.0f, 0, 0, 0);
    sl_gx_register_bp_write(&s, bp(0xE8, 0));
    m = decode(s);
    CHECK_EQ(m.fog_type, SL_GX_FOG_ORTHO_REVEXP);
    CHECK_EQ(m.fog_range, 0);
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.fog_c, -0.5f);
    CHECK_EQ(p.fog_range_center, -342);
    sl_gx_register_bp_write(&s, bp(0xE8, 0x3FF));
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.fog_range_center, 681);
    CHECK_EQ(decode(s).fog_range, 0); // the center's bits are not the enable
    sl_gx_register_bp_write(&s, bp(0xF0, 0xFFFFFF));
    sl_gx_material_params_decode(&s, &p);
    CHECK_EQ(p.fog_b_shift, 31);
    sl_gx_register_bp_write(&s, bp(0xF1, 0));
    CHECK_EQ(decode(s).fog_type, SL_GX_FOG_NONE);
}

TEST_CASE("gx material: missing arguments are ignored") {
    sl_gx_register_state_init(nullptr);
    sl_gx_register_bp_write(nullptr, 0);
    sl_gx_register_xf_write(nullptr, 0x1000, nullptr, 0);
    sl_gx_material_decode(nullptr, nullptr);
    sl_gx_material_params_decode(nullptr, nullptr);
    sl_gx_material m;
    std::memset(&m, 0xCD, sizeof m);
    sl_gx_material_decode(nullptr, &m);
    const sl_gx_material zero{};
    CHECK(same(m, zero));
}

TEST_CASE("gx material: the header is valid C") { CHECK_EQ(sl_test_gx_material_c(), 0); }
