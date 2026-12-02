// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's Ginja compile and draw on the null sink, read back through frame captures: Ginja models built in the
// console's layout (big-endian parameters, records, vertex arrays and 32-byte display lists), compiled with
// sl_ninja_compile_ginja and drawn with sl_ninja_draw_ginja. Each expected value is worked by hand from
// apply_ginja_material_params, draw_ginja_model_lists and their handlers as the kit's header states them: positions
// through each node's matrix, the lists each mask draws, the blend, depth and alpha test, logic ops, the render flags,
// texture generators and matrices, a motion walk's normals, the shadow pass, missing textures, what the compile
// counts, and the refusals.
#include <sonar/fmt/gx/display_list.h>
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "frames.hpp"
#include "ginja.hpp"
#include "sl_test.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <vector>

using namespace sonar::ninja;
using namespace ninja_test;

namespace {

// Parameter kinds, as ginja_parameter_handlers numbers them.
constexpr uint32_t k_format = 0, k_descriptor = 1, k_counts = 2, k_blend = 4, k_material = 5, k_texture = 8,
                   k_stage = 9, k_texgen = 10;

// Format words (attribute << 16 | count << 12 | type << 8): Ginja's attribute 1 is POS, 2 NRM, 3 CLR0 and 5 TEX0;
// count and type index ginja_vertex_component_counts and ginja_vertex_component_types.
constexpr uint32_t pos_f32 = 0x11400;    // XYZ of F32
constexpr uint32_t nrm_f32 = 0x20400;    // XYZ of F32
constexpr uint32_t clr0_rgba8 = 0x31A00; // RGBA8
constexpr uint32_t tex0_f32 = 0x51400;   // ST of F32
// Descriptor bits: each attribute's GXAttrType, POS at bit 2, NRM 4, CLR0 6 and TEX0 10.
constexpr uint32_t direct_pos = 0x4, index8_pos = 0x8, direct_nrm = 0x10, direct_clr0 = 0x40, direct_tex0 = 0x400;
// Stage words (stage << 12 | coordinates << 8 | map << 4 | channel), 8 naming none and channel 4 COLOR0A0.
constexpr uint32_t pass_colour = 0x884; // stage 0: PASSCLR
constexpr uint32_t modulate = 0x004;    // stage 0: MODULATE of map 0 at coordinates 0
// Generator words (coordinate << 16 | function << 12 | source << 4 | matrix): GX_TG_MTX2x4 of GX_TG_TEX0 through
// GX_IDENTITY.
constexpr uint32_t texcoord0 = 0x104A;
constexpr uint32_t texture0 = 0x50000; // texture 0 on map 0, both wraps REPEAT

struct GinjaParam {
    uint32_t kind, value;
};
struct Params {
    uint32_t address = 0, count = 0;
};
struct List {
    uint32_t address = 0, size = 0;
};
struct Rec {
    Params params;
    List list;
};

// Parameters in the console's layout: the kind's byte, then the word at 4.
Params params(Image& im, std::initializer_list<GinjaParam> ps) {
    im.align();
    const Params p{im.at(), static_cast<uint32_t>(ps.size())};
    for (const GinjaParam& q : ps) {
        im.b.push_back(static_cast<uint8_t>(q.kind));
        im.b.insert(im.b.end(), 3, 0);
        im.u32(q.value);
    }
    return p;
}

void pad32(Image& im) {
    while (im.at() % 32)
        im.b.push_back(0);
}

// A vertex of a display list, each attribute written when the command has it.
struct GV {
    float p[3];
    float n[3] = {};
    uint8_t c[4] = {};
    float t[2] = {};
};
constexpr uint32_t with_normal = 1, with_colour = 2, with_texcoord = 4;

// One draw command of vertex format 0 with direct attributes: positions, then those attributes names.
void command(Image& im, uint32_t primitive, uint32_t attributes, std::initializer_list<GV> vs) {
    im.b.push_back(static_cast<uint8_t>(primitive));
    im.u16(static_cast<uint32_t>(vs.size()));
    for (const GV& v : vs) {
        for (const float f : v.p)
            im.f32(f);
        if (attributes & with_normal)
            for (const float f : v.n)
                im.f32(f);
        if (attributes & with_colour)
            im.b.insert(im.b.end(), v.c, v.c + 4);
        if (attributes & with_texcoord)
            for (const float f : v.t)
                im.f32(f);
    }
}

// A display list at a 32-byte boundary, padded with NOPs to a multiple of 32 bytes.
template <class Body>
List display_list(Image& im, Body&& body) {
    pad32(im);
    const uint32_t a = im.at();
    body(im);
    pad32(im);
    return {a, im.at() - a};
}

List triangles(Image& im, uint32_t attributes, std::initializer_list<GV> vs) {
    return display_list(im, [&](Image& i) { command(i, SL_GX_TRIANGLES, attributes, vs); });
}

// The triangle the tests draw most, with positions alone.
List plain_triangle(Image& im) { return triangles(im, 0, {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 1, 0}}}); }

uint32_t records(Image& im, std::initializer_list<Rec> rs) {
    if (rs.size() == 0)
        return 0;
    im.align();
    const uint32_t a = im.at();
    for (const Rec& r : rs) {
        im.u32(r.params.address);
        im.u32(r.params.count);
        im.u32(r.list.address);
        im.u32(r.list.size);
    }
    return a;
}

// A Ginja model: its vertex arrays, then its primary and secondary records and their counts.
uint32_t ginja_model(Image& im, std::initializer_list<Rec> primary, std::initializer_list<Rec> secondary = {},
                     uint32_t arrays = 0) {
    const uint32_t p = records(im, primary), s = records(im, secondary);
    im.align();
    const uint32_t m = im.at();
    im.u32(arrays);
    im.u32(0);
    im.u32(p);
    im.u32(s);
    im.u16(static_cast<uint32_t>(primary.size()));
    im.u16(static_cast<uint32_t>(secondary.size()));
    return m;
}

// A vertex array list: (attribute, stride, data) entries ended by attribute 0xFF.
struct ArrayEntry {
    uint32_t attribute, stride, data;
};
uint32_t arrays(Image& im, std::initializer_list<ArrayEntry> es) {
    im.align();
    const uint32_t a = im.at();
    for (const ArrayEntry& e : es) {
        im.b.push_back(static_cast<uint8_t>(e.attribute));
        im.b.push_back(static_cast<uint8_t>(e.stride));
        im.b.insert(im.b.end(), 6, 0);
        im.u32(e.data);
        im.u32(0);
    }
    im.b.push_back(0xFF);
    im.b.insert(im.b.end(), 15, 0);
    return a;
}

// The parameters of an unlit, untextured record of positions alone, PASSCLR of the material register, and those
// after them.
Params unlit(Image& im, std::initializer_list<GinjaParam> more = {}, uint32_t material = 0x804020FFu) {
    std::vector<GinjaParam> ps = {{k_descriptor, direct_pos},
                                  {k_format, pos_f32},
                                  {k_counts, 0x10101},
                                  {k_stage, pass_colour},
                                  {k_material, material}};
    ps.insert(ps.end(), more.begin(), more.end());
    im.align();
    const Params p{im.at(), static_cast<uint32_t>(ps.size())};
    for (const GinjaParam& q : ps) {
        im.b.push_back(static_cast<uint8_t>(q.kind));
        im.b.insert(im.b.end(), 3, 0);
        im.u32(q.value);
    }
    return p;
}

// The parameters of a textured record: positions and coordinates 0, one unlit channel, one generator of coordinates
// 0 and one MODULATE stage, the texture word and stage word given, and those after them.
Params textured(Image& im, uint32_t texture, uint32_t stage, std::initializer_list<GinjaParam> more = {}) {
    std::vector<GinjaParam> ps = {{k_descriptor, direct_pos | direct_tex0},
                                  {k_format, pos_f32},
                                  {k_format, tex0_f32},
                                  {k_counts, 0x10111},
                                  {k_texture, texture},
                                  {k_stage, stage},
                                  {k_texgen, texcoord0}};
    ps.insert(ps.end(), more.begin(), more.end());
    im.align();
    const Params p{im.at(), static_cast<uint32_t>(ps.size())};
    for (const GinjaParam& q : ps) {
        im.b.push_back(static_cast<uint8_t>(q.kind));
        im.b.insert(im.b.end(), 3, 0);
        im.u32(q.value);
    }
    return p;
}

List textured_triangle(Image& im) {
    return triangles(im, with_texcoord,
                     {{{0, 0, 0}, {}, {}, {0, 0}}, {{1, 0, 0}, {}, {}, {1, 0}}, {{0, 1, 0}, {}, {}, {0, 1}}});
}

// A desc for one draw of model's primary records: matrices for its nodes, ambient colours of 128, alpha reference
// 0x30, GXInit's start state, the textures given.
sl_ninja_ginja_desc ginja_desc(const sl_ninja_model* model, const sl_mat34* matrices,
                               const sl_ninja_draw_texture* textures = nullptr, uint32_t texture_count = 0) {
    sl_ninja_ginja_desc d{};
    d.matrices = matrices;
    d.matrix_count = static_cast<uint32_t>(model->nodes.size());
    d.textures = textures;
    d.texture_count = texture_count;
    for (auto& a : d.ambient) {
        a[0] = a[1] = a[2] = 128;
        a[3] = 255;
    }
    d.alpha_reference = 0x30;
    d.lists = SL_NINJA_LISTS_PRIMARY;
    sl_ninja_ginja_state_default(&d.start);
    return d;
}

// Draw i's triangles hold the points through m, each vertex one of them, every point met.
void check_points(const GinjaFrame& f, uint32_t i, const sl_mat34& m, std::initializer_list<GV> points) {
    const auto list = f.triangles(i);
    REQUIRE(!list.empty());
    for (const GV& p : points) {
        float expect[3];
        transform(m, p.p, expect);
        bool met = false;
        for (const sl_capture_triangle* t : list)
            for (uint32_t k = 0; k < 3; ++k)
                met = met || (std::fabs(t->v[k].clip[0] - expect[0]) < 1e-5f &&
                              std::fabs(t->v[k].clip[1] - expect[1]) < 1e-5f &&
                              std::fabs(t->v[k].clip[2] - expect[2]) < 1e-5f);
        CHECK(met);
    }
    for (const sl_capture_triangle* t : list) {
        for (uint32_t k = 0; k < 3; ++k) {
            bool known = false;
            for (const GV& p : points) {
                float expect[3];
                transform(m, p.p, expect);
                known = known || (std::fabs(t->v[k].clip[0] - expect[0]) < 1e-5f &&
                                  std::fabs(t->v[k].clip[1] - expect[1]) < 1e-5f &&
                                  std::fabs(t->v[k].clip[2] - expect[2]) < 1e-5f);
            }
            CHECK(known);
            CHECK_EQ(t->v[k].clip[3], 1.0f);
        }
    }
}

void check_blend(const sl_capture_draw& x, uint8_t src, uint8_t dst, uint8_t op) {
    CHECK_EQ(x.material.blend, SL_BLEND_CUSTOM);
    CHECK_EQ(x.material.blend_equation.color_src, src);
    CHECK_EQ(x.material.blend_equation.color_dst, dst);
    CHECK_EQ(x.material.blend_equation.color_op, op);
}

void check_alpha_test(const sl_capture_draw& x, uint8_t reference) {
    const sl_combiner_desc& cd = x.combiner;
    CHECK_EQ(cd.alpha_test, 1u);
    CHECK_EQ(cd.alpha_comp[0], SL_ALPHA_COMPARE_GREATER);
    CHECK_EQ(cd.alpha_ref[0], reference);
    CHECK_EQ(cd.alpha_comp[1], SL_ALPHA_COMPARE_ALWAYS);
    CHECK_EQ(cd.alpha_op, SL_AOP_AND);
}

// A light far up the y axis, 64 bright, added to the desc as light 0.
struct AddLight {
    sl_light* light;
    void operator()(sl_frame* frame, sl_ninja_ginja_desc& d) const {
        const sl_mat34 at = translate(0, 1000, 0);
        sl_light_desc ld{};
        ld.xform = sl_xform_set(frame, 0, &at, 0);
        ld.color[0] = ld.color[1] = ld.color[2] = 64;
        ld.color[3] = 255;
        ld.angle_attenuation[0] = 1.0f;
        ld.distance_attenuation[0] = 1.0f;
        *light = sl_frame_light(frame, &ld);
        REQUIRE(light->id != 0);
        d.lights = light;
        d.light_count = 1;
    }
};

} // namespace

TEST_CASE("kit ninja: a Ginja record draws its list with the channels, stage and material its parameters set") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t m = ginja_model(im, {{unlit(im), plain_triangle(im)}});
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE(c.model->ginja);
    CHECK(c.model->ginja->model.id != 0);
    const sl_ninja_model_counts n = c.counts();
    CHECK_EQ(n.nodes, 1u);
    CHECK_EQ(n.records, 1u);
    CHECK_EQ(n.sections, 1u);
    CHECK_EQ(n.triangles, 1u);
    CHECK_EQ(n.vertices, 3u);
    CHECK_EQ(n.bad_parameters, 0u);
    CHECK_EQ(n.unset_vertex_state, 0u);
    CHECK_EQ(n.unset_material_state, 0u);
    CHECK_EQ(n.dropped_draws, 0u);

    const sl_mat34 matrices[1] = {translate(1, 2, 3)};
    const sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
    GinjaFrame f(draw.get(), c.model, d);
    REQUIRE_EQ(f.result, SL_OK);
    REQUIRE_EQ(f.draws(), 1u);
    check_points(f, 0, matrices[0], {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 1, 0}}});
    // Untextured and unblended: opaque, tested LESS and written, late; the alpha test as GXInit left it, off.
    const sl_capture_draw& x = f.draw(0);
    CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
    CHECK_EQ(x.material.flags, 0u);
    CHECK_EQ(x.material.depth_compare, SL_DEPTH_LESS);
    CHECK_EQ(x.material.cull, SL_CULL_NONE);
    const sl_combiner_desc& cd = x.combiner;
    CHECK_EQ(cd.stage_count, 1u);
    CHECK_EQ(cd.stages[0].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(cd.stages[0].color.d, SL_CC_RASC);
    CHECK_EQ(cd.stages[0].alpha.d, SL_CA_RASA);
    CHECK_EQ(cd.stages[0].channel, SL_COLOR0A0);
    CHECK_EQ(cd.alpha_test, 0u);
    CHECK_EQ(cd.early_depth, 0u);
    CHECK_EQ(cd.write, SL_COMBINER_WRITE_VALUE);
    CHECK_EQ(x.texture_count, 0u);
    check_colour(f.vertex(0), 128, 64, 32, 255);

    CHECK_EQ(f.out.sections, 1u);
    CHECK_EQ(f.out.passed_over, 0u);
    CHECK_EQ(f.out.missing_textures, 0u);
    CHECK_EQ(f.out.logic_blends, 0u);
    CHECK_EQ(f.out.extra_stages, 0u);
    // The cache as the parameters left it; GX's mode as end_ginja_model_draw resets it after a model draw.
    const sl_ninja_ginja_state& e = f.out.end;
    CHECK_EQ(e.material[0], 128);
    CHECK_EQ(e.material[1], 64);
    CHECK_EQ(e.material[2], 32);
    CHECK_EQ(e.material[3], 255);
    CHECK_EQ(e.texture, -1);
    CHECK_EQ(e.textured, 0u);
    CHECK_EQ(e.blend, 0u);
    CHECK_EQ(e.blend_mode, SL_GX_BM_NONE);
    CHECK_EQ(e.depth_test, 1u);
    CHECK_EQ(e.depth_compare, SL_GX_LESS);
    CHECK_EQ(e.depth_write, 1u);
    CHECK_EQ(e.early_depth, 1u);
    CHECK_EQ(e.alpha_compare[0], SL_GX_GREATER);
    CHECK_EQ(e.alpha_reference[0], 0u);
    CHECK_EQ(e.alpha_compare[1], SL_GX_ALWAYS);
    CHECK_EQ(e.alpha_op, SL_GX_AOP_AND);
}

TEST_CASE("kit ninja: a Ginja tree draws each node's model through its matrix, the parameters kept between models") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    set_model(im, root, ginja_model(im, {{unlit(im), plain_triangle(im)}}));
    // The child's positions are indexed in its array; its one parameter is the descriptor, the rest the root's.
    im.align();
    const uint32_t positions = im.at();
    for (const float f : {0.0f, 0.0f, 5.0f, 1.0f, 0.0f, 5.0f, 0.0f, 1.0f, 5.0f})
        im.f32(f);
    const uint32_t a = arrays(im, {{1, 12, positions}});
    const List indexed = display_list(im, [](Image& i) {
        i.b.push_back(SL_GX_TRIANGLES);
        i.u16(3);
        i.b.insert(i.b.end(), {0, 1, 2});
    });
    set_model(im, child, ginja_model(im, {{params(im, {{k_descriptor, index8_pos}}), indexed}}, {}, a));
    set_child(im, root, child);
    Compiled c(b.src(), root, 0, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model_counts n = c.counts();
    CHECK_EQ(n.nodes, 2u);
    CHECK_EQ(n.records, 2u);
    CHECK_EQ(n.sections, 2u);
    CHECK_EQ(n.triangles, 2u);
    CHECK_EQ(n.bad_parameters, 0u);
    CHECK_EQ(n.unset_vertex_state, 0u);
    CHECK_EQ(n.unset_material_state, 0u);

    // The view turns and moves the world; the matrices are eye space, so the clip positions are the matrices'.
    sl_mat34 view = rotate_y90;
    view.m[0][3] = -1.0f;
    view.m[2][3] = 5.0f;
    const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};
    sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
    d.view = &view;
    d.id = 9;
    GinjaFrame f(draw.get(), c.model, d);
    REQUIRE_EQ(f.result, SL_OK);
    REQUIRE_EQ(f.draws(), 2u);
    check_points(f, 0, matrices[0], {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 1, 0}}});
    check_points(f, 1, matrices[1], {{{0, 0, 5}}, {{1, 0, 5}}, {{0, 1, 5}}});
    check_colour(f.vertex(1), 128, 64, 32, 255);
    CHECK_EQ(f.out.sections, 2u);
}

TEST_CASE(
    "kit ninja: GX's swap reads a Ginja record's stage 0 through its tables; a desc of the size before reads none") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const List tri = textured_triangle(im);
    const uint32_t model = ginja_model(im, {{textured(im, texture0, modulate), tri}}, {});
    Compiled c(b.src(), model, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    Texture rgba;
    const uint8_t alpha[4] = {3, 3, 3, 3}, red[4] = {0, 0, 0, 3}, same[4] = {0, 1, 2, 3};
    const auto desc = [&](uint8_t swapped, const uint8_t (&ras)[4], const uint8_t (&texture)[4]) {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices, &rgba.entry, 1);
        d.swapped = swapped;
        std::memcpy(d.ras_swap, ras, sizeof d.ras_swap);
        std::memcpy(d.texture_swap, texture, sizeof d.texture_swap);
        return d;
    };
    {
        GinjaFrame f(draw.get(), c.model, desc(1, red, alpha));
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_combiner_desc& x = f.draw(0).combiner;
        CHECK_EQ(x.stages[0].color.b, SL_CC_TEXC);
        const uint8_t ras = x.stages[0].ras_swap, tex = x.stages[0].tex_swap;
        REQUIRE(ras < 4);
        REQUIRE(tex < 4);
        CHECK(std::memcmp(x.swap[ras], red, sizeof red) == 0);
        CHECK(std::memcmp(x.swap[tex], alpha, sizeof alpha) == 0);
    }
    sl_ninja_ginja_desc old = desc(1, red, alpha);
    old.struct_size = static_cast<uint32_t>(offsetof(sl_ninja_ginja_desc, swapped));
    const sl_ninja_ginja_desc plain[] = {desc(0, red, alpha), desc(1, same, same), old};
    for (const sl_ninja_ginja_desc& d : plain) {
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_combiner_desc& x = f.draw(0).combiner;
        CHECK_EQ(x.stages[0].ras_swap, 0u);
        CHECK_EQ(x.stages[0].tex_swap, 0u);
    }
}

TEST_CASE("kit ninja: Ginja's list masks draw the primary records, then the secondary records the mode leaves them") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    // Model 1: a textured primary record, and a secondary record blending SRCALPHA onto ONE.
    const List tri = textured_triangle(im);
    const Rec primary{textured(im, texture0, modulate), tri};
    const uint32_t m1 = ginja_model(im, {primary}, {{textured(im, texture0, modulate, {{k_blend, 0x6100}}), tri}});
    // Model 2: its secondary record blends SRCALPHA onto INVSRCALPHA, which a CMPR texture with alpha draws opaque
    // in the primary mask.
    const uint32_t m2 = ginja_model(im, {primary}, {{textured(im, texture0, modulate, {{k_blend, 0x6500}}), tri}});
    Compiled c1(b.src(), m1, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    Compiled c2(b.src(), m2, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c1.result, SL_OK);
    REQUIRE_EQ(c2.result, SL_OK);
    CHECK_EQ(c1.counts().records, 2u);
    CHECK_EQ(c1.counts().sections, 2u);
    const sl_mat34 matrices[1] = {identity};
    Texture rgba;
    Texture cmpr(SL_GX_TF_CMPR, SL_NINJA_TEXTURE_ALPHA);

    // The primary record, with no blend parameter: GX_BM_BLEND of SRCALPHA and INVSRCALPHA, written LEQUAL, no
    // alpha test; its texture sampled as Ginja binds it.
    const auto check_primary = [](const sl_capture_draw& x, const sl_ninja_draw_texture& t) {
        check_blend(x, SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, SL_BLEND_OP_ADD);
        CHECK_EQ(x.material.flags, 0u);
        CHECK_EQ(x.material.depth_compare, SL_DEPTH_LEQUAL);
        CHECK_EQ(x.combiner.alpha_test, 0u);
        CHECK_EQ(x.combiner.early_depth, 0u);
        CHECK_EQ(x.combiner.stage_count, 1u);
        CHECK_EQ(x.combiner.stages[0].texture, 0u);
        CHECK_EQ(x.combiner.stages[0].texcoord, 0u);
        CHECK_EQ(x.combiner.stages[0].color.b, SL_CC_TEXC);
        CHECK_EQ(x.combiner.stages[0].color.c, SL_CC_RASC);
        REQUIRE_EQ(x.texture_count, 1u);
        sl_sampler_desc expect{};
        sl_ninja_sampler(&t.info, SL_GX_REPEAT, SL_GX_REPEAT, &expect);
        CHECK_EQ(x.samplers[0].wrap_u, expect.wrap_u);
        CHECK_EQ(x.samplers[0].wrap_v, expect.wrap_v);
        CHECK_EQ(x.samplers[0].min_filter, expect.min_filter);
        CHECK_EQ(x.samplers[0].mag_filter, expect.mag_filter);
    };
    // The secondary record of model 1: blended without depth writes, alpha above 0.
    const auto check_secondary = [](const sl_capture_draw& x) {
        check_blend(x, SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD);
        CHECK_EQ(x.material.flags, SL_MATERIAL_NO_DEPTH_WRITE);
        CHECK_EQ(x.material.depth_compare, SL_DEPTH_LEQUAL);
        check_alpha_test(x, 0);
    };

    struct Row {
        const sl_ninja_model* model;
        const Texture* texture;
        uint32_t lists, flags;
        uint32_t draws, passed_over;
    };
    const Row rows[] = {
        {c1.model, &rgba, SL_NINJA_LISTS_PRIMARY, 0, 1, 1},   // the secondary record left to the blended pass
        {c1.model, &rgba, 3, 0, 2, 0},                        // both lists: every record
        {c1.model, &rgba, SL_NINJA_LISTS_SECONDARY, 0, 1, 0}, // the blended pass
        {c1.model, &rgba, 3, SL_NINJA_DRAW_BLEND_DEPTH, 2, 0},
        {c1.model, &rgba, 3, SL_NINJA_DRAW_ALPHA, 2, 0},
        {c2.model, &cmpr, SL_NINJA_LISTS_PRIMARY, 0, 2, 0},   // the CMPR record drawn opaque
        {c2.model, &cmpr, SL_NINJA_LISTS_SECONDARY, 0, 0, 1}, // and left out of the blended pass
    };
    for (const Row& r : rows) {
        sl_ninja_ginja_desc d = ginja_desc(r.model, matrices, &r.texture->entry, 1);
        d.lists = r.lists;
        d.flags = r.flags;
        GinjaFrame f(draw.get(), r.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), r.draws);
        CHECK_EQ(f.out.sections, r.draws);
        CHECK_EQ(f.out.passed_over, r.passed_over);
        const sl_ninja_ginja_state& e = f.out.end;
        CHECK_EQ(e.textured, 1u);
        CHECK_EQ(e.texture, 0);
        if (r.model == c1.model && r.lists == SL_NINJA_LISTS_PRIMARY) {
            check_primary(f.draw(0), r.texture->entry);
            CHECK_EQ(e.blend, 0x6100u); // the skipped record's parameters still ran
        } else if (r.model == c1.model && r.lists == SL_NINJA_LISTS_SECONDARY) {
            check_secondary(f.draw(0));
        } else if (r.model == c1.model && r.flags == 0) {
            check_primary(f.draw(0), r.texture->entry);
            check_secondary(f.draw(1));
            CHECK_EQ(e.blend_mode, SL_GX_BM_BLEND);
            CHECK_EQ(e.blend_destination, SL_GX_BL_ONE);
            CHECK_EQ(e.depth_compare, SL_GX_LESS); // end_ginja_model_draw's
            CHECK_EQ(e.early_depth, 1u);
        } else if (r.flags == SL_NINJA_DRAW_BLEND_DEPTH) {
            // The blended record writes depth and tests alpha against the desc's reference.
            check_blend(f.draw(1), SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD);
            CHECK_EQ(f.draw(1).material.flags, 0u);
            check_alpha_test(f.draw(1), 0x30);
        } else if (r.flags == SL_NINJA_DRAW_ALPHA) {
            // The primary record's blend alone, the depth and alpha test as the start left them. The mode skips the
            // secondary record before its blend is set, and both lists draw it anyway, with the primary's blend. No
            // reset at the end.
            for (uint32_t i = 0; i < 2; ++i) {
                const sl_capture_draw& x = f.draw(i);
                CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
                CHECK_EQ(x.material.flags, 0u);
                CHECK_EQ(x.material.depth_compare, SL_DEPTH_LEQUAL);
                CHECK_EQ(x.combiner.alpha_test, 0u);
            }
            CHECK_EQ(e.blend, 0x6100u);
            CHECK_EQ(e.depth_compare, SL_GX_LEQUAL);
            CHECK_EQ(e.alpha_compare[0], SL_GX_ALWAYS);
        } else if (r.model == c2.model && r.draws == 2) {
            const sl_capture_draw& x = f.draw(1);
            CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
            CHECK_EQ(x.material.flags, 0u);
            CHECK_EQ(x.material.depth_compare, SL_DEPTH_LEQUAL);
            check_alpha_test(x, 0x30);
            CHECK_EQ(x.combiner.early_depth, 0u);
        }
    }
}

TEST_CASE("kit ninja: Ginja's logic ops draw as Dolphin draws them without logic ops, subtraction as subtraction") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const List tri = plain_triangle(im);
    const uint32_t m = ginja_model(im, {{unlit(im, {{k_blend, 0x8001}}), tri},    // AND
                                        {params(im, {{k_blend, 0x800C}}), tri},   // INVCOPY
                                        {params(im, {{k_blend, 0x8005}}), tri},   // NOOP
                                        {params(im, {{k_blend, 0xC000}}), tri}}); // SUBTRACT
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(c.counts().sections, 4u);
    const sl_mat34 matrices[1] = {identity};
    GinjaFrame f(draw.get(), c.model, ginja_desc(c.model, matrices));
    REQUIRE_EQ(f.result, SL_OK);
    // NOOP changes nothing and writes no depth: left out, and not counted.
    REQUIRE_EQ(f.draws(), 3u);
    CHECK_EQ(f.out.sections, 3u);
    CHECK_EQ(f.out.passed_over, 0u);
    CHECK_EQ(f.out.logic_blends, 1u);
    for (uint32_t i = 0; i < 3; ++i) {
        CHECK_EQ(f.draw(i).material.flags, SL_MATERIAL_NO_DEPTH_WRITE);
        CHECK_EQ(f.draw(i).material.depth_compare, SL_DEPTH_LEQUAL);
    }
    check_blend(f.draw(0), SL_BLEND_FACTOR_DST_COLOR, SL_BLEND_FACTOR_ZERO, SL_BLEND_OP_ADD);
    CHECK_EQ(f.draw(0).combiner.write, SL_COMBINER_WRITE_VALUE);
    CHECK_EQ(f.draw(1).material.blend, SL_BLEND_OPAQUE);
    CHECK_EQ(f.draw(1).combiner.write, SL_COMBINER_WRITE_INVERTED);
    check_blend(f.draw(2), SL_BLEND_FACTOR_ONE, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_SUBTRACT);
    CHECK_EQ(f.out.end.blend, 0xC000u);
    CHECK_EQ(f.out.end.blend_mode, SL_GX_BM_SUBTRACT);
}

TEST_CASE("kit ninja: the render flags set the depth, the material colour and the blend of Ginja's records") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t m = ginja_model(im, {{unlit(im, {{k_blend, 0}}, 0x40404040u), plain_triangle(im)}});
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    struct Row {
        uint32_t flags;
        float colour[4];
        uint8_t r, g, b_, a;
    };
    const Row rows[] = {
        {0, {}, 64, 64, 64, 64},
        {SL_NINJA_DRAW_DEPTH_ALWAYS, {}, 64, 64, 64, 64},
        {SL_NINJA_DRAW_MATERIAL_COLOR, {0.5f, 0.25f, 1.0f, 1.0f}, 128, 64, 255, 255},
        {SL_NINJA_DRAW_MATERIAL_ADD, {0.25f, 0.25f, 0.25f, 0.25f}, 128, 128, 128, 128},
        {SL_NINJA_DRAW_BLEND_OVERRIDE, {}, 64, 64, 64, 64},
    };
    for (const Row& r : rows) {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
        d.flags = r.flags;
        for (int i = 0; i < 4; ++i)
            d.material_color[i] = r.colour[i];
        d.blend_override = 0x6100;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_capture_draw& x = f.draw(0);
        check_colour(f.vertex(0), r.r, r.g, r.b_, r.a);
        CHECK_EQ(f.out.end.material[0], r.r);
        if (r.flags == SL_NINJA_DRAW_DEPTH_ALWAYS) {
            // Over what is drawn, without depth writes; the blend as the start left it.
            CHECK_EQ(x.material.flags, SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
            CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
        } else if (r.flags == SL_NINJA_DRAW_BLEND_OVERRIDE) {
            // The blend parameter reads as the override, untextured records blending without depth writes.
            check_blend(x, SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD);
            CHECK_EQ(x.material.flags, SL_MATERIAL_NO_DEPTH_WRITE);
            CHECK_EQ(x.material.depth_compare, SL_DEPTH_LEQUAL);
            CHECK_EQ(f.out.end.blend, 0x6100u);
        } else {
            CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
            CHECK_EQ(x.material.flags, 0u);
            CHECK_EQ(x.material.depth_compare, SL_DEPTH_LESS);
            CHECK_EQ(f.out.end.blend, 0u);
        }
    }
}

TEST_CASE("kit ninja: Ginja's texture generators take their matrices, matrix 4 the node's environment matrix") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    // Two generators: coordinates 0 through matrix 0, and the normal through matrix 4; two stages sampling map 0.
    const Params p = params(im, {{k_descriptor, direct_pos | direct_nrm | direct_tex0},
                                 {k_format, pos_f32},
                                 {k_format, nrm_f32},
                                 {k_format, tex0_f32},
                                 {k_counts, 0x20121},
                                 {k_texture, texture0},
                                 {k_stage, modulate},
                                 {k_stage, 0x1104},
                                 {k_texgen, 0x1040},
                                 {k_texgen, 0x11014}});
    const List list = triangles(im, with_normal | with_texcoord,
                                {{{0, 0, 0}, {1, 0, 0}, {}, {0.25f, 0.5f}},
                                 {{1, 0, 0}, {1, 0, 0}, {}, {0.25f, 0.5f}},
                                 {{0, 1, 0}, {1, 0, 0}, {}, {0.25f, 0.5f}}});
    const uint32_t m = ginja_model(im, {{p, list}});
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(c.counts().unset_material_state, 0u);
    const sl_mat34 matrices[1] = {rotate_z90};
    const sl_mat34 texture_matrices[5] = {scale(2, 3, 1), identity, identity, identity, translate(0.25f, 0, 0)};
    Texture rgba;
    struct Row {
        uint32_t flags;
        float s, t; // generator 1's
    };
    const Row rows[] = {
        {SL_NINJA_DRAW_ENVIRONMENT, 0.5f, 0.0f}, // the node's: 0.5 - x / 2, 0.5 - y / 2 of the eye-space normal
        {0, 1.25f, 0.0f},                        // the game's matrix 4
    };
    for (const Row& r : rows) {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices, &rgba.entry, 1);
        d.flags = r.flags;
        d.texture_matrices = texture_matrices;
        d.texture_matrix_count = 5;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_capture_draw& x = f.draw(0);
        CHECK_EQ(x.combiner.stage_count, 2u);
        CHECK_EQ(x.combiner.stages[1].texture, 0u);
        CHECK_EQ(x.combiner.stages[1].texcoord, 1u);
        CHECK_EQ(x.combiner.stages[1].color.c, SL_CC_CPREV);
        CHECK_EQ(x.texture_count, 1u);
        for (const sl_capture_triangle* t : f.triangles(0)) {
            for (uint32_t k = 0; k < 3; ++k) {
                CHECK_NEAR(t->v[k].texcoord[0][0], 0.5f, 1e-6f);
                CHECK_NEAR(t->v[k].texcoord[0][1], 1.5f, 1e-6f);
                CHECK_NEAR(t->v[k].texcoord[1][0], r.s, 1e-6f);
                CHECK_NEAR(t->v[k].texcoord[1][1], r.t, 1e-6f);
            }
        }
    }
}

TEST_CASE("kit ninja: Ginja's post stages and generators draw after a record's own, as the desc gives them") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t m = ginja_model(im, {{textured(im, texture0, modulate), textured_triangle(im)}});
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    const sl_mat34 texture_matrices[1] = {translate(0.5f, 0.25f, 1)};
    Texture rgba;
    sl_texture_desc td{};
    td.width = 256;
    td.height = 256;
    td.format = SL_TEXTURE_RGBA8;
    td.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture copy = sl_texture_create(&td);
    REQUIRE(copy.id != 0);
    // A projected shadow's: stage 1 DECAL of map 1 at coordinates 1 and COLOR0A0, coordinates 1 GX_TG_MTX3x4 of
    // GX_TG_POS through GX_TEXMTX0; and a stage 0 the record's own stage 0 stands in front of.
    sl_ninja_ginja_stage stages[2] = {};
    stages[0] = {0, 0xFF, 0xFF, 4, SL_NINJA_TEV_REPLACE, {}, {}};
    stages[1] = {1, 1, 1, 4, SL_NINJA_TEV_DECAL, {}, {}};
    stages[1].texture.texture = copy;
    const sl_ninja_ginja_texgen texgens[1] = {{1, 0, 0, 30}};
    const auto desc = [&](uint32_t flags, uint8_t extra_stages, uint8_t extra_texgens) {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices, &rgba.entry, 1);
        d.flags = flags;
        d.texture_matrices = texture_matrices;
        d.texture_matrix_count = 1;
        d.extra_stage_count = extra_stages;
        d.extra_texgen_count = extra_texgens;
        d.stages = stages;
        d.stage_count = 2;
        d.texgens = texgens;
        d.texgen_count = 1;
        return d;
    };
    {
        GinjaFrame f(draw.get(), c.model, desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1));
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.out.extra_drawn, 1u);
        CHECK_EQ(f.out.extra_stages, 0u);
        const sl_capture_draw& x = f.draw(0);
        const sl_combiner_desc& cd = x.combiner;
        REQUIRE_EQ(cd.stage_count, 2u);
        // The record's MODULATE of map 0 at stage 0, not the desc's REPLACE.
        CHECK_EQ(cd.stages[0].texture, 0u);
        CHECK_EQ(cd.stages[0].color.b, SL_CC_TEXC);
        CHECK_EQ(cd.stages[0].color.c, SL_CC_RASC);
        // GX_DECAL: the copy over the colour before by its alpha, the alpha before.
        const sl_combiner_stage& s = cd.stages[1];
        CHECK_EQ(s.texture, 1u);
        CHECK_EQ(s.texcoord, 1u);
        CHECK_EQ(s.channel, SL_COLOR0A0);
        CHECK_EQ(s.color.a, SL_CC_CPREV);
        CHECK_EQ(s.color.b, SL_CC_TEXC);
        CHECK_EQ(s.color.c, SL_CC_TEXA);
        CHECK_EQ(s.color.d, SL_CC_ZERO);
        CHECK_EQ(s.alpha.a, SL_CA_ZERO);
        CHECK_EQ(s.alpha.b, SL_CA_ZERO);
        CHECK_EQ(s.alpha.c, SL_CA_ZERO);
        CHECK_EQ(s.alpha.d, SL_CA_APREV);
        REQUIRE_EQ(x.texture_count, 2u);
        CHECK(x.textures[0].hash != 0);
        CHECK_EQ(x.textures[1].hash, 0u);
        CHECK_EQ(x.textures[1].width, 256u);
        CHECK_EQ(x.textures[1].flags & SL_TEXTURE_COPY_TARGET, SL_TEXTURE_COPY_TARGET);
        // Generator 1, as the capture applies it: TEXMTX0 of the position, x + 0.5 and y + 0.25 over z + 1.
        for (const sl_capture_triangle* t : f.triangles(0))
            for (uint32_t k = 0; k < 3; ++k) {
                CHECK_NEAR(t->v[k].texcoord[1][0], t->v[k].clip[0] + 0.5f, 1e-6f);
                CHECK_NEAR(t->v[k].texcoord[1][1], t->v[k].clip[1] + 0.25f, 1e-6f);
            }
    }
    // Each GXSetTevOp mode of stage 1: color a, b, c, d and alpha a, b, c, d.
    struct Mode {
        uint8_t mode;
        uint8_t color[4], alpha[4];
    };
    const Mode modes[] = {
        {SL_NINJA_TEV_MODULATE,
         {SL_CC_ZERO, SL_CC_TEXC, SL_CC_CPREV, SL_CC_ZERO},
         {SL_CA_ZERO, SL_CA_TEXA, SL_CA_APREV, SL_CA_ZERO}},
        {SL_NINJA_TEV_BLEND,
         {SL_CC_CPREV, SL_CC_ONE, SL_CC_TEXC, SL_CC_ZERO},
         {SL_CA_ZERO, SL_CA_TEXA, SL_CA_APREV, SL_CA_ZERO}},
        {SL_NINJA_TEV_REPLACE,
         {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC},
         {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA}},
        {SL_NINJA_TEV_PASSCLR,
         {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_CPREV},
         {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_APREV}},
    };
    for (const Mode& md : modes) {
        stages[1].mode = md.mode;
        GinjaFrame f(draw.get(), c.model, desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1));
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_combiner_stage& s = f.draw(0).combiner.stages[1];
        CHECK_EQ(s.color.a, md.color[0]);
        CHECK_EQ(s.color.b, md.color[1]);
        CHECK_EQ(s.color.c, md.color[2]);
        CHECK_EQ(s.color.d, md.color[3]);
        CHECK_EQ(s.alpha.a, md.alpha[0]);
        CHECK_EQ(s.alpha.b, md.alpha[1]);
        CHECK_EQ(s.alpha.c, md.alpha[2]);
        CHECK_EQ(s.alpha.d, md.alpha[3]);
        // PASSCLR samples nothing: the copy is not bound.
        CHECK_EQ(f.draw(0).texture_count, md.mode == SL_NINJA_TEV_PASSCLR ? 1u : 2u);
    }
    stages[1].mode = SL_NINJA_TEV_DECAL;
    // Without the flag, without counts, and past 8 generators: the record's own counts, and those last two counted.
    struct Row {
        uint32_t flags;
        uint8_t extra_stages, extra_texgens;
        uint32_t extra_stages_out;
    };
    const Row rows[] = {{0, 1, 1, 0}, {SL_NINJA_DRAW_EXTRA_STAGES, 0, 0, 1}, {SL_NINJA_DRAW_EXTRA_STAGES, 1, 8, 1}};
    for (const Row& r : rows) {
        GinjaFrame f(draw.get(), c.model, desc(r.flags, r.extra_stages, r.extra_texgens));
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.draw(0).combiner.stage_count, 1u);
        CHECK_EQ(f.draw(0).texture_count, 1u);
        for (const sl_capture_triangle* t : f.triangles(0)) // no generator 1: coordinates 1 read 0
            for (uint32_t k = 0; k < 3; ++k) {
                CHECK_EQ(t->v[k].texcoord[1][0], 0.0f);
                CHECK_EQ(t->v[k].texcoord[1][1], 0.0f);
            }
        CHECK_EQ(f.out.extra_drawn, 0u);
        CHECK_EQ(f.out.extra_stages, r.extra_stages_out);
    }
    {
        // A map no parameter and no given stage holds a texture for: not drawn.
        stages[1].texture.texture = sl_texture{};
        GinjaFrame f(draw.get(), c.model, desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1));
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.draws(), 0u);
        CHECK_EQ(f.out.missing_textures, 1u);
        stages[1].texture.texture = copy;
    }
    // What GX would misread: refused.
    const auto refused = [&](sl_ninja_ginja_desc d) {
        GinjaFrame f(draw.get(), c.model, d);
        CHECK_EQ(f.result, SL_ERROR_INVALID_ARGUMENT);
    };
    sl_ninja_ginja_desc d = desc(SL_NINJA_DRAW_EXTRA_STAGES, 16, 1); // 16 extra stages
    refused(d);
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 9); // 9 extra generators
    refused(d);
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1);
    d.stages = nullptr;
    refused(d);
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1);
    d.texgens = nullptr;
    refused(d);
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1);
    d.stage_count = 17;
    refused(d);
    const sl_ninja_ginja_stage stage1 = stages[1];
    const sl_ninja_ginja_stage bad_stages[] = {
        {16, 1, 1, 4, SL_NINJA_TEV_DECAL, {}, {}},
        {1, 8, 1, 4, SL_NINJA_TEV_DECAL, {}, {}},
        {1, 1, 8, 4, SL_NINJA_TEV_DECAL, {}, {}},
        {1, 1, 1, 9, SL_NINJA_TEV_DECAL, {}, {}},
        {1, 1, 1, 4, 5, {}, {}},
        stage1, // a stage given twice
    };
    for (const sl_ninja_ginja_stage& bs : bad_stages) {
        stages[0] = bs;
        refused(desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1));
    }
    stages[0] = {0, 0xFF, 0xFF, 4, SL_NINJA_TEV_REPLACE, {}, {}};
    const sl_ninja_ginja_texgen bad_texgens[][2] = {
        {{1, 0, 0, 31}, {}},            // no matrix
        {{1, 0, 0, 63}, {}},            // past GX_IDENTITY
        {{8, 0, 0, 30}, {}},            // no coordinate
        {{1, 0, 21, 30}, {}},           // no source
        {{1, 11, 0, 30}, {}},           // no function
        {{1, 2, 13, 30}, {}},           // an emboss of a later coordinate
        {{1, 0, 0, 30}, {1, 0, 0, 60}}, // a coordinate given twice
    };
    for (const auto& bt : bad_texgens) {
        d = desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1);
        d.texgens = bt;
        d.texgen_count = bt[1].matrix ? 2 : 1;
        refused(d);
    }
    {
        // A desc of the size before extra_stage_count and a result before extra_drawn: no extras, nothing written past.
        sl_ninja_ginja_desc old = desc(SL_NINJA_DRAW_EXTRA_STAGES, 1, 1);
        old.struct_size = offsetof(sl_ninja_ginja_desc, extra_stage_count);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame);
        sl_view_desc vd{};
        vd.camera.view = identity;
        vd.camera.projection = sonar::Mat44{};
        vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
        const sl_view view = sl_frame_view(frame, &vd);
        sl_ninja_ginja_result out{};
        out.struct_size = offsetof(sl_ninja_ginja_result, extra_drawn);
        out.extra_drawn = 55;
        CHECK_EQ(sl_ninja_draw_ginja(draw.get(), frame, view, c.model, &old, &out), SL_OK);
        CHECK_EQ(out.sections, 1u);
        CHECK_EQ(out.extra_stages, 1u);
        CHECK_EQ(out.extra_drawn, 55u);
        CHECK_EQ(sl_frame_submit(frame), SL_OK);
        sl_capture_destroy(sl_capture_take());
    }
    sl_texture_release(copy);
}

TEST_CASE(
    "kit ninja: a Ginja record whose stages take a use of the desc's indirect stages offsets them by its lookups") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t m = ginja_model(im, {{textured(im, texture0, modulate), textured_triangle(im)}});
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    const sl_mat34 texture_matrices[1] = {identity};
    Texture rgba, lookup;
    sl_texture_desc td{};
    td.width = 256;
    td.height = 256;
    td.format = SL_TEXTURE_RGBA8;
    td.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture copy = sl_texture_create(&td);
    REQUIRE(copy.id != 0);
    // A refraction's: stage 1 DECAL of the frame's copy at map 1 through coordinates 1 of the position, offset by
    // indirect stage 0's lookup of map 5 at coordinates 0 through matrix 0, as setup_indirect_tev_ordinary sets it.
    sl_ninja_ginja_stage stage{1, 1, 1, 4, SL_NINJA_TEV_DECAL, {}, {}};
    stage.texture.texture = copy;
    const sl_ninja_ginja_texgen texgen{1, 0, 0, 30};
    sl_ninja_indirect_stage indirect{};
    indirect.texcoord = 0;
    indirect.texture_map = 5;
    indirect.texture.texture = lookup.entry.texture;
    sl_ninja_tev_indirect use{};
    use.stage = 1;
    use.matrix = 1; // GX_ITM_0
    const auto desc = [&](uint32_t flags) {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices, &rgba.entry, 1);
        d.flags = flags;
        d.texture_matrices = texture_matrices;
        d.texture_matrix_count = 1;
        d.extra_stage_count = 1;
        d.extra_texgen_count = 1;
        d.stages = &stage;
        d.stage_count = 1;
        d.texgens = &texgen;
        d.texgen_count = 1;
        d.indirects = &indirect;
        d.indirect_count = 1;
        d.stage_indirects = &use;
        d.stage_indirect_count = 1;
        const float k[2][3] = {{0.5f, 0, 0}, {0, 0.5f, 0}};
        std::memcpy(d.indirect_matrices[0], k, sizeof k);
        d.indirect_scale_exp[0] = -2;
        const uint16_t sizes[8][2] = {{}, {640, 480}, {}, {}, {}, {64, 64}, {}, {}};
        std::memcpy(d.map_sizes, sizes, sizeof sizes);
        return d;
    };
    {
        GinjaFrame f(draw.get(), c.model, desc(SL_NINJA_DRAW_EXTRA_STAGES));
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.out.extra_drawn, 1u);
        const sl_capture_draw& x = f.draw(0);
        const sl_combiner_desc& cd = x.combiner;
        REQUIRE_EQ(cd.stage_count, 2u);
        // Bindings by first use: the record's texture, the copy, then the lookup.
        REQUIRE_EQ(x.texture_count, 3u);
        CHECK_EQ(cd.stages[1].texture, 1u);
        REQUIRE_EQ(cd.indirect_count, 1u);
        CHECK_EQ(cd.indirects[0].texture, 2u);
        CHECK_EQ(cd.indirects[0].texcoord, 0u);
        CHECK_EQ(cd.stages[0].indirect.matrix, SL_ITM_OFF);
        CHECK_EQ(cd.stages[1].indirect.lookup, 0u);
        CHECK_EQ(cd.stages[1].indirect.matrix, SL_ITM_0);
        // The matrix as GXSetIndTexMtx takes it, and each coordinate's size as GX's last stage reading it sets it:
        // coordinates 0 the record's texture's, over the lookup's map 5; coordinates 1 the copy's map, as given.
        const sl_combiner_params& p = x.params;
        const int16_t want[2][3] = {{512, 0, 0}, {0, 512, 0}};
        CHECK(std::memcmp(p.ind_matrix[0], want, sizeof want) == 0);
        CHECK_EQ(p.ind_scale_exp[0], -2);
        CHECK_EQ(p.texcoord_size[0][0], 2u);
        CHECK_EQ(p.texcoord_size[0][1], 2u);
        CHECK_EQ(p.texcoord_size[1][0], 640u);
        CHECK_EQ(p.texcoord_size[1][1], 480u);
    }
    {
        // Without the extra stages the record's one stage takes no use: drawn as without indirect stages.
        GinjaFrame f(draw.get(), c.model, desc(0));
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.draw(0).combiner.indirect_count, 0u);
        CHECK_EQ(f.draw(0).texture_count, 1u);
        CHECK_EQ(f.draw(0).params.ind_matrix[0][0][0], 0);
    }
    {
        // GXSetNumIndStages(0): the use reads nothing.
        sl_ninja_ginja_desc d = desc(SL_NINJA_DRAW_EXTRA_STAGES);
        d.indirects = nullptr;
        d.indirect_count = 0;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.draw(0).combiner.indirect_count, 0u);
        CHECK_EQ(f.draw(0).combiner.stages[1].indirect.matrix, SL_ITM_OFF);
        CHECK_EQ(f.draw(0).texture_count, 2u);
    }
    {
        // A lookup whose map holds no texture: not drawn.
        indirect.texture.texture = sl_texture{};
        GinjaFrame f(draw.get(), c.model, desc(SL_NINJA_DRAW_EXTRA_STAGES));
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.draws(), 0u);
        CHECK_EQ(f.out.missing_textures, 1u);
        indirect.texture.texture = lookup.entry.texture;
    }
    {
        // A desc of the size before the indirect stages: none.
        sl_ninja_ginja_desc old = desc(SL_NINJA_DRAW_EXTRA_STAGES);
        old.struct_size = offsetof(sl_ninja_ginja_desc, indirects);
        GinjaFrame f(draw.get(), c.model, old);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.draw(0).combiner.indirect_count, 0u);
    }
    // What GX would misread: refused.
    const auto refused = [&](const sl_ninja_ginja_desc& d) {
        GinjaFrame f(draw.get(), c.model, d);
        CHECK_EQ(f.result, SL_ERROR_INVALID_ARGUMENT);
    };
    sl_ninja_ginja_desc d = desc(SL_NINJA_DRAW_EXTRA_STAGES);
    d.indirect_count = 5;
    refused(d);
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES);
    d.stage_indirects = nullptr;
    refused(d);
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES);
    d.indirect_scale_exp[1] = 15;
    refused(d);
    const sl_ninja_tev_indirect twice[2] = {use, use};
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES);
    d.stage_indirects = twice;
    d.stage_indirect_count = 2;
    refused(d);
    sl_ninja_tev_indirect bad = use;
    bad.matrix = 4;
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES);
    d.stage_indirects = &bad;
    refused(d);
    sl_ninja_indirect_stage far = indirect;
    far.scale_s = 9;
    d = desc(SL_NINJA_DRAW_EXTRA_STAGES);
    d.indirects = &far;
    refused(d);
    sl_texture_release(copy);
}

TEST_CASE("kit ninja: a Ginja motion walk's normals take the inverse transpose of each node's matrix") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const Params p = params(im, {{k_descriptor, direct_pos | direct_nrm},
                                 {k_format, pos_f32},
                                 {k_format, nrm_f32},
                                 {k_counts, 0x10001}, // lit
                                 {k_stage, pass_colour}});
    const List list =
        triangles(im, with_normal, {{{0, 0, 0}, {1, 1, 0}}, {{1, 0, 0}, {1, 1, 0}}, {{0, 1, 0}, {1, 1, 0}}});
    const uint32_t root = object(im, 0x7);
    set_model(im, root, ginja_model(im, {{p, list}}));
    Compiled walk(b.src(), root, 0, sl_ninja_compile_ginja);
    Compiled motion(b.src(), root, SL_NINJA_COMPILE_MOTION, sl_ninja_compile_ginja);
    REQUIRE_EQ(walk.result, SL_OK);
    REQUIRE_EQ(motion.result, SL_OK);
    const sl_mat34 matrices[1] = {scale(2, 1, 1)};
    sl_light light{};
    struct Row {
        const sl_ninja_model* model;
        float x, y; // the unit normal's
    };
    const float r5 = 1.0f / std::sqrt(5.0f);
    const Row rows[] = {
        {walk.model, 2 * r5, r5},   // the static walk's: the matrix itself, as Ginja leaves GX's normal matrix
        {motion.model, r5, 2 * r5}, // (0.5, 1, 0)
    };
    for (const Row& r : rows) {
        sl_ninja_ginja_desc d = ginja_desc(r.model, matrices);
        d.light_mask = 1;
        GinjaFrame f(draw.get(), r.model, d, AddLight{&light});
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        // Lit: the ambient 128 and the light above add to the white material.
        CHECK(f.vertex(0).color[0][0] > 140);
        for (const sl_capture_triangle* t : f.triangles(0)) {
            for (uint32_t k = 0; k < 3; ++k) {
                CHECK_NEAR(t->v[k].normal[0], r.x, 1e-5f);
                CHECK_NEAR(t->v[k].normal[1], r.y, 1e-5f);
                CHECK_NEAR(t->v[k].normal[2], 0.0f, 1e-5f);
            }
        }
    }
}

TEST_CASE("kit ninja: a Ginja motion walk drawn through the queue takes each node's matrix for its normals and "
          "environment, and ends as its last record left GX") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const float r5 = 1.0f / std::sqrt(5.0f);
    {
        // Lit and untextured: the record sets depth tested LESS and written, late, and no alpha test.
        const Params p = params(im, {{k_descriptor, direct_pos | direct_nrm},
                                     {k_format, pos_f32},
                                     {k_format, nrm_f32},
                                     {k_counts, 0x10001},
                                     {k_stage, pass_colour}});
        const List list =
            triangles(im, with_normal, {{{0, 0, 0}, {1, 1, 0}}, {{1, 0, 0}, {1, 1, 0}}, {{0, 1, 0}, {1, 1, 0}}});
        const uint32_t root = object(im, 0x7);
        set_model(im, root, ginja_model(im, {{p, list}}));
        Compiled walk(b.src(), root, 0, sl_ninja_compile_ginja);
        Compiled motion(b.src(), root, SL_NINJA_COMPILE_MOTION, sl_ninja_compile_ginja);
        REQUIRE_EQ(walk.result, SL_OK);
        REQUIRE_EQ(motion.result, SL_OK);
        const sl_mat34 matrices[1] = {scale(2, 1, 1)};
        sl_light light{};
        struct Row {
            const sl_ninja_model* model;
            uint32_t ginja_flags;
            float x, y; // the unit normal's
            bool reset; // end_ginja_model_draw's
        };
        const Row rows[] = {
            {motion.model, 0, r5, 2 * r5, true},                      // draw_ginja_motion's
            {motion.model, SL_NINJA_GINJA_QUEUED, 2 * r5, r5, false}, // draw_ginja_model_with_motion's
            {walk.model, 0, 2 * r5, r5, false},                       // draw_ginja_object's, with the flag or not
            {walk.model, SL_NINJA_GINJA_QUEUED, 2 * r5, r5, false},
        };
        for (const Row& r : rows) {
            sl_ninja_ginja_desc d = ginja_desc(r.model, matrices);
            d.light_mask = 1;
            d.ginja_flags = r.ginja_flags;
            GinjaFrame f(draw.get(), r.model, d, AddLight{&light});
            REQUIRE_EQ(f.result, SL_OK);
            REQUIRE_EQ(f.draws(), 1u);
            for (const sl_capture_triangle* t : f.triangles(0)) {
                for (uint32_t k = 0; k < 3; ++k) {
                    CHECK_NEAR(t->v[k].normal[0], r.x, 1e-5f);
                    CHECK_NEAR(t->v[k].normal[1], r.y, 1e-5f);
                    CHECK_NEAR(t->v[k].normal[2], 0.0f, 1e-5f);
                }
            }
            const sl_ninja_ginja_state& e = f.out.end;
            CHECK_EQ(e.depth_test, 1u);
            CHECK_EQ(e.depth_compare, SL_GX_LESS);
            CHECK_EQ(e.depth_write, 1u);
            CHECK_EQ(e.early_depth, r.reset ? 1u : 0u);
            CHECK_EQ(e.alpha_compare[0], r.reset ? SL_GX_GREATER : SL_GX_ALWAYS);
            CHECK_EQ(e.alpha_reference[0], 0u);
        }
    }
    {
        // A generator of the normal through matrix 4, as in the static walk's test above.
        const Params p = params(im, {{k_descriptor, direct_pos | direct_nrm | direct_tex0},
                                     {k_format, pos_f32},
                                     {k_format, nrm_f32},
                                     {k_format, tex0_f32},
                                     {k_counts, 0x20121},
                                     {k_texture, texture0},
                                     {k_stage, modulate},
                                     {k_stage, 0x1104},
                                     {k_texgen, 0x1040},
                                     {k_texgen, 0x11014}});
        const List list = triangles(im, with_normal | with_texcoord,
                                    {{{0, 0, 0}, {1, 0, 0}, {}, {0.25f, 0.5f}},
                                     {{1, 0, 0}, {1, 0, 0}, {}, {0.25f, 0.5f}},
                                     {{0, 1, 0}, {1, 0, 0}, {}, {0.25f, 0.5f}}});
        const uint32_t root = object(im, 0x7);
        set_model(im, root, ginja_model(im, {{p, list}}));
        Compiled motion(b.src(), root, SL_NINJA_COMPILE_MOTION, sl_ninja_compile_ginja);
        REQUIRE_EQ(motion.result, SL_OK);
        const sl_mat34 matrices[1] = {rotate_z90};
        const sl_mat34 texture_matrices[5] = {scale(2, 3, 1), identity, identity, identity, translate(0.25f, 0, 0)};
        Texture rgba;
        struct Row {
            uint32_t ginja_flags;
            float s, t; // generator 1's
        };
        const Row rows[] = {
            {0, 1.25f, 0.0f},                    // draw_ginja_motion's: the game's matrix 4
            {SL_NINJA_GINJA_QUEUED, 0.5f, 0.0f}, // the queue's: the node's, 0.5 - x / 2, 0.5 - y / 2
        };
        for (const Row& r : rows) {
            sl_ninja_ginja_desc d = ginja_desc(motion.model, matrices, &rgba.entry, 1);
            d.flags = SL_NINJA_DRAW_ENVIRONMENT;
            d.ginja_flags = r.ginja_flags;
            d.texture_matrices = texture_matrices;
            d.texture_matrix_count = 5;
            GinjaFrame f(draw.get(), motion.model, d);
            REQUIRE_EQ(f.result, SL_OK);
            REQUIRE_EQ(f.draws(), 1u);
            for (const sl_capture_triangle* t : f.triangles(0)) {
                for (uint32_t k = 0; k < 3; ++k) {
                    CHECK_NEAR(t->v[k].texcoord[0][0], 0.5f, 1e-6f);
                    CHECK_NEAR(t->v[k].texcoord[0][1], 1.5f, 1e-6f);
                    CHECK_NEAR(t->v[k].texcoord[1][0], r.s, 1e-6f);
                    CHECK_NEAR(t->v[k].texcoord[1][1], r.t, 1e-6f);
                }
            }
        }
    }
}

TEST_CASE("kit ninja: Ginja's shadow pass draws the primary records in its material colour, without fog") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    // Unlit, the material colour from the vertex: 10, 20, 30, 40.
    const Params p = params(im, {{k_descriptor, direct_pos | direct_clr0},
                                 {k_format, pos_f32},
                                 {k_format, clr0_rgba8},
                                 {k_counts, 0x10901},
                                 {k_stage, pass_colour},
                                 {k_material, 0x804020FF}});
    const List list = triangles(
        im, with_colour,
        {{{0, 0, 0}, {}, {10, 20, 30, 40}}, {{1, 0, 0}, {}, {10, 20, 30, 40}}, {{0, 1, 0}, {}, {10, 20, 30, 40}}});
    const uint32_t m = ginja_model(im, {{p, list}}, {{p, list}});
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};

    sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
    d.fog = SL_FOG_LINEAR;
    {
        // The primary mask draws the unblended secondary record too.
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 2u);
        for (uint32_t i = 0; i < 2; ++i) {
            CHECK_EQ(f.draw(i).combiner.fog, SL_FOG_LINEAR);
            check_colour(f.vertex(i), 10, 20, 30, 40);
        }
    }
    d.ginja_flags = SL_NINJA_GINJA_SHADOW;
    d.lists = 3;
    {
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u); // the primary record alone
        const sl_capture_draw& x = f.draw(0);
        CHECK_EQ(x.combiner.fog, SL_FOG_NONE);
        CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
        CHECK_EQ(x.material.depth_compare, SL_DEPTH_LEQUAL);
        CHECK_EQ(x.material.flags, 0u);
        check_colour(f.vertex(0), 0, 0, 0, 0x7F);
        CHECK_EQ(f.out.end.material[3], 0x7F);
    }
    d.lists = SL_NINJA_LISTS_SECONDARY;
    {
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.draws(), 0u);
        CHECK_EQ(f.out.sections, 0u);
    }
    // A depth test that passes nothing: passed over.
    d.lists = SL_NINJA_LISTS_PRIMARY;
    d.start.depth_compare = SL_GX_NEVER;
    {
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.draws(), 0u);
        CHECK_EQ(f.out.passed_over, 1u);
    }
}

TEST_CASE("kit ninja: a Ginja record whose stages sample a map with no texture is not drawn") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const List tri = textured_triangle(im);
    const uint32_t map1 = ginja_model(im, {{textured(im, texture0, 0x0014), tri}});    // samples map 1
    const uint32_t index5 = ginja_model(im, {{textured(im, 0x50005, modulate), tri}}); // texture 5 on map 0
    const uint32_t map7 = ginja_model(im, {{textured(im, texture0, 0x0074), tri}});    // map 7: none GX has
    Compiled c1(b.src(), map1, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    Compiled c5(b.src(), index5, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    Compiled c7(b.src(), map7, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c1.result, SL_OK);
    REQUIRE_EQ(c5.result, SL_OK);
    REQUIRE_EQ(c7.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    Texture rgba;
    sl_ninja_draw_texture zero{};
    zero.info = rgba.entry.info;
    struct Row {
        const sl_ninja_model* model;
        const sl_ninja_draw_texture* texture;
        uint8_t start_map;
        uint32_t draws;
    };
    const Row rows[] = {
        {c1.model, &rgba.entry, 0, 0}, // map 1: no parameter bound it, and the start's texture is on map 0
        {c1.model, &rgba.entry, 1, 1}, // the start's texture is on map 1
        {c1.model, &zero, 1, 0},       // a zero handle
        {c5.model, &rgba.entry, 0, 0}, // past the list
        {c7.model, &rgba.entry, 0, 0},
    };
    for (const Row& r : rows) {
        sl_ninja_ginja_desc d = ginja_desc(r.model, matrices, r.texture, 1);
        d.start.texture = 0;
        d.start.texture_map = r.start_map;
        GinjaFrame f(draw.get(), r.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), r.draws);
        CHECK_EQ(f.out.sections, r.draws);
        CHECK_EQ(f.out.missing_textures, 1u - r.draws);
        if (r.draws)
            CHECK_EQ(f.draw(0).texture_count, 1u);
    }
}

TEST_CASE("kit ninja: a Ginja model's textures are those its records' texture parameters bind, each once") {
    Built b;
    Image& im = b.image;
    const List tri = textured_triangle(im);
    // Texture 5 on map 0, texture 0 on map 0, texture 5 again, texture 9 on map 1 sampled by the stage, and an
    // untextured record.
    const uint32_t model = ginja_model(im, {{textured(im, 0x50005, modulate), tri},
                                            {textured(im, texture0, modulate), tri},
                                            {textured(im, 0x50005, modulate), tri},
                                            {textured(im, 0x50000 | 1u << 13 | 9, 0x0014), tri},
                                            {unlit(im), plain_triangle(im)}});
    const uint32_t bare = ginja_model(im, {{unlit(im), plain_triangle(im)}});
    Compiled c(b.src(), model, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    Compiled untextured(b.src(), bare, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(untextured.result, SL_OK);
    const uint32_t* textures = nullptr;
    REQUIRE_EQ(sl_ninja_model_textures(c.model, &textures), 3u);
    CHECK_EQ(textures[0], 0u);
    CHECK_EQ(textures[1], 5u);
    CHECK_EQ(textures[2], 9u);
    CHECK_EQ(sl_ninja_model_textures(untextured.model, &textures), 0u);
    CHECK(textures == nullptr);
}

TEST_CASE("kit ninja: the Ginja compile counts what it leaves out and what the console would misread") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const List tri = plain_triangle(im);
    const List lines = display_list(im, [](Image& i) { command(i, SL_GX_LINES, 0, {{{0, 0, 0}}, {{1, 0, 0}}}); });
    // Arrays of attribute 0 and 13, which GXSetArray would write past the arrays' registers.
    const uint32_t a = arrays(im, {{0, 12, 0x20000}, {13, 12, 0x20000}});
    const uint32_t m =
        ginja_model(im,
                    {
                        // No descriptor yet: nothing drawn.
                        {params(im, {{k_format, pos_f32}, {k_counts, 0x10101}, {k_stage, pass_colour}}), tri},
                        // The descriptor, then kinds 3 and 11, a format of attribute 14, a stage of channel 9 and a
                        // generator of coordinate 8: each misread; and a list of lines.
                        {params(im, {{k_descriptor, direct_pos},
                                     {3, 1},
                                     {11, 1},
                                     {k_format, 0xE1400},
                                     {k_stage, 0x889},
                                     {k_texgen, 0x8104A}}),
                         lines},
                        // Two stages, the second never set: drawn as GXInit's.
                        {params(im, {{k_counts, 0x20101}}), tri},
                        // Three channels: not drawn.
                        {params(im, {{k_counts, 0x10103}}), tri},
                    },
                    {}, a);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model_counts n = c.counts();
    CHECK_EQ(n.records, 4u);
    CHECK_EQ(n.bad_parameters, 8u); // 2 arrays, 5 parameters and 1 counts word
    CHECK_EQ(n.unset_vertex_state, 1u);
    CHECK_EQ(n.unset_material_state, 1u);
    CHECK_EQ(n.dropped_draws, 1u);
    CHECK_EQ(n.sections, 2u);

    const sl_mat34 matrices[1] = {identity};
    GinjaFrame f(draw.get(), c.model, ginja_desc(c.model, matrices));
    REQUIRE_EQ(f.result, SL_OK);
    REQUIRE_EQ(f.draws(), 1u);
    const sl_combiner_desc& cd = f.draw(0).combiner;
    CHECK_EQ(cd.stage_count, 2u);
    CHECK_EQ(cd.stages[1].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(cd.stages[1].channel, SL_COLOR0A0);
    CHECK_EQ(cd.stages[1].color.d, SL_CC_CPREV);
    CHECK_EQ(f.out.sections, 1u);
}

namespace {

constexpr uint32_t tex0_s16_8 = 0x51308; // ST of S16, 8 fraction bits
constexpr uint32_t index8_tex0 = 0x800;  // TEX0 read by an 8-bit index

// A triangle at depth z whose positions are direct and whose coordinates 0 are entries 0, 1 and 2 of their array.
List indexed_triangle(Image& im, float z) {
    return display_list(im, [z](Image& i) {
        i.b.push_back(SL_GX_TRIANGLES);
        i.u16(3);
        const float xy[3][2] = {{0, 0}, {1, 0}, {0, 1}};
        for (uint8_t k = 0; k < 3; ++k) {
            i.f32(xy[k][0]);
            i.f32(xy[k][1]);
            i.f32(z);
            i.b.push_back(k);
        }
    });
}

// A textured triangle at depth z with direct coordinates, its position's x and y.
List direct_triangle(Image& im, float z) {
    return triangles(im, with_texcoord,
                     {{{0, 0, z}, {}, {}, {0, 0}}, {{1, 0, z}, {}, {}, {1, 0}}, {{0, 1, z}, {}, {}, {0, 1}}});
}

// The draw whose first vertex is at depth z.
uint32_t draw_at(const GinjaFrame& f, float z) {
    for (uint32_t i = 0; i < f.draws(); ++i)
        if (std::fabs(f.vertex(i).clip[2] - z) < 1e-4f)
            return i;
    REQUIRE(false);
    return 0;
}

// A 4 x 4 texture beside frames.hpp's 2 x 2, to tell by its size which of them a draw bound.
class WideTexture {
  public:
    WideTexture() {
        static const uint8_t texels[64] = {};
        sl_texture_desc desc{};
        desc.width = 4;
        desc.height = 4;
        desc.format = SL_TEXTURE_RGBA8;
        desc.data = texels;
        entry.texture = sl_texture_create(&desc);
        REQUIRE(entry.texture.id != 0);
        entry.info.format = SL_GX_TF_RGBA8;
        entry.info.width = 4;
        entry.info.height = 4;
    }
    ~WideTexture() { sl_texture_release(entry.texture); }
    WideTexture(const WideTexture&) = delete;
    WideTexture& operator=(const WideTexture&) = delete;

    sl_ninja_draw_texture entry{};
};

// Offsets and writes no model of one node takes.
const sl_ninja_uv_offset ginja_uv_of_node_1 = {1, 0, 0, 0, 0};
const sl_ninja_uv_offset ginja_uv_of_flag_4 = {0, 0, 0, 0, 0x4};
const sl_ninja_texture_write write_of_node_1 = {1, 0, SL_NINJA_TEXTURE_WRITE_INDEX, 0};
const sl_ninja_texture_write write_of_list_2 = {0, 2u << 16, SL_NINJA_TEXTURE_WRITE_INDEX, 0};
const sl_ninja_texture_write write_of_flag_4 = {0, 0, 0x4, 0};
const sl_ninja_texture_write write_past_index = {0, 0, SL_NINJA_TEXTURE_WRITE_INDEX, 0x2000};
const sl_ninja_texture_write write_without_index = {0, 0, SL_NINJA_TEXTURE_WRITE_REPEAT, 1};

} // namespace

TEST_CASE("kit ninja: a Ginja draw's uv offsets move the indexed coordinates of the arrays the game's write steps") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    // One array of coordinates 0, 256 a texture, that two models list: the root's, and the model the root's child
    // and the child's sibling both draw. scroll_ginja_mesh_uvs on either model steps its entries.
    im.align();
    const uint32_t uvs = im.at();
    for (const uint32_t v : {0u, 0u, 256u, 0u, 0u, 256u})
        im.u16(v);
    const uint32_t root_arrays = arrays(im, {{5, 4, uvs}});
    const uint32_t child_arrays = arrays(im, {{5, 4, uvs}});
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    const uint32_t twin = object(im, 0x7);
    set_child(im, root, child);
    set_sibling(im, child, twin);
    // The root: at depth 0 the array's coordinates through the identity, at depth 1 direct coordinates, which no
    // write reaches. The other model: at depth 2 the array's through texture matrix 0, at depth 3 through the
    // identity again.
    const Rec r0{params(im, {{k_descriptor, direct_pos | index8_tex0},
                             {k_format, pos_f32},
                             {k_format, tex0_s16_8},
                             {k_counts, 0x10111},
                             {k_texture, texture0},
                             {k_stage, modulate},
                             {k_texgen, texcoord0}}),
                 indexed_triangle(im, 0)};
    const Rec r1{params(im, {{k_descriptor, direct_pos | direct_tex0}, {k_format, tex0_f32}}), direct_triangle(im, 1)};
    const Rec c0{params(im, {{k_descriptor, direct_pos | index8_tex0}, {k_format, tex0_s16_8}, {k_texgen, 0x1040}}),
                 indexed_triangle(im, 2)};
    const Rec c1{params(im, {{k_texgen, texcoord0}}), indexed_triangle(im, 3)};
    set_model(im, root, ginja_model(im, {r0, r1}, {}, root_arrays));
    const uint32_t shared = ginja_model(im, {c0, c1}, {}, child_arrays);
    set_model(im, child, shared);
    set_model(im, twin, shared);
    Compiled c(b.src(), root, 0, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(c.counts().nodes, 3u);
    CHECK_EQ(c.counts().unset_vertex_state, 0u);
    CHECK_EQ(c.counts().unset_material_state, 0u);
    // The twin draws ten further.
    const sl_mat34 matrices[3] = {identity, identity, translate(0, 0, 10)};
    const sl_mat34 texture_matrices[1] = {scale(2, 3, 1)};
    Texture rgba;
    const auto desc = [&](const std::vector<sl_ninja_uv_offset>& offsets) {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices, &rgba.entry, 1);
        d.texture_matrices = texture_matrices;
        d.texture_matrix_count = 1;
        d.uv_offsets = offsets.data();
        d.uv_offset_count = static_cast<uint32_t>(offsets.size());
        return d;
    };
    // The draw at depth z has the coordinates (a * (x + s), b * (y + t)) of its positions.
    const auto check = [](const GinjaFrame& f, float z, float a, float b2, float ds, float dt) {
        const auto list = f.triangles(draw_at(f, z));
        REQUIRE_EQ(list.size(), size_t{1});
        for (uint32_t k = 0; k < 3; ++k) {
            const sl_capture_vertex& v = list[0]->v[k];
            CHECK_NEAR(v.texcoord[0][0], a * (v.clip[0] + ds), 2e-3f);
            CHECK_NEAR(v.texcoord[0][1], b2 * (v.clip[1] + dt), 2e-3f);
        }
    };
    struct Row {
        std::vector<sl_ninja_uv_offset> offsets;
        float s, t;
    };
    const Row rows[] = {
        {{}, 0, 0},
        // A write of the shared model, in 256ths; a flag of the chunk draw's is ignored.
        {{{1, 0, 64, -128, SL_NINJA_UV_UNCLAMP}}, 0.25f, -0.5f},
        // Named by its second node: the array moves once.
        {{{2, 0, 64, -128, 0}}, 0.25f, -0.5f},
        // Writes of both models that list the array sum as the console's 16 bits wrap: 0x7FFF + 2 is -32767.
        {{{0, 0, 0x7FFF, 0, 0}, {1, 0, 2, 256, 0}}, -32767.0f / 256.0f, 1.0f},
        // Both nodes of one model: two writes of it.
        {{{1, 0, 64, 0, 0}, {2, 0, 64, 0, 0}}, 0.5f, 0},
    };
    for (const Row& r : rows) {
        const sl_ninja_ginja_desc d = desc(r.offsets);
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 6u);
        check(f, 0, 1, 1, r.s, r.t);
        check(f, 1, 1, 1, 0, 0);
        check(f, 2, 2, 3, r.s, r.t);
        check(f, 3, 1, 1, r.s, r.t);
        check(f, 12, 2, 3, r.s, r.t);
        check(f, 13, 1, 1, r.s, r.t);
    }
    // A caller built before the field: its offsets are not read.
    {
        sl_ninja_ginja_desc d = desc(rows[1].offsets);
        d.struct_size = offsetof(sl_ninja_ginja_desc, uv_offsets);
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        check(f, 0, 1, 1, 0, 0);
        check(f, 12, 2, 3, 0, 0);
    }

    // The sections that read the array through the identity share one transform of the frame, its move; one read
    // through a matrix has its own, the matrix after the move. They blend between ticks by the draw's id, and
    // SL_NINJA_UV_SNAP shows a jump unblended.
    struct Step {
        int16_t s;
        uint32_t flags;
        float expect;
        uint8_t snap;
    };
    const Step steps[] = {
        {64, 0, 0.25f, SL_SNAP_UNMATCHED},
        {128, 0, 0.375f, SL_SNAP_NONE},
        {-64, SL_NINJA_UV_SNAP, -0.25f, SL_SNAP_EXPLICIT},
    };
    for (const Step& step : steps) {
        const std::vector<sl_ninja_uv_offset> offsets = {{1, 0, step.s, 0, step.flags}};
        sl_ninja_ginja_desc d = desc(offsets);
        d.id = 55;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(0.5f, &r), SL_OK);
        REQUIRE_EQ(r.draw_count, 6u);
        uint32_t numbers[6] = {}, uses[6] = {}, distinct = 0, moved = 0;
        for (uint32_t i = 0; i < r.draw_count; ++i) {
            const sl_draw_desc& x = r.draws[i].desc;
            if (x.texture_xform_count == 0)
                continue;
            REQUIRE_EQ(x.texture_xform_count, 1u);
            const uint32_t n = sl_frame_number(x.texture_xforms[0].id);
            REQUIRE(n != 0);
            REQUIRE(n <= r.xform_count);
            uint32_t k = 0;
            while (k < distinct && numbers[k] != n)
                ++k;
            if (k == distinct)
                numbers[distinct++] = n;
            ++uses[k];
            ++moved;
        }
        CHECK_EQ(moved, 5u);
        REQUIRE_EQ(distinct, 3u);
        uint32_t shared_moves = 0, own = 0;
        for (uint32_t k = 0; k < distinct; ++k) {
            const sl_mat34& m = r.xforms[numbers[k] - 1];
            if (uses[k] == 3) { // depths 0, 3 and 13
                ++shared_moves;
                CHECK_EQ(m.m[0][0], 1.0f);
                CHECK_NEAR(m.m[0][3], step.expect, 1e-5f);
            } else { // depths 2 and 12: the game's matrix after the move
                REQUIRE_EQ(uses[k], 1u);
                ++own;
                CHECK_EQ(m.m[0][0], 2.0f);
                CHECK_EQ(m.m[1][1], 3.0f);
                CHECK_NEAR(m.m[0][3], 2.0f * step.expect, 1e-5f);
            }
            CHECK_EQ(m.m[1][3], 0.0f);
            CHECK_EQ(r.snaps[numbers[k] - 1], step.snap);
        }
        CHECK_EQ(shared_moves, 1u);
        CHECK_EQ(own, 2u);
    }
}

TEST_CASE("kit ninja: a Ginja draw's texture writes change the texture and wraps of the records the game wrote") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    // Primary: record 0 binds texture 0; record 1 has no texture parameter and draws with what record 0 bound; record
    // 2 binds texture 0 again, a word Ginja's cache passes over until a write makes record 0's another. Secondary:
    // record 0 binds texture 1, clamped, and blends onto ONE. set_ginja_model_texture_slot writes the index of each
    // list's first record; set_ginja_texture_wrap_repeat its wraps.
    const Rec p0{textured(im, texture0, modulate), direct_triangle(im, 0)};
    const Rec p1{params(im, {{k_material, 0x804020FFu}}), direct_triangle(im, 1)};
    const Rec p2{params(im, {{k_texture, texture0}}), direct_triangle(im, 2)};
    const Rec s0{params(im, {{k_texture, 0x00001}, {k_blend, 0x6100}}), direct_triangle(im, 3)};
    const uint32_t m = ginja_model(im, {p0, p1, p2}, {s0});
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(c.counts().records, 4u);
    const sl_mat34 matrices[1] = {identity};
    Texture rgba;
    WideTexture wide;
    const sl_ninja_draw_texture textures[2] = {rgba.entry, wide.entry};
    constexpr uint32_t set_index = SL_NINJA_TEXTURE_WRITE_INDEX, set_repeat = SL_NINJA_TEXTURE_WRITE_REPEAT;
    constexpr uint32_t secondary = 1u << 16;
    struct Row {
        std::vector<sl_ninja_texture_write> writes;
        uint32_t texture[4];    // per depth, the list's entry drawn
        bool secondary_repeats; // the secondary record's wraps
        int32_t end_texture;
    };
    const Row rows[] = {
        {{}, {0, 0, 0, 1}, false, 1},
        // The primary's first record: the record after it without a parameter follows, the one with its own does not.
        {{{0, 0, set_index, 1}}, {1, 1, 0, 1}, false, 1},
        // The secondary's first record, index and wraps.
        {{{0, secondary, set_index | set_repeat, 0}}, {0, 0, 0, 0}, true, 0},
        // The wraps alone.
        {{{0, secondary, set_repeat, 0}}, {0, 0, 0, 1}, true, 1},
        // Two writes of one record apply in order.
        {{{0, 0, set_index, 0}, {0, 0, set_index, 1}}, {1, 1, 0, 1}, false, 1},
        // A record without a texture parameter, and one the model does not have: nothing changes.
        {{{0, 1, set_index, 1}, {0, 7, set_index, 1}, {0, secondary | 1, set_index | set_repeat, 0}},
         {0, 0, 0, 1},
         false,
         1},
    };
    for (const Row& r : rows) {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices, textures, 2);
        d.lists = SL_NINJA_LISTS_PRIMARY | SL_NINJA_LISTS_SECONDARY;
        d.texture_writes = r.writes.data();
        d.texture_write_count = static_cast<uint32_t>(r.writes.size());
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 4u);
        for (uint32_t z = 0; z < 4; ++z) {
            const sl_capture_draw& x = f.draw(draw_at(f, static_cast<float>(z)));
            REQUIRE_EQ(x.texture_count, 1u);
            CHECK_EQ(x.textures[0].width, r.texture[z] == 0 ? 2u : 4u);
            const uint32_t wrap = z < 3 || r.secondary_repeats ? SL_GX_REPEAT : SL_GX_CLAMP;
            sl_sampler_desc expect{};
            sl_ninja_sampler(&textures[r.texture[z]].info, wrap, wrap, &expect);
            CHECK_EQ(x.samplers[0].wrap_u, expect.wrap_u);
            CHECK_EQ(x.samplers[0].wrap_v, expect.wrap_v);
        }
        CHECK_EQ(f.out.end.texture, r.end_texture);
        CHECK_EQ(f.out.end.wrap_s, r.secondary_repeats ? SL_GX_REPEAT : SL_GX_CLAMP);
        CHECK_EQ(f.out.end.wrap_t, r.secondary_repeats ? SL_GX_REPEAT : SL_GX_CLAMP);
    }
    // A caller built before the field: its writes are not read.
    {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices, textures, 2);
        d.texture_writes = rows[1].writes.data();
        d.texture_write_count = 1;
        d.struct_size = offsetof(sl_ninja_ginja_desc, uv_offsets);
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 3u);
        CHECK_EQ(f.draw(draw_at(f, 0)).textures[0].width, 2u);
    }
}

TEST_CASE("kit ninja: the Ginja draw refuses bad arguments, a chunk model and a model with no core model") {
    Built b;
    Image& im = b.image;
    const uint32_t square = square_model(im, 0x01);
    const uint32_t m = ginja_model(im, {{unlit(im), plain_triangle(im)}});
    im.align();
    const uint32_t empty = im.at();
    im.b.insert(im.b.end(), 0x14, 0);
    // Compiled before the render module starts: no core model.
    Compiled early(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    REQUIRE_EQ(early.result, SL_OK);

    Library lib;
    Draw draw;
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    Compiled ce(b.src(), empty, SL_NINJA_COMPILE_MODEL, sl_ninja_compile_ginja);
    Compiled chunk(b.src(), square, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(ce.result, SL_OK);
    REQUIRE_EQ(chunk.result, SL_OK);
    CHECK_EQ(ce.counts().sections, 0u);
    const sl_mat34 matrices[2] = {identity, identity};

    sl_frame* f = sl_frame_begin();
    REQUIRE(f);
    sl_view_desc vd{};
    vd.camera.view = identity;
    vd.camera.projection = sonar::Mat44{};
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    const sl_view view = sl_frame_view(f, &vd);
    const sl_ninja_ginja_desc good = ginja_desc(c.model, matrices);
    sl_ninja_ginja_result out{};
    CHECK_EQ(sl_ninja_draw_ginja(nullptr, f, view, c.model, &good, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), nullptr, view, c.model, &good, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, nullptr, &good, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, c.model, nullptr, &out), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_ginja_result small{};
    small.struct_size = 8;
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, c.model, &good, &small), SL_ERROR_INVALID_ARGUMENT);
    // Each compile's model in the other's draw.
    const sl_ninja_ginja_desc chunk_in_ginja = ginja_desc(chunk.model, matrices);
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, chunk.model, &chunk_in_ginja, &out), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_chunk_desc ginja_in_chunk{};
    ginja_in_chunk.matrices = matrices;
    ginja_in_chunk.matrix_count = 1;
    sl_ninja_chunk_result chunk_out{};
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, c.model, &ginja_in_chunk, &chunk_out), SL_ERROR_INVALID_ARGUMENT);
    using Change = void (*)(sl_ninja_ginja_desc&);
    const Change changes[] = {
        [](sl_ninja_ginja_desc& d) { d.struct_size = 8; },
        [](sl_ninja_ginja_desc& d) { d.matrices = nullptr; },
        [](sl_ninja_ginja_desc& d) { d.matrix_count = 2; },
        [](sl_ninja_ginja_desc& d) { d.texture_matrices = &identity, d.texture_matrix_count = 11; },
        [](sl_ninja_ginja_desc& d) { d.texture_matrix_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.light_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.lights = nine_lights, d.light_count = 9; },
        [](sl_ninja_ginja_desc& d) { d.texture_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.cull = 4; },
        [](sl_ninja_ginja_desc& d) { d.fog = 1; },
        [](sl_ninja_ginja_desc& d) { d.fog = 3; },
        [](sl_ninja_ginja_desc& d) { d.fog = 16; },
        [](sl_ninja_ginja_desc& d) { d.fog_range = 2; },
        [](sl_ninja_ginja_desc& d) { d.lists = 4; },
        [](sl_ninja_ginja_desc& d) { d.flags = 0x2; },
        [](sl_ninja_ginja_desc& d) { d.ginja_flags = 0x1; },
        [](sl_ninja_ginja_desc& d) { d.start.texture_map = 4; },
        [](sl_ninja_ginja_desc& d) { d.start.blend_mode = 4; },
        [](sl_ninja_ginja_desc& d) { d.start.texture = -2; },
        [](sl_ninja_ginja_desc& d) { d.start.depth_compare = 8; },
        [](sl_ninja_ginja_desc& d) { d.view = &singular; },
        [](sl_ninja_ginja_desc& d) { d.uv_offset_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.uv_offsets = &ginja_uv_of_node_1, d.uv_offset_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.uv_offsets = &ginja_uv_of_flag_4, d.uv_offset_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.texture_write_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.texture_writes = &write_of_node_1, d.texture_write_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.texture_writes = &write_of_list_2, d.texture_write_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.texture_writes = &write_of_flag_4, d.texture_write_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.texture_writes = &write_past_index, d.texture_write_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.texture_writes = &write_without_index, d.texture_write_count = 1; },
        [](sl_ninja_ginja_desc& d) { d.motion_frames = -1.0f; },
        [](sl_ninja_ginja_desc& d) { d.motion_frames = std::numeric_limits<float>::infinity(); },
        [](sl_ninja_ginja_desc& d) { d.motion_frame = std::numeric_limits<float>::quiet_NaN(); },
        [](sl_ninja_ginja_desc& d) { d.swapped = 2; },
        [](sl_ninja_ginja_desc& d) { d.swapped = 1, d.ras_swap[1] = 4; },
        [](sl_ninja_ginja_desc& d) { d.swapped = 1, d.texture_swap[3] = 4; },
    };
    for (const Change change : changes) {
        sl_ninja_ginja_desc d = good;
        change(d);
        CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, c.model, &d, &out), SL_ERROR_INVALID_ARGUMENT);
    }
    // No core model.
    const sl_ninja_ginja_desc early_desc = ginja_desc(early.model, matrices);
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, early.model, &early_desc, &out), SL_ERROR_NOT_INITIALIZED);
    // No sections: nothing recorded, the state the draw leaves.
    sl_ninja_ginja_desc empty_desc = ginja_desc(ce.model, matrices);
    empty_desc.start.material[0] = 0x10;
    out = sl_ninja_ginja_result{};
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, ce.model, &empty_desc, &out), SL_OK);
    CHECK_EQ(out.sections, 0u);
    CHECK_EQ(out.end.material[0], 0x10);
    CHECK_EQ(out.end.depth_compare, SL_GX_LESS);
    // A NULL result is fine.
    CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, c.model, &good, nullptr), SL_OK);
    CHECK_EQ(sl_frame_submit(f), SL_OK);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture);
    CHECK_EQ(capture->draw_count, 1u); // the last draw alone
    sl_capture_destroy(capture);

    // A NULL state is ignored.
    sl_ninja_ginja_state_default(nullptr);
}

namespace {

// A Ginja model's bytes as sl_ninja_model_write writes them, and their FNV-1a hash.
std::vector<uint8_t> ginja_bytes(const sl_ninja_model* model) {
    const size_t size = sl_ninja_model_write(model, nullptr, 0);
    std::vector<uint8_t> bytes(size);
    REQUIRE(size != 0);
    REQUIRE_EQ(sl_ninja_model_write(model, bytes.data(), bytes.size()), size);
    return bytes;
}
uint64_t ginja_fnv(const std::vector<uint8_t>& bytes) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint8_t b : bytes)
        h = (h ^ b) * 0x100000001B3ull;
    return h;
}

} // namespace

TEST_CASE("kit ninja: the store writes a Ginja tree as these bytes, its hidden node's records under ALL_NODES") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    // The tree of the test above, its child hidden: ALL_NODES compiles the child's records too.
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7 | SL_NINJA_EVAL_HIDE);
    set_model(im, root, ginja_model(im, {{unlit(im), plain_triangle(im)}}));
    set_model(im, child, ginja_model(im, {{unlit(im), plain_triangle(im)}}));
    set_child(im, root, child);
    Compiled c(b.src(), root, 0, sl_ninja_compile_ginja);
    Compiled all(b.src(), root, SL_NINJA_COMPILE_ALL_NODES, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(all.result, SL_OK);
    CHECK_EQ(c.counts().sections, 1u);
    CHECK_EQ(all.counts().sections, 2u);
    CHECK_EQ(all.counts().hidden_reads, 0u);
    CHECK(sl_ninja_model_key(c.model) != sl_ninja_model_key(all.model));
    const sl_ninja_model_node* nodes = nullptr;
    REQUIRE_EQ(sl_ninja_model_nodes(c.model, &nodes), 2u);
    CHECK_EQ(nodes[1].flags, 0u);
    REQUIRE_EQ(sl_ninja_model_nodes(all.model, &nodes), 2u);
    CHECK_EQ(nodes[1].flags, SL_NINJA_MODEL_NODE_DRAWN);

    // A format change shows here: the bytes' sizes and hashes, printed when they differ.
    const std::vector<uint8_t> bytes = ginja_bytes(c.model);
    const std::vector<uint8_t> all_bytes = ginja_bytes(all.model);
    CHECK_EQ(bytes.size(), size_t{700});
    CHECK_EQ(ginja_fnv(bytes), 0xb78c366a859c23a7ull);
    CHECK_EQ(all_bytes.size(), size_t{788});
    CHECK_EQ(ginja_fnv(all_bytes), 0x04551211e9d7abbcull);
    if (sonar::test::case_failures() != 0)
        std::printf("ginja store: %zu bytes fnv 0x%016llxull, ALL %zu bytes fnv 0x%016llxull\n", bytes.size(),
                    static_cast<unsigned long long>(ginja_fnv(bytes)), all_bytes.size(),
                    static_cast<unsigned long long>(ginja_fnv(all_bytes)));

    // Cut at any length, or a byte more, it is refused.
    for (size_t n = 0; n <= all_bytes.size(); ++n) {
        std::vector<uint8_t> cut(all_bytes.begin(), all_bytes.begin() + static_cast<std::ptrdiff_t>(n));
        cut.push_back(0); // the data pointer is never NULL, even cut to nothing
        sl_ninja_model* out = nullptr;
        if (n == all_bytes.size()) {
            CHECK_EQ(sl_ninja_model_read(cut.data(), cut.size(), &out), SL_ERROR_IO);
        } else
            CHECK_EQ(sl_ninja_model_read(cut.data(), n, &out), SL_ERROR_IO);
        CHECK(!out);
    }

    // Any one byte changed: refused, or a model the draw takes.
    uint32_t read_ok = 0;
    for (size_t i = 0; i < all_bytes.size(); ++i) {
        std::vector<uint8_t> changed = all_bytes;
        changed[i] ^= 0xFF;
        sl_ninja_model* out = nullptr;
        const sl_result r = sl_ninja_model_read(changed.data(), changed.size(), &out);
        CHECK(r == SL_OK || r == SL_ERROR_IO || r == SL_ERROR_VERSION_MISMATCH);
        CHECK_EQ(r == SL_OK, out != nullptr);
        if (r != SL_OK)
            continue;
        ++read_ok;
        const std::vector<sl_mat34> matrices(out->nodes.size(), identity);
        sl_ninja_ginja_desc d = ginja_desc(out, matrices.data());
        d.lists = SL_NINJA_LISTS_PRIMARY | SL_NINJA_LISTS_SECONDARY;
        GinjaFrame f(draw.get(), out, d);
        CHECK_EQ(f.result, SL_OK);
        sl_ninja_model_release(out);
    }
    CHECK(read_ok > 0);
    std::printf("ginja store: %u of %zu single-byte changes read\n", read_ok, all_bytes.size());
}

TEST_CASE("kit ninja: a Ginja draw leaves out the records of the nodes drawn_nodes leaves out, and takes its class") {
    Library lib;
    Draw draw;
    // The tree of two nodes above: the child's one parameter is the descriptor, the rest the root's.
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    set_model(im, root, ginja_model(im, {{unlit(im), plain_triangle(im)}}));
    im.align();
    const uint32_t positions = im.at();
    for (const float f : {0.0f, 0.0f, 5.0f, 1.0f, 0.0f, 5.0f, 0.0f, 1.0f, 5.0f})
        im.f32(f);
    const uint32_t a = arrays(im, {{1, 12, positions}});
    const List indexed = display_list(im, [](Image& i) {
        i.b.push_back(SL_GX_TRIANGLES);
        i.u16(3);
        i.b.insert(i.b.end(), {0, 1, 2});
    });
    set_model(im, child, ginja_model(im, {{params(im, {{k_descriptor, index8_pos}}), indexed}}, {}, a));
    set_child(im, root, child);
    Compiled c(b.src(), root, 0, sl_ninja_compile_ginja);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};

    const uint32_t root_only = 0x1, child_only = 0x2, neither = 0x0;
    {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
        d.drawn_nodes = &root_only;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        check_points(f, 0, matrices[0], {{{0, 0, 0}}, {{1, 0, 0}}, {{0, 1, 0}}});
        CHECK_EQ(f.out.sections, 1u);
        CHECK_EQ(f.out.hidden_sections, 1u);
    }
    {
        // The child alone keeps the parameters the compile gave it from the root's record: its material colour.
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
        d.drawn_nodes = &child_only;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        check_points(f, 0, matrices[1], {{{0, 0, 5}}, {{1, 0, 5}}, {{0, 1, 5}}});
        check_colour(f.vertex(0), 128, 64, 32, 255);
        CHECK_EQ(f.out.sections, 1u);
        CHECK_EQ(f.out.hidden_sections, 1u);
    }
    {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
        d.drawn_nodes = &neither;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.draws(), 0u);
        CHECK_EQ(f.out.sections, 0u);
        CHECK_EQ(f.out.hidden_sections, 2u);
    }
    {
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
        d.cls = SL_DRAW_CLASS_WORLD;
        d.draw_flags = SL_DRAW_STATIC;
        GinjaFrame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.out.hidden_sections, 0u);
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
        REQUIRE_EQ(r.draw_count, 2u);
        for (uint32_t i = 0; i < 2; ++i) {
            CHECK_EQ(r.draws[i].desc.cls, SL_DRAW_CLASS_WORLD);
            CHECK_EQ(r.draws[i].desc.flags & SL_DRAW_STATIC, SL_DRAW_STATIC);
        }
    }
    {
        // A desc and a result of the size before drawn_nodes and hidden_sections: every node, nothing written past.
        sl_ninja_ginja_desc d = ginja_desc(c.model, matrices);
        d.struct_size = offsetof(sl_ninja_ginja_desc, drawn_nodes);
        d.drawn_nodes = &neither;
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame);
        sl_view_desc vd{};
        vd.camera.view = identity;
        vd.camera.projection = sonar::Mat44{};
        vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
        const sl_view view = sl_frame_view(frame, &vd);
        sl_ninja_ginja_result out{};
        out.struct_size = offsetof(sl_ninja_ginja_result, hidden_sections);
        out.hidden_sections = 55;
        CHECK_EQ(sl_ninja_draw_ginja(draw.get(), frame, view, c.model, &d, &out), SL_OK);
        CHECK_EQ(out.sections, 2u);
        CHECK_EQ(out.hidden_sections, 55u);
        d.struct_size = offsetof(sl_ninja_ginja_desc, drawn_nodes) - 4;
        CHECK_EQ(sl_ninja_draw_ginja(draw.get(), frame, view, c.model, &d, &out), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_frame_submit(frame), SL_OK);
    }
}
