// SPDX-License-Identifier: GPL-3.0-or-later
// Materials made at runtime (render.h, sl_material_cache): one material per description as it draws, the parts a
// description's draws ignore left out, the depth offset kept, release after 30 frames unfound, and descriptions the
// render module refuses. Materials are made through the null sink's render module.
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <limits>

namespace {

// sl_init and the null sink's render module for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "material-cache-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// Materials alive and not released.
uint32_t kept() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.materials - s.pending_releases;
}

// One stage that passes the konst color through.
sl_combiner_desc konst_combiner() {
    sl_combiner_desc c{};
    c.stage_count = 1;
    sl_combiner_stage& s = c.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD, 0, 0, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, 0, 0, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR_ZERO;
    s.konst_color = SL_KCSEL_K0;
    s.konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t i = 0; i < 4; ++i)
            c.swap[t][i] = i;
    return c;
}

} // namespace

TEST_CASE("material cache: one material per description, whatever its debug name") {
    Library library;
    sl_material_cache* cache = sl_material_cache_create();
    REQUIRE(cache != nullptr);
    sl_combiner_desc combiner = konst_combiner();
    sl_material_desc a{};
    a.blend = SL_BLEND_OPAQUE;
    a.debug_name = "first";
    a.combiner = &combiner;
    const sl_material first = sl_material_cache_get(cache, &a);
    REQUIRE(first.id != 0);
    CHECK_EQ(kept(), 1u);

    sl_material_desc b = a;
    b.debug_name = "second";
    sl_combiner_desc copy = combiner; // read through the pointer, not by its address
    b.combiner = &copy;
    CHECK_EQ(sl_material_cache_get(cache, &b).id, first.id);

    b.cull = SL_CULL_FRONT;
    const sl_material culled = sl_material_cache_get(cache, &b);
    CHECK(culled.id != 0);
    CHECK(culled.id != first.id);
    copy.alpha_test = 1;
    copy.alpha_comp[0] = SL_ALPHA_COMPARE_GEQUAL;
    copy.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    copy.alpha_ref[0] = 8;
    const sl_material tested = sl_material_cache_get(cache, &b);
    CHECK(tested.id != culled.id);
    b.combiner = nullptr; // the fixed function
    const sl_material fixed = sl_material_cache_get(cache, &b);
    CHECK(fixed.id != tested.id);
    CHECK_EQ(kept(), 4u);
    CHECK_EQ(sl_material_cache_get(cache, &a).id, first.id);
    CHECK_EQ(kept(), 4u);

    sl_material_cache_destroy(cache);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("material cache: the parts a description's draws ignore are left out") {
    Library library;
    sl_material_cache* cache = sl_material_cache_create();
    REQUIRE(cache != nullptr);
    sl_combiner_desc combiner = konst_combiner();
    sl_material_desc a{};
    a.blend = SL_BLEND_OPAQUE;
    a.flags = SL_MATERIAL_NO_DEPTH_TEST;
    a.combiner = &combiner;
    const sl_material first = sl_material_cache_get(cache, &a);
    REQUIRE(first.id != 0);

    sl_combiner_desc other = combiner;
    other.stages[1] = other.stages[0];
    other.stages[15].texcoord = 3;
    other.indirects[0].texture = 2;
    other.texgens[0].source = SL_TEXGEN_FROM_NORMAL;
    other.lighting[0].lit = 1;
    other.lighting[3].lights = 1;
    sl_material_desc b = a;
    b.combiner = &other;
    b.blend_equation = {SL_BLEND_FACTOR_ONE, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD,
                        SL_BLEND_FACTOR_ONE, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD};
    b.depth_compare = SL_DEPTH_GEQUAL;
    // The alpha test's parts with the test off, a depth format without a depth texture and a constant alpha's value
    // without a constant alpha.
    other.alpha_comp[0] = SL_ALPHA_COMPARE_GEQUAL;
    other.alpha_ref[0] = 8;
    other.alpha_op = SL_AOP_OR;
    other.depth_format = SL_COMBINER_DEPTH_Z16;
    other.constant_alpha_value = 128;
    // SL_MATERIAL_UNLIT, which no sink reads, and a bit that names no flag.
    b.flags |= SL_MATERIAL_UNLIT | 0x80000000u;
    CHECK_EQ(sl_material_cache_get(cache, &b).id, first.id);
    CHECK_EQ(kept(), 1u);

    // The same parts count once their counts and flags reach them.
    other.alpha_test = 1;
    const sl_material tested = sl_material_cache_get(cache, &b);
    CHECK(tested.id != first.id);
    other.alpha_test = 0;
    other.depth_texture = SL_COMBINER_DEPTH_TEXTURE_ADD;
    const sl_material depth_texture = sl_material_cache_get(cache, &b);
    CHECK(depth_texture.id != first.id);
    other.depth_format = SL_COMBINER_DEPTH_Z8;
    CHECK(sl_material_cache_get(cache, &b).id != depth_texture.id);
    other.depth_texture = SL_COMBINER_DEPTH_TEXTURE_OFF;
    other.constant_alpha = 1;
    const sl_material constant = sl_material_cache_get(cache, &b);
    CHECK(constant.id != first.id);
    other.constant_alpha_value = 0;
    CHECK(sl_material_cache_get(cache, &b).id != constant.id);
    other.constant_alpha = 0;
    CHECK_EQ(sl_material_cache_get(cache, &b).id, first.id);
    other.channel_count = 1;
    const sl_material lit = sl_material_cache_get(cache, &b);
    CHECK(lit.id != first.id);
    other.channel_count = 2;
    const sl_material lit2 = sl_material_cache_get(cache, &b);
    CHECK(lit2.id != lit.id);
    other.channel_count = 0;
    other.texgen_count = 1;
    CHECK(sl_material_cache_get(cache, &b).id != first.id);
    other.texgen_count = 0;
    other.stage_count = 2;
    CHECK(sl_material_cache_get(cache, &b).id != first.id);
    other.stage_count = 1;
    b.flags = 0;
    const sl_material depth = sl_material_cache_get(cache, &b);
    CHECK(depth.id != first.id);
    // SL_MATERIAL_INDIRECT_STATED, which the draw classes read.
    b.flags = SL_MATERIAL_INDIRECT_STATED;
    CHECK(sl_material_cache_get(cache, &b).id != depth.id);
    b.flags = 0;
    b.blend = SL_BLEND_CUSTOM;
    const sl_material custom = sl_material_cache_get(cache, &b);
    CHECK(custom.id != depth.id);
    b.blend_equation.color_dst = SL_BLEND_FACTOR_ZERO;
    CHECK(sl_material_cache_get(cache, &b).id != custom.id);
    CHECK_EQ(kept(), 14u);
    sl_material_cache_destroy(cache);
}

TEST_CASE("material cache: two depth offsets give two materials, with or without a depth test") {
    Library library;
    sl_material_cache* cache = sl_material_cache_create();
    REQUIRE(cache != nullptr);
    sl_material_desc a{};
    a.blend = SL_BLEND_OPAQUE;
    const sl_material none = sl_material_cache_get(cache, &a);
    REQUIRE(none.id != 0);
    sl_material_desc b = a;
    b.depth_offset = -0.0001f;
    const sl_material nearer = sl_material_cache_get(cache, &b);
    CHECK(nearer.id != 0);
    CHECK(nearer.id != none.id);
    CHECK_EQ(sl_material_cache_get(cache, &b).id, nearer.id);
    CHECK_EQ(kept(), 2u);
    // Without the test, the depth written still moves.
    a.flags = b.flags = SL_MATERIAL_NO_DEPTH_TEST;
    const sl_material untested = sl_material_cache_get(cache, &a);
    CHECK(untested.id != 0);
    CHECK(sl_material_cache_get(cache, &b).id != untested.id);
    CHECK_EQ(kept(), 4u);

    // An offset that is not finite is refused, and not kept.
    b.depth_offset = std::numeric_limits<float>::quiet_NaN();
    CHECK_EQ(sl_material_cache_get(cache, &b).id, 0u);
    b.depth_offset = std::numeric_limits<float>::infinity();
    CHECK_EQ(sl_material_cache_get(cache, &b).id, 0u);
    CHECK_EQ(kept(), 4u);
    sl_material_cache_destroy(cache);
}

TEST_CASE("material cache: a material nothing finds for 30 frames is released") {
    Library library;
    sl_material_cache* cache = sl_material_cache_create();
    REQUIRE(cache != nullptr);
    sl_material_desc opaque{};
    opaque.blend = SL_BLEND_OPAQUE;
    sl_material_desc alpha = opaque;
    alpha.blend = SL_BLEND_ALPHA;
    const sl_material kept_one = sl_material_cache_get(cache, &opaque);
    REQUIRE(kept_one.id != 0);
    REQUIRE(sl_material_cache_get(cache, &alpha).id != 0);
    for (int frame = 0; frame < 30; ++frame) {
        sl_material_cache_advance(cache);
        CHECK_EQ(sl_material_cache_get(cache, &opaque).id, kept_one.id);
    }
    CHECK_EQ(kept(), 2u);
    sl_material_cache_advance(cache);
    CHECK_EQ(kept(), 1u);
    CHECK_EQ(sl_material_cache_get(cache, &opaque).id, kept_one.id);
    const sl_material again = sl_material_cache_get(cache, &alpha);
    CHECK(again.id != 0);
    CHECK_EQ(kept(), 2u);
    sl_material_cache_destroy(cache);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("material cache: a description the render module refuses is not kept") {
    sl_material_desc opaque{};
    opaque.blend = SL_BLEND_OPAQUE;
    {
        // Stopped: every description is refused.
        sl_material_cache* cache = sl_material_cache_create();
        REQUIRE(cache != nullptr);
        CHECK_EQ(sl_material_cache_get(cache, &opaque).id, 0u);
        sl_material_cache_destroy(cache);
    }
    Library library;
    sl_material_cache* cache = sl_material_cache_create();
    REQUIRE(cache != nullptr);
    sl_combiner_desc bad = konst_combiner();
    bad.stage_count = 0;
    sl_material_desc refused = opaque;
    refused.combiner = &bad;
    CHECK_EQ(sl_material_cache_get(cache, &refused).id, 0u);
    CHECK_EQ(kept(), 0u);
    bad.stage_count = 1;
    CHECK(sl_material_cache_get(cache, &refused).id != 0);
    CHECK_EQ(sl_material_cache_get(cache, nullptr).id, 0u);
    CHECK_EQ(sl_material_cache_get(nullptr, &opaque).id, 0u);
    sl_material_cache_advance(nullptr);
    sl_material_cache_destroy(nullptr);
    sl_material_cache_destroy(cache);
}
