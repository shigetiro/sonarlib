// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's chunk draw on the null sink, read back through frame captures: joints in world space from the console's
// eye-space matrices, lighting, the combiner, blend, depth and alpha test as Ginja's chunk draw sets them
// (set_chunk_blend_depth_mode, submit_chunk_material_color, set_strip_lighting_chan_ctrl), passes, masks, the
// environment matrix on both paths, CPU sections as frame meshes, the state a draw leaves, and the refusals. Each
// expected value is worked by hand from those functions as the kit's header states them.
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "frames.hpp"
#include "sl_test.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

using namespace sonar::ninja;
using namespace ninja_test;

namespace {

// The start state of the draws: no blend, a material colour of 200, 100, 50, 255, alpha reference 0x10, texture 0
// with s clamped and t mirrored.
sl_ninja_draw_state start_state() {
    sl_ninja_draw_state s{};
    s.material[0] = 200;
    s.material[1] = 100;
    s.material[2] = 50;
    s.material[3] = 255;
    s.alpha_reference = 0x10;
    s.texture = 0;
    s.wrap_s = SL_GX_CLAMP;
    s.wrap_t = SL_GX_MIRROR;
    return s;
}

// A desc for one draw of model: matrices for its nodes, an ambient colour of 128, alpha reference 0x30, the start
// state above, the textures given.
sl_ninja_chunk_desc chunk_desc(const sl_ninja_model* model, const sl_mat34* matrices,
                               const sl_ninja_draw_texture* textures = nullptr, uint32_t texture_count = 0) {
    sl_ninja_chunk_desc d{};
    d.matrices = matrices;
    d.matrix_count = static_cast<uint32_t>(model->nodes.size());
    d.textures = textures;
    d.texture_count = texture_count;
    d.ambient[0] = d.ambient[1] = d.ambient[2] = 128;
    d.ambient[3] = 255;
    d.alpha_reference = 0x30;
    d.start = start_state();
    return d;
}

// A chunk model of the square, with one textured (0x41) strip of flags over it, coordinates in 256ths.
uint32_t textured_model(Image& im, uint32_t flags) {
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x41, flags, {{0, 0, 0, 1, 256, 0, 2, 0, 256, 3, 256, 256}}, 3);
    polygons_end(im);
    set_lists(im, m, v, p);
    return m;
}

// Every triangle of every section is where the console's sums of its vertices' writes put it, in eye space, when node
// i's matrix is matrices[i]: draw i is section i.
void check_positions(const Frame& frame, const sl_ninja_model& model, const sl_mat34* matrices) {
    REQUIRE_EQ(frame.draws(), static_cast<uint32_t>(model.sections.size()));
    for (uint32_t i = 0; i < model.sections.size(); ++i) {
        const Section& s = model.sections[i];
        const auto triangles = frame.triangles(i);
        REQUIRE_EQ(static_cast<uint32_t>(triangles.size()), s.index_count / 3);
        for (uint32_t t = 0; t < triangles.size(); ++t) {
            for (uint32_t k = 0; k < 3; ++k) {
                const Vertex& v = model.vertices[s.first_vertex + model.indices[s.first_index + 3 * t + k]];
                float expect[3], normal[3];
                REQUIRE(evaluate(model, v.value, matrices, expect, normal));
                for (int c = 0; c < 3; ++c)
                    CHECK_NEAR(triangles[t]->v[k].clip[c], expect[c], 1e-4f);
                CHECK_EQ(triangles[t]->v[k].clip[3], 1.0f);
            }
        }
    }
}

} // namespace

TEST_CASE("kit ninja: a draw puts each node's vertices where its eye-space matrix does, through the view's inverse") {
    Library lib;
    Draw draw;
    // A tree of two nodes, each with a square: the root's, then the child's raised by 5.
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    set_model(im, root, square_model(im, 0x01));
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 5}, {1, 0, 5}, {0, 1, 5}, {1, 1, 5}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0x01, {{0, 1, 2, 3}});
    polygons_end(im);
    set_lists(im, m, v, p);
    set_model(im, child, m);
    set_child(im, root, child);
    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE(c.model->model.id != 0);
    REQUIRE_EQ(c.model->sections.size(), size_t{2});

    // The view turns and moves the world; the matrices are eye space, so the clip positions are the matrices'.
    sl_mat34 view = rotate_y90;
    view.m[0][3] = -1.0f;
    view.m[2][3] = 5.0f;
    const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};
    sl_ninja_chunk_desc d = chunk_desc(c.model, matrices);
    d.view = &view;
    d.id = 7;
    Frame f(draw.get(), c.model, d);
    REQUIRE_EQ(f.result, SL_OK);
    check_positions(f, *c.model, matrices);

    // IL strips: PASSCLR of the material register, unlit, opaque, no depth writes on a 0x40 strip, the start's
    // reference, back faces drawn.
    const sl_capture_draw& x = f.draw(0);
    CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
    CHECK_EQ(x.material.flags, SL_MATERIAL_NO_DEPTH_WRITE);
    CHECK_EQ(x.material.cull, SL_CULL_NONE);
    CHECK_EQ(x.material.depth_compare, SL_DEPTH_LEQUAL);
    const sl_combiner_desc& cd = x.combiner;
    CHECK_EQ(cd.stage_count, 1u);
    CHECK_EQ(cd.stages[0].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(cd.stages[0].color.d, SL_CC_RASC);
    CHECK_EQ(cd.stages[0].alpha.d, SL_CA_RASA);
    CHECK_EQ(cd.stages[0].channel, SL_COLOR0A0);
    CHECK_EQ(cd.alpha_test, 1u);
    CHECK_EQ(cd.alpha_comp[0], SL_ALPHA_COMPARE_GREATER);
    CHECK_EQ(cd.alpha_comp[1], SL_ALPHA_COMPARE_ALWAYS);
    CHECK_EQ(cd.alpha_op, SL_AOP_AND);
    CHECK_EQ(cd.alpha_ref[0], 0x10);
    CHECK_EQ(cd.early_depth, 0u);
    CHECK_EQ(cd.fog, SL_FOG_NONE);
    CHECK_EQ(x.texture_count, 0u);
    check_colour(f.vertex(0), 200, 100, 50, 255);
    check_colour(f.vertex(1), 200, 100, 50, 255);

    CHECK_EQ(f.out.sections, 2u);
    CHECK_EQ(f.out.passed_over, 0u);
    CHECK_EQ(f.out.missing_textures, 0u);
    CHECK_EQ(f.out.path_changes, 0u);
    CHECK_EQ(f.out.cpu_vertices, 0u);
    CHECK_EQ(f.out.end.material[0], 200);
    CHECK_EQ(f.out.end.blend, 0u);
    CHECK_EQ(f.out.end.alpha_reference, 0u); // end_chunk_draw's
    CHECK_EQ(f.out.end.texture, 0);
    CHECK_EQ(f.out.end.wrap_s, SL_GX_CLAMP);
    CHECK_EQ(f.out.end.wrap_t, SL_GX_MIRROR);
}

TEST_CASE("kit ninja: lit strips take the ambient colour and the lights the mask names, IL strips neither") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t lit = square_model(b.image, 0);
    const uint32_t unlit = square_model(b.image, 0x01);
    Compiled cl(b.src(), lit, SL_NINJA_COMPILE_MODEL);
    Compiled cu(b.src(), unlit, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(cl.result, SL_OK);
    REQUIRE_EQ(cu.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};

    // A light far up the y axis, 64 bright: the squares' normals face it.
    sl_light light{};
    const auto add_light = [&light](sl_frame* frame, sl_ninja_chunk_desc& d) {
        const sl_mat34 at = translate(0, 1000, 0);
        sl_light_desc ld{};
        ld.xform = sl_xform_set(frame, 0, &at, 0);
        ld.color[0] = ld.color[1] = ld.color[2] = 64;
        ld.color[3] = 255;
        ld.angle_attenuation[0] = 1.0f;
        ld.distance_attenuation[0] = 1.0f;
        light = sl_frame_light(frame, &ld);
        REQUIRE(light.id != 0);
        d.lights = &light;
        d.light_count = 1;
    };
    struct Row {
        const sl_ninja_model* model;
        uint32_t mask;
        uint8_t r, g, b;
    };
    // The material scaled by the light's sum in 256ths, 255 reading 256: 128 + 64 = 192 gives 200 -> 150.
    const Row rows[] = {
        {cl.model, 1, 150, 75, 37},  // light 0
        {cl.model, 2, 100, 50, 25},  // light 1, which the draw lacks: ambient alone
        {cl.model, 0, 100, 50, 25},  // no lights
        {cu.model, 1, 200, 100, 50}, // IL: the register
    };
    for (const Row& r : rows) {
        sl_ninja_chunk_desc d = chunk_desc(r.model, matrices);
        d.light_mask = r.mask;
        Frame f(draw.get(), r.model, d, add_light);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        check_colour(f.vertex(0), r.r, r.g, r.b, 255);
    }
}

TEST_CASE("kit ninja: a textured strip's blend, depth writes and alpha test follow Ginja's blend and depth mode") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t blended = textured_model(b.image, 0x08 | 0x01);
    const uint32_t opaque = textured_model(b.image, 0x01);
    Compiled cb(b.src(), blended, SL_NINJA_COMPILE_MODEL);
    Compiled co(b.src(), opaque, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(cb.result, SL_OK);
    REQUIRE_EQ(co.result, SL_OK);
    REQUIRE_EQ(cb.model->sections.size(), size_t{1});
    REQUIRE_EQ(co.model->sections.size(), size_t{1});
    Texture rgba;
    Texture cmpr(SL_GX_TF_CMPR);
    Texture cmpr_alpha(SL_GX_TF_CMPR, SL_NINJA_TEXTURE_ALPHA);
    const sl_mat34 matrices[1] = {identity};

    struct Row {
        const char* name;
        bool ua;
        const Texture* texture;
        uint16_t blend;
        uint32_t flags;
        uint32_t ginja_flags;
        float alpha; // material_color's
        bool write;
        uint8_t reference;
        uint8_t early;
        uint8_t src, dst; // sl_blend_factor; 0, 0 for opaque
    };
    constexpr uint8_t sa = SL_BLEND_FACTOR_SRC_ALPHA, isa = SL_BLEND_FACTOR_INV_SRC_ALPHA;
    const Row rows[] = {
        {"alpha", true, &rgba, 0x2500, SL_NINJA_DRAW_ALPHA, 0, 0, true, 0x30, 0, sa, isa},
        {"alpha, reference 0", true, &rgba, 0x2500, SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_ALPHA_REFERENCE_ZERO, 0, 0,
         true, 0, 0, sa, isa},
        {"no reason", true, &rgba, 0x2500, 0, 0, 0, false, 0, 0, sa, isa},
        {"blend depth", true, &rgba, 0x2500, SL_NINJA_DRAW_BLEND_DEPTH, 0, 0, true, 0x30, 0, sa, isa},
        {"blend depth, shadow", true, &rgba, 0x2500, SL_NINJA_DRAW_BLEND_DEPTH, SL_NINJA_GINJA_SHADOW, 0, false, 0, 0,
         sa, isa},
        {"material colour not opaque", true, &rgba, 0x2500, SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_MATERIAL_COLOR, 0, 0.5f,
         true, 0, 0, sa, isa},
        {"material add not opaque", true, &rgba, 0x2500, SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_MATERIAL_ADD, 0, 0.5f,
         true, 0, 0, sa, isa},
        {"material colour opaque", true, &rgba, 0x2500, SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_MATERIAL_COLOR, 0, 1.0f,
         true, 0x30, 0, sa, isa},
        {"cmpr", true, &cmpr, 0x2500, 0, 0, 0, true, 0x30, 0, sa, isa},
        {"cmpr, its flag asked", true, &cmpr, 0x2500, SL_NINJA_DRAW_CMPR_ALPHA_FLAG, 0, 0, false, 0, 0, sa, isa},
        {"cmpr, its flag asked and set", true, &cmpr_alpha, 0x2500, SL_NINJA_DRAW_CMPR_ALPHA_FLAG, 0, 0, true, 0x30, 0,
         sa, isa},
        {"other factors", true, &rgba, 0x0100, SL_NINJA_DRAW_ALPHA, 0, 0, false, 0, 0, SL_BLEND_FACTOR_ZERO,
         SL_BLEND_FACTOR_ONE},
        {"colour factors", true, &rgba, 0x1300, 0, 0, 0, false, 0, 0, SL_BLEND_FACTOR_DST_COLOR,
         SL_BLEND_FACTOR_INV_SRC_COLOR},
        {"opaque", false, &rgba, 0x2500, SL_NINJA_DRAW_ALPHA, 0, 0, true, 0x10, 1, 0, 0},
        {"opaque cmpr with alpha", false, &cmpr_alpha, 0, 0, 0, 0, true, 0x1F, 0, 0, 0},
        {"opaque cmpr", false, &cmpr, 0, 0, 0, 0, true, 0x10, 1, 0, 0},
        {"no depth writes", false, &rgba, 0, SL_NINJA_DRAW_NO_DEPTH_WRITE, 0, 0, false, 0x10, 1, 0, 0},
        {"blended, no depth writes", true, &rgba, 0x2500, SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_NO_DEPTH_WRITE, 0, 0,
         false, 0x30, 0, sa, isa},
    };
    for (const Row& r : rows) {
        const sl_ninja_model* model = r.ua ? cb.model : co.model;
        sl_ninja_chunk_desc d = chunk_desc(model, matrices, &r.texture->entry, 1);
        d.start.blend = r.blend;
        d.flags = r.flags;
        d.ginja_flags = r.ginja_flags;
        d.material_color[3] = r.alpha;
        Frame f(draw.get(), model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_capture_draw& x = f.draw(0);
        if ((x.material.flags == 0) != r.write || x.combiner.alpha_ref[0] != r.reference ||
            x.combiner.early_depth != r.early)
            std::printf("row: %s\n", r.name);
        CHECK_EQ(x.material.flags, r.write ? 0u : SL_MATERIAL_NO_DEPTH_WRITE);
        CHECK_EQ(x.combiner.alpha_ref[0], r.reference);
        CHECK_EQ(x.combiner.early_depth, r.early);
        if (r.ua) {
            CHECK_EQ(x.material.blend, SL_BLEND_CUSTOM);
            CHECK_EQ(x.material.blend_equation.color_src, r.src);
            CHECK_EQ(x.material.blend_equation.color_dst, r.dst);
            CHECK_EQ(x.material.blend_equation.color_op, SL_BLEND_OP_ADD);
            CHECK_EQ(x.material.blend_equation.alpha_src, r.src);
            CHECK_EQ(x.material.blend_equation.alpha_dst, r.dst);
        } else {
            CHECK_EQ(x.material.blend, SL_BLEND_OPAQUE);
        }
        // MODULATE of texture 0 and the register, through the texture's sampler at the start's wraps.
        CHECK_EQ(x.combiner.stages[0].texture, 0u);
        CHECK_EQ(x.combiner.stages[0].color.b, SL_CC_TEXC);
        CHECK_EQ(x.combiner.stages[0].color.c, SL_CC_RASC);
        CHECK_EQ(x.combiner.stages[0].alpha.b, SL_CA_TEXA);
        CHECK_EQ(x.combiner.stages[0].alpha.c, SL_CA_RASA);
        REQUIRE_EQ(x.texture_count, 1u);
        sl_sampler_desc sampler{};
        sl_ninja_sampler(&r.texture->entry.info, SL_GX_CLAMP, SL_GX_MIRROR, &sampler);
        CHECK_EQ(x.samplers[0].wrap_u, sampler.wrap_u);
        CHECK_EQ(x.samplers[0].wrap_v, sampler.wrap_v);
        CHECK_EQ(x.samplers[0].min_filter, sampler.min_filter);
        CHECK_EQ(x.samplers[0].mag_filter, sampler.mag_filter);
        // The strip's coordinates.
        const auto t = f.triangles(0);
        REQUIRE(!t.empty());
        const Section& s = model->sections[0];
        for (uint32_t k = 0; k < 3; ++k) {
            const Vertex& v = model->vertices[s.first_vertex + model->indices[s.first_index + k]];
            CHECK_EQ(t[0]->v[k].texcoord[0][0], v.uv[0]);
            CHECK_EQ(t[0]->v[k].texcoord[0][1], v.uv[1]);
        }
    }
}

TEST_CASE("kit ninja: a pass leaves out the textured strips of the other pass, never a 0x40 strip") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0x01, {{0, 1, 2}});
    strips(im, 0x41, 0x08 | 0x01, {{1, 0, 0, 3, 256, 0, 2, 0, 256}}, 3);
    strips(im, 0x41, 0x01, {{0, 0, 0, 3, 256, 256, 2, 0, 256}}, 3);
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(c.model->sections.size(), size_t{3});
    Texture rgba;
    const sl_mat34 matrices[1] = {identity};
    struct Row {
        uint32_t pass;
        uint32_t drawn;
        bool blended_drawn, opaque_drawn;
    };
    const Row rows[] = {
        {0, 3, true, true},
        {SL_NINJA_PASS_OPAQUE, 2, false, true},
        {SL_NINJA_PASS_BLENDED, 2, true, false},
        {SL_NINJA_PASS_OPAQUE | SL_NINJA_PASS_BLENDED, 2, false, true},
    };
    for (const Row& r : rows) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, &rgba.entry, 1);
        d.pass = r.pass;
        d.start.blend = 0x2500;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.out.sections, r.drawn);
        CHECK_EQ(f.out.passed_over, 3 - r.drawn);
        REQUIRE_EQ(f.draws(), r.drawn);
        CHECK_EQ(f.draw(0).combiner.stages[0].texture, SL_COMBINER_NO_TEXTURE); // the 0x40 strip, always drawn
        uint32_t blended = 0, opaque = 0;
        for (uint32_t i = 1; i < f.draws(); ++i)
            (f.draw(i).material.blend == SL_BLEND_CUSTOM ? blended : opaque) += 1;
        CHECK_EQ(blended, r.blended_drawn ? 1u : 0u);
        CHECK_EQ(opaque, r.opaque_drawn ? 1u : 0u);
    }
}

TEST_CASE("kit ninja: a section of weighted writes draws the console's sums in eye space, by core's terms on the GPU, "
          "or by the CPU as a frame mesh") {
    Library lib;
    Draw draw;
    for (uint32_t run = 0; run < 4; ++run) {
        const bool env = (run & 1) != 0, scrambled = run >= 2;
        // Five nodes, each adding a fifth of its slots' positions, at points that differ, whose weights leave 1 / 256
        // of 1: drawn by core's terms; or, where the fourth's writes follow a colour chunk that has them read the
        // plain matrix as a paired one, summed on the CPU, as the console sums them.
        Built b;
        Image& im = b.image;
        uint32_t parent = 0, root = 0;
        for (uint32_t i = 0; i < 5; ++i) {
            const uint32_t node = object(im, 0x7);
            const uint32_t m = model(im);
            const uint32_t v = im.at();
            const float x = static_cast<float>(i);
            if (scrambled && i == 3)
                vertices_23(im, 8, {{0, 0, 0}}, 0xFFFFFFFFu);
            vertices_2c(im, i == 0 ? 0 : 2, 0, {{{x, 0, 0}, 51, 0}, {{x, 1, 0}, 51, 1}, {{x, 2, 1}, 51, 2}});
            vertices_end(im);
            uint32_t p = 0;
            if (i == 4) {
                p = im.at();
                if (env)
                    strips(im, 0x40, 0x40, {{0, 1, 2}});
                else
                    strips(im, 0x40, 0, {{0, 1, 2}});
                polygons_end(im);
            }
            set_lists(im, m, v, p);
            set_model(im, node, m);
            if (i == 0)
                root = node;
            else
                set_child(im, parent, node);
            parent = node;
        }
        Compiled c(b.src(), root, 0);
        REQUIRE_EQ(c.result, SL_OK);
        const sl_ninja_model& model = *c.model;
        REQUIRE_EQ(model.sections.size(), size_t{1});
        REQUIRE_EQ((model.sections[0].bits & strip_cpu) != 0, scrambled);
        CHECK_EQ(c.counts().term_vertices, scrambled ? 0u : 3u);
        Texture rgba;
        const sl_mat34 matrices[5] = {translate(1, 0, 0), translate(0, 2, 0), rotate_z90, translate(0, 0, 3),
                                      rotate_y90};
        sl_mat34 view = rotate_y90;
        view.m[1][3] = 4.0f;
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, &rgba.entry, 1);
        d.view = &view;
        d.flags = SL_NINJA_DRAW_ENVIRONMENT;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.out.cpu_vertices, scrambled ? 3u : 0u);
        CHECK_EQ(f.out.sections, 1u);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.draw(0).normals, 1u);
        const auto t = f.triangles(0);
        REQUIRE_EQ(t.size(), size_t{1});
        const Section& s = model.sections[0];
        for (uint32_t k = 0; k < 3; ++k) {
            const Vertex& v = model.vertices[s.first_vertex + model.indices[s.first_index + k]];
            float position[3], normal[3];
            REQUIRE(evaluate(model, v.value, matrices, position, normal));
            for (int i = 0; i < 3; ++i)
                CHECK_NEAR(t[0]->v[k].clip[i], position[i], 1e-5f);
            if (env) {
                // s = 0.5 - x / 2 and t = 0.5 - y / 2 of the sum's normal in eye space, as the console's.
                CHECK_NEAR(t[0]->v[k].texcoord[0][0], 0.5f - normal[0] / 2, 1e-5f);
                CHECK_NEAR(t[0]->v[k].texcoord[0][1], 0.5f - normal[1] / 2, 1e-5f);
            } else {
                // Lit with no lights: the register times the ambient colour.
                check_colour(t[0]->v[k], 100, 50, 25, 255);
            }
        }
    }
}

TEST_CASE("kit ninja: rigid sections draw from one mesh and summed ones from a mesh of terms, the view's move once") {
    Library lib;
    Draw draw;
    // The root writes a square and the first half of three more slots, and draws the square; its child adds a quarter
    // of its points to the three and draws them: their weights leave a quarter of 1 to the view joint.
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 0, 2);
    set_child(im, root, child);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_2c(im, 0, 4, {{{0, 0, 1}, 128, 0}, {{1, 0, 1}, 128, 1}, {{0, 1, 1}, 128, 2}});
    vertices_end(im);
    const uint32_t p0 = im.at();
    strips(im, 0x40, 0x01, {{0, 1, 2, 3}});
    polygons_end(im);
    set_lists(im, m0, v0, p0);
    const uint32_t m1 = model(im);
    const uint32_t v1 = im.at();
    vertices_2c(im, 2, 4, {{{2, 0, 0}, 64, 0}, {{2, 1, 0}, 64, 1}, {{2, 2, 0}, 64, 2}});
    vertices_end(im);
    const uint32_t p1 = im.at();
    strips(im, 0x40, 0x01, {{4, 5, 6}});
    polygons_end(im);
    set_lists(im, m1, v1, p1);
    set_model(im, root, m0);
    set_model(im, child, m1);
    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    REQUIRE(model.model.id != 0);
    REQUIRE_EQ(model.sections.size(), size_t{2});
    CHECK_EQ(c.counts().term_vertices, 3u);
    CHECK_EQ(model.mesh_count, 2u);
    CHECK(model.meshes[0].id != 0);
    CHECK(model.meshes[1].id != 0);
    CHECK_EQ(model.sections[0].mesh, 0u);
    CHECK_EQ(model.sections[1].mesh, 1u);
    CHECK(!drawn_by_terms(model, model.sections[0]));
    CHECK(drawn_by_terms(model, model.sections[1]));

    sl_mat34 view = rotate_y90;
    view.m[0][3] = 6.0f;
    view.m[1][3] = -3.0f;
    view.m[2][3] = 9.0f;
    const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};
    sl_ninja_chunk_desc d = chunk_desc(c.model, matrices);
    d.view = &view;
    Frame f(draw.get(), c.model, d);
    REQUIRE_EQ(f.result, SL_OK);
    CHECK_EQ(f.out.cpu_vertices, 0u);
    check_positions(f, model, matrices);
}

TEST_CASE("kit ninja: environment strips on the GPU generate coordinates from the normal in eye space") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0x40, {{0, 1, 2, 3}});
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(c.model->sections.size(), size_t{1});
    REQUIRE(c.model->sections[0].path == Path::plain_env);
    Texture rgba;
    // The node turns the normal (0, 1, 0) to (-1, 0, 0) in eye space; the view turns the world about y.
    const sl_mat34 matrices[1] = {rotate_z90};
    const sl_mat34 view = rotate_y90;
    const sl_mat34 doubled = {{{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, 0, 1}}};
    struct Row {
        uint32_t flags;
        const sl_mat34* environment;
        float s, t;
    };
    const Row rows[] = {
        {SL_NINJA_DRAW_ENVIRONMENT, &doubled, 1.0f, 0.5f}, // the draw's own: 0.5 - x / 2, 0.5 - y / 2
        {0, &doubled, -2.0f, 0.0f},                        // the game's
    };
    for (const Row& r : rows) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, &rgba.entry, 1);
        d.view = &view;
        d.flags = r.flags;
        d.environment = r.environment;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.draw(0).combiner.stages[0].texture, 0u);
        CHECK_EQ(f.draw(0).material.flags, 0u); // the blend and depth mode of an opaque strip: writes
        CHECK_EQ(f.draw(0).combiner.early_depth, 1u);
        for (const sl_capture_triangle* t : f.triangles(0)) {
            for (uint32_t k = 0; k < 3; ++k) {
                CHECK_NEAR(t->v[k].texcoord[0][0], r.s, 1e-6f);
                CHECK_NEAR(t->v[k].texcoord[0][1], r.t, 1e-6f);
                CHECK_NEAR(t->v[k].normal[0], -1.0f, 1e-6f);
            }
        }
    }
}

TEST_CASE("kit ninja: the material register and the state a draw leaves follow its chunks and the render flags") {
    Library lib;
    Draw draw;
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    im.u16(0x11 | 0x2500); // a diffuse material chunk, blend bits 0x2500
    im.u16(2);
    im.u16(0x2030);                 // green 0x20, blue 0x30
    im.u16(0x8010);                 // alpha 0x80, red 0x10
    im.u16(0x08 | 0x2000 | 0x4000); // texture chunk: texture 1, s clamped, t mirrored
    im.u16(1);
    strips(im, 0x41, 0x01, {{0, 0, 0, 1, 256, 0, 2, 0, 256}}, 3);
    polygons_end(im);
    set_lists(im, m, v, p);
    const uint32_t bare = square_model(im, 0x01);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    Compiled cb(b.src(), bare, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(cb.result, SL_OK);
    // Texture 0 has a zero handle: a draw that bound it would draw nothing.
    Texture rgba;
    const sl_ninja_draw_texture textures[2] = {sl_ninja_draw_texture{}, rgba.entry};
    const sl_mat34 matrices[1] = {identity};

    struct Row {
        uint32_t flags;
        uint32_t ginja_flags;
        float material_color[4];
        uint8_t expect[4];
    };
    const Row rows[] = {
        {0, 0, {}, {0x10, 0x20, 0x30, 0x80}},
        {SL_NINJA_DRAW_MATERIAL_COLOR, 0, {0.5f, 0.25f, 1.0f, 1.0f}, {128, 64, 255, 255}},
        {SL_NINJA_DRAW_MATERIAL_ADD, 0, {0.25f, 0, -1.0f, 0}, {80, 0x20, 0, 0x80}},
        {0, SL_NINJA_GINJA_SHADOW, {}, {0, 0, 0, 0x7F}},
    };
    for (const Row& r : rows) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, textures, 2);
        d.start.wrap_s = d.start.wrap_t = SL_GX_REPEAT;
        d.flags = r.flags;
        d.ginja_flags = r.ginja_flags;
        std::memcpy(d.material_color, r.material_color, sizeof d.material_color);
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        check_colour(f.vertex(0), r.expect[0], r.expect[1], r.expect[2], r.expect[3]);
        // The strip's texture and wraps are the chunk's, not the start's.
        CHECK_EQ(f.out.missing_textures, 0u);
        sl_sampler_desc sampler{};
        sl_ninja_sampler(&rgba.entry.info, SL_GX_CLAMP, SL_GX_MIRROR, &sampler);
        CHECK_EQ(f.draw(0).samplers[0].wrap_u, sampler.wrap_u);
        CHECK_EQ(f.draw(0).samplers[0].wrap_v, sampler.wrap_v);
        const sl_ninja_draw_state& e = f.out.end;
        for (int i = 0; i < 4; ++i)
            CHECK_EQ(e.material[i], r.expect[i]);
        CHECK_EQ(e.blend, 0x2500u);
        CHECK_EQ(e.alpha_reference, 0u);
        CHECK_EQ(e.texture, 1);
        CHECK_EQ(e.wrap_s, SL_GX_CLAMP);
        CHECK_EQ(e.wrap_t, SL_GX_MIRROR);
    }

    // No chunks: the draw leaves the start's state, but its reference.
    sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices);
    d.start.blend = 0x1300;
    d.start.texture = 5;
    d.start.wrap_s = SL_GX_REPEAT;
    Frame f(draw.get(), cb.model, d);
    REQUIRE_EQ(f.result, SL_OK);
    const sl_ninja_draw_state& e = f.out.end;
    CHECK_EQ(e.material[0], 200);
    CHECK_EQ(e.material[3], 255);
    CHECK_EQ(e.blend, 0x1300u);
    CHECK_EQ(e.alpha_reference, 0u);
    CHECK_EQ(e.texture, 5);
    CHECK_EQ(e.wrap_s, SL_GX_REPEAT);
    CHECK_EQ(e.wrap_t, SL_GX_MIRROR);
}

TEST_CASE("kit ninja: the masks give strips their lighting and blending, a path the compile did not take counted") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t lit = square_model(b.image, 0);
    const uint32_t unlit = square_model(b.image, 0x01);
    const uint32_t textured = textured_model(b.image, 0x01);
    Compiled cl(b.src(), lit, SL_NINJA_COMPILE_MODEL);
    Compiled cu(b.src(), unlit, SL_NINJA_COMPILE_MODEL);
    Compiled ct(b.src(), textured, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(cl.result, SL_OK);
    REQUIRE_EQ(cu.result, SL_OK);
    REQUIRE_EQ(ct.result, SL_OK);
    Texture rgba;
    const sl_mat34 matrices[1] = {identity};

    // IL set on a lit square: drawn unlit, as the console would.
    {
        sl_ninja_chunk_desc d = chunk_desc(cl.model, matrices);
        d.flags = SL_NINJA_DRAW_MASK;
        d.and_mask = 0xFFFF;
        d.or_mask = 0x0100;
        Frame f(draw.get(), cl.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        check_colour(f.vertex(0), 200, 100, 50, 255);
        CHECK_EQ(f.out.path_changes, 0u);
    }
    // Without SL_NINJA_DRAW_MASK the masks are not read.
    {
        sl_ninja_chunk_desc d = chunk_desc(cl.model, matrices);
        d.and_mask = 0;
        d.or_mask = 0x0100;
        Frame f(draw.get(), cl.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        check_colour(f.vertex(0), 100, 50, 25, 255);
    }
    // IL cleared on a square compiled without normals: drawn with the compile's lighting, counted.
    {
        sl_ninja_chunk_desc d = chunk_desc(cu.model, matrices);
        d.flags = SL_NINJA_DRAW_MASK;
        d.and_mask = 0xFEFF;
        Frame f(draw.get(), cu.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        check_colour(f.vertex(0), 200, 100, 50, 255);
        CHECK_EQ(f.out.path_changes, 1u);
    }
    // UA set on a textured strip: blended.
    {
        sl_ninja_chunk_desc d = chunk_desc(ct.model, matrices, &rgba.entry, 1);
        d.flags = SL_NINJA_DRAW_MASK | SL_NINJA_DRAW_ALPHA;
        d.and_mask = 0xFFFF;
        d.or_mask = 0x0800;
        d.start.blend = 0x2500;
        Frame f(draw.get(), ct.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.draw(0).material.blend, SL_BLEND_CUSTOM);
        CHECK_EQ(f.draw(0).combiner.alpha_ref[0], 0x30);
        CHECK_EQ(f.out.path_changes, 0u);
    }
    // ENV set on a textured strip: the console would generate its coordinates; drawn with the strip's, counted.
    {
        sl_ninja_chunk_desc d = chunk_desc(ct.model, matrices, &rgba.entry, 1);
        d.flags = SL_NINJA_DRAW_MASK | SL_NINJA_DRAW_ENVIRONMENT;
        d.and_mask = 0xFFFF;
        d.or_mask = 0x4000;
        Frame f(draw.get(), ct.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.out.path_changes, 1u);
        const auto t = f.triangles(0);
        REQUIRE(!t.empty());
        const Section& s = ct.model->sections[0];
        const Vertex& v = ct.model->vertices[s.first_vertex + ct.model->indices[s.first_index + 1]];
        CHECK_EQ(t[0]->v[1].texcoord[0][0], v.uv[0]);
        CHECK_EQ(t[0]->v[1].texcoord[0][1], v.uv[1]);
    }
}

TEST_CASE("kit ninja: missing textures, extra stages, culling and fog") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t textured = textured_model(b.image, 0x01);
    Compiled c(b.src(), textured, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    Texture rgba;
    const sl_ninja_draw_texture empty{};
    const sl_mat34 matrices[1] = {identity};

    // A texture with no entry, a zero handle, or none bound: not drawn, counted.
    for (int row = 0; row < 3; ++row) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, row == 1 ? &empty : nullptr, row == 1 ? 1u : 0u);
        if (row == 2) {
            d.textures = &rgba.entry;
            d.texture_count = 1;
            d.start.texture = -1;
        }
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.out.missing_textures, 1u);
        CHECK_EQ(f.out.sections, 0u);
        CHECK_EQ(f.draws(), 0u);
    }
    // Extra stages: drawn without them, counted.
    {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, &rgba.entry, 1);
        d.flags = SL_NINJA_DRAW_EXTRA_STAGES;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.out.extra_stages, 1u);
        CHECK_EQ(f.draws(), 1u);
    }
    // GX's culls: its front faces are core's back faces; all faces draws nothing.
    const uint8_t culls[4] = {SL_CULL_NONE, SL_CULL_BACK, SL_CULL_FRONT, 0};
    for (uint8_t cull = SL_GX_CULL_NONE; cull <= SL_GX_CULL_ALL; ++cull) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, &rgba.entry, 1);
        d.cull = cull;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        if (cull == SL_GX_CULL_ALL) {
            CHECK_EQ(f.out.passed_over, 1u);
            CHECK_EQ(f.draws(), 0u);
        } else {
            REQUIRE_EQ(f.draws(), 1u);
            CHECK_EQ(f.draw(0).material.cull, culls[cull]);
        }
    }
    // Fog, with its values from params; none in the shadow pass.
    sl_combiner_params fog{};
    fog.fog_a = 0.25f;
    fog.fog_c = 2.0f;
    fog.fog_color[0] = 9;
    fog.depth_bias = 77; // not the fog's: not copied
    for (const bool shadow : {false, true}) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, &rgba.entry, 1);
        d.fog = SL_FOG_LINEAR;
        d.fog_range = 1;
        d.params = &fog;
        d.ginja_flags = shadow ? SL_NINJA_GINJA_SHADOW : 0u;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_capture_draw& x = f.draw(0);
        CHECK_EQ(x.combiner.fog, shadow ? SL_FOG_NONE : SL_FOG_LINEAR);
        CHECK_EQ(x.combiner.fog_range, shadow ? 0u : 1u);
        CHECK_EQ(x.params.fog_a, shadow ? 0.0f : 0.25f);
        CHECK_EQ(x.params.fog_c, shadow ? 0.0f : 2.0f);
        CHECK_EQ(x.params.fog_color[0], shadow ? 0u : 9u);
    }
}

TEST_CASE(
    "kit ninja: GX's swap reads a chunk draw's stage 0 through its tables; a desc of the size before reads none") {
    // As the Gol Dragon's draw under set_tev_swap_channels(3, 3, 3, 3): alpha in every channel of both colours.
    Library lib;
    Draw draw;
    Built b;
    const uint32_t textured = textured_model(b.image, 0x01);
    Compiled c(b.src(), textured, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    Texture rgba;
    const sl_mat34 matrices[1] = {identity};
    const uint8_t alpha[4] = {3, 3, 3, 3}, red[4] = {0, 0, 0, 3}, same[4] = {0, 1, 2, 3};
    const auto desc = [&](uint8_t swapped, const uint8_t (&ras)[4], const uint8_t (&texture)[4]) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, &rgba.entry, 1);
        d.swapped = swapped;
        std::memcpy(d.ras_swap, ras, sizeof d.ras_swap);
        std::memcpy(d.texture_swap, texture, sizeof d.texture_swap);
        return d;
    };
    {
        Frame f(draw.get(), c.model, desc(1, alpha, red));
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_combiner_desc& x = f.draw(0).combiner;
        CHECK_EQ(x.stages[0].color.b, SL_CC_TEXC); // still MODULATE
        CHECK_EQ(x.stages[0].color.c, SL_CC_RASC);
        const uint8_t ras = x.stages[0].ras_swap, tex = x.stages[0].tex_swap;
        REQUIRE(ras < 4);
        REQUIRE(tex < 4);
        CHECK(std::memcmp(x.swap[ras], alpha, sizeof alpha) == 0);
        CHECK(std::memcmp(x.swap[tex], red, sizeof red) == 0);
    }
    // Unswapped, swapped through the identity, a desc of the size before the fields: each channel as itself.
    sl_ninja_chunk_desc old = desc(1, alpha, red);
    old.struct_size = static_cast<uint32_t>(offsetof(sl_ninja_chunk_desc, swapped));
    const sl_ninja_chunk_desc plain[] = {desc(0, alpha, red), desc(1, same, same), old};
    for (const sl_ninja_chunk_desc& d : plain) {
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        const sl_combiner_desc& x = f.draw(0).combiner;
        CHECK_EQ(x.stages[0].ras_swap, 0u);
        CHECK_EQ(x.stages[0].tex_swap, 0u);
        CHECK(std::memcmp(x.swap[0], same, sizeof same) == 0);
    }
}

// A texture chunk of the console's layout: type 8 with its wrap bits, and the texture's index.
void texture_chunk(Image& im, uint32_t bits, uint32_t texture) {
    im.u16(0x08 | bits);
    im.u16(texture);
}

// Offsets no model takes: of a node it does not have, and of a flag the kit does not know.
const sl_ninja_uv_offset uv_of_node_1 = {1, 0, 0, 0, 0};
const sl_ninja_uv_offset uv_of_flag_4 = {0, 0, 0, 0, 0x4};
// List writes no model takes: of a node it does not have, a mask of no byte, a mask past the bytes, a reserved byte.
const sl_ninja_list_write list_of_node_1 = {1, 4, {0, 0, 0, 0}, 0x1, {0, 0, 0}};
const sl_ninja_list_write list_mask_0 = {0, 4, {0, 0, 0, 0}, 0x0, {0, 0, 0}};
const sl_ninja_list_write list_mask_16 = {0, 4, {0, 0, 0, 0}, 0x10, {0, 0, 0}};
const sl_ninja_list_write list_reserved = {0, 4, {0, 0, 0, 0}, 0x1, {0, 1, 0}};

TEST_CASE("kit ninja: a draw's uv offsets move the strips the game's write reaches and clear their clamps") {
    Library lib;
    Draw draw;
    // A root, its child, and the child's sibling drawing the child's model. The root's list: texture 1 clamped in s
    // with its flip bit and clamped in t, strip A in 256ths, strip B after it; texture 2, strip C in 4096ths; then a
    // cache chunk keeping texture 1 clamped in s and strip D. The other model's list: the cached part, then texture
    // 1 clamped in s and strip E. scroll_chunk_plist_uvs on the root's list for texture 1 clears the clamps of both
    // its texture chunks and steps A and D, the strip chunks right after them; for texture 2 it steps C.
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    const uint32_t twin = object(im, 0x7);
    set_child(im, root, child);
    set_sibling(im, child, twin);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p0 = im.at();
    texture_chunk(im, 0x2000 | 0x8000 | 0x1000, 1);
    strips(im, 0x41, 0x01, {{0, 0, 0, 1, 256, 0, 2, 0, 256}}, 3);     // A
    strips(im, 0x41, 0x01, {{1, 256, 0, 2, 0, 256, 3, 256, 256}}, 3); // B
    texture_chunk(im, 0, 2);
    strips(im, 0x42, 0x01, {{0, 0, 0, 1, 4096, 0, 2, 0, 4096}}, 3); // C
    im.u16(0x04 | 3 << 8);
    texture_chunk(im, 0x2000, 1);
    strips(im, 0x41, 0x01, {{0, 0, 0, 1, 256, 0, 2, 0, 256}}, 3); // D
    polygons_end(im);
    set_lists(im, m0, v0, p0);
    const uint32_t m1 = model(im);
    const uint32_t p1 = im.at();
    im.u16(0x05 | 3 << 8);
    texture_chunk(im, 0x2000, 1);
    strips(im, 0x41, 0x01, {{0, 0, 0, 1, 256, 0, 2, 0, 256}}, 3); // E
    polygons_end(im);
    set_lists(im, m1, 0, p1);
    set_model(im, root, m0);
    set_model(im, child, m1);
    set_model(im, twin, m1);

    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& compiled = *c.model;
    // A, B and C by the root; D and E by the child, then by its twin. A list is kept under the first node that
    // draws its model: the root for D, the child for both E.
    constexpr uint32_t strip_a = 0, strip_c = 2, count = 7;
    REQUIRE_EQ(compiled.sections.size(), size_t{count});
    const uint32_t nodes[count] = {0, 0, 0, 1, 1, 2, 2};
    const uint32_t kept[count] = {0, 0, 0, 0, 1, 0, 1};
    const bool moves[count] = {true, false, true, true, true, true, true};
    for (uint32_t i = 0; i < count; ++i) {
        REQUIRE_EQ(compiled.sections[i].node, nodes[i]);
        REQUIRE_EQ(compiled.sections[i].texture_node, kept[i]);
        REQUIRE_EQ((compiled.sections[i].bits & strip_uv_moves) != 0, moves[i]);
    }
    const sl_mat34 matrices[3] = {identity, identity, identity};
    Texture rgba;
    const sl_ninja_draw_texture textures[3] = {rgba.entry, rgba.entry, rgba.entry};

    // Draw i's coordinates are the compile's moved by (ds, dt), and its sampler wraps as (s, t).
    struct Expect {
        float ds, dt;
        uint8_t s, t;
    };
    const auto check = [&](const Frame& f, uint32_t i, const Expect& e) {
        const Section& section = compiled.sections[i];
        const auto t = f.triangles(i);
        REQUIRE_EQ(static_cast<uint32_t>(t.size()), section.index_count / 3);
        for (uint32_t k = 0; k < 3; ++k) {
            const Vertex& v = compiled.vertices[section.first_vertex + compiled.indices[section.first_index + k]];
            CHECK_NEAR(t[0]->v[k].texcoord[0][0], v.uv[0] + e.ds, 1e-4f);
            CHECK_NEAR(t[0]->v[k].texcoord[0][1], v.uv[1] + e.dt, 1e-4f);
        }
        sl_sampler_desc sampler{};
        sl_ninja_sampler(&rgba.entry.info, e.s, e.t, &sampler);
        REQUIRE_EQ(f.draw(i).texture_count, 1u);
        CHECK_EQ(f.draw(i).samplers[0].wrap_u, sampler.wrap_u);
        CHECK_EQ(f.draw(i).samplers[0].wrap_v, sampler.wrap_v);
    };
    constexpr uint8_t clamp = SL_GX_CLAMP, repeat = SL_GX_REPEAT, mirror = SL_GX_MIRROR;
    // The compile's coordinates: A's corner at s 256 is 1 texture, C's at 4096 too.
    {
        float most_a = 0, most_c = 0;
        for (uint32_t k = 0; k < 3; ++k) {
            const Section& sa = compiled.sections[strip_a];
            const Section& sc = compiled.sections[strip_c];
            most_a = std::max(most_a, compiled.vertices[sa.first_vertex + compiled.indices[sa.first_index + k]].uv[0]);
            most_c = std::max(most_c, compiled.vertices[sc.first_vertex + compiled.indices[sc.first_index + k]].uv[0]);
        }
        CHECK_EQ(most_a, 1.0f);
        CHECK_EQ(most_c, 1.0f);
    }

    struct Row {
        const char* name;
        std::vector<sl_ninja_uv_offset> offsets;
        Expect expect[count];
        uint8_t end_s, end_t;
    };
    const Row rows[] = {
        {"none",
         {},
         {{0, 0, clamp, clamp},
          {0, 0, clamp, clamp},
          {0, 0, repeat, repeat},
          {0, 0, clamp, repeat},
          {0, 0, clamp, repeat},
          {0, 0, clamp, repeat},
          {0, 0, clamp, repeat}},
         clamp,
         repeat},
        // Two writes of the root's texture 1, the first clearing the clamps: their steps sum as 16 bits wrap, 0x7FC0
        // + 0x80 to -32704, in 256ths; s mirrors where the chunk has the flip bit. B draws with the same texture
        // chunk, so its clamps go too, and its coordinates stay.
        {"the root's texture 1",
         {{0, 1, 0x7FC0, -64, SL_NINJA_UV_UNCLAMP}, {0, 1, 0x80, 32, 0}},
         {{-127.75f, -0.125f, mirror, repeat},
          {0, 0, mirror, repeat},
          {0, 0, repeat, repeat},
          {-127.75f, -0.125f, repeat, repeat},
          {0, 0, clamp, repeat},
          {-127.75f, -0.125f, repeat, repeat},
          {0, 0, clamp, repeat}},
         clamp,
         repeat},
        // The root's texture 2, in 4096ths, without the clamps' clearing; the other model's texture 1, named by its
        // second node: both nodes that draw it follow, and the state the draw leaves; a texture no chunk names.
        {"the root's texture 2, the other model's texture 1",
         {{0, 2, 4096, 2048, 0},
          {2, 1, 256, 0, SL_NINJA_UV_UNCLAMP | SL_NINJA_UV_SNAP},
          {0, 7, 1, 1, SL_NINJA_UV_UNCLAMP}},
         {{0, 0, clamp, clamp},
          {0, 0, clamp, clamp},
          {1.0f, 0.5f, repeat, repeat},
          {0, 0, clamp, repeat},
          {1.0f, 0, repeat, repeat},
          {0, 0, clamp, repeat},
          {1.0f, 0, repeat, repeat}},
         repeat,
         repeat},
        // Entries of both nodes of one model are two writes of it.
        {"both nodes of one model",
         {{1, 1, 256, 0, 0}, {2, 1, 256, -256, 0}},
         {{0, 0, clamp, clamp},
          {0, 0, clamp, clamp},
          {0, 0, repeat, repeat},
          {0, 0, clamp, repeat},
          {2.0f, -1.0f, clamp, repeat},
          {0, 0, clamp, repeat},
          {2.0f, -1.0f, clamp, repeat}},
         clamp,
         repeat},
    };
    for (const Row& r : rows) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, textures, 3);
        d.uv_offsets = r.offsets.data();
        d.uv_offset_count = static_cast<uint32_t>(r.offsets.size());
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), count);
        for (uint32_t i = 0; i < count; ++i)
            check(f, i, r.expect[i]);
        CHECK_EQ(f.out.end.texture, 1);
        CHECK_EQ(f.out.end.wrap_s, r.end_s);
        CHECK_EQ(f.out.end.wrap_t, r.end_t);
    }

    // A caller built before the field: its offsets are not read.
    {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, textures, 3);
        d.uv_offsets = rows[1].offsets.data();
        d.uv_offset_count = 2;
        d.struct_size = offsetof(sl_ninja_chunk_desc, uv_offsets);
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        for (uint32_t i = 0; i < count; ++i)
            check(f, i, rows[0].expect[i]);
    }

    // The move is one transform of the frame for the sections moved alike, blended between ticks by the draw's id:
    // A, D and D again share the root's. A sum that wraps around blends the short way under the wraps the write left,
    // 127.75 to -127.75 through 128, and SL_NINJA_UV_SNAP shows a jump unblended.
    struct Step {
        int16_t s;
        uint32_t flags;
        float expect;
        uint8_t snap;
    };
    const Step steps[] = {
        {64, SL_NINJA_UV_UNCLAMP, 0.25f, SL_SNAP_UNMATCHED},
        {128, SL_NINJA_UV_UNCLAMP, 0.375f, SL_SNAP_NONE},
        {0x7FC0, SL_NINJA_UV_UNCLAMP | SL_NINJA_UV_SNAP, 127.75f, SL_SNAP_EXPLICIT},
        {-0x7FC0, SL_NINJA_UV_UNCLAMP, -128.0f, SL_SNAP_NONE},
    };
    for (const Step& step : steps) {
        const sl_ninja_uv_offset offset = {0, 1, step.s, 0, step.flags};
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices, textures, 3);
        d.id = 77;
        d.uv_offsets = &offset;
        d.uv_offset_count = 1;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(0.5f, &r), SL_OK);
        REQUIRE_EQ(r.draw_count, count);
        uint32_t moved = 0, number = 0;
        for (uint32_t i = 0; i < r.draw_count; ++i) {
            const sl_draw_desc& x = r.draws[i].desc;
            if (x.texture_xform_count == 0)
                continue;
            REQUIRE_EQ(x.texture_xform_count, 1u);
            const uint32_t n = sl_frame_number(x.texture_xforms[0].id);
            CHECK(number == 0 || number == n);
            number = n;
            ++moved;
        }
        CHECK_EQ(moved, 3u);
        REQUIRE(number != 0);
        REQUIRE(number <= r.xform_count);
        CHECK_NEAR(r.xforms[number - 1].m[0][3], step.expect, 1e-4f);
        CHECK_EQ(r.xforms[number - 1].m[1][3], 0.0f);
        CHECK_EQ(r.snaps[number - 1], step.snap);
    }
}

TEST_CASE("kit ninja: the draw refuses bad arguments and a model with no core model") {
    Built b;
    const uint32_t square = square_model(b.image, 0x01);
    // An empty model: a polygon list of a material chunk alone.
    Image& im = b.image;
    const uint32_t empty = model(im);
    const uint32_t p = im.at();
    im.u16(0x11 | 0x2500);
    im.u16(2);
    im.u16(0x2030);
    im.u16(0x8010);
    polygons_end(im);
    set_lists(im, empty, 0, p);
    // Compiled before the render module starts: no core model.
    Compiled early(b.src(), square, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(early.result, SL_OK);

    Library lib;
    Draw draw;
    Compiled c(b.src(), square, SL_NINJA_COMPILE_MODEL);
    Compiled ce(b.src(), empty, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(ce.result, SL_OK);
    REQUIRE_EQ(ce.model->sections.size(), size_t{0});
    const sl_mat34 matrices[2] = {identity, identity};

    sl_frame* f = sl_frame_begin();
    REQUIRE(f);
    sl_view_desc vd{};
    vd.camera.view = identity;
    vd.camera.projection = sonar::Mat44{};
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    const sl_view view = sl_frame_view(f, &vd);
    const sl_ninja_chunk_desc good = chunk_desc(c.model, matrices);
    sl_ninja_chunk_result out{};
    CHECK_EQ(sl_ninja_draw_chunk(nullptr, f, view, c.model, &good, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), nullptr, view, c.model, &good, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, nullptr, &good, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, c.model, nullptr, &out), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_chunk_result small{};
    small.struct_size = 8;
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, c.model, &good, &small), SL_ERROR_INVALID_ARGUMENT);
    using Change = void (*)(sl_ninja_chunk_desc&);
    const Change changes[] = {
        [](sl_ninja_chunk_desc& d) { d.struct_size = 8; },
        [](sl_ninja_chunk_desc& d) { d.matrices = nullptr; },
        [](sl_ninja_chunk_desc& d) { d.matrix_count = 2; },
        [](sl_ninja_chunk_desc& d) { d.light_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.lights = nine_lights, d.light_count = 9; },
        [](sl_ninja_chunk_desc& d) { d.texture_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.cull = 4; },
        [](sl_ninja_chunk_desc& d) { d.fog = 1; },
        [](sl_ninja_chunk_desc& d) { d.fog = 3; },
        [](sl_ninja_chunk_desc& d) { d.fog = 16; },
        [](sl_ninja_chunk_desc& d) { d.fog_range = 2; },
        [](sl_ninja_chunk_desc& d) { d.pass = 4; },
        [](sl_ninja_chunk_desc& d) { d.flags = 0x2; },
        [](sl_ninja_chunk_desc& d) { d.ginja_flags = 0x1; },
        [](sl_ninja_chunk_desc& d) { d.view = &singular; },
        [](sl_ninja_chunk_desc& d) { d.uv_offset_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.uv_offsets = &uv_of_node_1, d.uv_offset_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.uv_offsets = &uv_of_flag_4, d.uv_offset_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.list_write_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.list_writes = &list_of_node_1, d.list_write_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.list_writes = &list_mask_0, d.list_write_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.list_writes = &list_mask_16, d.list_write_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.list_writes = &list_reserved, d.list_write_count = 1; },
        [](sl_ninja_chunk_desc& d) { d.motion_frames = -1.0f; },
        [](sl_ninja_chunk_desc& d) { d.motion_frames = std::numeric_limits<float>::infinity(); },
        [](sl_ninja_chunk_desc& d) { d.motion_frame = std::numeric_limits<float>::quiet_NaN(); },
        [](sl_ninja_chunk_desc& d) { d.swapped = 2; },
        [](sl_ninja_chunk_desc& d) { d.swapped = 1, d.ras_swap[1] = 4; },
        [](sl_ninja_chunk_desc& d) { d.swapped = 1, d.texture_swap[3] = 4; },
    };
    for (const Change change : changes) {
        sl_ninja_chunk_desc d = good;
        change(d);
        CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, c.model, &d, &out), SL_ERROR_INVALID_ARGUMENT);
    }
    // No core model.
    const sl_ninja_chunk_desc early_desc = chunk_desc(early.model, matrices);
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, early.model, &early_desc, &out), SL_ERROR_NOT_INITIALIZED);
    // No sections: nothing recorded, the state the chunks leave.
    const sl_ninja_chunk_desc empty_desc = chunk_desc(ce.model, matrices);
    out = sl_ninja_chunk_result{};
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, ce.model, &empty_desc, &out), SL_OK);
    CHECK_EQ(out.sections, 0u);
    CHECK_EQ(out.end.material[0], 0x10);
    CHECK_EQ(out.end.material[3], 0x80);
    CHECK_EQ(out.end.blend, 0x2500u);
    // A NULL result is fine.
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, c.model, &good, nullptr), SL_OK);
    CHECK_EQ(sl_frame_submit(f), SL_OK);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture);
    CHECK_EQ(capture->draw_count, 1u); // the last draw alone
    sl_capture_destroy(capture);

    sl_ninja_draw_destroy(nullptr);
    sl_ninja_draw_advance(nullptr);
}

TEST_CASE("kit ninja: a draw's materials last across frames and come back after the cache lets them go") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t square = square_model(b.image, 0x01);
    Compiled c(b.src(), square, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    const sl_ninja_chunk_desc d = chunk_desc(c.model, matrices);
    for (const uint32_t idle : {0u, 1u, 40u}) {
        for (uint32_t i = 0; i < idle; ++i)
            sl_ninja_draw_advance(draw.get());
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        REQUIRE_EQ(f.draws(), 1u);
        CHECK_EQ(f.draw(0).material.flags, SL_MATERIAL_NO_DEPTH_WRITE);
        check_colour(f.vertex(0), 200, 100, 50, 255);
    }
}

TEST_CASE("kit ninja: drawn_nodes leaves out the nodes the walk did not draw, their strips setting no strip flags") {
    Library lib;
    Draw draw;
    // A root whose square has vertex colours, and a child whose square has normals, both strips of flags 0. After
    // the root's strip the child's changes no flag, so the console keeps the root's lighting for it, unlit
    // (set_strip_lighting_chan_ctrl runs only on a change), and the compile keeps the child no normals.
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    const uint32_t coloured = model(im);
    const uint32_t v = im.at();
    vertices_23(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}, 0xFF204060);
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0, {{0, 1, 2, 3}});
    polygons_end(im);
    set_lists(im, coloured, v, p);
    set_model(im, root, coloured);
    const uint32_t lit = model(im);
    const uint32_t lv = im.at();
    vertices_29(im, 0, {{0, 0, 5}, {1, 0, 5}, {0, 1, 5}, {1, 1, 5}});
    vertices_end(im);
    const uint32_t lp = im.at();
    strips(im, 0x40, 0, {{0, 1, 2, 3}});
    polygons_end(im);
    set_lists(im, lit, lv, lp);
    set_model(im, child, lit);
    set_child(im, root, child);
    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    REQUIRE_EQ(c.model->sections.size(), size_t{2});
    REQUIRE_EQ(c.model->sections[0].node, 0u);
    REQUIRE_EQ(c.model->sections[1].node, 1u);
    const sl_mat34 matrices[2] = {identity, translate(0, 0, 1)};

    struct Row {
        uint32_t drawn; // the desc's one word of node bits
        uint32_t sections, hidden, path_changes;
        float z; // the first drawn vertex's depth
    };
    const Row rows[] = {
        {0x3, 2, 0, 0, 0.0f}, // both, as a NULL drawn_nodes draws them
        {0x1, 1, 1, 0, 0.0f}, // the root alone
        // The child alone: its strip is the walk's first, so it sets its own lighting, lit, which the compile kept no
        // normals for: drawn with the compile's, a path change.
        {0x2, 1, 1, 1, 6.0f},
        {0x0, 0, 2, 0, 0.0f},
    };
    for (const Row& r : rows) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices);
        d.drawn_nodes = &r.drawn;
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        CHECK_EQ(f.out.sections, r.sections);
        CHECK_EQ(f.out.hidden_sections, r.hidden);
        CHECK_EQ(f.out.passed_over, 0u);
        CHECK_EQ(f.out.path_changes, r.path_changes);
        REQUIRE_EQ(f.draws(), r.sections);
        if (r.sections)
            CHECK_EQ(f.vertex(0).clip[2], r.z);
    }
    sl_ninja_chunk_desc every = chunk_desc(c.model, matrices);
    Frame f(draw.get(), c.model, every);
    REQUIRE_EQ(f.result, SL_OK);
    CHECK_EQ(f.out.sections, 2u);
    CHECK_EQ(f.out.hidden_sections, 0u);
}

TEST_CASE("kit ninja: a draw's class and flags reach each of its draws, and a desc and result of the first size work") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t square = square_model(b.image, 0x01);
    Compiled c(b.src(), square, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};

    sl_ninja_chunk_desc d = chunk_desc(c.model, matrices);
    d.cls = SL_DRAW_CLASS_CHARACTER;
    d.draw_flags = SL_DRAW_CASTS_SHADOWS | SL_DRAW_RECEIVES_SHADOWS;
    {
        Frame f(draw.get(), c.model, d);
        REQUIRE_EQ(f.result, SL_OK);
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
        REQUIRE_EQ(r.draw_count, 1u);
        CHECK_EQ(r.draws[0].desc.cls, SL_DRAW_CLASS_CHARACTER);
        CHECK_EQ(r.draws[0].desc.flags & (SL_DRAW_CASTS_SHADOWS | SL_DRAW_RECEIVES_SHADOWS),
                 SL_DRAW_CASTS_SHADOWS | SL_DRAW_RECEIVES_SHADOWS);
    }
    {
        Frame f(draw.get(), c.model, chunk_desc(c.model, matrices));
        REQUIRE_EQ(f.result, SL_OK);
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
        REQUIRE_EQ(r.draw_count, 1u);
        CHECK_EQ(r.draws[0].desc.cls, SL_DRAW_CLASS_UNKNOWN); // the compile's
        CHECK_EQ(r.draws[0].desc.flags & (SL_DRAW_CASTS_SHADOWS | SL_DRAW_RECEIVES_SHADOWS), 0u);
    }

    // A caller built before the fields were added: the desc's size ends before drawn_nodes, so the bytes after it
    // are not read and every node draws, and the result's before hidden_sections, which is not written.
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame);
    sl_view_desc vd{};
    vd.camera.view = identity;
    vd.camera.projection = sonar::Mat44{};
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    const sl_view view = sl_frame_view(frame, &vd);
    const uint32_t no_nodes = 0;
    sl_ninja_chunk_desc old = chunk_desc(c.model, matrices);
    old.struct_size = offsetof(sl_ninja_chunk_desc, drawn_nodes);
    old.drawn_nodes = &no_nodes;
    old.cls = SL_DRAW_CLASS_HUD; // past the size: unread
    sl_ninja_chunk_result out{};
    out.struct_size = offsetof(sl_ninja_chunk_result, hidden_sections);
    out.hidden_sections = 55;
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), frame, view, c.model, &old, &out), SL_OK);
    CHECK_EQ(out.sections, 1u);
    CHECK_EQ(out.hidden_sections, 55u);
    CHECK_EQ(out.struct_size, static_cast<uint32_t>(offsetof(sl_ninja_chunk_result, hidden_sections)));
    // Sizes between the first and the full are read and written as far as they reach; shorter ones are refused.
    old.struct_size = offsetof(sl_ninja_chunk_desc, drawn_nodes) - 4;
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), frame, view, c.model, &old, &out), SL_ERROR_INVALID_ARGUMENT);
    old.struct_size = offsetof(sl_ninja_chunk_desc, drawn_nodes);
    out.struct_size = offsetof(sl_ninja_chunk_result, hidden_sections) - 4;
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), frame, view, c.model, &old, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_frame_submit(frame), SL_OK);
    sl_resolved_frame r;
    REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.draws[0].desc.cls, SL_DRAW_CLASS_UNKNOWN);
}

TEST_CASE("kit ninja: a motion draw gives its nodes the motion's phase, and a desc of the size before gives none") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t square = square_model(b.image, 0x01);
    Compiled c(b.src(), square, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    const auto hash = [&](float frame, float frames, uint32_t size) {
        sl_ninja_chunk_desc d = chunk_desc(c.model, matrices);
        d.motion_frame = frame;
        d.motion_frames = frames;
        if (size != 0)
            d.struct_size = size;
        Frame f(draw.get(), c.model, d);
        CHECK_EQ(f.result, SL_OK);
        return sl_render_frame_hash();
    };
    const uint64_t unphased = hash(0.0f, 0.0f, 0);
    CHECK(hash(4.0f, 31.0f, 0) != unphased);
    CHECK(hash(8.0f, 31.0f, 0) != hash(4.0f, 31.0f, 0));
    CHECK_EQ(hash(4.0f, 0.0f, 0), unphased);
    CHECK_EQ(hash(4.0f, 31.0f, offsetof(sl_ninja_chunk_desc, motion_frame)), unphased);
}

namespace {

// Lays writes over an image's polygon list at list, as the console stores them: byte k of a 16-bit word is the
// word's high byte when k is even, wherever the image keeps words in the host's order.
void lay_writes(Image& im, uint32_t list, const std::vector<sl_ninja_list_write>& writes) {
    for (const sl_ninja_list_write& w : writes)
        for (uint32_t k = 0; k < 4; ++k)
            if (w.mask >> k & 1u) {
                const uint32_t at = list + w.offset + k;
                im.b[(im.host ? at ^ 1u : at) - im.base] = w.bytes[k];
            }
}

// A write of n bytes at offset, from the first byte of bytes.
sl_ninja_list_write list_write(uint32_t node, uint32_t offset, std::initializer_list<uint8_t> bytes) {
    sl_ninja_list_write w{};
    w.node = node;
    w.offset = offset;
    uint32_t k = 0;
    for (uint8_t b : bytes) {
        w.bytes[k] = b;
        w.mask = static_cast<uint8_t>(w.mask | 1u << k++);
    }
    return w;
}

// Two frames draw alike: the same draws, materials, combiners, parameters, textures, samplers and vertices, and the
// same state left.
void check_same(const Frame& a, const Frame& b) {
    REQUIRE_EQ(a.result, SL_OK);
    REQUIRE_EQ(b.result, SL_OK);
    REQUIRE_EQ(a.draws(), b.draws());
    for (uint32_t i = 0; i < a.draws(); ++i) {
        const sl_capture_draw& x = a.draw(i);
        const sl_capture_draw& y = b.draw(i);
        CHECK_EQ(x.material.blend, y.material.blend);
        CHECK_EQ(x.material.cull, y.material.cull);
        CHECK_EQ(x.material.flags, y.material.flags);
        CHECK_EQ(x.material.alpha_cutoff, y.material.alpha_cutoff);
        CHECK_EQ(x.material.depth_compare, y.material.depth_compare);
        CHECK(std::memcmp(&x.combiner, &y.combiner, sizeof x.combiner) == 0);
        CHECK(std::memcmp(&x.params, &y.params, sizeof x.params) == 0);
        REQUIRE_EQ(x.texture_count, y.texture_count);
        for (uint32_t t = 0; t < x.texture_count; ++t) {
            CHECK_EQ(x.textures[t].hash, y.textures[t].hash);
            CHECK(std::memcmp(&x.samplers[t], &y.samplers[t], sizeof x.samplers[t]) == 0);
        }
        const auto tx = a.triangles(i);
        const auto ty = b.triangles(i);
        REQUIRE_EQ(tx.size(), ty.size());
        for (size_t t = 0; t < tx.size(); ++t)
            CHECK(std::memcmp(tx[t]->v, ty[t]->v, sizeof tx[t]->v) == 0);
    }
    CHECK(std::memcmp(&a.out.end, &b.out.end, sizeof a.out.end) == 0);
    CHECK_EQ(a.out.sections, b.out.sections);
    CHECK_EQ(a.out.path_changes, b.out.path_changes);
}

// The list the writes go to, each chunk's offset in it: texture 1 clamped in s and t; a material chunk of blend 0x25
// with a diffuse colour of 0x10, 0x20, 0x30, 0x80 and ambient and specular colours; blended strips A and B, alike, so
// one section; a blend chunk of 0x13; blended strip C.
struct ListModel {
    uint32_t model = 0, list = 0;
    uint32_t texture = 0, material = 0, a = 0, b = 0, blend = 0, c = 0;
};
ListModel list_model(Image& im) {
    ListModel l;
    l.model = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    l.list = im.at();
    texture_chunk(im, 0x2000 | 0x1000, 1);
    l.material = im.at() - l.list;
    im.u16(0x17 | 0x2500);
    im.u16(6);
    im.u16(0x2030); // diffuse: green, blue
    im.u16(0x8010); // alpha, red
    im.u16(0x4050); // ambient
    im.u16(0xFF60);
    im.u16(0x7080); // specular
    im.u16(0xFF90);
    l.a = im.at() - l.list;
    strips(im, 0x41, 0x08 | 0x01, {{0, 0, 0, 1, 256, 0, 2, 0, 256}}, 3);
    l.b = im.at() - l.list;
    strips(im, 0x41, 0x08 | 0x01, {{1, 256, 0, 2, 0, 256, 3, 256, 256}}, 3);
    l.blend = im.at() - l.list;
    im.u16(0x01 | 0x1300);
    l.c = im.at() - l.list;
    strips(im, 0x41, 0x08 | 0x01, {{0, 0, 0, 1, 256, 0, 3, 256, 256}}, 3);
    polygons_end(im);
    set_lists(im, l.model, v, l.list);
    return l;
}

} // namespace

TEST_CASE("kit ninja: a draw's list writes draw as the compile of lists that hold the bytes written") {
    Library lib;
    Draw draw;
    const sl_mat34 matrices[1] = {identity};
    Texture rgba;
    const sl_ninja_draw_texture textures[2] = {rgba.entry, rgba.entry};

    struct Row {
        const char* name;
        std::vector<sl_ninja_list_write> writes; // offsets from the chunk named by each one's node, below
        uint32_t unfollowed;
        bool alike; // the draw is the compile's of the lists holding the writes
    };
    // The writes' nodes name the chunk they are offset from, 0 to 5: the texture, material, A, B, blend and C chunks.
    const Row rows[] = {
        {"diffuse", {list_write(1, 4, {0x11, 0x22, 0x33, 0x44})}, 0, true},
        {"green", {list_write(1, 4, {0x51})}, 0, true},
        {"blue", {list_write(1, 5, {0x52})}, 0, true},
        {"alpha", {list_write(1, 6, {0x53})}, 0, true},
        {"red", {list_write(1, 7, {0x54})}, 0, true},
        {"green and blue as one 16-bit store", {list_write(1, 4, {0xAB, 0xCD})}, 0, true},
        {"the last write of a byte wins", {list_write(1, 6, {0x01}), list_write(1, 5, {0x02, 0x03})}, 0, true},
        {"ambient and specular, which the console does not read",
         {list_write(1, 8, {1, 2, 3, 4}), list_write(1, 12, {5, 6, 7, 8})},
         0,
         true},
        {"the material chunk's blend", {list_write(1, 0, {0x13})}, 0, true},
        {"its blend with bits the console does not read", {list_write(1, 0, {0xE5})}, 0, true},
        {"the blend chunk's blend", {list_write(4, 0, {0x25})}, 0, true},
        {"the texture repeats", {list_write(0, 0, {0x00})}, 0, true},
        {"the texture mirrors", {list_write(0, 0, {0xC0})}, 0, true},
        {"the texture clamps with its flips", {list_write(0, 0, {0xF0})}, 0, true},
        {"the texture's other bits", {list_write(0, 0, {0x3F})}, 0, true},
        {"A's and B's flags", {list_write(2, 0, {0x01}), list_write(3, 0, {0x01})}, 0, true},
        {"C's flags", {list_write(5, 0, {0x01})}, 0, true},
        // Not followed: A's flags alone, which B in its section keeps; B's alone; a texture's index; A's and B's
        // flags lit; a type byte.
        {"A's flags alone", {list_write(2, 0, {0x01})}, 1, false},
        {"B's flags alone", {list_write(3, 0, {0x01})}, 1, false},
        {"the texture's index", {list_write(0, 2, {0x00, 0x00})}, 2, false},
        // A's and B's flags lit, which the compile kept no normals to light: drawn with the compile's lighting.
        {"A's and B's flags lit", {list_write(2, 0, {0x08}), list_write(3, 0, {0x08})}, 2, false},
        {"the material chunk's type", {list_write(1, 1, {0x11})}, 1, false},
    };
    for (const bool host : {false, true}) {
        Built bx(host);
        const ListModel l = list_model(bx.image);
        const uint32_t chunks[6] = {l.texture, l.material, l.a, l.b, l.blend, l.c};
        Compiled cx(bx.src(), l.model, SL_NINJA_COMPILE_MODEL);
        REQUIRE_EQ(cx.result, SL_OK);
        REQUIRE_EQ(cx.model->sections.size(), size_t{2}); // A and B, then C
        for (const Row& r : rows) {
            std::vector<sl_ninja_list_write> writes = r.writes;
            for (sl_ninja_list_write& w : writes) {
                w.offset += chunks[w.node];
                w.node = 0;
            }
            Built by(host);
            by.image = bx.image;
            lay_writes(by.image, l.list, writes);
            Compiled cy(by.src(), l.model, SL_NINJA_COMPILE_MODEL);
            REQUIRE_EQ(cy.result, SL_OK);
            struct Flags {
                uint32_t flags;
                float colour[4];
            };
            const Flags flag_rows[] = {{0, {}},
                                       {SL_NINJA_DRAW_MATERIAL_COLOR, {0.5f, 0.25f, 1.0f, 1.0f}},
                                       {SL_NINJA_DRAW_MATERIAL_ADD, {0.25f, 0, -1.0f, 0}},
                                       {SL_NINJA_DRAW_ALPHA, {}}};
            for (const Flags& fl : flag_rows) {
                const int failures = sonar::test::case_failures();
                sl_ninja_chunk_desc dx = chunk_desc(cx.model, matrices, textures, 2);
                dx.flags = fl.flags;
                std::memcpy(dx.material_color, fl.colour, sizeof fl.colour);
                sl_ninja_chunk_desc dy = dx;
                dy.matrix_count = static_cast<uint32_t>(cy.model->nodes.size());
                dx.list_writes = writes.data();
                dx.list_write_count = static_cast<uint32_t>(writes.size());
                const Frame fx(draw.get(), cx.model, dx);
                CHECK_EQ(fx.out.unfollowed_writes, r.unfollowed);
                if (r.alike) {
                    const Frame fy(draw.get(), cy.model, dy);
                    CHECK_EQ(fy.out.unfollowed_writes, 0u);
                    check_same(fx, fy);
                }
                if (sonar::test::case_failures() != failures)
                    std::printf("row: %s%s, flags 0x%x\n", r.name, host ? ", host order" : "", fl.flags);
            }
        }
    }
}

TEST_CASE("kit ninja: list writes reach every node that draws the model, and the lists a model cached") {
    Library lib;
    Draw draw;
    // A root drawing m0, its child and the child's sibling drawing m1, and a node with no model. m0's list: a
    // material chunk, strip A, then a cache chunk keeping a material chunk and strip D. m1's list: the cached part,
    // then a material chunk and strip E. A list is kept under the first node that draws its model: the root for the
    // cached part, the child for E, whichever node a write names.
    Built bx;
    Image& im = bx.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    const uint32_t twin = object(im, 0x7);
    const uint32_t bare = object(im, 0x7);
    set_child(im, root, child);
    set_sibling(im, child, twin);
    set_sibling(im, twin, bare);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p0 = im.at();
    im.u16(0x11 | 0x2500);
    im.u16(2);
    im.u16(0x2030);
    im.u16(0x8010);
    strips(im, 0x40, 0x01, {{0, 1, 2}}); // A
    im.u16(0x04 | 3 << 8);
    const uint32_t cached = im.at() - p0;
    im.u16(0x11 | 0x2500);
    im.u16(2);
    im.u16(0x4050);
    im.u16(0x9060);
    strips(im, 0x40, 0x01, {{1, 2, 3}}); // D
    polygons_end(im);
    set_lists(im, m0, v0, p0);
    const uint32_t m1 = model(im);
    const uint32_t p1 = im.at();
    im.u16(0x05 | 3 << 8);
    const uint32_t e = im.at() - p1;
    im.u16(0x11 | 0x2500);
    im.u16(2);
    im.u16(0x6070);
    im.u16(0xA050);
    strips(im, 0x40, 0x01, {{0, 2, 3}}); // E
    polygons_end(im);
    set_lists(im, m1, 0, p1);
    set_model(im, root, m0);
    set_model(im, child, m1);
    set_model(im, twin, m1);
    Compiled cx(bx.src(), root, 0);
    REQUIRE_EQ(cx.result, SL_OK);
    REQUIRE_EQ(cx.model->nodes.size(), size_t{4});
    const sl_mat34 matrices[4] = {identity, identity, identity, identity};

    struct Row {
        const char* name;
        std::vector<sl_ninja_list_write> writes;
        uint32_t m0_at, m1_at; // where the writes of the root's and the child's are laid in the compile's bytes
        uint32_t unfollowed;
    };
    const Row rows[] = {
        {"the cached colour, by the root", {list_write(0, cached + 4, {0x11, 0x22, 0x33, 0x44})}, p0, 0, 0},
        {"E's colour, by the twin", {list_write(2, e + 4, {0x11, 0x22, 0x33, 0x44})}, 0, p1, 0},
        {"E's colour, by the child", {list_write(1, e + 4, {0x11, 0x22, 0x33, 0x44})}, 0, p1, 0},
    };
    for (const Row& r : rows) {
        const int failures = sonar::test::case_failures();
        Built by;
        by.image = bx.image;
        std::vector<sl_ninja_list_write> laid = r.writes;
        for (sl_ninja_list_write& w : laid)
            w.node = 0;
        lay_writes(by.image, r.m0_at ? r.m0_at : r.m1_at, laid);
        Compiled cy(by.src(), root, 0);
        REQUIRE_EQ(cy.result, SL_OK);
        sl_ninja_chunk_desc dx = chunk_desc(cx.model, matrices);
        const sl_ninja_chunk_desc dy = dx;
        dx.list_writes = r.writes.data();
        dx.list_write_count = static_cast<uint32_t>(r.writes.size());
        const Frame fx(draw.get(), cx.model, dx);
        const Frame fy(draw.get(), cy.model, dy);
        CHECK_EQ(fx.out.unfollowed_writes, r.unfollowed);
        check_same(fx, fy);
        if (sonar::test::case_failures() != failures)
            std::printf("row: %s\n", r.name);
    }

    // A write of a node with no model is not followed.
    sl_ninja_chunk_desc d = chunk_desc(cx.model, matrices);
    const sl_ninja_list_write nodeless = list_write(3, 4, {0x11, 0x22});
    d.list_writes = &nodeless;
    d.list_write_count = 1;
    const Frame f(draw.get(), cx.model, d);
    CHECK_EQ(f.result, SL_OK);
    CHECK_EQ(f.out.unfollowed_writes, 2u);
}

TEST_CASE("kit ninja: strips whose state other chunks give draw in other sections, so that a write reaches one") {
    Library lib;
    Draw draw;
    // Two material chunks of one colour, a strip after each: once one section, now two, and a write of the second
    // colour draws as the compile of the bytes. A desc of the size before list_writes reads none, and a result of
    // the size before unfollowed_writes is written without it.
    Built bx;
    Image& im = bx.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    im.u16(0x11 | 0x2500);
    im.u16(2);
    im.u16(0x2030);
    im.u16(0x8010);
    strips(im, 0x40, 0x01, {{0, 1, 2}});
    const uint32_t second = im.at() - p;
    im.u16(0x11 | 0x2500);
    im.u16(2);
    im.u16(0x2030);
    im.u16(0x8010);
    strips(im, 0x40, 0x01, {{1, 2, 3}});
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled cx(bx.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(cx.result, SL_OK);
    REQUIRE_EQ(cx.model->sections.size(), size_t{2});
    const std::vector<sl_ninja_list_write> writes = {list_write(0, second + 4, {0x11, 0x22, 0x33, 0x44})};
    Built by;
    by.image = bx.image;
    lay_writes(by.image, p, writes);
    Compiled cy(by.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(cy.result, SL_OK);
    const sl_mat34 matrices[1] = {identity};
    sl_ninja_chunk_desc dx = chunk_desc(cx.model, matrices);
    const sl_ninja_chunk_desc dy = dx;
    dx.list_writes = writes.data();
    dx.list_write_count = 1;
    {
        const Frame fx(draw.get(), cx.model, dx);
        const Frame fy(draw.get(), cy.model, dy);
        CHECK_EQ(fx.out.unfollowed_writes, 0u);
        check_same(fx, fy);
        check_colour(fx.vertex(0), 0x10, 0x20, 0x30, 0x80);
        check_colour(fx.vertex(1), 0x44, 0x11, 0x22, 0x33);
    }
    {
        sl_ninja_chunk_desc old = dx;
        old.struct_size = offsetof(sl_ninja_chunk_desc, list_writes);
        const Frame fo(draw.get(), cx.model, old);
        REQUIRE_EQ(fo.result, SL_OK);
        check_colour(fo.vertex(1), 0x10, 0x20, 0x30, 0x80);
    }
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame);
    sl_view_desc vd{};
    vd.camera.view = identity;
    vd.camera.projection = sonar::Mat44{};
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    const sl_view view = sl_frame_view(frame, &vd);
    const sl_ninja_list_write unfollowed = list_write(0, 1, {0x12});
    dx.list_writes = &unfollowed;
    sl_ninja_chunk_result out{};
    out.struct_size = offsetof(sl_ninja_chunk_result, unfollowed_writes);
    out.unfollowed_writes = 55;
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), frame, view, cx.model, &dx, &out), SL_OK);
    CHECK_EQ(out.unfollowed_writes, 55u);
    out.struct_size = sizeof out;
    CHECK_EQ(sl_ninja_draw_chunk(draw.get(), frame, view, cx.model, &dx, &out), SL_OK);
    CHECK_EQ(out.unfollowed_writes, 1u);
    CHECK_EQ(sl_frame_submit(frame), SL_OK);
}
