// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's chunk draw on the null sink, read back through frame captures: joints in world space from the console's
// eye-space matrices, lighting, the combiner, blend, depth and alpha test as Ginja's chunk draw sets them
// (set_chunk_blend_depth_mode, submit_chunk_material_color, set_strip_lighting_chan_ctrl), passes, masks, the
// environment matrix on both paths, CPU sections as frame meshes, the state a draw leaves, and the refusals. Each
// expected value is worked by hand from those functions as the kit's header states them.
#include <sonar/base/math.hpp>
#include <sonar/dev/render.h>
#include <sonar/dev/render_capture.h>
#include <sonar/kit/ninja/ninja.h>
#include <sonar/sonar.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "sl_test.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace sonar::ninja;
using namespace ninja_test;

namespace {

// sl_init and sl_render_init with frame captures for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "kit-ninja-draw-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_HASH_FRAMES | SL_RENDER_CAPTURE_FRAMES;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// A draw the test owns: declared after the Library, so that it goes first.
class Draw {
  public:
    Draw() : draw_(sl_ninja_draw_create()) { REQUIRE(draw_); }
    ~Draw() { sl_ninja_draw_destroy(draw_); }
    Draw(const Draw&) = delete;
    Draw& operator=(const Draw&) = delete;
    sl_ninja_draw* get() const { return draw_; }

  private:
    sl_ninja_draw* draw_;
};

sl_mat34 translate(float x, float y, float z) { return {{{1, 0, 0, x}, {0, 1, 0, y}, {0, 0, 1, z}}}; }
const sl_mat34 identity = translate(0, 0, 0);
const sl_mat34 rotate_z90 = {{{0, -1, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0}}}; // y to -x
const sl_mat34 rotate_y90 = {{{0, 0, 1, 0}, {0, 1, 0, 0}, {-1, 0, 0, 0}}}; // z to x

void transform(const sl_mat34& m, const float p[3], float out[3]) {
    for (int i = 0; i < 3; ++i)
        out[i] = m.m[i][0] * p[0] + m.m[i][1] * p[1] + m.m[i][2] * p[2] + m.m[i][3];
}

const sl_light nine_lights[9] = {};
const sl_mat34 singular = {{{1, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 1, 0}}};

void nothing(sl_frame*, sl_ninja_chunk_desc&) {}

// One frame: a view whose camera's view matrix is the desc's view and whose projection is the identity, so that clip
// space is eye space; prepare(frame, desc) adds what the draw needs of the frame; then the draw, the submit and the
// frame's capture.
class Frame {
  public:
    template <class Prepare>
    Frame(sl_ninja_draw* draw, const sl_ninja_model* model, sl_ninja_chunk_desc desc, Prepare&& prepare) {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f);
        sl_view_desc vd{};
        vd.camera.view = desc.view ? *desc.view : identity;
        vd.camera.projection = sonar::Mat44{};
        vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
        const sl_view view = sl_frame_view(f, &vd);
        prepare(f, desc);
        result = sl_ninja_draw_chunk(draw, f, view, model, &desc, &out);
        CHECK_EQ(sl_frame_submit(f), SL_OK);
        capture_ = sl_capture_take();
        REQUIRE(capture_);
    }
    Frame(sl_ninja_draw* draw, const sl_ninja_model* model, const sl_ninja_chunk_desc& desc)
        : Frame(draw, model, desc, nothing) {}
    ~Frame() { sl_capture_destroy(capture_); }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;

    const sl_capture& capture() const { return *capture_; }
    uint32_t draws() const { return capture_->draw_count; }
    const sl_capture_draw& draw(uint32_t i) const {
        REQUIRE(i < capture_->draw_count);
        return capture_->draws[i];
    }
    // Draw i's triangles, in order.
    std::vector<const sl_capture_triangle*> triangles(uint32_t i) const {
        std::vector<const sl_capture_triangle*> list;
        for (uint32_t t = 0; t < capture_->triangle_count; ++t)
            if (capture_->triangles[t].draw == i)
                list.push_back(&capture_->triangles[t]);
        return list;
    }
    // Draw i's first vertex.
    const sl_capture_vertex& vertex(uint32_t i) const {
        const auto t = triangles(i);
        REQUIRE(!t.empty());
        return t[0]->v[0];
    }

    sl_result result = SL_ERROR_INVALID_ARGUMENT;
    sl_ninja_chunk_result out{};

  private:
    sl_capture* capture_ = nullptr;
};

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

// A 2 x 2 RGBA8 texture, described to the draw as format, with info flags.
class Texture {
  public:
    explicit Texture(uint32_t format = SL_GX_TF_RGBA8, uint32_t flags = 0) {
        static const uint8_t texels[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128};
        sl_texture_desc desc{};
        desc.width = 2;
        desc.height = 2;
        desc.format = SL_TEXTURE_RGBA8;
        desc.data = texels;
        entry.texture = sl_texture_create(&desc);
        REQUIRE(entry.texture.id != 0);
        entry.info.format = format;
        entry.info.width = 2;
        entry.info.height = 2;
        entry.info.flags = flags;
    }
    ~Texture() { sl_texture_release(entry.texture); }
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    sl_ninja_draw_texture entry{};
};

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

// Every triangle of every GPU section is where its vertices' nodes' matrices put it: draw i is section i.
void check_positions(const Frame& frame, const sl_ninja_model& model, const sl_mat34* matrices) {
    REQUIRE_EQ(frame.draws(), static_cast<uint32_t>(model.sections.size()));
    for (uint32_t i = 0; i < model.sections.size(); ++i) {
        const Section& s = model.sections[i];
        const auto triangles = frame.triangles(i);
        REQUIRE_EQ(static_cast<uint32_t>(triangles.size()), s.index_count / 3);
        for (uint32_t t = 0; t < triangles.size(); ++t) {
            for (uint32_t k = 0; k < 3; ++k) {
                const Vertex& v = model.vertices[s.first_vertex + model.indices[s.first_index + 3 * t + k]];
                REQUIRE_EQ(v.joint_count, 1u);
                REQUIRE(v.joints[0] < model.nodes.size());
                float expect[3];
                transform(matrices[v.joints[0]], v.position, expect);
                for (int c = 0; c < 3; ++c)
                    CHECK_NEAR(triangles[t]->v[k].clip[c], expect[c], 1e-5f);
                CHECK_EQ(triangles[t]->v[k].clip[3], 1.0f);
            }
        }
    }
}

void check_colour(const sl_capture_vertex& v, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    CHECK_EQ(v.color[0][0], r);
    CHECK_EQ(v.color[0][1], g);
    CHECK_EQ(v.color[0][2], b);
    CHECK_EQ(v.color[0][3], a);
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

TEST_CASE("kit ninja: a CPU section draws the console's sums in eye space as a frame mesh") {
    Library lib;
    Draw draw;
    for (const bool env : {false, true}) {
        // Five nodes, each adding a fifth of its slots' positions: too many joints for the GPU.
        Built b;
        Image& im = b.image;
        uint32_t parent = 0, root = 0;
        for (uint32_t i = 0; i < 5; ++i) {
            const uint32_t node = object(im, 0x7);
            const uint32_t m = model(im);
            const uint32_t v = im.at();
            const float x = static_cast<float>(i);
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
        REQUIRE((model.sections[0].bits & strip_cpu) != 0);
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
        CHECK_EQ(f.out.cpu_vertices, 3u);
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
                CHECK_NEAR(t[0]->v[k].texcoord[0][0], 0.5f - normal[0] / 2, 1e-6f);
                CHECK_NEAR(t[0]->v[k].texcoord[0][1], 0.5f - normal[1] / 2, 1e-6f);
            } else {
                // Lit with no lights: the register times the ambient colour.
                check_colour(t[0]->v[k], 100, 50, 25, 255);
            }
        }
    }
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
