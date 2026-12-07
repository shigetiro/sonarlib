// SPDX-License-Identifier: GPL-3.0-or-later
// What a reflected ray sees of the draw it hits, on the CPU (render/hit_records.hpp, render/hit_textures.hpp): each
// material's recipe from its combiner, each draw's record, each mesh's attributes and their places, and the layers of
// the textures' small copies.
#include "render/hit_records.hpp"
#include "render/hit_textures.hpp"

#include <sonar/render.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace {

using sonar::Vector;
using sonar::render::hit_add_one;
using sonar::render::hit_additive;
using sonar::render::hit_alpha_const;
using sonar::render::hit_alpha_ras;
using sonar::render::hit_alpha_tex;
using sonar::render::hit_attributes;
using sonar::render::hit_blended;
using sonar::render::hit_channel;
using sonar::render::hit_channel1;
using sonar::render::hit_constant;
using sonar::render::hit_copied;
using sonar::render::hit_copy_level;
using sonar::render::hit_draw_color;
using sonar::render::hit_lit;
using sonar::render::hit_matrix;
using sonar::render::hit_none;
using sonar::render::hit_rasterized;
using sonar::render::hit_recipe;
using sonar::render::hit_record;
using sonar::render::hit_rgba8;
using sonar::render::hit_sampling;
using sonar::render::hit_swizzle_rrrg;
using sonar::render::hit_swizzle_rrrr;
using sonar::render::hit_vertex_ambient;
using sonar::render::hit_vertex_material;
using sonar::render::HitArena;
using sonar::render::HitAttributes;
using sonar::render::HitLayers;
using sonar::render::HitPlace;
using sonar::render::HitRecipe;
using sonar::render::HitRecord;
using sonar::render::Material;
using sonar::render::Mesh;
using sonar::render::Texture;

// A stage whose color unit is d + lerp(a, b, c) into PREV, sampling texture at coordinates 0, of color 0.
sl_combiner_stage stage(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t texture = SL_COMBINER_NO_TEXTURE) {
    sl_combiner_stage s{};
    s.color = {a, b, c, d, SL_TEV_ADD, 0, 0, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_TEV_ADD, 0, 0, 1, SL_TEVPREV};
    s.texture = texture;
    s.texcoord = 0;
    s.channel = SL_COLOR0A0;
    s.konst_color = SL_KCSEL_1;
    return s;
}

Material combiner(std::initializer_list<sl_combiner_stage> stages) {
    Material m;
    m.has_combiner = true;
    for (const sl_combiner_stage& s : stages)
        m.combiner.stages[m.combiner.stage_count++] = s;
    return m;
}

// The usual first stage: the texture times the rasterized color.
sl_combiner_stage textured() { return stage(SL_CC_ZERO, SL_CC_TEXC, SL_CC_RASC, SL_CC_ZERO, 2); }

uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }

// Konst color 1 and register 1 (REG1) set; register 1's red past 255 and green below 0.
sl_combiner_params constants() {
    sl_combiner_params params{};
    params.konst[1][0] = 200;
    params.konst[1][1] = 100;
    params.konst[1][2] = 50;
    params.konst[1][3] = 25;
    params.registers[2][0] = 300;
    params.registers[2][1] = -5;
    params.registers[2][2] = 7;
    return params;
}

} // namespace

TEST_CASE("hit recipes: a material without a combiner") {
    const HitRecipe r = hit_recipe(Material{});
    CHECK(r.texture == 0);
    CHECK(r.generator == HitRecipe::none);
    CHECK(r.flags == (hit_rasterized | hit_vertex_material | hit_draw_color));
    CHECK(hit_constant(r, nullptr, sl_vec4{1.0f, 0.5f, 0.0f, 1.0f}) == rgba(255, 128, 0, 255));
}

TEST_CASE("hit recipes: a texture times the rasterized color, unlit") {
    const HitRecipe r = hit_recipe(combiner({textured()}));
    CHECK(r.texture == 2);
    CHECK(r.generator == HitRecipe::none);
    CHECK(r.flags == (hit_rasterized | hit_vertex_material));
    CHECK(r.konst == HitRecipe::none);
    CHECK(r.reg == 0);
    CHECK(hit_constant(r, nullptr, sl_vec4{}) == 0xFFFFFFFFu);
}

TEST_CASE("hit recipes: lit, the material the register's and the ambient the vertex's") {
    Material m = combiner({textured()});
    m.combiner.channel_count = 1;
    m.combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_VERTEX, 1, 0, 0};
    CHECK(hit_recipe(m).flags == (hit_rasterized | hit_channel | hit_lit | hit_vertex_ambient));
    // Color 1 without its channel gives zero, not taken.
    m.combiner.stages[0].channel = SL_COLOR1A1;
    CHECK(hit_recipe(m).flags == 0);
    m.combiner.channel_count = 2;
    m.combiner.lighting[1] = {0, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_VERTEX, 0, 0, 0};
    CHECK(hit_recipe(m).flags == (hit_rasterized | hit_channel | hit_vertex_material | hit_channel1));
}

TEST_CASE("hit recipes: a matrix generator of the first coordinates") {
    Material m = combiner({textured()});
    m.combiner.texgen_count = 2;
    m.combiner.texgens[1] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 0, 0, 0, 0};
    m.combiner.stages[0].texcoord = 1;
    const HitRecipe r = hit_recipe(m);
    CHECK(r.texture == 2);
    CHECK(r.generator == 1);
}

TEST_CASE("hit recipes: a projected or normalized generator, another source, or an indirect stage keeps none") {
    Material m = combiner({textured()});
    m.combiner.texgen_count = 1;
    m.combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 1, 0, 0, 0};
    CHECK(hit_recipe(m).texture == HitRecipe::none);
    m.combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 0, 0, 1, 0};
    CHECK(hit_recipe(m).texture == HitRecipe::none);
    m.combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_NORMAL, 0, 0, 0, 0};
    CHECK(hit_recipe(m).texture == HitRecipe::none);
    m.combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 0, 0, 0, 0};
    CHECK(hit_recipe(m).texture == 2);
    m.combiner.indirect_count = 1;
    m.combiner.stages[0].indirect.lookup = 0;
    CHECK(hit_recipe(m).texture == HitRecipe::none);
    // The mesh's second coordinates, as they are, keep none too.
    Material second = combiner({textured()});
    second.combiner.stages[0].texcoord = 1;
    CHECK(hit_recipe(second).texture == HitRecipe::none);
}

TEST_CASE("hit recipes: the textured stage's konst color") {
    const sl_combiner_params params = constants();
    Material m = combiner({stage(SL_CC_ZERO, SL_CC_TEXC, SL_CC_KONST, SL_CC_ZERO, 0)});
    m.combiner.stages[0].konst_color = SL_KCSEL_K1;
    const HitRecipe r = hit_recipe(m);
    CHECK(r.konst == SL_KCSEL_K1);
    CHECK(!(r.flags & hit_rasterized));
    CHECK(hit_constant(r, &params, sl_vec4{}) == rgba(200, 100, 50, 255));
}

TEST_CASE("hit recipes: a later stage's konst channel, and the fractions") {
    const sl_combiner_params params = constants();
    Material m = combiner({textured(), stage(SL_CC_ZERO, SL_CC_CPREV, SL_CC_KONST, SL_CC_ZERO)});
    m.combiner.stages[1].konst_color = SL_KCSEL_K1_A;
    HitRecipe r = hit_recipe(m);
    CHECK(r.konst == SL_KCSEL_K1_A);
    CHECK(hit_constant(r, &params, sl_vec4{}) == rgba(25, 25, 25, 255));
    r.konst = SL_KCSEL_3_4;
    CHECK(hit_constant(r, &params, sl_vec4{}) == rgba(191, 191, 191, 255));
    r.konst = 9; // reads 0, as on the hardware
    CHECK(hit_constant(r, &params, sl_vec4{}) == rgba(0, 0, 0, 255));
    // Stages past the last that writes PREV are not read.
    m.combiner.stages[1].color.dest = SL_TEVREG2;
    CHECK(hit_recipe(m).konst == HitRecipe::none);
}

TEST_CASE("hit recipes: a register's starting value, not one an earlier stage wrote") {
    const sl_combiner_params params = constants();
    Material m = combiner({textured(), stage(SL_CC_ZERO, SL_CC_CPREV, SL_CC_C1, SL_CC_ZERO)});
    HitRecipe r = hit_recipe(m);
    CHECK(r.reg == 2);
    CHECK(hit_constant(r, &params, sl_vec4{}) == rgba(255, 0, 7, 255));
    m.combiner.stages[0].color.dest = SL_TEVREG1;
    r = hit_recipe(m);
    CHECK(r.reg == 0);
    CHECK(r.konst == HitRecipe::none);
}

TEST_CASE("hit recipes: a stage without a texture") {
    const HitRecipe r = hit_recipe(combiner({stage(SL_CC_ZERO, SL_CC_RASC, SL_CC_C0, SL_CC_ZERO)}));
    CHECK(r.texture == HitRecipe::none);
    CHECK(r.reg == 1);
    CHECK(r.flags == (hit_rasterized | hit_vertex_material));
}

namespace {

const float identity[2][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};

HitRecipe lit_recipe() {
    Material m = combiner({textured()});
    m.combiner.channel_count = 1;
    m.combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 1, 0, 0};
    return hit_recipe(m);
}

} // namespace

TEST_CASE("hit records: a rigid draw's words") {
    sl_combiner_params params{};
    const uint8_t material[4] = {10, 20, 30, 40}, ambient[4] = {50, 60, 70, 80};
    std::memcpy(params.material[0], material, 4);
    std::memcpy(params.ambient[0], ambient, 4);
    const HitRecord r = hit_record(lit_recipe(), HitPlace{600, 1200, 30, hit_none}, &params, sl_vec4{}, identity, 7);
    CHECK(r.attributes == 600);
    CHECK(r.indices == 1200);
    CHECK(r.first == 30);
    CHECK(r.positions == hit_none);
    CHECK(r.layer == 7);
    CHECK(r.matrix[0][0] == 1.0f);
    CHECK(r.matrix[1][2] == 0.0f);
    CHECK(r.constant == 0xFFFFFFFFu);
    CHECK(r.material == rgba(10, 20, 30, 40));
    CHECK(r.ambient == rgba(50, 60, 70, 80));
    CHECK(r.flags == (hit_rasterized | hit_channel | hit_lit));
    CHECK(r.sampling == 0);
    const HitRecord wrapped = hit_record(lit_recipe(), HitPlace{600, 1200, 30, hit_none}, &params, sl_vec4{}, identity,
                                         7, hit_sampling(SL_WRAP_MIRROR, SL_WRAP_CLAMP, hit_swizzle_rrrg));
    CHECK(wrapped.sampling == (2u | 1u << 2 | 2u << 4));
}

TEST_CASE("hit records: a skinned draw without indices, and a recipe without a texture") {
    HitRecipe flat = lit_recipe();
    flat.texture = HitRecipe::none;
    const HitRecord r = hit_record(flat, HitPlace{0, hit_none, 0, 4096}, nullptr, sl_vec4{}, identity, 7,
                                   hit_sampling(SL_WRAP_CLAMP, SL_WRAP_CLAMP, hit_swizzle_rrrr));
    CHECK(r.indices == hit_none);
    CHECK(r.positions == 4096);
    CHECK(r.layer == hit_none);
    CHECK(r.sampling == 0); // no layer, nothing sampled
    CHECK(r.material == 0);
}

TEST_CASE("hit matrices: none is the identity, scaled") {
    float out[2][3];
    hit_matrix(nullptr, nullptr, 2.0f, 0.5f, out);
    CHECK(out[0][0] == 2.0f);
    CHECK(out[0][1] == 0.0f);
    CHECK(out[1][1] == 0.5f);
    CHECK(out[1][2] == 0.0f);
}

TEST_CASE("hit matrices: a scroll through a texture matrix, then a post matrix's scale") {
    // s' = 2s + 0.25 (its last two columns summed: 0.125 + 0.125), t' = t - 0.5; then s'' = s', t'' = 3t' + 1.
    const float texture[3][4] = {{2.0f, 0.0f, 0.125f, 0.125f}, {0.0f, 1.0f, 0.0f, -0.5f}, {0, 0, 1, 0}};
    const float post[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 3.0f, 0.0f, 1.0f}, {0, 0, 1, 0}};
    float out[2][3];
    hit_matrix(texture, post, 1.0f, 1.0f, out);
    CHECK(out[0][0] == 2.0f);
    CHECK(out[0][1] == 0.0f);
    CHECK(out[0][2] == 0.25f);
    CHECK(out[1][0] == 0.0f);
    CHECK(out[1][1] == 3.0f);
    CHECK(out[1][2] == -0.5f);
    // And the texels the coordinates span.
    hit_matrix(texture, post, 4.0f, 2.0f, out);
    CHECK(out[0][0] == 8.0f);
    CHECK(out[0][2] == 1.0f);
    CHECK(out[1][2] == -1.0f);
}

TEST_CASE("hit matrices: a swap of s and t") {
    const float post[3][4] = {{0.0f, 1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, {0, 0, 1, 0}};
    float out[2][3];
    hit_matrix(nullptr, post, 1.0f, 1.0f, out);
    CHECK(out[0][1] == 1.0f);
    CHECK(out[1][0] == 1.0f);
    CHECK(out[0][0] == 0.0f);
}

TEST_CASE("hit colors as RGBA8") {
    CHECK(hit_rgba8(0.0f, 1.0f, 0.5f, 2.0f) == rgba(0, 255, 128, 255));
    CHECK(hit_rgba8(-1.0f, std::nanf(""), 0.0f, 0.0f) == 0);
}

TEST_CASE("hit recipes: blended, additive, and alpha-source flags") {
    // Plain (non-combiner) blended and additive materials track all alpha factors.
    {
        Material alpha_plain;
        alpha_plain.blend = SL_BLEND_ALPHA;
        const HitRecipe r = hit_recipe(alpha_plain);
        CHECK(r.flags == (hit_rasterized | hit_vertex_material | hit_draw_color | hit_blended | hit_alpha_tex |
                          hit_alpha_ras | hit_alpha_const));
    }
    {
        Material add_plain;
        add_plain.blend = SL_BLEND_ADD;
        const HitRecipe r = hit_recipe(add_plain);
        CHECK((r.flags & hit_additive) != 0u);
        CHECK((r.flags & hit_add_one) == 0u);
    }
    {
        Material add_one;
        add_one.blend = SL_BLEND_CUSTOM;
        add_one.blend_equation = {SL_BLEND_FACTOR_ONE, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD,
                                  SL_BLEND_FACTOR_ONE, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD};
        const HitRecipe r = hit_recipe(add_one);
        CHECK((r.flags & hit_add_one) != 0u);
        CHECK((r.flags & hit_additive) == 0u);
    }
    // Combiner blended material whose alpha unit reads ONLY TEXA: unused color register alpha does not zero constant.a.
    {
        Material m;
        m.blend = SL_BLEND_ADD;
        m.has_combiner = true;
        m.combiner.stage_count = 1;
        sl_combiner_stage& st = m.combiner.stages[0];
        st.texture = 0;
        st.texcoord = 0;
        st.channel = SL_COLOR_ZERO;
        st.color = {SL_CC_ZERO, SL_CC_TEXC, SL_CC_C0, SL_CC_ZERO, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
        st.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD,
                    SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        const HitRecipe r = hit_recipe(m);
        CHECK((r.flags & hit_additive) != 0u);
        CHECK((r.flags & hit_alpha_tex) != 0u);
        CHECK((r.flags & hit_alpha_ras) == 0u);
        CHECK((r.flags & hit_alpha_const) == 0u);
        sl_combiner_params p{};
        p.registers[1][0] = 200;
        p.registers[1][1] = 100;
        p.registers[1][2] = 50;
        p.registers[1][3] = 0; // unused by alpha unit
        CHECK(hit_constant(r, &p, {}) == rgba(200, 100, 50, 255));
    }
    // Combiner blended material whose alpha unit reads A1 (REG1.a) while color reads C0 (REG0.rgb).
    {
        Material m;
        m.blend = SL_BLEND_ALPHA;
        m.has_combiner = true;
        m.combiner.stage_count = 1;
        sl_combiner_stage& st = m.combiner.stages[0];
        st.texture = 0;
        st.texcoord = 0;
        st.channel = SL_COLOR_ZERO;
        st.color = {SL_CC_ZERO, SL_CC_TEXC, SL_CC_C0, SL_CC_ZERO, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
        st.alpha = {SL_CA_ZERO, SL_CA_TEXA, SL_CA_A1, SL_CA_ZERO, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
        const HitRecipe r = hit_recipe(m);
        CHECK((r.flags & hit_blended) != 0u);
        CHECK((r.flags & (hit_alpha_tex | hit_alpha_const)) == (hit_alpha_tex | hit_alpha_const));
        CHECK(r.alpha_reg == 2);
        sl_combiner_params p{};
        p.registers[1][0] = 255;
        p.registers[1][1] = 128;
        p.registers[1][2] = 64;
        p.registers[2][3] = 96;
        CHECK(hit_constant(r, &p, {}) == rgba(255, 128, 64, 96));
    }
}

namespace {

// FLOAT3 position, FLOAT2 coordinates, UNORM8X4 color: 24 bytes.
struct Vertex {
    float p[3], st[2];
    uint8_t c[4];
};
const Vertex vertices[3] = {{{1, 2, 3}, {0.5f, 0.25f}, {255, 0, 0, 255}},
                            {{4, 5, 6}, {1.0f, 0.0f}, {0, 255, 0, 128}},
                            {{7, 8, 9}, {0.0f, 1.0f}, {0, 0, 255, 0}}};

Mesh three() {
    Mesh m;
    m.vertex_count = 3;
    m.vertex_stride = sizeof(Vertex);
    m.primitive = SL_PRIMITIVE_TRIANGLES;
    m.attribute_count = 3;
    m.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    m.attributes[1] = {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12};
    m.attributes[2] = {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 20};
    return m;
}

} // namespace

TEST_CASE("hit attributes: without indices") {
    Vector<uint8_t> out;
    HitAttributes layout;
    REQUIRE(hit_attributes(three(), vertices, nullptr, out, layout));
    CHECK(layout.vertex_count == 3);
    CHECK(layout.index_count == 0);
    REQUIRE(out.size() == 72);
    float f[5];
    uint32_t c;
    std::memcpy(f, out.data() + 24, 20);
    std::memcpy(&c, out.data() + 44, 4);
    CHECK(f[0] == 4.0f);
    CHECK(f[2] == 6.0f);
    CHECK(f[3] == 1.0f);
    CHECK(f[4] == 0.0f);
    CHECK(c == rgba(0, 255, 0, 128));
}

TEST_CASE("hit attributes: 16-bit indices, one past the vertices clamped") {
    Mesh m = three();
    m.index_format = SL_INDEX_U16;
    m.index_count = 3;
    const uint16_t indices[3] = {2, 0, 9};
    Vector<uint8_t> out;
    HitAttributes layout;
    REQUIRE(hit_attributes(m, vertices, indices, out, layout));
    CHECK(layout.index_count == 3);
    CHECK(layout.index_offset == 72);
    REQUIRE(out.size() == 84);
    uint32_t x[3];
    std::memcpy(x, out.data() + 72, 12);
    CHECK(x[0] == 2);
    CHECK(x[1] == 0);
    CHECK(x[2] == 3);
}

TEST_CASE("hit attributes: without coordinates or color, 0 and white") {
    Mesh m = three();
    m.attribute_count = 1;
    Vector<uint8_t> out;
    HitAttributes layout;
    REQUIRE(hit_attributes(m, vertices, nullptr, out, layout));
    float st[2];
    uint32_t c;
    std::memcpy(st, out.data() + 12, 8);
    std::memcpy(&c, out.data() + 20, 4);
    CHECK(st[0] == 0.0f);
    CHECK(st[1] == 0.0f);
    CHECK(c == 0xFFFFFFFFu);
}

TEST_CASE("hit attributes: a mesh rays do not see, or no vertices") {
    Mesh m = three();
    Vector<uint8_t> out;
    HitAttributes layout;
    m.primitive = SL_PRIMITIVE_LINES;
    CHECK(!hit_attributes(m, vertices, nullptr, out, layout));
    m.primitive = SL_PRIMITIVE_TRIANGLES;
    CHECK(!hit_attributes(m, nullptr, nullptr, out, layout));
}

TEST_CASE("the hit attributes' places") {
    HitArena arena(4096);
    const uint32_t a = arena.take(600);
    const uint32_t b = arena.take(300);
    CHECK(a == 0);
    CHECK(b == 600);
    CHECK(arena.capacity() == 1024);
    // Doubled when nothing fits.
    const uint32_t c = arena.take(500);
    CHECK(c == 900);
    CHECK(arena.capacity() == 2048);
    CHECK(arena.used() == 1400);
    // Freed places merge: a and b together take 900.
    arena.free(a, 600);
    arena.free(b, 300);
    CHECK(arena.take(900) == 0);
    // At most max_words, and not grown for a place that would not fit at the most.
    CHECK(arena.take(4000) == hit_none);
    CHECK(arena.capacity() == 2048);
    CHECK(arena.take(0) == hit_none);
    arena.free(c, 500);
    CHECK(arena.take(3000) == 900);
    CHECK(arena.capacity() == 4096);
}

TEST_CASE("the small copies' layers") {
    HitLayers layers(2, 4);
    CHECK(layers.layers() == 2);
    CHECK(layers.take() == 0);
    CHECK(layers.take() == 1);
    CHECK(layers.take() == 2);
    CHECK(layers.layers() == 4);
    layers.free(1);
    CHECK(layers.used() == 2);
    CHECK(layers.take() == 1);
    CHECK(layers.take() == 3);
    CHECK(layers.take() == hit_none);
    CHECK(layers.missed() == 1);
    CHECK(layers.layers() == 4);

    Texture t;
    CHECK(hit_copied(t));
    t.flags = SL_TEXTURE_COPY_TARGET;
    CHECK(!hit_copied(t));

    CHECK(hit_copy_level(256, 128, 9) == 2);
    CHECK(hit_copy_level(256, 128, 2) == 1);
    CHECK(hit_copy_level(100, 30, 7) == 0);
    CHECK(hit_copy_level(64, 64, 7) == 0);
    CHECK(hit_copy_level(32, 512, 10) == 3);
}
