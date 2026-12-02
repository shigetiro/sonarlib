// SPDX-License-Identifier: GPL-3.0-or-later
// What a ray sees of a cut-out, on the CPU (render/ray_cutouts.hpp): each material's recipe from its combiner, the
// pass set of its alpha test, each texture's alpha mask, how a draw covers, and the words the masks and meshes share.
#include "render/ray_cutouts.hpp"
#include "render/texture_convert.hpp"

#include <sonar/render.h>

#include "sl_test.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>

namespace {

using sonar::Vector;
using sonar::render::cutout_constant;
using sonar::render::cutout_cover;
using sonar::render::cutout_mask;
using sonar::render::cutout_mask_words;
using sonar::render::cutout_multiply;
using sonar::render::cutout_pass;
using sonar::render::cutout_passes;
using sonar::render::cutout_recipe;
using sonar::render::cutout_solid_vertices;
using sonar::render::CutoutConstant;
using sonar::render::CutoutMask;
using sonar::render::CutoutMaskKind;
using sonar::render::CutoutRecipe;
using sonar::render::CutoutWords;
using sonar::render::hit_none;
using sonar::render::hit_vertex_bytes;
using sonar::render::Material;
using sonar::render::RayCover;
using sonar::render::Texture;

// A stage whose alpha unit is d + lerp(a, b, c) into PREV, sampling texture at coordinates 0, of color 0.
sl_combiner_stage stage(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t texture = 0) {
    sl_combiner_stage s{};
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_TEV_ADD, 0, 0, 1, SL_TEVPREV};
    s.alpha = {a, b, c, d, SL_TEV_ADD, 0, 0, 1, SL_TEVPREV};
    s.texture = texture;
    s.texcoord = 0;
    s.channel = SL_COLOR0A0;
    s.konst_color = SL_KCSEL_1;
    s.konst_alpha = SL_KCSEL_1;
    return s;
}

// A combiner of the stages with GX's usual swap tables, kept where its alpha is past 0.
Material combiner(std::initializer_list<sl_combiner_stage> stages) {
    Material m;
    m.has_combiner = true;
    for (const sl_combiner_stage& s : stages)
        m.combiner.stages[m.combiner.stage_count++] = s;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            m.combiner.swap[t][c] = c;
    m.combiner.alpha_test = 1;
    m.combiner.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
    m.combiner.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    m.combiner.alpha_op = SL_AOP_AND;
    return m;
}

// The usual cut-out: the texture's alpha times the rasterized alpha.
sl_combiner_stage texture_times_vertex() { return stage(SL_CA_ZERO, SL_CA_TEXA, SL_CA_RASA, SL_CA_ZERO); }

uint32_t count(const uint32_t (&pass)[8]) {
    uint32_t n = 0;
    for (uint32_t a = 0; a < 256; ++a)
        n += cutout_passes(pass, a);
    return n;
}

} // namespace

TEST_CASE("the alphas an alpha test and a cutoff keep") {
    uint32_t pass[8];
    const uint8_t greater[2] = {SL_ALPHA_COMPARE_GREATER, SL_ALPHA_COMPARE_ALWAYS}, refs[2] = {0, 0};
    cutout_pass(true, greater, refs, SL_AOP_AND, 0.0f, pass);
    CHECK(!cutout_passes(pass, 0));
    CHECK(cutout_passes(pass, 1));
    CHECK(cutout_passes(pass, 255));
    CHECK_EQ(count(pass), 255u);
    // Off, every alpha; a cutoff of one half from 128.
    cutout_pass(false, greater, refs, SL_AOP_AND, 0.0f, pass);
    CHECK_EQ(count(pass), 256u);
    cutout_pass(false, greater, refs, SL_AOP_AND, 0.5f, pass);
    CHECK(!cutout_passes(pass, 127));
    CHECK(cutout_passes(pass, 128));
    // Two compares joined: between 64 and 192 by AND, outside by XOR of the same.
    const uint8_t band[2] = {SL_ALPHA_COMPARE_GEQUAL, SL_ALPHA_COMPARE_LEQUAL}, ends[2] = {64, 192};
    cutout_pass(true, band, ends, SL_AOP_AND, 0.0f, pass);
    CHECK_EQ(count(pass), 129u);
    CHECK(!cutout_passes(pass, 63));
    CHECK(cutout_passes(pass, 64));
    CHECK(cutout_passes(pass, 192));
    CHECK(!cutout_passes(pass, 193));
    cutout_pass(true, band, ends, SL_AOP_XOR, 0.0f, pass);
    CHECK_EQ(count(pass), 127u);
}

TEST_CASE("GX's product of alphas") {
    CHECK_EQ(cutout_multiply(255, 255), 255u);
    CHECK_EQ(cutout_multiply(200, 255), 200u);
    CHECK_EQ(cutout_multiply(255, 0), 0u);
    CHECK_EQ(cutout_multiply(128, 128), 64u);
}

TEST_CASE("a cut-out's recipe from its combiner") {
    // The texture's alpha times the vertex's, with no lighting channels.
    {
        const CutoutRecipe r = cutout_recipe(combiner({texture_times_vertex()}));
        CHECK(r.followed);
        CHECK(r.combiner);
        CHECK(!r.channels);
        CHECK(r.vertex);
        CHECK(!r.zero);
        CHECK_EQ(r.texture, 0);
        CHECK_EQ(r.generator, CutoutRecipe::none);
        CHECK_EQ(r.factor_count, 0);
        CHECK(!cutout_passes(r.pass, 0));
        CHECK(cutout_passes(r.pass, 1));
    }
    // Through a matrix generator of coordinates 0, and times a konst alpha in a second stage.
    {
        sl_combiner_stage second = stage(SL_CA_ZERO, SL_CA_APREV, SL_CA_KONST, SL_CA_ZERO, SL_COMBINER_NO_TEXTURE);
        second.konst_alpha = SL_KCSEL_K0_A;
        Material m = combiner({stage(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA, 3), second});
        m.combiner.texgen_count = 1;
        m.combiner.texgens[0].type = SL_TEXGEN_MATRIX;
        m.combiner.texgens[0].source = SL_TEXGEN_FROM_TEXCOORD0;
        const CutoutRecipe r = cutout_recipe(m);
        CHECK(r.followed);
        CHECK(!r.vertex);
        CHECK_EQ(r.texture, 3);
        CHECK_EQ(r.generator, 0);
        REQUIRE_EQ(r.factor_count, 1);
        CHECK(r.factors[0].kind == CutoutConstant::konst);
        sl_combiner_params params{};
        params.konst[0][3] = 128;
        CHECK_EQ(cutout_constant(r, &params, sl_vec4{}), 128u);
        CHECK_EQ(cutout_constant(r, nullptr, sl_vec4{}), 0u);
    }
    // A projected generator, a lit channel's alpha, or a sum of two alphas is not followed.
    {
        Material m = combiner({texture_times_vertex()});
        m.combiner.texgen_count = 1;
        m.combiner.texgens[0].type = SL_TEXGEN_MATRIX;
        m.combiner.texgens[0].source = SL_TEXGEN_FROM_TEXCOORD0;
        m.combiner.texgens[0].projected = 1;
        CHECK(!cutout_recipe(m).followed);
    }
    {
        Material m = combiner({texture_times_vertex()});
        m.combiner.channel_count = 1;
        m.combiner.lighting[2].lit = 1;
        const CutoutRecipe r = cutout_recipe(m);
        CHECK(!r.followed);
        CHECK(r.channels);
        CHECK(cutout_cover(r, nullptr, true, true, 255) == RayCover::cutout_unseen);
    }
    CHECK(!cutout_recipe(combiner({stage(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA)})).factor_count);
    CHECK(!cutout_recipe(combiner({stage(SL_CA_TEXA, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA)})).followed);
    // An unlit channel from the material: its alpha a constant.
    {
        Material m = combiner({texture_times_vertex()});
        m.combiner.channel_count = 1;
        m.combiner.lighting[2].material_source = SL_CHANNEL_FROM_REGISTER;
        const CutoutRecipe r = cutout_recipe(m);
        CHECK(r.followed);
        CHECK(!r.vertex);
        REQUIRE_EQ(r.factor_count, 1);
        CHECK(r.factors[0].kind == CutoutConstant::material);
    }
    // A zero rasterized color: 0 at every hit.
    {
        sl_combiner_stage s = texture_times_vertex();
        s.channel = SL_COLOR_ZERO;
        const CutoutRecipe r = cutout_recipe(combiner({s}));
        CHECK(r.followed);
        CHECK(r.zero);
        CHECK(cutout_cover(r, nullptr, true, true, cutout_constant(r, nullptr, sl_vec4{})) == RayCover::cutout_unseen);
    }
    // Without a combiner: texture 0, the vertex's alpha and the draw's color's, by its cutoff.
    {
        Material m;
        m.alpha_cutoff = 0.5f;
        const CutoutRecipe r = cutout_recipe(m);
        CHECK(r.followed);
        CHECK(!r.combiner);
        CHECK(r.vertex);
        CHECK_EQ(r.texture, 0);
        REQUIRE_EQ(r.factor_count, 1);
        CHECK(r.factors[0].kind == CutoutConstant::color);
        CHECK_EQ(cutout_constant(r, nullptr, sl_vec4{1, 1, 1, 0.5f}), 128u);
        CHECK(cutout_passes(r.pass, 128));
        CHECK(!cutout_passes(r.pass, 127));
    }
}

TEST_CASE("a texture's alpha mask") {
    Vector<uint32_t> words;
    CutoutMask mask;
    Texture t;
    t.width = 2;
    t.height = 2;
    t.format = SL_TEXTURE_RGBA8;
    const uint8_t texels[16] = {1, 2, 3, 0, 4, 5, 6, 255, 7, 8, 9, 128, 0, 0, 0, 255};
    REQUIRE(cutout_mask(t, texels, words, mask));
    CHECK(mask.kind == CutoutMaskKind::mask);
    CHECK_EQ(mask.width, 2u);
    CHECK_EQ(mask.height, 2u);
    REQUIRE_EQ(words.size(), size_t{1});
    CHECK_EQ(cutout_mask_words(mask), 1u);
    CHECK_EQ(words[0], 0u | 255u << 8 | 128u << 16 | 255u << 24);
    // Every alpha 255, or a format without alpha: solid, no words.
    const uint8_t opaque[16] = {1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255, 0, 0, 0, 255};
    REQUIRE(cutout_mask(t, opaque, words, mask));
    CHECK(mask.kind == CutoutMaskKind::solid);
    CHECK(words.empty());
    CHECK_EQ(cutout_mask_words(mask), 0u);
    t.format = SL_TEXTURE_RGB565;
    REQUIRE(cutout_mask(t, texels, words, mask));
    CHECK(mask.kind == CutoutMaskKind::solid);
    // No data, a copy target or BC7: unknown.
    t.format = SL_TEXTURE_RGBA8;
    REQUIRE(cutout_mask(t, nullptr, words, mask));
    CHECK(mask.kind == CutoutMaskKind::unknown);
    t.flags = SL_TEXTURE_COPY_TARGET;
    REQUIRE(cutout_mask(t, texels, words, mask));
    CHECK(mask.kind == CutoutMaskKind::unknown);
    t.flags = 0;
    t.format = SL_TEXTURE_BC7;
    REQUIRE(cutout_mask(t, texels, words, mask));
    CHECK(mask.kind == CutoutMaskKind::unknown);
    // One byte a texel, as it is; past 256 a side, every other column.
    Vector<uint8_t> wide;
    REQUIRE(wide.resize(512 * 2));
    for (uint32_t i = 0; i < wide.size(); ++i)
        wide[i] = static_cast<uint8_t>(i % 512 < 256 ? 0 : 200);
    t.width = 512;
    t.height = 2;
    t.format = SL_TEXTURE_R8;
    REQUIRE(cutout_mask(t, wide.data(), words, mask));
    CHECK(mask.kind == CutoutMaskKind::mask);
    CHECK_EQ(mask.width, 256u);
    CHECK_EQ(mask.height, 1u);
    REQUIRE_EQ(words.size(), size_t{64});
    CHECK_EQ(words[0], 0u);
    CHECK_EQ(words[63], 0xC8C8C8C8u);
}

TEST_CASE("a block texture's alpha mask, read from its blocks' alphas alone") {
    // Against the mask of the level decoded whole (texture_convert.hpp), sampled as cutout_mask samples: odd sides past
    // 256 with edge blocks, blocks of every BC1 mode.
    uint32_t seed = 12345;
    const auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<uint8_t>(seed >> 24);
    };
    const uint32_t w = 509, h = 9, blocks = ((w + 3) / 4) * ((h + 3) / 4);
    Vector<uint8_t> data, decoded;
    REQUIRE(data.resize(size_t{blocks} * 16));
    REQUIRE(decoded.resize(size_t{w} * h * 4));
    for (const sl_texture_format format : {SL_TEXTURE_BC1, SL_TEXTURE_BC2, SL_TEXTURE_BC3}) {
        for (uint8_t& b : data)
            b = next();
        Texture t;
        t.width = w;
        t.height = h;
        t.format = format;
        Vector<uint32_t> words;
        CutoutMask mask;
        REQUIRE(cutout_mask(t, data.data(), words, mask));
        if (format == SL_TEXTURE_BC1)
            sonar::render::bc1_to_rgba8(data.data(), w, h, decoded.data());
        else if (format == SL_TEXTURE_BC2)
            sonar::render::bc2_to_rgba8(data.data(), w, h, decoded.data());
        else
            sonar::render::bc3_to_rgba8(data.data(), w, h, decoded.data());
        REQUIRE(mask.kind == CutoutMaskKind::mask);
        CHECK_EQ(mask.width, 254u);
        CHECK_EQ(mask.height, 4u);
        uint32_t differ = 0;
        for (uint32_t y = 0; y < mask.height; ++y)
            for (uint32_t x = 0; x < mask.width; ++x) {
                const uint32_t i = y * mask.width + x, sx = std::min(x * 2, w - 1), sy = std::min(y * 2, h - 1);
                differ += ((words[i / 4] >> (8 * (i % 4))) & 255u) != decoded[(size_t{sy} * w + sx) * 4 + 3];
            }
        CHECK_EQ(differ, 0u);
    }
    // BC1: blocks of four colors are opaque, so are those of three colors without the fourth index inside the level.
    Texture t;
    t.width = 6;
    t.height = 2;
    t.format = SL_TEXTURE_BC1;
    uint8_t two[16] = {0x00, 0x20, 0x00, 0x10, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x10, 0x00, 0x20, 0xAA, 0xAA, 0xFF, 0xFF};
    Vector<uint32_t> words;
    CutoutMask mask;
    REQUIRE(cutout_mask(t, two, words, mask));
    CHECK(mask.kind == CutoutMaskKind::solid); // the second's index 3 texels lie in its rows past the level's 2
    two[13] = 0xAB;                            // row 1's first texel at index 3
    REQUIRE(cutout_mask(t, two, words, mask));
    CHECK(mask.kind == CutoutMaskKind::mask);
    t.width = 5; // the second block's first column alone inside the level
    two[13] = 0xEA;
    REQUIRE(cutout_mask(t, two, words, mask));
    CHECK(mask.kind == CutoutMaskKind::solid);
}

TEST_CASE("how a cut-out draw covers") {
    const CutoutRecipe r = cutout_recipe(combiner({texture_times_vertex()}));
    CutoutMask varied, solid, unknown;
    varied.kind = CutoutMaskKind::mask;
    varied.width = varied.height = 4;
    solid.kind = CutoutMaskKind::solid;
    // Tested at its hits where its texture's alpha or its vertices' vary, when its mesh is in the words.
    CHECK(cutout_cover(r, &varied, true, true, 255) == RayCover::cutout);
    CHECK(cutout_cover(r, &varied, false, true, 255) == RayCover::cutout_unseen);
    CHECK(cutout_cover(r, &solid, true, false, 255) == RayCover::cutout);
    CHECK(cutout_cover(r, &unknown, true, true, 255) == RayCover::cutout_unseen);
    // Otherwise whole where its constant passes, unseen where it does not.
    CHECK(cutout_cover(r, &solid, true, true, 255) == RayCover::cutout_whole);
    CHECK(cutout_cover(r, nullptr, false, true, 255) == RayCover::cutout_whole);
    CHECK(cutout_cover(r, &varied, true, true, 0) == RayCover::cutout_unseen);
    // A test every alpha passes: whole.
    Material always = combiner({texture_times_vertex()});
    always.combiner.alpha_comp[0] = SL_ALPHA_COMPARE_ALWAYS;
    CHECK(cutout_cover(cutout_recipe(always), &varied, false, false, 0) == RayCover::cutout_whole);
}

TEST_CASE("the vertices' alphas and the shared words") {
    Vector<uint8_t> attributes;
    REQUIRE(attributes.resize(2 * hit_vertex_bytes));
    for (uint32_t i = 0; i < attributes.size(); ++i)
        attributes[i] = 255;
    CHECK(cutout_solid_vertices(attributes, 2));
    CHECK(!cutout_solid_vertices(attributes, 3));
    attributes[hit_vertex_bytes + 23] = 254;
    CHECK(!cutout_solid_vertices(attributes, 2));
    CHECK(cutout_solid_vertices(attributes, 1));

    CutoutWords words(64);
    const uint32_t some[3] = {7, 8, 9};
    const uint32_t at = words.put(some, 3);
    REQUIRE(at != hit_none);
    CHECK_EQ(words.words()[at + 2], 9u);
    CHECK_EQ(words.written_first(), at);
    CHECK_EQ(words.written_end(), at + 3);
    words.clear_written();
    CHECK_EQ(words.written_first(), words.written_end());
    const uint32_t more = words.put(some, 2);
    REQUIRE(more != hit_none);
    CHECK_EQ(words.written_end() - words.written_first(), 2u);
    Vector<uint32_t> big;
    REQUIRE(big.resize(65));
    CHECK_EQ(words.put(big.data(), 65), hit_none);
}
