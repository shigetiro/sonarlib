// emu64's render state: the state emu64_init leaves, zmode's depth tests and decal writes, blend_mode's blends,
// alpha_compare's two comparisons, cullmode's swapped faces, dirty_check's fog, what each call leaves alone and null
// descriptions. Every expected value is worked out here from emu64's GX calls (emu64.c in the Animal Crossing
// decompilation), gbi.h's render modes, gbi_extensions.h's decal modes and GXSetFog (dolphin/gx/GXPixel.c), its
// values in single precision as the console computes them.
#include <sonar/emu64/render_mode.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>

extern "C" int sl_test_emu64_render_mode_c(void);

namespace {

// gbi.h's render mode bits in othermode low, and its geometry mode's culling (F3DEX2).
constexpr uint32_t G_AC_THRESHOLD = 1, G_AC_DITHER = 3;
constexpr uint32_t AA_EN = 0x8, Z_CMP = 0x10, Z_UPD = 0x20, IM_RD = 0x40, CLR_ON_CVG = 0x80, CVG_DST_WRAP = 0x100,
                   CVG_DST_FULL = 0x200, CVG_DST_SAVE = 0x300, ZMODE_INTER = 0x400, ZMODE_XLU = 0x800,
                   ZMODE_DEC = 0xC00, CVG_X_ALPHA = 0x1000, ALPHA_CVG_SEL = 0x2000, FORCE_BL = 0x4000;
constexpr uint32_t G_ZBUFFER = 0x1, G_SHADE = 0x4, G_CULL_FRONT = 0x200, G_CULL_BACK = 0x400;
// gbi_extensions.h's decal modes, in the geometry mode.
constexpr uint32_t G_DECAL_LEQUAL = 0x00, G_DECAL_GEQUAL = 0x10, G_DECAL_EQUAL = 0x20, G_DECAL_ALWAYS = 0x30,
                   G_DECAL_SPECIAL = 0x40;

// gbi.h's render modes, without the blender's inputs in the high half, which emu64 reads only as IM_RD and FORCE_BL.
constexpr uint32_t OPA_SURF = AA_EN | Z_CMP | Z_UPD | IM_RD | ALPHA_CVG_SEL; // RM_AA_ZB_OPA_SURF
constexpr uint32_t XLU_SURF = AA_EN | Z_CMP | IM_RD | CVG_DST_WRAP | CLR_ON_CVG | FORCE_BL | ZMODE_XLU;
constexpr uint32_t TEX_EDGE = AA_EN | Z_CMP | Z_UPD | IM_RD | CVG_X_ALPHA | ALPHA_CVG_SEL; // RM_AA_ZB_TEX_EDGE
constexpr uint32_t OPA_DECAL = AA_EN | Z_CMP | IM_RD | CVG_DST_WRAP | ALPHA_CVG_SEL | ZMODE_DEC;
constexpr uint32_t XLU_DECAL = AA_EN | Z_CMP | IM_RD | CVG_DST_WRAP | CLR_ON_CVG | FORCE_BL | ZMODE_DEC;
constexpr uint32_t NOZ_OPA_SURF = FORCE_BL;                        // RM_OPA_SURF
constexpr uint32_t NOZ_XLU_SURF = IM_RD | CVG_DST_FULL | FORCE_BL; // RM_XLU_SURF
constexpr uint32_t BLENDER = 0x00550000;                           // OPA_SURF's, both cycles

constexpr uint32_t NO_TEST = SL_MATERIAL_NO_DEPTH_TEST, NO_DEPTH = SL_MATERIAL_NO_DEPTH_WRITE;
constexpr uint32_t NO_COLOR = SL_MATERIAL_NO_COLOR_WRITE, NO_ALPHA = SL_MATERIAL_NO_ALPHA_WRITE;
constexpr uint32_t UNLIT = SL_MATERIAL_UNLIT;

struct Fresh {
    sl_emu64_render_state state{};
    sl_combiner_desc combiner{};
    Fresh() { sl_emu64_render_init(&state, &combiner); }
};

// A material's depth and write flags with its depth compare, as one value to check.
uint32_t depth(const sl_material_desc& m) {
    return (m.flags & (NO_TEST | NO_DEPTH | NO_COLOR | NO_ALPHA)) | static_cast<uint32_t>(m.depth_compare) << 8;
}
constexpr uint32_t depth(uint32_t flags, sl_depth_compare compare) {
    return flags | static_cast<uint32_t>(compare) << 8;
}

bool opaque(const sl_material_desc& m) {
    const sl_blend_equation& e = m.blend_equation;
    return m.blend == SL_BLEND_OPAQUE && e.color_src == 0 && e.color_dst == 0 && e.color_op == 0 && e.alpha_src == 0 &&
           e.alpha_dst == 0 && e.alpha_op == 0;
}
// SL_BLEND_CUSTOM adding src and dst times their factors, for color and alpha alike.
bool blends(const sl_material_desc& m, sl_blend_factor src, sl_blend_factor dst) {
    const sl_blend_equation& e = m.blend_equation;
    return m.blend == SL_BLEND_CUSTOM && e.color_src == src && e.color_dst == dst && e.color_op == SL_BLEND_OP_ADD &&
           e.alpha_src == src && e.alpha_dst == dst && e.alpha_op == SL_BLEND_OP_ADD;
}

// The alpha test as its four fields, with alpha_test and alpha_op checked apart.
uint32_t comps(const sl_combiner_desc& c) {
    return static_cast<uint32_t>(c.alpha_comp[0]) << 24 | static_cast<uint32_t>(c.alpha_ref[0]) << 16 |
           static_cast<uint32_t>(c.alpha_comp[1]) << 8 | c.alpha_ref[1];
}
constexpr uint32_t comps(sl_compare comp0, uint32_t ref0, sl_compare comp1, uint32_t ref1) {
    return static_cast<uint32_t>(comp0) << 24 | ref0 << 16 | static_cast<uint32_t>(comp1) << 8 | ref1;
}
bool off(const sl_combiner_desc& c) { return c.alpha_test == 0 && comps(c) == 0 && c.alpha_op == SL_AOP_AND; }

TEST_CASE("kit emu64: init is GX's render state after emu64_init") {
    sl_emu64_render_state state{};
    sl_combiner_desc c{};
    state.material.flags = UNLIT | NO_COLOR | NO_DEPTH;
    state.material.alpha_cutoff = 0.5f;
    state.material.debug_name = "kept";
    state.material.blend_equation.color_src = SL_BLEND_FACTOR_DST_COLOR;
    state.cull_all = 1;
    c.stage_count = 5;
    c.alpha_test = 1;
    c.alpha_comp[1] = SL_COMPARE_LESS;
    c.alpha_ref[0] = 9;
    c.alpha_op = SL_AOP_XOR;
    c.early_depth = 1;
    c.fog = 4;
    c.fog_range = 1;
    c.output = SL_COMBINER_OUTPUT_RGBA8;
    c.constant_alpha = 1;
    c.constant_alpha_value = 7;
    c.write = 1;
    c.depth_texture = SL_COMBINER_DEPTH_TEXTURE_ADD;
    c.depth_format = 2;
    sl_emu64_render_init(&state, &c);

    // GX_CULL_BACK, GX_BM_NONE, color writes without alpha writes (emu64_init's), GX_LEQUAL with depth writes.
    const sl_material_desc& m = state.material;
    CHECK_EQ(m.cull, SL_CULL_FRONT);
    CHECK_EQ(state.cull_all, 0);
    CHECK(opaque(m));
    CHECK_EQ(depth(m), depth(NO_ALPHA, SL_DEPTH_LEQUAL));
    CHECK_EQ(m.flags & UNLIT, UNLIT);
    CHECK_EQ(m.alpha_cutoff, 0.5f);
    CHECK_EQ(m.debug_name, "kept");

    // GX_ALWAYS twice, GX_ZT_DISABLE with GX_TF_Z8, GX_FOG_NONE without range adjustment, no destination alpha,
    // and GX_PF_RGBA6_Z24 dithered; the stages stay sl_emu64_combiner_init's.
    CHECK(off(c));
    CHECK_EQ(c.early_depth, 0);
    CHECK_EQ(c.depth_texture, SL_COMBINER_DEPTH_TEXTURE_OFF);
    CHECK_EQ(c.depth_format, SL_COMBINER_DEPTH_Z8);
    CHECK_EQ(c.fog, SL_FOG_NONE);
    CHECK_EQ(c.fog_range, 0);
    CHECK_EQ(c.write, SL_COMBINER_WRITE_VALUE);
    CHECK_EQ(c.constant_alpha, 0);
    CHECK_EQ(c.constant_alpha_value, 0);
    CHECK_EQ(c.output, SL_COMBINER_OUTPUT_RGBA6_DITHER);
    CHECK_EQ(c.stage_count, 5);
}

TEST_CASE("kit emu64: zmode tests depth less, or as the decal mode says") {
    struct Case {
        uint32_t othermode_low, geometry_mode, expected;
    };
    for (const Case& t : std::initializer_list<Case>{
             // No Z_CMP: GX_ALWAYS with Z_UPD's writes, or no test and no writes.
             {0, 0, depth(NO_TEST | NO_DEPTH | NO_ALPHA, SL_DEPTH_LEQUAL)},
             {NOZ_XLU_SURF, 0, depth(NO_TEST | NO_DEPTH | NO_ALPHA, SL_DEPTH_LEQUAL)},
             {Z_UPD, 0, depth(NO_TEST | NO_ALPHA, SL_DEPTH_LEQUAL)},
             {Z_UPD | ZMODE_DEC, G_DECAL_SPECIAL | G_DECAL_GEQUAL, depth(NO_TEST | NO_ALPHA, SL_DEPTH_LEQUAL)},
             // Z_CMP: GX_LESS, writing with Z_UPD.
             {OPA_SURF, 0, depth(NO_ALPHA, SL_DEPTH_LESS)},
             {TEX_EDGE | BLENDER, G_ZBUFFER | G_SHADE, depth(NO_ALPHA, SL_DEPTH_LESS)},
             {XLU_SURF, 0, depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_LESS)},
             {Z_CMP | ZMODE_INTER, G_DECAL_EQUAL, depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_LESS)},
             // A decal: the decal mode's compare, color without alpha unless it is the special GEQUAL one.
             {OPA_DECAL, G_DECAL_LEQUAL, depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_LEQUAL)},
             {OPA_DECAL, G_DECAL_GEQUAL, depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_GEQUAL)},
             {OPA_DECAL, G_DECAL_EQUAL, depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_EQUAL)},
             {OPA_DECAL, G_DECAL_ALWAYS, depth(NO_TEST | NO_DEPTH | NO_ALPHA, SL_DEPTH_LEQUAL)},
             {OPA_DECAL | Z_UPD, G_DECAL_EQUAL, depth(NO_ALPHA, SL_DEPTH_EQUAL)},
             {OPA_DECAL | Z_UPD, G_DECAL_ALWAYS, depth(NO_TEST | NO_ALPHA, SL_DEPTH_LEQUAL)},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_LEQUAL, depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_LEQUAL)},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_GEQUAL, depth(NO_DEPTH | NO_COLOR, SL_DEPTH_GEQUAL)},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_EQUAL, depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_EQUAL)},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_ALWAYS, depth(NO_TEST | NO_DEPTH | NO_ALPHA, SL_DEPTH_LEQUAL)},
         }) {
        Fresh f;
        f.state.material.flags |= UNLIT;
        sl_emu64_zmode(&f.state, t.othermode_low, t.geometry_mode);
        CHECK_EQ(depth(f.state.material), t.expected);
        CHECK_EQ(f.state.material.flags & UNLIT, UNLIT);
        CHECK(opaque(f.state.material));
        CHECK_EQ(f.state.material.cull, SL_CULL_FRONT);
    }
}

TEST_CASE("kit emu64: zmode's writes stay until a decal that tests depth sets them") {
    Fresh f;
    sl_material_desc& m = f.state.material;
    // The special GEQUAL decal writes alpha alone.
    sl_emu64_zmode(&f.state, XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_GEQUAL);
    CHECK_EQ(depth(m), depth(NO_DEPTH | NO_COLOR, SL_DEPTH_GEQUAL));
    // What is not a decal, or does not test depth, leaves the writes so.
    sl_emu64_zmode(&f.state, OPA_SURF, 0);
    CHECK_EQ(depth(m), depth(NO_COLOR, SL_DEPTH_LESS));
    sl_emu64_zmode(&f.state, Z_UPD | ZMODE_DEC, G_DECAL_SPECIAL);
    CHECK_EQ(depth(m), depth(NO_TEST | NO_COLOR, SL_DEPTH_LEQUAL));
    sl_emu64_zmode(&f.state, ZMODE_DEC, G_DECAL_EQUAL);
    CHECK_EQ(depth(m), depth(NO_TEST | NO_DEPTH | NO_COLOR, SL_DEPTH_LEQUAL));
    // The special LEQUAL decal after it writes color again, and no alpha.
    sl_emu64_zmode(&f.state, XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_LEQUAL);
    CHECK_EQ(depth(m), depth(NO_DEPTH | NO_ALPHA, SL_DEPTH_LEQUAL));
    sl_emu64_zmode(&f.state, XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_GEQUAL);
    sl_emu64_zmode(&f.state, OPA_DECAL | Z_UPD, G_DECAL_GEQUAL);
    CHECK_EQ(depth(m), depth(NO_ALPHA, SL_DEPTH_GEQUAL));
}

TEST_CASE("kit emu64: blend_mode blends by source alpha, or by destination alpha for the special decal") {
    struct Case {
        uint32_t othermode_low, geometry_mode;
        sl_blend_factor src, dst; // both ZERO: opaque
    };
    constexpr sl_blend_factor ZERO = SL_BLEND_FACTOR_ZERO, SA = SL_BLEND_FACTOR_SRC_ALPHA,
                              ISA = SL_BLEND_FACTOR_INV_SRC_ALPHA, DA = SL_BLEND_FACTOR_DST_ALPHA,
                              IDA = SL_BLEND_FACTOR_INV_DST_ALPHA;
    for (const Case& t : std::initializer_list<Case>{
             // IM_RD with FORCE_BL blends; either alone does not.
             {OPA_SURF, 0, ZERO, ZERO},
             {TEX_EDGE | BLENDER, 0, ZERO, ZERO},
             {NOZ_OPA_SURF, 0, ZERO, ZERO},
             {XLU_SURF, 0, SA, ISA},
             {NOZ_XLU_SURF, 0, SA, ISA},
             {IM_RD | FORCE_BL, 0, SA, ISA},
             // Only a decal reads the decal mode: the special LEQUAL one blends by the alpha the special GEQUAL one
             // wrote, and that one draws opaque.
             {XLU_SURF, G_DECAL_SPECIAL, SA, ISA},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_LEQUAL, DA, IDA},
             {OPA_DECAL, G_DECAL_SPECIAL | G_DECAL_LEQUAL, DA, IDA},
             {ZMODE_DEC, G_DECAL_SPECIAL, DA, IDA},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_GEQUAL, ZERO, ZERO},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_EQUAL, SA, ISA},
             {XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_ALWAYS, SA, ISA},
             {XLU_DECAL, G_DECAL_GEQUAL, SA, ISA},
             {OPA_DECAL, G_DECAL_SPECIAL | G_DECAL_EQUAL, ZERO, ZERO},
         }) {
        Fresh f;
        sl_material_desc& m = f.state.material;
        // From a blend and from opaque alike.
        for (const bool from_blend : {false, true}) {
            if (from_blend)
                sl_emu64_blend_mode(&f.state, XLU_DECAL, G_DECAL_SPECIAL);
            sl_emu64_blend_mode(&f.state, t.othermode_low, t.geometry_mode);
            if (t.src == ZERO)
                CHECK(opaque(m));
            else
                CHECK(blends(m, t.src, t.dst));
            CHECK_EQ(depth(m), depth(NO_ALPHA, SL_DEPTH_LEQUAL));
        }
    }
}

TEST_CASE("kit emu64: alpha_compare tests the blend alpha and the texture edge alpha") {
    struct Case {
        uint32_t othermode_low;
        uint8_t blend_alpha, tex_edge_alpha;
        uint32_t expected; // 0: off
    };
    constexpr sl_compare GE = SL_COMPARE_GEQUAL, ALWAYS = SL_COMPARE_ALWAYS;
    for (const Case& t : std::initializer_list<Case>{
             // G_AC_THRESHOLD: alpha at least the blend color's.
             {OPA_SURF, 0x80, 144, 0},
             {OPA_SURF | G_AC_THRESHOLD, 0x80, 144, comps(GE, 0x80, ALWAYS, 0)},
             {XLU_SURF | G_AC_THRESHOLD, 0xFF, 144, comps(GE, 0xFF, ALWAYS, 0)},
             {NOZ_OPA_SURF | G_AC_THRESHOLD, 1, 0, comps(GE, 1, ALWAYS, 0)},
             {OPA_SURF | G_AC_DITHER, 0x80, 144, 0},
             {OPA_SURF | 2, 0x80, 144, 0},
             // Coverage times alpha read as alpha, clamped, on a surface neither translucent nor a decal: alpha at
             // least the texture edge's.
             {TEX_EDGE, 0x80, 144, comps(ALWAYS, 0, GE, 144)},
             {TEX_EDGE | BLENDER, 0x80, 1, comps(ALWAYS, 0, GE, 1)},
             {TEX_EDGE | ZMODE_INTER, 0x80, 144, comps(ALWAYS, 0, GE, 144)},
             {AA_EN | CVG_X_ALPHA | ALPHA_CVG_SEL, 0, 200, comps(ALWAYS, 0, GE, 200)},
             {TEX_EDGE | G_AC_DITHER, 0x80, 144, comps(ALWAYS, 0, GE, 144)},
             {TEX_EDGE | CVG_DST_WRAP, 0x80, 144, 0},
             {TEX_EDGE | CVG_DST_FULL, 0x80, 144, 0},
             {TEX_EDGE | CVG_DST_SAVE, 0x80, 144, 0},
             {TEX_EDGE | ZMODE_XLU, 0x80, 144, 0},
             {TEX_EDGE | ZMODE_DEC, 0x80, 144, 0},
             {TEX_EDGE & ~AA_EN, 0x80, 144, 0},
             {TEX_EDGE & ~CVG_X_ALPHA, 0x80, 144, 0},
             {TEX_EDGE & ~ALPHA_CVG_SEL, 0x80, 144, 0},
             // Both, ANDed.
             {TEX_EDGE | G_AC_THRESHOLD, 0x40, 144, comps(GE, 0x40, GE, 144)},
             // GEQUAL 0 keeps every alpha, as ALWAYS does.
             {OPA_SURF | G_AC_THRESHOLD, 0, 144, 0},
             {TEX_EDGE, 0x80, 0, 0},
             {TEX_EDGE | G_AC_THRESHOLD, 0, 0, 0},
             {TEX_EDGE | G_AC_THRESHOLD, 0, 144, comps(ALWAYS, 0, GE, 144)},
             {TEX_EDGE | G_AC_THRESHOLD, 0x40, 0, comps(GE, 0x40, ALWAYS, 0)},
         }) {
        // From a test that is on, with depth tested early, and from one that is off.
        for (const bool from_on : {false, true}) {
            Fresh f;
            sl_combiner_desc& c = f.combiner;
            if (from_on) {
                sl_emu64_alpha_compare(&c, TEX_EDGE | G_AC_THRESHOLD, 0x10, 0x20);
                c.alpha_op = SL_AOP_OR;
                c.early_depth = 1;
            }
            sl_emu64_alpha_compare(&c, t.othermode_low, t.blend_alpha, t.tex_edge_alpha);
            if (t.expected == 0) {
                CHECK(off(c));
            } else {
                CHECK_EQ(c.alpha_test, 1);
                CHECK_EQ(comps(c), t.expected);
                CHECK_EQ(c.alpha_op, SL_AOP_AND);
            }
            CHECK_EQ(c.early_depth, 0);
            CHECK_EQ(c.output, SL_COMBINER_OUTPUT_RGBA6_DITHER);
            CHECK_EQ(depth(f.state.material), depth(NO_ALPHA, SL_DEPTH_LEQUAL));
        }
    }
}

TEST_CASE("kit emu64: cullmode swaps front and back, and both cull every triangle") {
    struct Case {
        uint32_t geometry_mode;
        sl_cull cull;
        uint8_t cull_all;
    };
    for (const Case& t : std::initializer_list<Case>{
             {0, SL_CULL_NONE, 0},
             {G_ZBUFFER | G_SHADE | 0x3000 | 0x100 | 0x800, SL_CULL_NONE, 0},
             {G_CULL_BACK, SL_CULL_BACK, 0},   // GX_CULL_FRONT
             {G_CULL_FRONT, SL_CULL_FRONT, 0}, // GX_CULL_BACK
             {G_CULL_BACK | G_ZBUFFER | G_DECAL_SPECIAL, SL_CULL_BACK, 0},
             {G_CULL_FRONT | G_CULL_BACK, SL_CULL_NONE, 1}, // GX_CULL_ALL
         }) {
        // From each earlier culling.
        for (const uint32_t before : {0u, G_CULL_FRONT, G_CULL_BACK, G_CULL_FRONT | G_CULL_BACK}) {
            Fresh f;
            sl_emu64_cullmode(&f.state, before);
            sl_emu64_cullmode(&f.state, t.geometry_mode);
            CHECK_EQ(f.state.material.cull, t.cull);
            CHECK_EQ(f.state.cull_all, t.cull_all);
            CHECK(opaque(f.state.material));
            CHECK_EQ(depth(f.state.material), depth(NO_ALPHA, SL_DEPTH_LEQUAL));
        }
    }
}

TEST_CASE("kit emu64: the calls set only their own state") {
    Fresh f;
    sl_material_desc& m = f.state.material;
    sl_combiner_desc& c = f.combiner;
    sl_emu64_zmode(&f.state, XLU_DECAL, G_DECAL_SPECIAL | G_DECAL_GEQUAL);
    sl_emu64_blend_mode(&f.state, XLU_SURF, 0);
    sl_emu64_alpha_compare(&c, TEX_EDGE | G_AC_THRESHOLD, 0x40, 144);
    sl_emu64_cullmode(&f.state, G_CULL_FRONT | G_CULL_BACK);
    // Each call after leaves the others' state as it is.
    sl_emu64_cullmode(&f.state, G_CULL_BACK);
    CHECK_EQ(depth(m), depth(NO_DEPTH | NO_COLOR, SL_DEPTH_GEQUAL));
    CHECK(blends(m, SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA));
    CHECK_EQ(comps(c), comps(SL_COMPARE_GEQUAL, 0x40, SL_COMPARE_GEQUAL, 144));
    CHECK_EQ(m.cull, SL_CULL_BACK);
    CHECK_EQ(f.state.cull_all, 0);
    sl_emu64_zmode(&f.state, OPA_SURF, 0);
    CHECK(blends(m, SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA));
    CHECK_EQ(comps(c), comps(SL_COMPARE_GEQUAL, 0x40, SL_COMPARE_GEQUAL, 144));
    CHECK_EQ(m.cull, SL_CULL_BACK);
    sl_emu64_blend_mode(&f.state, OPA_SURF, 0);
    sl_emu64_alpha_compare(&c, OPA_SURF, 0x40, 144);
    CHECK_EQ(depth(m), depth(NO_COLOR, SL_DEPTH_LESS));
    CHECK_EQ(m.cull, SL_CULL_BACK);
    CHECK(opaque(m));
    CHECK(off(c));
    CHECK_EQ(c.output, SL_COMBINER_OUTPUT_RGBA6_DITHER);
}

TEST_CASE("kit emu64: a null description is skipped") {
    sl_emu64_render_init(nullptr, nullptr);
    sl_emu64_zmode(nullptr, OPA_SURF, 0);
    sl_emu64_blend_mode(nullptr, XLU_SURF, 0);
    sl_emu64_alpha_compare(nullptr, TEX_EDGE, 0, 144);
    sl_emu64_cullmode(nullptr, G_CULL_BACK);
    sl_emu64_render_state state{};
    sl_combiner_desc c{};
    c.output = SL_COMBINER_OUTPUT_RGBA8;
    sl_emu64_render_init(&state, nullptr);
    CHECK_EQ(state.material.cull, SL_CULL_FRONT);
    CHECK_EQ(c.output, SL_COMBINER_OUTPUT_RGBA8);
    state.material.cull = SL_CULL_NONE;
    sl_emu64_render_init(nullptr, &c);
    CHECK_EQ(c.output, SL_COMBINER_OUTPUT_RGBA6_DITHER);
    CHECK_EQ(state.material.cull, SL_CULL_NONE);
}

// The blender's first cycle taking the fog color (G_BL_CLR_FOG, othermode low's top two bits), and G_FOG.
constexpr uint32_t BL_FOG = 0xC0000000u, G_FOG = 0x10000;
// G_MW_FOG's multiplier and offset for which emu64 finds the range 1000 to 1127 (500 - -1001 * 500 / 1001, and
// 128000 / 1001 more), the depths 0 and 0.125 before the projection ((1000 - 1000) / 1064, (1127 - 1000) / 1016).
constexpr int16_t ZMULT = 1001, ZOFFSET = -1001;
// GXSetFog's B of 0.5 when it has no depths: a magnitude of 8388638 * 0.5 and a shift of 1.
constexpr uint32_t HALF = 4194319;

uint32_t bits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof b);
    return b;
}
float from_bits(uint32_t b) {
    float f;
    std::memcpy(&f, &b, sizeof f);
    return f;
}

// A projection whose depth is mtx[2][2] and mtx[2][3]; emu64 reads nothing else of the matrix, here NaN.
sl_emu64_projection projection(uint8_t type, float m22, float m23, float nearz, float farz) {
    sl_emu64_projection p;
    for (auto& row : p.mtx)
        for (float& v : row)
            v = from_bits(0xFFC0DEADu);
    p.mtx[2][2] = m22, p.mtx[2][3] = m23;
    p.nearz = nearz, p.farz = farz, p.type = type;
    return p;
}
// Perspective (GX_PERSPECTIVE): -(-mtx[2][3] / (z + mtx[2][2])) takes 0 and 0.125 to 2 and 2.5.
sl_emu64_projection perspective(float nearz, float farz) { return projection(0, -0.625f, -1.25f, nearz, farz); }
// Orthographic (GX_ORTHOGRAPHIC): -((z - mtx[2][3]) / mtx[2][2]) takes 0 and 0.125 to -0 and -0.125.
sl_emu64_projection orthographic(float nearz, float farz) { return projection(1, 1.0f, 0.0f, nearz, farz); }

struct FogValues {
    uint8_t fog;
    uint32_t a, c, magnitude;
    uint8_t shift;
};
FogValues fog_values(const sl_combiner_desc& c, const sl_combiner_params& p) {
    return {c.fog, bits(p.fog_a), bits(p.fog_c), p.fog_b_magnitude, p.fog_b_shift};
}
void check_fog(const FogValues& got, const FogValues& want) {
    CHECK_EQ(got.fog, want.fog);
    CHECK_EQ(got.a, want.a);
    CHECK_EQ(got.c, want.c);
    CHECK_EQ(got.magnitude, want.magnitude);
    CHECK_EQ(got.shift, want.shift);
}

TEST_CASE("kit emu64: fog is linear between the depths the projection gives the fog factors") {
    struct Case {
        int16_t zmult, zoffset;
        sl_emu64_projection projection;
        FogValues want;
    };
    for (const Case& t : std::initializer_list<Case>{
             // startz 2, endz 2.5: A = 1 * 3 / ((3 - 1) * 0.5) = 3, B = 3 / 2 = 0.75 * 2^1, C = 2 / 0.5 = 4; a is
             // A / 2^2, the magnitude 8388638 * 0.75 = 6291478.5 truncated.
             {ZMULT, ZOFFSET, perspective(1.0f, 3.0f), {SL_FOG_LINEAR, 0x3F400000u, 0x40800000u, 6291478, 2}},
             // startz -0, endz -0.125: A = -3 / (4 * -0.125) = 6, B = 1 / 4 = 0.5 * 2^-1, C = -0 / -0.125 = 0; a is
             // A / 2^0.
             {ZMULT, ZOFFSET, orthographic(-3.0f, 1.0f), {SL_FOG_LINEAR, 0x40C00000u, 0, HALF, 0}},
             // any type but 0 is orthographic
             {ZMULT, ZOFFSET, projection(2, 1.0f, 0.0f, -3.0f, 1.0f), {SL_FOG_LINEAR, 0x40C00000u, 0, HALF, 0}},
             // near 0: A = 0, B = 4 / 4 = 1, a mantissa of 1 itself, C = 2 / 0.5 = 4; the magnitude is 8388638 * 1
             {ZMULT, ZOFFSET, perspective(0.0f, 4.0f), {SL_FOG_LINEAR, 0, 0x40800000u, 8388638, 1}},
             // gSPFogPosition(970, 1000)'s factors, 4266 and -4010, give back the range 969 (500 - -4010 * 500 / 4266,
             // truncated) to 999 (128000 / 4266 more), the depths -0.029135339 and -0.00098425197, which a GX
             // perspective with near 47 and far 3000 (mtx[2][2] -47 / 2953, mtx[2][3] -141000 / 2953) takes to
             // startz 1059.8583 and endz 2825.2837: A = 141000 / (2953 * 1765.4254) rounds to 0x3CDD8FFF, one below
             // dividing by each in turn, a is A / 2^2, B = 3000 / 2953 = 0.50796 * 2^1, C = 1059.8583 / 1765.4254.
             {4266,
              -4010,
              projection(0, from_bits(0xBC82624Fu), from_bits(0xC23EFE02u), 47.0f, 3000.0f),
              {SL_FOG_LINEAR, 0x3BDD8000u, 0x3F19A000u, 4261075, 2}},
             // equal near and far: no depths, A 0, B 0.5, C 0
             {ZMULT, ZOFFSET, perspective(2.0f, 2.0f), {SL_FOG_LINEAR, 0, 0, HALF, 1}},
             // equal startz and endz: an mtx[2][2] of 0 takes both depths to -inf, so no depths either
             {ZMULT, ZOFFSET, projection(1, 0.0f, -1.0f, -3.0f, 1.0f), {SL_FOG_LINEAR, 0, 0, HALF, 1}},
             // The range -500 to -128500 (500 - -2 * 500 / -1, and 128000 / -1 more), converted as unsigned:
             // 4294966796 and 4294838796, as floats 4294966784 and 4294838784, give the depths 4036622 and
             // 4227202.5, so startz -4036622 and endz -4227202.5, 190580.5 nearer: C = 21.180666 (0x41A97201),
             // A = -3 / (4 * -190580.5) = 3.9353449e-6 (0x36840C5B), B as above.
             {-1, -2, orthographic(-3.0f, 1.0f), {SL_FOG_LINEAR, 0x36840000u, 0x41A97000u, HALF, 0}},
         }) {
        sl_combiner_desc c{};
        sl_combiner_params p{};
        CHECK_EQ(sl_emu64_fog(&c, &p, BL_FOG, G_FOG, t.zmult, t.zoffset, &t.projection, 0x12345678u), 1);
        check_fog(fog_values(c, p), t.want);
        // G_SETFOGCOLOR's red, green and blue; its alpha is not GX's
        CHECK_EQ(p.fog_color[0], 0x12);
        CHECK_EQ(p.fog_color[1], 0x34);
        CHECK_EQ(p.fog_color[2], 0x56);
    }
}

TEST_CASE("kit emu64: fog's values are the console's, to their bits") {
    struct Case {
        sl_emu64_projection projection;
        FogValues want;
    };
    for (const Case& t : std::initializer_list<Case>{
             // B = 1 / 8 = 0.5 * 2^-2: the shift's -1 is slw's count 63, which shifts the 1 out, and a is
             // A / 0 = 7 / 0, infinite; the shift field keeps -1's low 5 bits.
             {orthographic(-7.0f, 1.0f), {SL_FOG_LINEAR, 0x7F800000u, 0, HALF, 31}},
             // B = 1 / (1 + 2^35), 2^-35 as a float, = 0.5 * 2^-34: a shift of -33, slw's count 31, makes INT_MIN,
             // so a is A / -2^31 = 8 / -2^31.
             {orthographic(-34359738368.0f, 1.0f), {SL_FOG_LINEAR, 0xB1800000u, 0, HALF, 31}},
             // B = inf / inf and A = inf * 0 / ...: the console's default NaN, positive (0x7FC00000; x86's is
             // negative). B is not positive, so it keeps its exponent and a magnitude of 0.
             {perspective(0.0f, INFINITY), {SL_FOG_LINEAR, 0x7FC00000u, 0x40800000u, 0, 1}},
             // A NaN in the matrix carries through, its sign flipped by the negation, its low 12 bits dropped by the
             // register; NaN depths are unequal, so not degenerate.
             {projection(1, 1.0f, from_bits(0xFFC12345u), -3.0f, 1.0f),
              {SL_FOG_LINEAR, 0x7FC12000u, 0x7FC12000u, HALF, 0}},
         }) {
        sl_combiner_desc c{};
        sl_combiner_params p{};
        CHECK_EQ(sl_emu64_fog(&c, &p, BL_FOG, G_FOG, ZMULT, ZOFFSET, &t.projection, 0), 1);
        check_fog(fog_values(c, p), t.want);
    }
}

TEST_CASE("kit emu64: no fog without the blender's fog color, G_FOG or a multiplier") {
    struct Case {
        uint32_t othermode_low, geometry_mode;
        int16_t zmult;
    };
    for (const Case& t : std::initializer_list<Case>{
             {0, G_FOG, ZMULT},
             {0x40000000u | OPA_SURF, G_FOG, ZMULT},
             {0x80000000u, G_FOG | G_ZBUFFER, ZMULT},
             {0x30000000u, G_FOG, ZMULT}, // the second cycle's fog color
             {BL_FOG | OPA_SURF, ~G_FOG, ZMULT},
             {BL_FOG, G_FOG, 0},
         }) {
        // after fog, so each value is set again: GXSetFog(GX_FOG_NONE, 0, 0, 0, 0, color), no depths
        sl_combiner_desc c{};
        sl_combiner_params p{};
        const sl_emu64_projection fog = perspective(1.0f, 3.0f);
        CHECK_EQ(sl_emu64_fog(&c, &p, BL_FOG, G_FOG, ZMULT, ZOFFSET, &fog, 0), 1);
        CHECK_EQ(sl_emu64_fog(&c, &p, t.othermode_low, t.geometry_mode, t.zmult, ZOFFSET, nullptr, 0xAABBCCDDu), 0);
        check_fog(fog_values(c, p), {SL_FOG_NONE, 0, 0, HALF, 1});
        CHECK_EQ(p.fog_color[0], 0xAA);
        CHECK_EQ(p.fog_color[1], 0xBB);
        CHECK_EQ(p.fog_color[2], 0xCC);
    }
}

TEST_CASE("kit emu64: fog sets only its own fields, and skips a null description") {
    sl_combiner_desc c, c0;
    sl_combiner_params p, p0;
    std::memset(&c0, 0x5A, sizeof c0);
    std::memset(&p0, 0x5A, sizeof p0);
    c = c0, p = p0;
    const sl_emu64_projection proj = perspective(1.0f, 3.0f);
    CHECK_EQ(sl_emu64_fog(&c, &p, BL_FOG, G_FOG, ZMULT, ZOFFSET, &proj, 0x12345678u), 1);
    const FogValues want{SL_FOG_LINEAR, 0x3F400000u, 0x40800000u, 6291478, 2};
    check_fog(fog_values(c, p), want);
    c0.fog = c.fog;
    p0.fog_a = p.fog_a, p0.fog_c = p.fog_c, p0.fog_b_magnitude = p.fog_b_magnitude, p0.fog_b_shift = p.fog_b_shift;
    std::memcpy(p0.fog_color, p.fog_color, sizeof p0.fog_color);
    CHECK_EQ(std::memcmp(&c, &c0, sizeof c), 0);
    CHECK_EQ(std::memcmp(&p, &p0, sizeof p), 0);

    sl_combiner_desc c1{};
    sl_combiner_params p1{};
    CHECK_EQ(sl_emu64_fog(nullptr, &p1, BL_FOG, G_FOG, ZMULT, ZOFFSET, &proj, 0x12345678u), 1);
    CHECK_EQ(sl_emu64_fog(&c1, nullptr, BL_FOG, G_FOG, ZMULT, ZOFFSET, &proj, 0x12345678u), 1);
    check_fog(fog_values(c1, p1), want);
    CHECK_EQ(std::memcmp(p1.fog_color, p.fog_color, sizeof p.fog_color), 0);
    CHECK_EQ(sl_emu64_fog(nullptr, nullptr, BL_FOG, G_FOG, ZMULT, ZOFFSET, &proj, 0), 1);
    CHECK_EQ(sl_emu64_fog(nullptr, nullptr, 0, 0, 0, 0, nullptr, 0), 0);
}

TEST_CASE("kit emu64: the render state header compiles as C") { CHECK_EQ(sl_test_emu64_render_mode_c(), 0); }

} // namespace
