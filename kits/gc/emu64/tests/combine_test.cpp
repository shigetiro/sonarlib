// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's combiner: the TEV state emu64_init leaves, the G_SETCOMBINE_TEV form in one and two cycles, a hand-mapped
// mode, the general mapping's one-stage cycles and split subtractions, the stages a later mode leaves alone, modes
// that read TEXEL1, G_SETCOMBINE_NOTEV, a null description and replace_combine_to_tev's rewrite. Every expected value
// is worked out here from emu64's GX calls (emu64.c in the Animal Crossing decompilation) and gbi.h's command layout.
#include "combine.hpp"

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace {

namespace emu64 = sonar::emu64;

// A unit's inputs, a to d from the high byte.
constexpr uint32_t in(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return a << 24 | b << 16 | c << 8 | d; }
uint32_t inputs(const sl_combiner_unit& u) { return in(u.a, u.b, u.c, u.d); }

// Whether a unit has the operation emu64 always sets with it: no bias, a scale of 1, clamped, to PREV.
bool op_is(const sl_combiner_unit& u, uint8_t op) {
    return u.op == op && u.bias == SL_TB_ZERO && u.scale == SL_CS_SCALE_1 && u.clamp == 1 && u.dest == SL_TEVPREV;
}

// A stage's texture, coordinates and channel, as GXSetTevOrder sets them for emu64's four uses of it.
constexpr uint32_t order(uint32_t texture, uint32_t texcoord, uint32_t channel) {
    return texture << 16 | texcoord << 8 | channel;
}
uint32_t order(const sl_combiner_stage& s) { return order(s.texture, s.texcoord, s.channel); }
constexpr uint32_t TEX0 = order(0, 0, SL_COLOR0A0);                        // TEXCOORD0, TEXMAP0, COLOR0A0
constexpr uint32_t TEX1 = order(1, 1, SL_COLOR0A0);                        // TEXCOORD1, TEXMAP1, COLOR0A0
constexpr uint32_t RAS = order(SL_COMBINER_NO_TEXTURE, 0, SL_COLOR0A0);    // TEXCOORD_NULL, TEXMAP_NULL, COLOR0A0
constexpr uint32_t NONE = order(SL_COMBINER_NO_TEXTURE, 0, SL_COLOR_ZERO); // and COLOR_NULL

constexpr uint32_t PASS_COLOR = in(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_CPREV);
constexpr uint32_t PASS_ALPHA = in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_APREV);

// A stage that passes PREV on, or one of white with KONST alpha, each added.
bool pass(const sl_combiner_stage& s) {
    return inputs(s.color) == PASS_COLOR && inputs(s.alpha) == PASS_ALPHA && op_is(s.color, SL_TEV_ADD) &&
           op_is(s.alpha, SL_TEV_ADD);
}
bool white(const sl_combiner_stage& s) {
    return inputs(s.color) == in(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_ONE) &&
           inputs(s.alpha) == in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST) && op_is(s.color, SL_TEV_ADD) &&
           op_is(s.alpha, SL_TEV_ADD);
}

// gbi.h's combiner inputs: G_CCMUX_ for color, G_ACMUX_ for alpha.
enum : uint32_t {
    COMBINED = 0,
    TEXEL0 = 1,
    TEXEL1 = 2,
    PRIMITIVE = 3,
    SHADE = 4,
    ENVIRONMENT = 5,
    TEXEL1_ALPHA = 9,
    ENV_ALPHA = 12,
    C_0 = 31,
};
enum : uint32_t {
    A_COMBINED = 0,
    A_TEXEL0 = 1,
    A_TEXEL1 = 2,
    A_PRIMITIVE = 3,
    A_SHADE = 4,
    A_ENVIRONMENT = 5,
    A_0 = 7
};

struct Words {
    uint32_t w0, w1;
};

// gsDPSetCombineLERP: (a - b) * c + d for each cycle's color and alpha, laid out as gbi.h's GCCc0w0, GCCc1w0, GCCc0w1
// and GCCc1w1 lay them.
Words setcombine(uint32_t a0, uint32_t b0, uint32_t c0, uint32_t d0, uint32_t Aa0, uint32_t Ab0, uint32_t Ac0,
                 uint32_t Ad0, uint32_t a1, uint32_t b1, uint32_t c1, uint32_t d1, uint32_t Aa1, uint32_t Ab1,
                 uint32_t Ac1, uint32_t Ad1) {
    return {SL_EMU64_G_SETCOMBINE << 24 | (a0 & 15) << 20 | (c0 & 31) << 15 | (Aa0 & 7) << 12 | (Ac0 & 7) << 9 |
                (a1 & 15) << 5 | (c1 & 31),
            (b0 & 15) << 28 | (b1 & 15) << 24 | (Aa1 & 7) << 21 | (Ac1 & 7) << 18 | (d0 & 7) << 15 | (Ab0 & 7) << 12 |
                (Ad0 & 7) << 9 | (d1 & 7) << 6 | (Ab1 & 7) << 3 | (Ad1 & 7)};
}

// The same mode as G_SETCOMBINE_NOTEV, the command byte emu64 gives one it could not rewrite.
Words notev(Words w) { return {(w.w0 & 0xFFFFFF) | 0xCFu << 24, w.w1}; }

emu64::CombineResult combine(sl_combiner_desc& d, Words w, uint32_t cycle_type) {
    return emu64::combine(&d, w.w0, w.w1, cycle_type);
}

sl_combiner_desc fresh() {
    sl_combiner_desc d;
    std::memset(&d, 0xA5, sizeof d);
    emu64::combiner_init(&d);
    return d;
}

// A G_SETCOMBINE_TEV command. w1: color a0 b0 c0 d0 ZERO TEXC RASC ZERO, the texture's color times the rasterized
// color, and a1 b1 c1 d1 ZERO CPREV C1 ZERO, that times REG1. w0: alpha Aa0 Ab0 Ac0 Ad0 ZERO TEXA RASA ZERO, and Aa1
// Ab1 Ac1 Ad1 ZERO APREV A1 ZERO. With the second cycle passing PREV on instead: w1's low half F F F 0, w0's low 12
// bits 7 7 7 0.
constexpr Words tev{0xD0F2FE17u, 0xF8AFF04Fu};
constexpr Words tev_pass{0xD0F2FFF8u, 0xF8AFFFF0u};
// One whose first cycle reads a different input in each field, REG1 blended toward the texture by the rasterized
// alpha, plus REG2: w1 4 8 B 6, color C1 TEXC RASA C2, and w0 2 4 5 3, alpha A1 TEXA RASA A2. Its second cycle
// passes PREV on.
constexpr Words tev_blend{0xD052BFF8u, 0x48B6FFF0u};

// The general mapping's modes, none of them one emu64 maps by hand. The second cycle passes COMBINED on.
// (PRIMITIVE - 0) * TEXEL0 + ENVIRONMENT, alpha TEXEL0: GX's a holds N64's b, 0, so one stage per cycle.
const Words one_stage = setcombine(PRIMITIVE, C_0, TEXEL0, ENVIRONMENT, A_0, A_0, A_0, A_TEXEL0, C_0, C_0, C_0,
                                   COMBINED, A_0, A_0, A_0, A_COMBINED);
// (TEXEL0 - SHADE) * ENV_ALPHA + SHADE, alpha (TEXEL0 - SHADE) * PRIMITIVE + SHADE: GX's lerp, b == d.
const Words lerp = setcombine(TEXEL0, SHADE, ENV_ALPHA, SHADE, A_TEXEL0, A_SHADE, A_PRIMITIVE, A_SHADE, C_0, C_0, C_0,
                              COMBINED, A_0, A_0, A_0, A_COMBINED);
// (TEXEL0 - PRIMITIVE) * SHADE + ENVIRONMENT, alpha SHADE: b, PRIMITIVE, is subtracted in a second stage.
const Words split = setcombine(TEXEL0, PRIMITIVE, SHADE, ENVIRONMENT, A_0, A_0, A_0, A_SHADE, C_0, C_0, C_0, COMBINED,
                               A_0, A_0, A_0, A_COMBINED);
// Two cycles that each split color and alpha: (TEXEL0 - PRIMITIVE) * SHADE + ENVIRONMENT, then COMBINED in TEXEL0's
// place.
const Words split_both =
    setcombine(TEXEL0, PRIMITIVE, SHADE, ENVIRONMENT, A_TEXEL0, A_PRIMITIVE, A_SHADE, A_ENVIRONMENT, COMBINED,
               PRIMITIVE, SHADE, ENVIRONMENT, A_COMBINED, A_PRIMITIVE, A_SHADE, A_ENVIRONMENT);
// The same with only the colors split: alpha SHADE, then COMBINED.
const Words split_colors = setcombine(TEXEL0, PRIMITIVE, SHADE, ENVIRONMENT, A_0, A_0, A_0, A_SHADE, COMBINED,
                                      PRIMITIVE, SHADE, ENVIRONMENT, A_0, A_0, A_0, A_COMBINED);

// One of emu64's hand-mapped modes: TEXEL0's color and TEXEL1's alpha, which the general mapping cannot read.
const Words manual =
    setcombine(C_0, C_0, C_0, TEXEL0, A_0, A_0, A_0, A_TEXEL1, C_0, C_0, C_0, COMBINED, A_0, A_0, A_0, A_COMBINED);

TEST_CASE("kit emu64: init is GX's TEV state after emu64_init") {
    const sl_combiner_desc d = fresh();
    CHECK_EQ(d.stage_count, 2);
    CHECK(white(d.stages[0]));
    CHECK_EQ(order(d.stages[0]), TEX0);
    CHECK(pass(d.stages[1]));
    CHECK_EQ(order(d.stages[1]), order(1, 0, SL_COLOR0A0)); // TEXCOORD0, TEXMAP1
    for (int i = 2; i < 8; ++i) {
        CHECK(pass(d.stages[i]));
        CHECK_EQ(order(d.stages[i]), RAS);
    }
    // Stages 8 to 15 keep GXInit's zeroed registers: every input PREV, added, unclamped.
    for (int i = 8; i < SL_COMBINER_MAX_STAGES; ++i) {
        const sl_combiner_stage& s = d.stages[i];
        CHECK_EQ(inputs(s.color), in(SL_CC_CPREV, SL_CC_CPREV, SL_CC_CPREV, SL_CC_CPREV));
        CHECK_EQ(inputs(s.alpha), in(SL_CA_APREV, SL_CA_APREV, SL_CA_APREV, SL_CA_APREV));
        CHECK(s.color.op == SL_TEV_ADD && s.color.bias == 0 && s.color.scale == 0 && s.color.clamp == 0);
        CHECK(s.alpha.op == SL_TEV_ADD && s.alpha.bias == 0 && s.alpha.scale == 0 && s.alpha.clamp == 0);
        CHECK(s.color.dest == SL_TEVPREV && s.alpha.dest == SL_TEVPREV);
        CHECK_EQ(order(s), NONE);
    }
    static const sl_combiner_stage_indirect direct{};
    for (const sl_combiner_stage& s : d.stages) {
        CHECK_EQ(s.konst_color, SL_KCSEL_1_4);
        CHECK_EQ(s.konst_alpha, 0); // GX_TEV_KASEL_1
        CHECK(s.ras_swap == 0 && s.tex_swap == 0);
        CHECK(std::memcmp(&s.indirect, &direct, sizeof direct) == 0);
    }
    // RGBA, RRRA, GGGA, BBBA
    static const uint8_t swap[4][4] = {{0, 1, 2, 3}, {0, 0, 0, 3}, {1, 1, 1, 3}, {2, 2, 2, 3}};
    CHECK(std::memcmp(d.swap, swap, sizeof swap) == 0);
}

TEST_CASE("kit emu64: a G_SETCOMBINE_TEV command in one cycle") {
    sl_combiner_desc d = fresh();
    const emu64::CombineResult r = combine(d, tev, 0);
    CHECK_EQ(r.path, SL_EMU64_COMBINE_TEV);
    CHECK_EQ(r.texgen_count, 1);
    CHECK_EQ(d.stage_count, 1);
    CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_TEXC, SL_CC_RASC, SL_CC_ZERO));
    CHECK_EQ(inputs(d.stages[0].alpha), in(SL_CA_ZERO, SL_CA_TEXA, SL_CA_RASA, SL_CA_ZERO));
    CHECK(op_is(d.stages[0].color, SL_TEV_ADD) && op_is(d.stages[0].alpha, SL_TEV_ADD));
    CHECK_EQ(order(d.stages[0]), TEX0);
    for (int i = 1; i <= 2; ++i) {
        CHECK(white(d.stages[i]));
        CHECK_EQ(order(d.stages[i]), NONE);
    }
    CHECK(pass(d.stages[3])); // as emu64_init left it
    CHECK_EQ(order(d.stages[3]), RAS);

    sl_combiner_desc blend = fresh();
    CHECK_EQ(combine(blend, tev_blend, 0).texgen_count, 1);
    CHECK_EQ(inputs(blend.stages[0].color), in(SL_CC_C1, SL_CC_TEXC, SL_CC_RASA, SL_CC_C2));
    CHECK_EQ(inputs(blend.stages[0].alpha), in(SL_CA_A1, SL_CA_TEXA, SL_CA_RASA, SL_CA_A2));
}

TEST_CASE("kit emu64: a G_SETCOMBINE_TEV command in two cycles") {
    for (uint32_t cycle_type : {1u, 3u}) { // G_CYC_2CYCLE, and G_CYC_FILL, whose low bit is set too
        sl_combiner_desc d = fresh();
        const emu64::CombineResult r = combine(d, tev, cycle_type);
        CHECK_EQ(r.path, SL_EMU64_COMBINE_TEV);
        CHECK_EQ(r.texgen_count, 2);
        CHECK_EQ(d.stage_count, 2);
        CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_TEXC, SL_CC_RASC, SL_CC_ZERO));
        CHECK_EQ(inputs(d.stages[1].color), in(SL_CC_ZERO, SL_CC_CPREV, SL_CC_C1, SL_CC_ZERO));
        CHECK_EQ(inputs(d.stages[1].alpha), in(SL_CA_ZERO, SL_CA_APREV, SL_CA_A1, SL_CA_ZERO));
        CHECK(op_is(d.stages[1].color, SL_TEV_ADD) && op_is(d.stages[1].alpha, SL_TEV_ADD));
        CHECK_EQ(order(d.stages[1]), TEX1);
        CHECK(white(d.stages[2]));
        CHECK_EQ(order(d.stages[2]), NONE);
    }

    // A second cycle that passes PREV on in both color and alpha is left out; in either alone it is kept.
    sl_combiner_desc d = fresh();
    emu64::CombineResult r = combine(d, tev_pass, 1);
    CHECK_EQ(r.texgen_count, 1);
    CHECK_EQ(d.stage_count, 1);
    CHECK(white(d.stages[1]));
    CHECK_EQ(order(d.stages[1]), NONE);
    r = emu64::combine(&d, tev.w0, tev_pass.w1, 1);
    CHECK_EQ(r.texgen_count, 2);
    CHECK_EQ(d.stage_count, 2);
    CHECK_EQ(inputs(d.stages[1].color), PASS_COLOR);
    CHECK_EQ(inputs(d.stages[1].alpha), in(SL_CA_ZERO, SL_CA_APREV, SL_CA_A1, SL_CA_ZERO));
}

TEST_CASE("kit emu64: a hand-mapped mode") {
    const Words key = manual;
    CHECK_EQ(key.w0, 0xFCFFFFFFu); // gsDPSetCombineLERP(0, 0, 0, TEXEL0, 0, 0, 0, TEXEL1, 0, 0, 0, COMBINED, 0, 0, 0,
    CHECK_EQ(key.w1, 0xFFFCF438u); //                    COMBINED)
    for (const Words w : {key, notev(key)})
        for (uint32_t cycle_type = 0; cycle_type < 4; ++cycle_type) {
            sl_combiner_desc d = fresh();
            combine(d, split_both, 1); // four stages, the first three of which the mode's reset replaces
            const emu64::CombineResult r = combine(d, w, cycle_type);
            CHECK_EQ(r.path, SL_EMU64_COMBINE_MANUAL);
            CHECK_EQ(r.texgen_count, 2);
            CHECK_EQ(d.stage_count, 2);
            CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC));
            CHECK_EQ(inputs(d.stages[0].alpha), in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO));
            CHECK_EQ(order(d.stages[0]), TEX0);
            CHECK_EQ(inputs(d.stages[1].color), PASS_COLOR);
            CHECK_EQ(inputs(d.stages[1].alpha), in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA));
            CHECK_EQ(order(d.stages[1]), TEX1);
            for (int i = 0; i < 2; ++i)
                CHECK(op_is(d.stages[i].color, SL_TEV_ADD) && op_is(d.stages[i].alpha, SL_TEV_ADD));
            CHECK(pass(d.stages[2]));
            CHECK_EQ(order(d.stages[2]), NONE);
            CHECK(op_is(d.stages[3].color, SL_TEV_SUB)); // the earlier mode's
        }
}

TEST_CASE("kit emu64: the general mapping, one stage a cycle") {
    for (const Words w : {one_stage, notev(one_stage)}) {
        sl_combiner_desc d = fresh();
        emu64::CombineResult r = combine(d, w, 0);
        CHECK_EQ(r.path, SL_EMU64_COMBINE_AUTO);
        CHECK_EQ(r.texgen_count, 2);
        CHECK_EQ(d.stage_count, 1);
        CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_C1, SL_CC_TEXC, SL_CC_C2));
        CHECK_EQ(inputs(d.stages[0].alpha), in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA));
        CHECK(op_is(d.stages[0].color, SL_TEV_ADD) && op_is(d.stages[0].alpha, SL_TEV_ADD));
        CHECK_EQ(order(d.stages[0]), TEX0);
        for (int i = 1; i <= 2; ++i) {
            CHECK(pass(d.stages[i]));
            CHECK_EQ(order(d.stages[i]), NONE);
        }

        // In two cycles emu64 maps the second even though it only passes COMBINED on: its test for that compares
        // the alpha's c with GX_CC_ZERO, which no alpha input is.
        for (uint32_t cycle_type : {1u, 3u}) {
            d = fresh();
            r = combine(d, w, cycle_type);
            CHECK_EQ(r.path, SL_EMU64_COMBINE_AUTO);
            CHECK_EQ(d.stage_count, 2);
            CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_C1, SL_CC_TEXC, SL_CC_C2));
            CHECK(pass(d.stages[1]));
            CHECK_EQ(order(d.stages[1]), TEX1);
            CHECK_EQ(order(d.stages[2]), NONE);
        }
    }

    sl_combiner_desc d = fresh();
    CHECK_EQ(combine(d, lerp, 0).path, SL_EMU64_COMBINE_AUTO);
    CHECK_EQ(d.stage_count, 1);
    CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_RASC, SL_CC_TEXC, SL_CC_A2, SL_CC_ZERO));
    CHECK_EQ(inputs(d.stages[0].alpha), in(SL_CA_RASA, SL_CA_TEXA, SL_CA_A1, SL_CA_ZERO));
    CHECK(op_is(d.stages[0].color, SL_TEV_ADD) && op_is(d.stages[0].alpha, SL_TEV_ADD));
}

TEST_CASE("kit emu64: the general mapping subtracts N64's b in a second stage") {
    sl_combiner_desc d = fresh();
    const emu64::CombineResult r = combine(d, split, 0);
    CHECK_EQ(r.path, SL_EMU64_COMBINE_AUTO);
    CHECK_EQ(d.stage_count, 2);
    // (0 - TEXEL0) * SHADE + ENVIRONMENT, then PREV - PRIMITIVE * SHADE
    CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_TEXC, SL_CC_RASC, SL_CC_C2));
    CHECK(op_is(d.stages[0].color, SL_TEV_ADD));
    CHECK_EQ(inputs(d.stages[1].color), in(SL_CC_ZERO, SL_CC_C1, SL_CC_RASC, SL_CC_CPREV));
    CHECK(op_is(d.stages[1].color, SL_TEV_SUB));
    // The alpha takes one stage; the second keeps the reset's pass.
    CHECK_EQ(inputs(d.stages[0].alpha), in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA));
    CHECK_EQ(inputs(d.stages[1].alpha), PASS_ALPHA);
    CHECK(op_is(d.stages[1].alpha, SL_TEV_ADD));
    CHECK_EQ(order(d.stages[0]), TEX0);
    CHECK_EQ(order(d.stages[1]), TEX0);
    CHECK(pass(d.stages[2]));
    CHECK_EQ(order(d.stages[2]), NONE);
}

TEST_CASE("kit emu64: four stages, the fourth kept by a later mode that sets only part of it") {
    sl_combiner_desc d = fresh();
    CHECK_EQ(combine(d, split_both, 1).path, SL_EMU64_COMBINE_AUTO);
    CHECK_EQ(d.stage_count, 4);
    CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_TEXC, SL_CC_RASC, SL_CC_C2));
    CHECK_EQ(inputs(d.stages[0].alpha), in(SL_CA_ZERO, SL_CA_TEXA, SL_CA_RASA, SL_CA_A2));
    CHECK_EQ(inputs(d.stages[1].color), in(SL_CC_ZERO, SL_CC_C1, SL_CC_RASC, SL_CC_CPREV));
    CHECK_EQ(inputs(d.stages[1].alpha), in(SL_CA_ZERO, SL_CA_A1, SL_CA_RASA, SL_CA_APREV));
    CHECK_EQ(inputs(d.stages[2].color), in(SL_CC_ZERO, SL_CC_CPREV, SL_CC_RASC, SL_CC_C2));
    CHECK_EQ(inputs(d.stages[2].alpha), in(SL_CA_ZERO, SL_CA_APREV, SL_CA_RASA, SL_CA_A2));
    CHECK_EQ(inputs(d.stages[3].color), in(SL_CC_ZERO, SL_CC_C1, SL_CC_RASC, SL_CC_CPREV));
    CHECK_EQ(inputs(d.stages[3].alpha), in(SL_CA_ZERO, SL_CA_A1, SL_CA_RASA, SL_CA_APREV));
    for (int i = 0; i < 4; ++i) {
        const uint8_t op = i % 2 ? SL_TEV_SUB : SL_TEV_ADD;
        CHECK(op_is(d.stages[i].color, op) && op_is(d.stages[i].alpha, op));
        CHECK_EQ(order(d.stages[i]), i < 2 ? TEX0 : TEX1);
    }

    // Splitting only the colors, the next mode sets stage 3's color and leaves its alpha as the last mode set it.
    CHECK_EQ(combine(d, split_colors, 1).path, SL_EMU64_COMBINE_AUTO);
    CHECK_EQ(d.stage_count, 4);
    CHECK_EQ(inputs(d.stages[2].alpha), PASS_ALPHA);
    CHECK_EQ(inputs(d.stages[3].color), in(SL_CC_ZERO, SL_CC_C1, SL_CC_RASC, SL_CC_CPREV));
    CHECK_EQ(inputs(d.stages[3].alpha), in(SL_CA_ZERO, SL_CA_A1, SL_CA_RASA, SL_CA_APREV));
    CHECK(op_is(d.stages[3].alpha, SL_TEV_SUB));
    CHECK_EQ(order(d.stages[3]), TEX1);

    // From a new frame, stage 3's alpha is emu64_init's pass.
    d = fresh();
    combine(d, split_colors, 1);
    CHECK_EQ(inputs(d.stages[3].alpha), PASS_ALPHA);
    CHECK(op_is(d.stages[3].alpha, SL_TEV_ADD));
}

TEST_CASE("kit emu64: a mode the general mapping cannot read draws white") {
    // (TEXEL1 - 0) * SHADE + 0, and SHADE's color times TEXEL1's alpha
    const Words texel1 =
        setcombine(TEXEL1, C_0, SHADE, C_0, A_0, A_0, A_0, A_SHADE, C_0, C_0, C_0, COMBINED, A_0, A_0, A_0, A_COMBINED);
    const Words texel1_alpha = setcombine(SHADE, C_0, TEXEL1_ALPHA, C_0, A_0, A_0, A_0, A_SHADE, C_0, C_0, C_0,
                                          COMBINED, A_0, A_0, A_0, A_COMBINED);
    for (const Words w : {texel1, texel1_alpha, notev(texel1)}) {
        sl_combiner_desc d = fresh();
        combine(d, split_both, 1);
        const emu64::CombineResult r = combine(d, w, 0);
        CHECK_EQ(r.path, SL_EMU64_COMBINE_UNSUPPORTED);
        CHECK_EQ(r.texgen_count, 2);
        CHECK_EQ(d.stage_count, 1);
        CHECK(white(d.stages[0]));
        CHECK_EQ(order(d.stages[0]), RAS);
        for (int i = 1; i <= 2; ++i) {
            CHECK(pass(d.stages[i]));
            CHECK_EQ(order(d.stages[i]), NONE);
        }
        CHECK(op_is(d.stages[3].color, SL_TEV_SUB)); // the earlier mode's
    }

    // The second cycle's TEXEL1 counts only in two cycles for color, but in one cycle too for alpha.
    const Words second_color = setcombine(PRIMITIVE, C_0, TEXEL0, ENVIRONMENT, A_0, A_0, A_0, A_TEXEL0, TEXEL1, C_0,
                                          C_0, COMBINED, A_0, A_0, A_0, A_COMBINED);
    const Words second_alpha = setcombine(PRIMITIVE, C_0, TEXEL0, ENVIRONMENT, A_0, A_0, A_0, A_TEXEL0, C_0, C_0, C_0,
                                          COMBINED, A_TEXEL1, A_0, A_0, A_COMBINED);
    sl_combiner_desc d = fresh();
    CHECK_EQ(combine(d, second_color, 0).path, SL_EMU64_COMBINE_AUTO);
    CHECK_EQ(inputs(d.stages[0].color), in(SL_CC_ZERO, SL_CC_C1, SL_CC_TEXC, SL_CC_C2));
    CHECK_EQ(combine(d, second_color, 1).path, SL_EMU64_COMBINE_UNSUPPORTED);
    CHECK_EQ(combine(d, second_alpha, 0).path, SL_EMU64_COMBINE_UNSUPPORTED);
    CHECK(white(d.stages[0]));
}

TEST_CASE("kit emu64: a null description gives only the result") {
    emu64::combiner_init(nullptr);
    emu64::CombineResult r = emu64::combine(nullptr, tev.w0, tev.w1, 1);
    CHECK(r.path == SL_EMU64_COMBINE_TEV && r.texgen_count == 2);
    r = emu64::combine(nullptr, tev_pass.w0, tev_pass.w1, 1);
    CHECK(r.path == SL_EMU64_COMBINE_TEV && r.texgen_count == 1);
    r = emu64::combine(nullptr, manual.w0, manual.w1, 0);
    CHECK(r.path == SL_EMU64_COMBINE_MANUAL && r.texgen_count == 2);
    r = emu64::combine(nullptr, one_stage.w0, one_stage.w1, 0);
    CHECK(r.path == SL_EMU64_COMBINE_AUTO && r.texgen_count == 2);
    r = emu64::combine(nullptr, 0xFC2FFFFFu, 0xFFFFFFFFu, 0); // TEXEL1 as the first cycle's a
    CHECK(r.path == SL_EMU64_COMBINE_UNSUPPORTED && r.texgen_count == 2);
}

TEST_CASE("kit emu64: replace_combine_to_tev's rewrite, and the modes it leaves as G_SETCOMBINE_NOTEV") {
    const auto rewrite = [](Words w, Words& out) { return emu64::combine_to_tev(w.w0, w.w1, out.w0, out.w1); };
    Words out{};

    // (TEXEL0 - 0) * SHADE + 0, alpha the same: b is zero, so GX's (0, a, c, d), as tev_pass holds them; the second
    // cycle's (0 - 0) * 0 + COMBINED is (ZERO, ZERO, ZERO, CPREV) and (ZERO, ZERO, ZERO, APREV).
    const Words modulate = setcombine(TEXEL0, C_0, SHADE, C_0, A_TEXEL0, A_0, A_SHADE, A_0, C_0, C_0, C_0, COMBINED,
                                      A_0, A_0, A_0, A_COMBINED);
    REQUIRE(rewrite(modulate, out));
    CHECK_EQ(out.w0, tev_pass.w0);
    CHECK_EQ(out.w1, tev_pass.w1);
    // The command byte is not read: the same mode as G_SETCOMBINE_NOTEV is rewritten the same.
    REQUIRE(rewrite(notev(modulate), out));
    CHECK_EQ(out.w0, tev_pass.w0);

    // lerp: b == d, so GX's (b, a, c, 0). Color (RASC, TEXC, A2, ZERO), w1 A 8 7 F; alpha (RASA, TEXA, A1, ZERO), w0
    // 5 4 2 7.
    REQUIRE(rewrite(lerp, out));
    CHECK_EQ(out.w0, 0xD0B17FF8u);
    CHECK_EQ(out.w1, 0xA87FFFF0u);
    // one_stage: color (ZERO, C1, TEXC, C2), w1 F 4 8 6; alpha (ZERO, ZERO, ZERO, TEXA), w0 7 7 7 4.
    REQUIRE(rewrite(one_stage, out));
    CHECK_EQ(out.w0, 0xD0FFCFF8u);
    CHECK_EQ(out.w1, 0xF486FFF0u);

    // A b that is neither zero nor d, in either cycle's color or alpha, and TEXEL1 anywhere, in either cycle, leave
    // the command as G_SETCOMBINE_NOTEV, which writes nothing.
    const Words split_alpha = setcombine(PRIMITIVE, C_0, TEXEL0, ENVIRONMENT, A_TEXEL0, A_PRIMITIVE, A_SHADE,
                                         A_ENVIRONMENT, C_0, C_0, C_0, COMBINED, A_0, A_0, A_0, A_COMBINED);
    const Words split_second = setcombine(PRIMITIVE, C_0, TEXEL0, ENVIRONMENT, A_0, A_0, A_0, A_TEXEL0, COMBINED,
                                          PRIMITIVE, SHADE, ENVIRONMENT, A_0, A_0, A_0, A_COMBINED);
    const Words second_color = setcombine(PRIMITIVE, C_0, TEXEL0, ENVIRONMENT, A_0, A_0, A_0, A_TEXEL0, TEXEL1, C_0,
                                          C_0, COMBINED, A_0, A_0, A_0, A_COMBINED);
    const Words texel1_alpha = setcombine(SHADE, C_0, TEXEL1_ALPHA, C_0, A_0, A_0, A_0, A_SHADE, C_0, C_0, C_0,
                                          COMBINED, A_0, A_0, A_0, A_COMBINED);
    for (const Words w : {split, split_alpha, split_second, split_both, second_color, texel1_alpha, manual}) {
        out = Words{1, 2};
        CHECK(!rewrite(w, out));
        CHECK(out.w0 == 1 && out.w1 == 2);
    }
}

} // namespace
