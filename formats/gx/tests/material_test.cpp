// GX materials from register state (material.h): BP writes and their mask, the combiner registers and konst colors
// sharing their addresses, XF register writes, and decoding the combiner and pixel-engine state GX's own
// register-writing functions set. The writes are encoded as the SDK's GD library encodes them.
#include <sonar/gx/material.h>

#include "sl_test.hpp"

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

    sl_gx_material_colors c;
    std::memset(&c, 0x55, sizeof c);
    sl_gx_material_colors_decode(&s, &c);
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
    sl_gx_material_colors_decode(&s, &c);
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

TEST_CASE("gx material: missing arguments are ignored") {
    sl_gx_register_state_init(nullptr);
    sl_gx_register_bp_write(nullptr, 0);
    sl_gx_register_xf_write(nullptr, 0x1000, nullptr, 0);
    sl_gx_material_decode(nullptr, nullptr);
    sl_gx_material_colors_decode(nullptr, nullptr);
    sl_gx_material m;
    std::memset(&m, 0xCD, sizeof m);
    sl_gx_material_decode(nullptr, &m);
    const sl_gx_material zero{};
    CHECK(same(m, zero));
}

TEST_CASE("gx material: the header is valid C") { CHECK_EQ(sl_test_gx_material_c(), 0); }
