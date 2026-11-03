// emu64's materials: the state emu64_init leaves, the setters' dirty flags, dirty_check's colors, fill color,
// combine mode, render state, fog and lighting channels, what rectangles set and later draws keep, the generators
// and lighting channel a draw's description has, one material per look across draws and frames, and what the kit
// refuses. The combine mode's stages and the render state's values are emu64::combine's, zmode's, alpha_compare's
// and fog's, which their own tests check; here they are expected where emu64's dirty_check and rectangles call them.
// Materials are made through the null sink's render module. Expected values come from emu64.c in the Animal
// Crossing decompilation.
#include <sonar/emu64/material.h>
#include <sonar/sonar.h>

#include "combine.hpp"
#include "material.hpp"
#include "render_mode.hpp"

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>

extern "C" int sl_test_emu64_material_c(void);

namespace {

namespace emu64 = sonar::emu64;

// gbi.h's othermode, geometry mode and combiner bits.
constexpr uint32_t G_AC_THRESHOLD = 1, Z_CMP = 0x10, Z_UPD = 0x20, BL_FOG = 3u << 30;
constexpr uint32_t G_CYC_2CYCLE = 1u << 20, G_CYC_COPY = 2u << 20;
constexpr uint32_t G_CULL_FRONT = 0x200, G_CULL_BACK = 0x400, G_FOG = 0x10000, G_LIGHTING = 0x20000,
                   G_LIGHTING_POSITIONAL = 0x400000;
constexpr uint32_t TEXEL0 = 1, SHADE = 4, C_0 = 31, A_TEXEL0 = 1, A_SHADE = 4, A_0 = 7;

constexpr uint32_t depth_flags = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;

// sl_init and the null sink's render module for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "kit-emu64-material-test";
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

// gsDPSetCombineLERP's two words, laid out as gbi.h's GCCc0w0, GCCc1w0, GCCc0w1 and GCCc1w1 lay them.
struct Words {
    uint32_t w0, w1;
};
Words setcombine(uint32_t a0, uint32_t b0, uint32_t c0, uint32_t d0, uint32_t Aa0, uint32_t Ab0, uint32_t Ac0,
                 uint32_t Ad0, uint32_t a1, uint32_t b1, uint32_t c1, uint32_t d1, uint32_t Aa1, uint32_t Ab1,
                 uint32_t Ac1, uint32_t Ad1) {
    return {SL_EMU64_G_SETCOMBINE << 24 | (a0 & 15) << 20 | (c0 & 31) << 15 | (Aa0 & 7) << 12 | (Ac0 & 7) << 9 |
                (a1 & 15) << 5 | (c1 & 31),
            (b0 & 15) << 28 | (b1 & 15) << 24 | (Aa1 & 7) << 21 | (Ac1 & 7) << 18 | (d0 & 7) << 15 | (Ab0 & 7) << 12 |
                (Ad0 & 7) << 9 | (d1 & 7) << 6 | (Ab1 & 7) << 3 | (Ad1 & 7)};
}
// G_CC_SHADE and G_CC_MODULATEIDECALA's texel times shade, in both cycles.
const Words shade =
    setcombine(C_0, C_0, C_0, SHADE, A_0, A_0, A_0, A_SHADE, C_0, C_0, C_0, SHADE, A_0, A_0, A_0, A_SHADE);
// A G_SETCOMBINE_TEV mode whose stages read coordinates 0 and 1.
constexpr Words tev = {0xD0F2FE17u, 0xF8AFF04Fu};
const Words modulate =
    setcombine(TEXEL0, C_0, SHADE, C_0, A_0, A_0, A_0, A_TEXEL0, TEXEL0, C_0, SHADE, C_0, A_0, A_0, A_0, A_TEXEL0);

// A unit's inputs, a to d from the high byte, and a stage's texture, coordinates and channel.
uint32_t inputs(const sl_combiner_unit& u) {
    return uint32_t{u.a} << 24 | uint32_t{u.b} << 16 | uint32_t{u.c} << 8 | u.d;
}
constexpr uint32_t in(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return a << 24 | b << 16 | c << 8 | d; }
constexpr uint32_t order(uint32_t texture, uint32_t texcoord, uint32_t channel) {
    return texture << 16 | texcoord << 8 | channel;
}
uint32_t order(const sl_combiner_stage& s) { return order(s.texture, s.texcoord, s.channel); }
constexpr uint32_t RAS = order(SL_COMBINER_NO_TEXTURE, 0, SL_COLOR0A0);
constexpr uint32_t NONE = order(SL_COMBINER_NO_TEXTURE, 0, SL_COLOR_ZERO);

// A channel as core describes one.
bool unlit(const sl_combiner_lighting& l, sl_channel_source material) {
    return l.lit == 0 && l.material_source == material && l.ambient_source == SL_CHANNEL_FROM_REGISTER &&
           l.lights == 0 && l.diffuse == SL_DIFFUSE_NONE && l.attenuation == SL_ATTENUATION_NONE;
}

// Whether two combiners have the same stages.
bool same_stages(const sl_combiner_desc& a, const sl_combiner_desc& b) {
    return a.stage_count == b.stage_count &&
           std::memcmp(a.stages, b.stages, sizeof(sl_combiner_stage) * a.stage_count) == 0;
}

// The texture maps a combiner's stages fetch.
uint8_t sampled(const sl_combiner_desc& c) {
    uint32_t mask = 0;
    for (uint8_t i = 0; i < c.stage_count; ++i)
        if (c.stages[i].texture != SL_COMBINER_NO_TEXTURE)
            mask |= 1u << (c.stages[i].texture & 7);
    return static_cast<uint8_t>(mask);
}

// GX's TEV stages as emu64_init and then a combine mode leave them.
sl_combiner_desc combined(Words w, uint32_t cycle_type = 0) {
    sl_combiner_desc c{};
    emu64::combiner_init(&c);
    emu64::combine(&c, w.w0, w.w1, cycle_type);
    return c;
}

// The materials for one test case, destroyed at its end.
class Materials {
  public:
    Materials() : m(sl_emu64_materials_create()) { REQUIRE(m != nullptr); }
    ~Materials() { sl_emu64_materials_destroy(m); }
    Materials(const Materials&) = delete;
    Materials& operator=(const Materials&) = delete;

    // A draw's material, and the description the kit made it from.
    sl_emu64_draw_material draw(uint32_t kind = SL_EMU64_DRAW_TRIANGLES, uint32_t tile = 0) {
        sl_emu64_draw_material out;
        std::memset(&out, 0xA5, sizeof out);
        REQUIRE_EQ(sl_emu64_material(m, kind, tile, &out), 1);
        desc = emu64::last_description(*m);
        REQUIRE(desc.combiner != nullptr);
        combiner = *desc.combiner;
        return out;
    }

    sl_emu64_materials* m;
    sl_material_desc desc{};
    sl_combiner_desc combiner{};
};

} // namespace

TEST_CASE("kit emu64 materials: the state emu64_init leaves") {
    Library library;
    Materials t;
    const sl_emu64_draw_material out = t.draw();
    CHECK(out.material.id != 0);
    CHECK_EQ(out.reserved, 0);
    CHECK_EQ(out.cull_all, 0);
    // dirty_check maps the zeroed combine mode, othermode and geometry mode.
    const sl_combiner_desc gx = combined({0, 0});
    CHECK(same_stages(t.combiner, gx));
    CHECK_EQ(out.combine_path, emu64::combine(nullptr, 0, 0, 0).path);
    CHECK_EQ(t.desc.blend, SL_BLEND_OPAQUE);
    CHECK_EQ(t.desc.cull, SL_CULL_NONE);
    CHECK_EQ(t.desc.flags, depth_flags | SL_MATERIAL_NO_ALPHA_WRITE);
    CHECK_EQ(t.desc.depth_compare, SL_DEPTH_LEQUAL);
    CHECK_EQ(t.desc.alpha_cutoff, 0.0f);
    CHECK_EQ(t.combiner.alpha_test, 0);
    CHECK_EQ(t.combiner.fog, SL_FOG_NONE);
    CHECK_EQ(t.combiner.output, SL_COMBINER_OUTPUT_RGBA6_DITHER);
    // REG0 to REG2 and the ambient color are set from emu64's zeroed colors; the material colors are GXInit's white.
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK_EQ(out.params.registers[r][c], 0);
    for (int c = 0; c < 4; ++c) {
        CHECK_EQ(out.params.ambient[0][c], 0);
        CHECK_EQ(out.params.material[0][c], 255);
        CHECK_EQ(out.params.material[1][c], 255);
    }
    CHECK(out.params.fog_a == 0.0f && out.params.fog_c == 0.0f);

    // G_CC_SHADE reads the vertex's color through one unlit channel. A stage's texture map is sampled, as GX fetches
    // it, whether or not the stage reads it; a texture's coordinates come from generator 0, TEX0 through its matrix.
    sl_emu64_set_combine(t.m, shade.w0, shade.w1);
    sl_emu64_draw_material lit = t.draw();
    CHECK_EQ(lit.textures, sampled(combined(shade)));
    CHECK_EQ(t.combiner.channel_count, 1);
    CHECK(unlit(t.combiner.lighting[0], SL_CHANNEL_FROM_VERTEX));
    CHECK(unlit(t.combiner.lighting[2], SL_CHANNEL_FROM_VERTEX));
    CHECK_EQ(t.combiner.lighting[1].lit + t.combiner.lighting[1].material_source, 0);
    sl_emu64_set_combine(t.m, modulate.w0, modulate.w1);
    lit = t.draw();
    CHECK(same_stages(t.combiner, combined(modulate)));
    CHECK_EQ(lit.textures, 1);
    CHECK_EQ(t.combiner.texgen_count, 1);
    CHECK_EQ(t.combiner.texgens[0].type, SL_TEXGEN_MATRIX);
    CHECK_EQ(t.combiner.texgens[0].source, SL_TEXGEN_FROM_TEXCOORD0);
    CHECK_EQ(t.combiner.texgens[0].projected + t.combiner.texgens[0].abc1, 0);
}

TEST_CASE("kit emu64 materials: colors reach the registers as dirty_check sets them") {
    Materials t;
    sl_emu64_set_prim_color(t.m, 0x11223344u, 0x80);
    sl_emu64_set_env_color(t.m, 0x55667788u);
    // RGBA5551 0x07C1: green's five bits, in the top five of a byte.
    sl_emu64_set_fill_color(t.m, 0x07C10000u);
    sl_emu64_draw_material out = t.draw();
    CHECK_EQ(out.material.id, 0u); // the render module is stopped
    const int16_t reg0[4] = {0, 0xF8, 0, 0x80}, reg1[4] = {0x11, 0x22, 0x33, 0x44}, reg2[4] = {0x55, 0x66, 0x77, 0x88};
    CHECK_EQ(std::memcmp(out.params.registers[1], reg0, sizeof reg0), 0);
    CHECK_EQ(std::memcmp(out.params.registers[2], reg1, sizeof reg1), 0);
    CHECK_EQ(std::memcmp(out.params.registers[3], reg2, sizeof reg2), 0);
    // The fill color's low half and blue: 0x003F is blue's five bits and alpha.
    sl_emu64_set_fill_color(t.m, 0x07C1003Fu);
    CHECK_EQ(t.draw().params.registers[1][2], 0);
    sl_emu64_set_fill_color(t.m, 0x003F0000u);
    out = t.draw();
    CHECK_EQ(out.params.registers[1][1], 0);
    CHECK_EQ(out.params.registers[1][2], 0xF8);
    // The LOD fraction alone changes REG0's alpha; the primitive color keeps its own.
    sl_emu64_set_prim_color(t.m, 0x11223344u, 0x10);
    out = t.draw();
    CHECK_EQ(out.params.registers[1][3], 0x10);
    CHECK_EQ(std::memcmp(out.params.registers[2], reg1, sizeof reg1), 0);
}

TEST_CASE("kit emu64 materials: a new blend color reaches the alpha test only when othermode low is dirtied") {
    Materials t;
    sl_emu64_set_blend_color(t.m, 0x00000020u);
    sl_emu64_set_othermode_low(t.m, G_AC_THRESHOLD);
    t.draw();
    CHECK_EQ(t.combiner.alpha_test, 1);
    CHECK_EQ(t.combiner.alpha_comp[0], SL_COMPARE_GEQUAL);
    CHECK_EQ(t.combiner.alpha_ref[0], 0x20);
    sl_emu64_set_blend_color(t.m, 0x00000040u);
    t.draw();
    CHECK_EQ(t.combiner.alpha_ref[0], 0x20);
    sl_emu64_set_othermode_low(t.m, G_AC_THRESHOLD); // unchanged: not dirtied
    t.draw();
    CHECK_EQ(t.combiner.alpha_ref[0], 0x20);
    sl_emu64_set_tex_edge_alpha(t.m, 144); // dirties it whatever the alpha
    t.draw();
    CHECK_EQ(t.combiner.alpha_ref[0], 0x40);
}

TEST_CASE("kit emu64 materials: othermode and the geometry mode set depth, blending and culling") {
    Materials t;
    sl_emu64_set_othermode_low(t.m, Z_CMP | Z_UPD);
    sl_emu64_set_geometry_mode(t.m, G_CULL_BACK);
    sl_emu64_draw_material out = t.draw();
    CHECK_EQ(t.desc.flags & depth_flags, 0u);
    CHECK_EQ(t.desc.depth_compare, SL_DEPTH_LESS);
    CHECK_EQ(t.desc.cull, SL_CULL_BACK);
    sl_emu64_set_geometry_mode(t.m, G_CULL_FRONT);
    t.draw();
    CHECK_EQ(t.desc.cull, SL_CULL_FRONT);
    sl_emu64_set_geometry_mode(t.m, G_CULL_FRONT | G_CULL_BACK);
    out = t.draw();
    CHECK_EQ(out.cull_all, 1);
    CHECK_EQ(t.desc.cull, SL_CULL_NONE);
    // Othermode high's cycle type maps the combine mode again; the same words do not.
    sl_emu64_set_combine(t.m, modulate.w0, modulate.w1);
    t.draw();
    CHECK(same_stages(t.combiner, combined(modulate)));
    sl_emu64_set_othermode_high(t.m, G_CYC_2CYCLE);
    t.draw();
    CHECK(same_stages(t.combiner, combined(modulate, 1)));
}

TEST_CASE("kit emu64 materials: lighting channels follow the lights and the geometry mode") {
    Materials t;
    sl_emu64_set_combine(t.m, shade.w0, shade.w1);
    sl_emu64_set_lights(t.m, 2, 0x10203040u);
    sl_emu64_set_geometry_mode(t.m, G_LIGHTING);
    sl_emu64_draw_material out = t.draw();
    const sl_combiner_lighting& color0 = t.combiner.lighting[0];
    CHECK_EQ(color0.lit, 1);
    CHECK_EQ(color0.material_source, SL_CHANNEL_FROM_REGISTER);
    CHECK_EQ(color0.ambient_source, SL_CHANNEL_FROM_REGISTER);
    CHECK_EQ(color0.lights, 3);
    CHECK_EQ(color0.diffuse, SL_DIFFUSE_CLAMP);
    CHECK_EQ(color0.attenuation, SL_ATTENUATION_NONE);
    CHECK(unlit(t.combiner.lighting[2], SL_CHANNEL_FROM_VERTEX));
    const uint8_t ambient[4] = {0x10, 0x20, 0x30, 0x40};
    CHECK_EQ(std::memcmp(out.params.ambient[0], ambient, 4), 0);
    sl_emu64_set_geometry_mode(t.m, G_LIGHTING | G_LIGHTING_POSITIONAL);
    t.draw();
    CHECK_EQ(t.combiner.lighting[0].attenuation, SL_ATTENUATION_SPOT);
    sl_emu64_set_lights(t.m, 0, 0x01020304u);
    out = t.draw();
    CHECK_EQ(t.combiner.lighting[0].lights, 0);
    CHECK_EQ(out.params.ambient[0][3], 4);
    sl_emu64_set_geometry_mode(t.m, 0);
    t.draw();
    CHECK(unlit(t.combiner.lighting[0], SL_CHANNEL_FROM_VERTEX));
}

TEST_CASE("kit emu64 materials: fog as dirty_check sets it") {
    Materials t;
    sl_emu64_projection projection{};
    for (int i = 0; i < 4; ++i)
        projection.mtx[i][i] = 1.0f;
    projection.mtx[2][2] = -0.625f;
    projection.mtx[2][3] = -1.25f;
    projection.mtx[3][2] = -1.0f;
    projection.mtx[3][3] = 0.0f;
    projection.nearz = 1.0f;
    projection.farz = 3.0f;
    sl_emu64_set_projection(t.m, &projection);
    sl_emu64_set_fog_color(t.m, 0x12345678u);
    sl_emu64_set_othermode_low(t.m, BL_FOG);
    sl_emu64_set_geometry_mode(t.m, G_FOG);
    // Off while the multiplier is 0, and on once G_MW_FOG sets it.
    sl_emu64_draw_material out = t.draw();
    CHECK_EQ(t.combiner.fog, SL_FOG_NONE);
    CHECK_EQ(out.params.fog_color[0], 0x12);
    sl_emu64_set_fog_factors(t.m, 1280, -248);
    out = t.draw();
    CHECK_EQ(t.combiner.fog, SL_FOG_LINEAR);
    sl_combiner_desc c{};
    sl_combiner_params p{};
    REQUIRE_EQ(emu64::fog(&c, &p, BL_FOG, G_FOG, 1280, -248, &projection, 0x12345678u), 1);
    CHECK_EQ(std::memcmp(&out.params.fog_a, &p.fog_a, sizeof p.fog_a), 0);
    CHECK_EQ(std::memcmp(&out.params.fog_c, &p.fog_c, sizeof p.fog_c), 0);
    CHECK_EQ(out.params.fog_b_magnitude, p.fog_b_magnitude);
    CHECK_EQ(out.params.fog_b_shift, p.fog_b_shift);
    CHECK_EQ(std::memcmp(out.params.fog_color, p.fog_color, sizeof p.fog_color), 0);
    // A new projection sets it again.
    projection.farz = 5.0f;
    sl_emu64_set_projection(t.m, &projection);
    out = t.draw();
    REQUIRE_EQ(emu64::fog(&c, &p, BL_FOG, G_FOG, 1280, -248, &projection, 0x12345678u), 1);
    CHECK_EQ(out.params.fog_b_magnitude, p.fog_b_magnitude);
    sl_emu64_set_geometry_mode(t.m, 0);
    t.draw();
    CHECK_EQ(t.combiner.fog, SL_FOG_NONE);
}

TEST_CASE("kit emu64 materials: rectangles set what later draws keep") {
    Materials t;
    sl_emu64_set_combine(t.m, modulate.w0, modulate.w1);
    sl_emu64_set_othermode_low(t.m, Z_CMP | Z_UPD);
    sl_emu64_set_geometry_mode(t.m, G_CULL_BACK);
    t.draw();
    const sl_combiner_desc gx = t.combiner;

    // A fill rectangle draws its stages from the rasterized color, which is the register's white, unculled.
    sl_emu64_draw_material out = t.draw(SL_EMU64_DRAW_FILL_RECTANGLE);
    CHECK_EQ(out.textures, 0);
    CHECK_EQ(t.combiner.stage_count, gx.stage_count);
    CHECK_EQ(order(t.combiner.stages[0]), RAS);
    CHECK_EQ(order(t.combiner.stages[1]), RAS);
    CHECK_EQ(t.combiner.texgen_count, 0);
    CHECK(unlit(t.combiner.lighting[0], SL_CHANNEL_FROM_REGISTER));
    CHECK_EQ(t.desc.cull, SL_CULL_NONE);
    // Triangles after it get their lighting and culling back, but not their stages' textures, until the combine
    // mode is dirtied again; their generators are gone, and coordinates 0 read 0.
    t.draw();
    CHECK(unlit(t.combiner.lighting[0], SL_CHANNEL_FROM_VERTEX));
    CHECK_EQ(t.desc.cull, SL_CULL_BACK);
    CHECK_EQ(order(t.combiner.stages[0]), RAS);
    out = t.draw(SL_EMU64_DRAW_TEXTURE_RECTANGLE, 3);
    CHECK_EQ(out.textures, 1u << 3);
    CHECK_EQ(order(t.combiner.stages[0]), order(3, 0, SL_COLOR_ZERO));
    CHECK_EQ(t.combiner.texgen_count, 1);
    CHECK_EQ(t.combiner.texgens[0].source, SL_TEXGEN_FROM_TEXCOORD0 + 7);
    CHECK_EQ(t.combiner.channel_count, gx.stage_count > 1 ? 1 : 0);
    sl_emu64_set_othermode_high(t.m, 0x10); // any change maps the combine mode again
    t.draw();
    CHECK(same_stages(t.combiner, gx));
    CHECK_EQ(t.combiner.texgens[0].source, SL_TEXGEN_FROM_TEXCOORD0);

    // A texture rectangle samples its tile through generator 0, and the next tile through generator 1; its stages
    // read no rasterized color.
    out = t.draw(SL_EMU64_DRAW_TEXTURE_RECTANGLE, 7);
    CHECK_EQ(order(t.combiner.stages[0]), order(7, 0, SL_COLOR_ZERO));
    CHECK_EQ(order(t.combiner.stages[1]), order(0, 1, SL_COLOR_ZERO));
    CHECK_EQ(out.textures, sampled(t.combiner));
    CHECK_EQ(t.desc.cull, SL_CULL_NONE);
    CHECK_EQ(t.desc.flags & depth_flags, 0u);
    // With two stages the second samples it: a G_SETCOMBINE_TEV mode's two cycles.
    sl_emu64_set_combine(t.m, tev.w0, tev.w1);
    sl_emu64_set_othermode_high(t.m, G_CYC_2CYCLE);
    t.draw();
    REQUIRE(t.combiner.stage_count >= 2);
    REQUIRE_EQ(t.combiner.texgen_count, 2);
    out = t.draw(SL_EMU64_DRAW_TEXTURE_RECTANGLE, 7);
    CHECK_EQ(order(t.combiner.stages[0]), order(7, 0, SL_COLOR_ZERO));
    CHECK_EQ(order(t.combiner.stages[1]), order(0, 1, SL_COLOR_ZERO));
    CHECK_EQ(out.textures & 0x81, 0x81);
    CHECK_EQ(t.combiner.texgens[1].source, SL_TEXGEN_FROM_TEXCOORD0);
    CHECK(t.combiner.channel_count == 0 || unlit(t.combiner.lighting[0], SL_CHANNEL_FROM_REGISTER));
    CHECK_EQ(t.desc.flags & depth_flags, 0u);
}

TEST_CASE("kit emu64 materials: copy mode's rectangles") {
    Materials t;
    sl_emu64_set_combine(t.m, modulate.w0, modulate.w1);
    sl_emu64_set_othermode_low(t.m, Z_CMP | Z_UPD);
    sl_emu64_set_othermode_high(t.m, G_CYC_COPY);
    t.draw();
    const sl_combiner_desc gx = t.combiner;

    // One stage of REG0's color with KONST alpha, no rasterized color, no depth.
    sl_emu64_draw_material out = t.draw(SL_EMU64_DRAW_FILL_RECTANGLE);
    CHECK_EQ(t.combiner.stage_count, 1);
    CHECK_EQ(inputs(t.combiner.stages[0].color), in(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0));
    CHECK_EQ(inputs(t.combiner.stages[0].alpha), in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST));
    CHECK_EQ(order(t.combiner.stages[0]), NONE);
    CHECK_EQ(t.combiner.channel_count, 0);
    CHECK_EQ(out.textures, 0);
    CHECK_EQ(t.desc.flags & depth_flags, depth_flags);
    // The next draw maps the combine mode and othermode again.
    t.draw();
    CHECK(same_stages(t.combiner, gx));
    CHECK_EQ(t.desc.flags & depth_flags, 0u);

    // One stage of the tile's texel.
    out = t.draw(SL_EMU64_DRAW_TEXTURE_RECTANGLE, 5);
    CHECK_EQ(t.combiner.stage_count, 1);
    CHECK_EQ(inputs(t.combiner.stages[0].color), in(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC));
    CHECK_EQ(inputs(t.combiner.stages[0].alpha), in(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA));
    CHECK_EQ(order(t.combiner.stages[0]), order(5, 0, SL_COLOR_ZERO));
    CHECK_EQ(out.textures, 1u << 5);
    CHECK_EQ(t.combiner.texgen_count, 1);
    CHECK_EQ(t.combiner.texgens[0].source, SL_TEXGEN_FROM_TEXCOORD0);
    CHECK_EQ(t.desc.flags & depth_flags, depth_flags);
}

TEST_CASE("kit emu64 materials: one material per look, across draws, frames and tasks") {
    Library library;
    Materials t;
    const sl_material first = t.draw().material;
    REQUIRE(first.id != 0);
    CHECK_EQ(t.draw().material.id, first.id);
    CHECK_EQ(kept(), 1u);
    sl_emu64_set_geometry_mode(t.m, G_CULL_BACK);
    const sl_material culled = t.draw().material;
    CHECK(culled.id != first.id);
    sl_emu64_set_geometry_mode(t.m, 0);
    CHECK_EQ(t.draw().material.id, first.id);
    // A changed color is a value of the draw, not a new material.
    sl_emu64_set_prim_color(t.m, 0xFFFFFFFFu, 0x40);
    CHECK_EQ(t.draw().material.id, first.id);
    CHECK_EQ(kept(), 2u);
    // emu64_init's state again draws as the first material.
    sl_emu64_materials_frame(t.m);
    sl_emu64_materials_reset(t.m);
    CHECK_EQ(t.draw().material.id, first.id);
    // Unused for 30 frames, a material is released.
    for (int frame = 0; frame < 30; ++frame) {
        sl_emu64_materials_frame(t.m);
        CHECK_EQ(t.draw().material.id, first.id);
    }
    sl_emu64_materials_frame(t.m);
    CHECK_EQ(kept(), 1u);
    sl_emu64_materials_destroy(t.m);
    t.m = sl_emu64_materials_create();
    REQUIRE(t.m != nullptr);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("kit emu64 materials: what the kit refuses") {
    Materials t;
    sl_emu64_draw_material out;
    std::memset(&out, 0xA5, sizeof out);
    CHECK_EQ(sl_emu64_material(t.m, SL_EMU64_DRAW_TEXTURE_RECTANGLE + 1, 0, &out), 0);
    CHECK_EQ(out.textures + out.cull_all + out.combine_path, 0);
    CHECK_EQ(sl_emu64_material(t.m, SL_EMU64_DRAW_TEXTURE_RECTANGLE, 8, &out), 0);
    CHECK_EQ(sl_emu64_material(nullptr, SL_EMU64_DRAW_TRIANGLES, 0, &out), 0);
    CHECK_EQ(sl_emu64_material(t.m, SL_EMU64_DRAW_TRIANGLES, 0, nullptr), 0);
    CHECK_EQ(sl_emu64_material(t.m, SL_EMU64_DRAW_TRIANGLES, 99, &out), 1); // the tile is a texture rectangle's
    CHECK_EQ(sl_emu64_material(t.m, SL_EMU64_DRAW_FILL_RECTANGLE, 99, &out), 1);
    sl_emu64_materials_destroy(nullptr);
    sl_emu64_materials_reset(nullptr);
    sl_emu64_materials_frame(nullptr);
    sl_emu64_set_combine(nullptr, 0, 0);
    sl_emu64_set_othermode_high(nullptr, 0);
    sl_emu64_set_othermode_low(nullptr, 0);
    sl_emu64_set_geometry_mode(nullptr, 0);
    sl_emu64_set_prim_color(nullptr, 0, 0);
    sl_emu64_set_env_color(nullptr, 0);
    sl_emu64_set_blend_color(nullptr, 0);
    sl_emu64_set_fog_color(nullptr, 0);
    sl_emu64_set_fill_color(nullptr, 0);
    sl_emu64_set_tex_edge_alpha(nullptr, 0);
    sl_emu64_set_fog_factors(nullptr, 0, 0);
    sl_emu64_set_projection(nullptr, nullptr);
    sl_emu64_set_projection(t.m, nullptr);
    sl_emu64_set_lights(nullptr, 0, 0);
}

TEST_CASE("kit emu64 materials: the header compiles as C") { CHECK_EQ(sl_test_emu64_material_c(), 0); }
