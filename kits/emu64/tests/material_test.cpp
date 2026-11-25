// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's materials: the state emu64_init leaves, the setters' dirty flags, dirty_check's colors, fill color,
// combine mode, render state, fog and lighting channels, what rectangles set and later draws keep, the generators
// and lighting channel a draw's description has, the tiles each draw sets up, texture_matrix's and texture_gen's
// matrices and when they change, a decal's depth offset, one material per look across draws and frames, and what
// the kit refuses. The combine mode's stages and the render state's values are emu64::combine's, zmode's,
// alpha_compare's and fog's, which their own tests check; here they are expected where emu64's dirty_check and
// rectangles call them. Materials are made through the null sink's render module. Expected values come from emu64.c in
// the Animal Crossing decompilation.
#include <sonar/emu64/material.h>
#include <sonar/sonar.h>

#include "combine.hpp"
#include "material.hpp"
#include "render_mode.hpp"
#include "texture.hpp"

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
constexpr uint32_t COMBINED = 0, TEXEL0 = 1, SHADE = 4, C_0 = 31, A_COMBINED = 0, A_TEXEL0 = 1, A_TEXEL1 = 2,
                   A_SHADE = 4, A_0 = 7;

constexpr uint32_t depth_flags = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;

const sl_mat34 identity = sl_mat34_identity();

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
const Words modulate =
    setcombine(TEXEL0, C_0, SHADE, C_0, A_0, A_0, A_0, A_TEXEL0, TEXEL0, C_0, SHADE, C_0, A_0, A_0, A_0, A_TEXEL0);
// One of emu64's hand-mapped modes, TEXEL0's color and TEXEL1's alpha: two stages that sample textures 0 and 1 through
// coordinates 0 and 1.
const Words two_textures =
    setcombine(C_0, C_0, C_0, TEXEL0, A_0, A_0, A_0, A_TEXEL1, C_0, C_0, C_0, COMBINED, A_0, A_0, A_0, A_COMBINED);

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

// A draw's stages from GX's: a stage that reads no TEXC or TEXA has no texture.
sl_combiner_desc bound(sl_combiner_desc c) {
    const auto reads = [](const sl_combiner_unit& u, uint8_t input) {
        return u.a == input || u.b == input || u.c == input || u.d == input;
    };
    for (uint8_t i = 0; i < c.stage_count; ++i) {
        sl_combiner_stage& s = c.stages[i];
        if (!reads(s.color, SL_CC_TEXC) && !reads(s.color, SL_CC_TEXA) && !reads(s.alpha, SL_CA_TEXA))
            s.texture = SL_COMBINER_NO_TEXTURE;
    }
    return c;
}

// The materials for one test case and the textures they set up, destroyed at its end.
class Materials {
  public:
    Materials() : textures(sl_emu64_textures_create()), m(sl_emu64_materials_create(textures)) {
        REQUIRE(textures != nullptr);
        REQUIRE(m != nullptr);
    }
    ~Materials() {
        sl_emu64_materials_destroy(m);
        sl_emu64_textures_destroy(textures);
    }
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

    sl_emu64_textures* textures;
    sl_emu64_materials* m;
    sl_material_desc desc{};
    sl_combiner_desc combiner{};
};

// gbi.h's texture filter, G_TEXTURE_GEN, and the decal bits of othermode low and the geometry mode.
constexpr uint32_t G_TF_BILERP = 0x2000, G_TEXTURE_GEN = 0x40000;
constexpr uint32_t ZMODE_DEC = 0xC00, G_ZBUFFER = 0x1, G_DECAL_GEQUAL = 0x10, G_DECAL_EQUAL = 0x20,
                   G_DECAL_ALWAYS = 0x30, G_DECAL_SPECIAL = 0x40;
// gbi.h's othermode low bits that blend.
constexpr uint32_t IM_RD = 0x40, FORCE_BL = 0x4000;

// G_TEXTURE's w0: on, with tile and level.
constexpr uint32_t texture(uint32_t tile, uint32_t level = 0) { return 0xD7u << 24 | level << 11 | tile << 8 | 1; }

// An I8 image's texels, 32 x 4.
const uint8_t image[128] = {};

// gDPLoadTextureTile's commands: texels (s0, t0) to (s1, t1) of an I8 image 32 texels wide into tile, line 2 at TMEM 0.
void load_tile(sl_emu64_textures* t, uint32_t tile, uint32_t s0, uint32_t t0, uint32_t s1, uint32_t t1) {
    const uint32_t settile = 0xF5u << 24 | 4u << 21 | 1u << 19 | 2u << 9;
    const uint32_t corner = s0 << 14 | t0 << 2, end = s1 << 14 | t1 << 2;
    REQUIRE_EQ(sl_emu64_tile_command(t, 0xFDu << 24 | 4u << 21 | 1u << 19 | 31, 0, image), 1);
    REQUIRE_EQ(sl_emu64_tile_command(t, settile, 7u << 24, nullptr), 1);
    REQUIRE_EQ(sl_emu64_tile_command(t, 0xF4u << 24 | corner, 7u << 24 | end, nullptr), 1);
    REQUIRE_EQ(sl_emu64_tile_command(t, settile, tile << 24, nullptr), 1);
    REQUIRE_EQ(sl_emu64_tile_command(t, 0xF2u << 24 | corner, tile << 24 | end, nullptr), 1);
}

// Texel times shade from tile 0, a 16 x 4 tile of texels (s0, 0) to (s0 + 15, 3), G_TEXTURE on at tile 0 with scales
// of 0, and othermode high.
void textured(Materials& t, uint32_t s0, uint32_t othermode_high = G_TF_BILERP) {
    sl_emu64_set_combine(t.m, modulate.w0, modulate.w1);
    sl_emu64_set_othermode_high(t.m, othermode_high);
    sl_emu64_set_texture(t.m, texture(0), 0);
    load_tile(t.textures, 0, s0, 0, s0 + 15, 3);
}

bool equal(const sl_mat34& a, const sl_mat34& b) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            if (a.m[r][c] != b.m[r][c])
                return false;
    return true;
}

} // namespace

TEST_CASE("kit emu64 materials: the state emu64_init leaves") {
    Library library;
    Materials t;
    const sl_emu64_draw_material out = t.draw();
    CHECK(out.material.id != 0);
    CHECK_EQ(out.texture_matrices, 0);
    for (const sl_mat34& mtx : out.texture_mtx)
        CHECK(std::memcmp(&mtx, &identity, sizeof mtx) == 0);
    CHECK_EQ(t.desc.depth_offset, 0.0f);
    CHECK_EQ(out.cull_all, 0);
    // dirty_check maps the zeroed combine mode, othermode and geometry mode.
    const sl_combiner_desc gx = bound(combined({0, 0}));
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

    // G_CC_SHADE reads the vertex's color through one unlit channel. Its stages read no texel, so though GX's order
    // names a texture map, none is sampled or bound, as the GX front end binds none; a texture's coordinates come
    // from generator 0, TEX0 through its matrix.
    sl_emu64_set_combine(t.m, shade.w0, shade.w1);
    sl_emu64_draw_material lit = t.draw();
    CHECK(sampled(combined(shade)) != 0);
    CHECK_EQ(lit.textures, 0);
    CHECK_EQ(t.combiner.texgen_count, 0);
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
    // With two stages the second samples it.
    sl_emu64_set_combine(t.m, two_textures.w0, two_textures.w1);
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

TEST_CASE("kit emu64 materials: texture_matrix's matrices from the tile and G_TEXTURE's scales") {
    // Bilinear with the N64 adjust: half a texel off. A 16 x 4 tile at (0, 0) at a scale of 32: S from -16 to 496,
    // T from -16 to 112.
    {
        Materials t;
        textured(t, 0);
        const sl_emu64_draw_material out = t.draw();
        CHECK_EQ(out.texture_matrices, 1);
        // texture_matrix's generator reads coordinates, not the normal.
        CHECK_EQ(out.normal_matrices, 0);
        CHECK(equal(out.texture_mtx[0], {{{1.0f / 512, 0, 0, 0.03125f}, {0, 1.0f / 128, 0, 0.125f}, {0, 0, 1, 0}}}));
        CHECK(equal(out.texture_mtx[1], identity));
        CHECK_EQ(t.combiner.texgens[0].source, SL_TEXGEN_FROM_TEXCOORD0);
    }
    // The Dolphin adjust, or point sampling, moves nothing: S from 0 to 512, T from 0 to 128.
    const sl_mat34 unmoved{{{1.0f / 512, 0, 0, 0}, {0, 1.0f / 128, 0, 0}, {0, 0, 1, 0}}};
    {
        Materials t;
        sl_emu64_set_texture_adjust(t.m, 1);
        textured(t, 0);
        CHECK(equal(t.draw().texture_mtx[0], unmoved));
    }
    {
        Materials t;
        textured(t, 0, 0);
        CHECK(equal(t.draw().texture_mtx[0], unmoved));
    }
    // A corner 2 texels in: S from 48 to 560.
    {
        Materials t;
        textured(t, 2);
        CHECK_EQ(t.draw().texture_mtx[0].m[0][3], -0.09375f);
    }
}

TEST_CASE("kit emu64 materials: G_TEXTURE's scales reach the matrix once tile 0 or 1 is next dirty") {
    Materials t;
    textured(t, 0);
    CHECK_EQ(t.draw().texture_mtx[0].m[0][0], 1.0f / 512);
    // An S scale word of 0x8000 is a scale of 64, kept until a tile is dirty.
    sl_emu64_set_texture(t.m, texture(2), 0x8000u << 16);
    CHECK_EQ(t.draw().texture_mtx[0].m[0][0], 1.0f / 512);
    // Tile 1 dirty, though G_TEXTURE's tiles are 2 and 3: S from -32 to 992.
    REQUIRE_EQ(sl_emu64_tile_command(t.textures, 0xF2u << 24, 1u << 24, nullptr), 1);
    const sl_emu64_draw_material out = t.draw();
    CHECK_EQ(out.texture_mtx[0].m[0][0], 1.0f / 1024);
    CHECK_EQ(out.texture_mtx[0].m[0][3], 0.03125f);
    CHECK_EQ(out.texture_mtx[0].m[1][1], 1.0f / 128);
}

TEST_CASE("kit emu64 materials: texture_gen's normal generators through the look-at") {
    Materials t;
    const int8_t x[3] = {64, 0, 0}, y[3] = {0, -64, 32};
    sl_emu64_set_look_at(t.m, 0, x);
    sl_emu64_set_look_at(t.m, 1, y);
    textured(t, 2);
    sl_emu64_set_geometry_mode(t.m, G_TEXTURE_GEN);
    CHECK_EQ(t.textures->commands.dirty, 0xFF);
    sl_emu64_draw_material out = t.draw();
    // The look-at's rows over 128, mapped from -1..1 to 0..1, at 2^21 / 32 / 64 = 1024, from the corner 2 texels in
    // and over the tile's 16 x 4.
    CHECK_EQ(out.texture_matrices, 1);
    // texture_gen's generator 0 reads the normal.
    CHECK_EQ(out.normal_matrices, 1);
    CHECK(equal(out.texture_mtx[0], {{{16, 0, 0, 31.875f}, {0, -64, 32, 128}, {0, 0, 0, 1}}}));
    CHECK_EQ(t.combiner.texgens[0].type, SL_TEXGEN_MATRIX);
    CHECK_EQ(t.combiner.texgens[0].source, SL_TEXGEN_FROM_NORMAL);
    CHECK_EQ(t.combiner.texgens[0].projected, 1);
    CHECK_EQ(t.combiner.texgens[0].abc1, 1);
    // A new look-at waits for a dirty tile too.
    const int8_t half[3] = {32, 0, 0};
    sl_emu64_set_look_at(t.m, 0, half);
    CHECK_EQ(t.draw().texture_mtx[0].m[0][0], 16.0f);
    REQUIRE_EQ(sl_emu64_tile_command(t.textures, 0xF2u << 24 | 8u << 12, 68u << 12 | 12, nullptr), 1);
    out = t.draw();
    CHECK_EQ(out.texture_mtx[0].m[0][0], 8.0f);
    CHECK_EQ(out.texture_mtx[0].m[0][3], 31.875f);
    // Off again, every tile is dirty, and the generator reads TEX0 through texture_matrix's matrix.
    t.textures->commands.dirty = 0;
    sl_emu64_set_geometry_mode(t.m, 0);
    CHECK_EQ(t.textures->commands.dirty, 0xFF);
    out = t.draw();
    CHECK_EQ(t.combiner.texgens[0].source, SL_TEXGEN_FROM_TEXCOORD0);
    CHECK_EQ(out.texture_matrices, 1);
    CHECK_EQ(out.normal_matrices, 0);
    CHECK_EQ(out.texture_mtx[0].m[2][2], 1.0f);
}

TEST_CASE("kit emu64 materials: the tiles each draw sets up") {
    Materials t;
    // Triangles: G_TEXTURE's tile through its level plus one.
    sl_emu64_set_texture(t.m, texture(2, 1), 0);
    t.textures->commands.dirty = 0xFF;
    t.draw();
    CHECK_EQ(t.textures->commands.dirty, 0xE3);
    // A texture rectangle: its tile and the next, 7 and 0.
    t.draw(SL_EMU64_DRAW_TEXTURE_RECTANGLE, 7);
    CHECK_EQ(t.textures->commands.dirty, 0x62);
    // A fill rectangle: none.
    t.draw(SL_EMU64_DRAW_FILL_RECTANGLE);
    CHECK_EQ(t.textures->commands.dirty, 0x62);
}

TEST_CASE("kit emu64 materials: a texture rectangle's generators read TEX0 through no matrix for later triangles") {
    {
        Materials t;
        textured(t, 0);
        REQUIRE_EQ(t.draw().texture_matrices, 1);
        t.draw(SL_EMU64_DRAW_TEXTURE_RECTANGLE, 0);
        const sl_emu64_draw_material out = t.draw();
        CHECK_EQ(out.texture_matrices, 0);
        CHECK(equal(out.texture_mtx[0], identity));
    }
    // Copy mode's keeps generator 1's: two stages read coordinates 0 and 1.
    Materials t;
    sl_emu64_set_combine(t.m, two_textures.w0, two_textures.w1);
    sl_emu64_set_othermode_high(t.m, G_CYC_2CYCLE | G_TF_BILERP);
    sl_emu64_set_texture(t.m, texture(0), 0);
    load_tile(t.textures, 0, 0, 0, 15, 3);
    load_tile(t.textures, 1, 0, 0, 15, 3);
    sl_emu64_draw_material out = t.draw();
    REQUIRE_EQ(out.texture_matrices, 3);
    const sl_mat34 second = out.texture_mtx[1];
    sl_emu64_set_othermode_high(t.m, G_CYC_COPY | G_TF_BILERP);
    t.draw(SL_EMU64_DRAW_TEXTURE_RECTANGLE, 0);
    sl_emu64_set_othermode_high(t.m, G_CYC_2CYCLE | G_TF_BILERP);
    out = t.draw();
    CHECK_EQ(out.texture_matrices, 2);
    CHECK(equal(out.texture_mtx[0], identity));
    CHECK(equal(out.texture_mtx[1], second));
}

TEST_CASE("kit emu64 materials: a decal's depth offset") {
    Materials t;
    const auto offset = [&](uint32_t othermode_low, uint32_t geometry_mode, uint32_t draw = SL_EMU64_DRAW_TRIANGLES) {
        sl_emu64_set_othermode_low(t.m, othermode_low);
        sl_emu64_set_geometry_mode(t.m, geometry_mode);
        t.draw(draw);
        return t.desc.depth_offset;
    };
    CHECK_EQ(offset(ZMODE_DEC, G_ZBUFFER), -0.0001f);
    CHECK_EQ(offset(ZMODE_DEC, G_ZBUFFER | G_DECAL_GEQUAL), 0.0001f);
    CHECK_EQ(offset(ZMODE_DEC, G_ZBUFFER | G_DECAL_EQUAL), 0.0f);
    CHECK_EQ(offset(ZMODE_DEC, G_ZBUFFER | G_DECAL_ALWAYS), 0.0f);
    CHECK_EQ(offset(ZMODE_DEC, 0), 0.0f);
    CHECK_EQ(offset(0x800, G_ZBUFFER), 0.0f);
    CHECK_EQ(offset(ZMODE_DEC, G_ZBUFFER, SL_EMU64_DRAW_FILL_RECTANGLE), 0.0f);
    CHECK_EQ(offset(ZMODE_DEC, G_ZBUFFER, SL_EMU64_DRAW_TEXTURE_RECTANGLE), 0.0f);
}

TEST_CASE("kit emu64 materials: the draws marked order-independent") {
    Library library;
    Materials t;
    const auto marked = [&](uint32_t othermode_low, uint32_t geometry_mode, uint32_t draw = SL_EMU64_DRAW_TRIANGLES) {
        sl_emu64_set_othermode_low(t.m, othermode_low);
        sl_emu64_set_geometry_mode(t.m, geometry_mode);
        return t.draw(draw).order_independent;
    };
    // emu64_init's state tests and writes no depth.
    CHECK_EQ(t.draw().order_independent, 0);
    // Opaque triangles that test depth LESS and write it and color, and not alpha: emu64's opaque 3D.
    CHECK_EQ(marked(Z_CMP | Z_UPD, G_ZBUFFER), 1);
    CHECK_EQ(t.desc.depth_compare, SL_DEPTH_LESS);
    CHECK_EQ(t.desc.flags, SL_MATERIAL_NO_ALPHA_WRITE);
    CHECK_EQ(marked(Z_CMP | Z_UPD, G_ZBUFFER | G_CULL_BACK), 1);
    // The depth test or write off.
    CHECK_EQ(marked(Z_CMP, G_ZBUFFER), 0);
    CHECK_EQ(marked(Z_UPD, G_ZBUFFER), 0);
    CHECK_EQ(marked(0, G_ZBUFFER), 0);
    // A decal under each of ZMODE_DEC's compares.
    for (const uint32_t decal : {0u, G_DECAL_GEQUAL, G_DECAL_EQUAL, G_DECAL_ALWAYS})
        CHECK_EQ(marked(ZMODE_DEC | Z_CMP | Z_UPD, G_ZBUFFER | decal), 0);
    // The special decal that writes alpha alone, and the one that blends by the destination's alpha.
    CHECK_EQ(marked(ZMODE_DEC | Z_CMP, G_ZBUFFER | G_DECAL_GEQUAL | G_DECAL_SPECIAL), 0);
    CHECK_EQ(t.desc.flags & (SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE), SL_MATERIAL_NO_COLOR_WRITE);
    CHECK_EQ(marked(ZMODE_DEC | Z_CMP, G_ZBUFFER | G_DECAL_SPECIAL), 0);
    CHECK(t.desc.blend != SL_BLEND_OPAQUE);
    // A blended mode.
    CHECK_EQ(marked(Z_CMP | Z_UPD | IM_RD | FORCE_BL, G_ZBUFFER), 0);
    CHECK(t.desc.blend != SL_BLEND_OPAQUE);
    // Rectangles, in the mode that marks triangles.
    CHECK_EQ(marked(Z_CMP | Z_UPD, G_ZBUFFER, SL_EMU64_DRAW_FILL_RECTANGLE), 0);
    CHECK_EQ(marked(Z_CMP | Z_UPD, G_ZBUFFER, SL_EMU64_DRAW_TEXTURE_RECTANGLE), 0);
    // And triangles again.
    CHECK_EQ(marked(Z_CMP | Z_UPD, G_ZBUFFER), 1);
}

TEST_CASE("kit emu64 materials: a decal's offset is part of its material") {
    Library library;
    Materials t;
    sl_emu64_set_othermode_low(t.m, ZMODE_DEC);
    sl_emu64_set_geometry_mode(t.m, G_ZBUFFER);
    const sl_material moved = t.draw().material;
    const sl_material_desc a = t.desc;
    sl_emu64_set_geometry_mode(t.m, G_ZBUFFER | G_DECAL_EQUAL);
    const sl_material still = t.draw().material;
    REQUIRE(moved.id != 0);
    CHECK(still.id != moved.id);
    CHECK(a.blend == t.desc.blend && a.cull == t.desc.cull && a.flags == t.desc.flags &&
          a.depth_compare == t.desc.depth_compare);
    CHECK(a.depth_offset != t.desc.depth_offset);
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
    t.m = sl_emu64_materials_create(t.textures);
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
