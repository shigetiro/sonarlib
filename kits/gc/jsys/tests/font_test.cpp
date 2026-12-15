// SPDX-License-Identifier: GPL-3.0-or-later
// JUTResFont's glyphs on J2D's kit on the null sink: a glyph's view, mesh and draw, the font's material at each output,
// the position matrix, runs and what closes one, the colors, the page's native texture, ports that draw nothing, core's
// refusals, the arguments and the stats. Each expected value is worked by hand from JUTResFont.cpp in the Animal
// Crossing decompilation and the kit's rules (jsys/font.h).
#include <sonar/dev/render.h>
#include <sonar/fmt/gx/texture.h>
#include <sonar/kit/jsys/font.h>
#include <sonar/kit/jsys/j2d.h>
#include <sonar/dev/render_capture.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

// The render module's limits a test sets: 0 keeps the default.
struct Limits {
    uint32_t views = 0, frame_meshes = 0, textures = 0, frame_mesh_bytes = 0;
};

class Library {
  public:
    explicit Library(const Limits& limits) {
        sl_init_desc init{};
        init.app_name = "kit-jsys-font-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_HASH_FRAMES | SL_RENDER_CAPTURE_FRAMES;
        desc.max_views = limits.views;
        desc.max_frame_meshes = limits.frame_meshes;
        desc.max_textures = limits.textures;
        desc.max_frame_mesh_bytes = limits.frame_mesh_bytes;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// The kit's object for the logical frame of 640 x 480 at output, a frame being recorded, and the frame's port:
// J2DOrthoGraph(0, 0, 640, 480, -1, 1)'s, the bounds 0, 0, 640 x 480, the scissor of the whole frame and the ortho of
// the box.
struct Fixture {
    explicit Fixture(const Limits& limits = Limits{}, sl_combiner_output output = SL_COMBINER_OUTPUT_RGBA8)
        : library(limits) {
        const sl_jsys_j2d_desc desc{.frame_width = 640, .frame_height = 480, .output = output};
        j2d = sl_jsys_j2d_create(&desc);
        REQUIRE(j2d != nullptr);
        frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_jsys_j2d_set_bounds(j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 480);
        sl_jsys_j2d_set_ortho(j2d, 0.0f, 0.0f, 640.0f, 480.0f, -1.0f, 1.0f);
    }
    ~Fixture() { sl_jsys_j2d_destroy(j2d); }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    // The frame submitted and presented into r at alpha 1, the frame as recorded.
    void present(sl_resolved_frame& r) {
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        frame = nullptr;
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
    }

    sl_jsys_j2d_stats stats() const {
        sl_jsys_j2d_stats s{};
        CHECK_EQ(sl_jsys_j2d_get_stats(j2d, &s), SL_OK);
        return s;
    }

    Library library;
    sl_jsys_j2d* j2d = nullptr;
    sl_frame* frame = nullptr;
};

uint64_t problems() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.problems + s.frames_invalid;
}

uint64_t overflows() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.overflows;
}

// A 64 x 64 I4 page, 2048 bytes, and a second of the same size and other texels.
uint8_t page_bytes[2][2048];

sl_gx_texture page(int which = 0) {
    for (size_t i = 0; i < sizeof page_bytes[0]; ++i)
        page_bytes[which][i] = static_cast<uint8_t>(i * 7 + static_cast<size_t>(which) * 101);
    sl_gx_texture t{};
    t.format = SL_GX_TF_I4;
    t.width = 64;
    t.height = 64;
    t.data = page_bytes[which];
    t.size = sizeof page_bytes[which];
    return t;
}

sl_jsys_glyph_vertex corner(float x, float y, float s, float t, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    sl_jsys_glyph_vertex v{};
    v.x = x;
    v.y = y;
    v.z = 0.0f;
    v.color[0] = r;
    v.color[1] = g;
    v.color[2] = b;
    v.color[3] = a;
    v.s = s;
    v.t = t;
    return v;
}

// drawChar_scale's corners of a glyph at (x0, y0) to (x1, y1) and (s0, t0) to (s1, t1) on its page: (min x, min y),
// (max x, min y), (max x, max y), (min x, max y), in one color.
struct Glyph {
    sl_jsys_glyph_vertex v[4];
};
Glyph glyph(float x0, float y0, float x1, float y1, float s0 = 0.0f, float t0 = 0.0f, float s1 = 1.0f,
            float t1 = 1.0f) {
    return Glyph{{corner(x0, y0, s0, t0, 255, 255, 255, 255), corner(x1, y0, s1, t0, 255, 255, 255, 255),
                  corner(x1, y1, s1, t1, 255, 255, 255, 255), corner(x0, y1, s0, t1, 255, 255, 255, 255)}};
}

// A J2D quad's corners of (x0, y0) to (x1, y1), black.
struct Box {
    sl_jsys_j2d_vertex v[4];
};
Box box(float x0, float y0, float x1, float y1) {
    Box b{};
    const float xy[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    for (int i = 0; i < 4; ++i) {
        b.v[i].x = xy[i][0];
        b.v[i].y = xy[i][1];
        b.v[i].color[3] = 255;
    }
    return b;
}

// A glyph's frame mesh vertex as the kit lays it out: the position, the color, then the page's coordinates.
struct GlyphVertex {
    float position[3];
    uint8_t color[4];
    float texcoord[2];
};
static_assert(sizeof(GlyphVertex) == 24, "24 bytes");

const GlyphVertex* vertices(const sl_resolved_frame& r, uint32_t mesh) {
    return static_cast<const GlyphVertex*>(r.frame_meshes[mesh].vertices);
}

const uint16_t* indices(const sl_resolved_frame& r, uint32_t mesh) {
    return static_cast<const uint16_t*>(r.frame_meshes[mesh].indices);
}

sl_mat34 identity() { return sl_mat34_identity(); }

// Draws g on p `count` times, each SL_OK.
void draw(Fixture& f, const sl_gx_texture& p, const Glyph& g, uint32_t count = 1, const sl_mat34& m = identity()) {
    for (uint32_t i = 0; i < count; ++i)
        REQUIRE_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, &p, g.v), SL_OK);
}

void check_unit(const sl_combiner_unit& u, const uint8_t (&abcd)[4]) {
    CHECK(std::memcmp(&u.a, abcd, 4) == 0);
    CHECK_EQ(u.op, SL_TEV_ADD);
    CHECK_EQ(u.bias, SL_TB_ZERO);
    CHECK_EQ(u.scale, SL_CS_SCALE_1);
    CHECK_EQ(u.clamp, 1u);
    CHECK_EQ(u.dest, SL_TEVPREV);
}

} // namespace

TEST_CASE("kit jsys font: a glyph is a 2D view, a mesh of its four corners and a draw on its page, at the flush") {
    Fixture f;
    const sl_mat34 m = identity();
    const sl_gx_texture p = page();
    const sl_jsys_glyph_vertex corners[4] = {
        corner(100, 50, 0.25f, 0.5f, 255, 0, 0, 255), corner(108, 50, 0.375f, 0.5f, 0, 255, 0, 255),
        corner(108, 62, 0.375f, 0.6875f, 0, 0, 255, 255), corner(100, 62, 0.25f, 0.6875f, 10, 20, 30, 40)};
    REQUIRE_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, &p, corners), SL_OK);
    // Held until the run closes.
    CHECK_EQ(f.stats().glyphs, 1u);
    CHECK_EQ(f.stats().runs, 0u);
    REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    CHECK_EQ(f.stats().runs, 1u);
    // A flush with no run open records nothing.
    CHECK_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    sl_resolved_frame r;
    f.present(r);

    REQUIRE_EQ(r.view_count, 1u);
    const sl_view_desc& v = r.views[0];
    CHECK_EQ(v.target, SL_TARGET_MAIN);
    CHECK_EQ(v.flags, SL_VIEW_2D);
    CHECK_EQ(static_cast<int>(v.anchor), SL_ANCHOR_CENTER);
    CHECK_EQ(v.id, 0u);
    const sl_mat34 eye = sl_mat34_identity();
    CHECK(std::memcmp(&v.camera.view, &eye, sizeof(sl_mat34)) == 0);
    // C_MTXOrtho(0, 480, 0, 640, -1, 1) with its depth moved by one, as a J2D quad's.
    const float ortho[4][4] = {{2.0f / 640.0f, 0, 0, -1}, {0, -2.0f / 480.0f, 0, 1}, {0, 0, -0.5f, 0.5f}, {0, 0, 0, 1}};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            CHECK_NEAR(v.camera.projection.m[row][col], ortho[row][col], 1e-6f);
    CHECK_EQ(v.viewport.width, 640.0f);
    CHECK_EQ(v.viewport.height, 480.0f);
    CHECK_EQ(v.scissor.width, 640u);
    CHECK_EQ(v.scissor.height, 480u);

    REQUIRE_EQ(r.frame_mesh_count, 1u);
    const sl_mesh_desc& mesh = r.frame_meshes[0];
    CHECK_EQ(mesh.vertex_count, 4u);
    CHECK_EQ(mesh.vertex_stride, 24u);
    CHECK_EQ(static_cast<int>(mesh.primitive), SL_PRIMITIVE_TRIANGLES);
    CHECK_EQ(static_cast<int>(mesh.index_format), SL_INDEX_U16);
    CHECK_EQ(mesh.index_count, 6u);
    REQUIRE_EQ(mesh.attribute_count, 3u);
    CHECK_EQ(static_cast<int>(mesh.attributes[0].semantic), SL_VERTEX_POSITION);
    CHECK_EQ(static_cast<int>(mesh.attributes[0].format), SL_VERTEX_FLOAT3);
    CHECK_EQ(mesh.attributes[0].offset, 0u);
    CHECK_EQ(static_cast<int>(mesh.attributes[1].semantic), SL_VERTEX_COLOR);
    CHECK_EQ(static_cast<int>(mesh.attributes[1].format), SL_VERTEX_UNORM8X4);
    CHECK_EQ(mesh.attributes[1].offset, 12u);
    CHECK_EQ(static_cast<int>(mesh.attributes[2].semantic), SL_VERTEX_TEXCOORD);
    CHECK_EQ(static_cast<int>(mesh.attributes[2].format), SL_VERTEX_FLOAT2);
    CHECK_EQ(mesh.attributes[2].offset, 16u);
    for (int i = 0; i < 4; ++i) {
        const GlyphVertex& got = vertices(r, 0)[i];
        CHECK_EQ(got.position[0], corners[i].x);
        CHECK_EQ(got.position[1], corners[i].y);
        CHECK_EQ(got.position[2], 0.0f);
        CHECK(std::memcmp(got.color, corners[i].color, 4) == 0);
        CHECK_EQ(got.texcoord[0], corners[i].s);
        CHECK_EQ(got.texcoord[1], corners[i].t);
    }
    const uint16_t order[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; ++i)
        CHECK_EQ(indices(r, 0)[i], order[i]);

    REQUIRE_EQ(r.draw_count, 1u);
    const sl_draw_desc& d = r.draws[0].desc;
    CHECK_EQ(r.draws[0].view.id, 1u);
    CHECK_EQ(d.mesh.id, 1u);
    CHECK_EQ(d.color.x, 1.0f);
    CHECK_EQ(d.color.y, 1.0f);
    CHECK_EQ(d.color.z, 1.0f);
    CHECK_EQ(d.color.w, 1.0f);
    CHECK_EQ(static_cast<int>(d.cls), SL_DRAW_CLASS_UNKNOWN);
    CHECK_EQ(d.flags, SL_DRAW_TEXT); // a font's glyphs
    CHECK_EQ(static_cast<int>(d.anchor), 0);
    CHECK_EQ(d.xform_count, 0u);
    REQUIRE_EQ(d.texture_count, 1u);
    CHECK(d.textures[0].texture.id != 0);
    // loadImage's texture object: clamped, linear, one level, LOD 0 to 0, no bias.
    const sl_sampler_desc& s = d.textures[0].sampler;
    CHECK_EQ(static_cast<int>(s.wrap_u), SL_WRAP_CLAMP);
    CHECK_EQ(static_cast<int>(s.wrap_v), SL_WRAP_CLAMP);
    CHECK_EQ(static_cast<int>(s.min_filter), SL_FILTER_LINEAR);
    CHECK_EQ(static_cast<int>(s.mag_filter), SL_FILTER_LINEAR);
    CHECK_EQ(static_cast<int>(s.mip_filter), SL_FILTER_NEAREST);
    CHECK_EQ(s.min_lod, 0.0f);
    CHECK_EQ(s.max_lod, 0.0f);
    CHECK_EQ(s.lod_bias, 0.0f);
    // setGX()'s colors in REG0 and REG1, and nothing else.
    REQUIRE(d.combiner_params != nullptr);
    sl_combiner_params expected{};
    for (int i = 0; i < 4; ++i)
        expected.registers[2][i] = 255;
    CHECK(std::memcmp(d.combiner_params, &expected, sizeof expected) == 0);

    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 1u);
    REQUIRE_EQ(capture->draws[0].texture_count, 1u);
    CHECK_EQ(capture->draws[0].textures[0].width, 64u);
    CHECK_EQ(capture->draws[0].textures[0].height, 64u);
    CHECK_EQ(capture->draws[0].textures[0].levels, 1u);
    CHECK(capture->draws[0].textures[0].hash != 0);
    // The triangles in clip space: the glyph's top left (100, 50) at x 100/320 - 1, y 1 - 50/240, depth 1/2.
    REQUIRE_EQ(capture->triangle_count, 2u);
    CHECK_NEAR(capture->triangles[0].v[0].clip[0], 100.0f / 320.0f - 1.0f, 1e-6f);
    CHECK_NEAR(capture->triangles[0].v[0].clip[1], 1.0f - 50.0f / 240.0f, 1e-6f);
    CHECK_NEAR(capture->triangles[0].v[0].clip[2], 0.5f, 1e-6f);
    sl_capture_destroy(capture);

    const sl_jsys_j2d_stats st = f.stats();
    CHECK_EQ(st.draws, 0u);
    CHECK_EQ(st.empty, 0u);
    CHECK_EQ(st.refused, 0u);
    CHECK_EQ(st.glyphs, 1u);
    CHECK_EQ(st.runs, 1u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: the material is setGX's two stages at each output") {
    const sl_combiner_output outputs[3] = {SL_COMBINER_OUTPUT_RGBA8, SL_COMBINER_OUTPUT_RGBA6,
                                           SL_COMBINER_OUTPUT_RGBA6_DITHER};
    for (const sl_combiner_output output : outputs) {
        Fixture f(Limits{}, output);
        const sl_gx_texture p = page();
        draw(f, p, glyph(0, 0, 8, 8));
        REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
        sl_resolved_frame r;
        f.present(r);
        sl_capture* capture = sl_capture_take();
        REQUIRE(capture != nullptr);
        REQUIRE_EQ(capture->draw_count, 1u);
        const sl_capture_draw& d = capture->draws[0];
        const sl_material_desc& mat = d.material;
        CHECK_EQ(static_cast<int>(mat.blend), SL_BLEND_CUSTOM);
        CHECK_EQ(mat.blend_equation.color_src, SL_BLEND_FACTOR_SRC_ALPHA);
        CHECK_EQ(mat.blend_equation.color_dst, SL_BLEND_FACTOR_INV_SRC_ALPHA);
        CHECK_EQ(mat.blend_equation.color_op, SL_BLEND_OP_ADD);
        CHECK_EQ(mat.blend_equation.alpha_src, SL_BLEND_FACTOR_SRC_ALPHA);
        CHECK_EQ(mat.blend_equation.alpha_dst, SL_BLEND_FACTOR_INV_SRC_ALPHA);
        CHECK_EQ(mat.blend_equation.alpha_op, SL_BLEND_OP_ADD);
        CHECK_EQ(static_cast<int>(mat.cull), SL_CULL_NONE);
        // The capture leaves SL_MATERIAL_UNLIT out, which no sink reads.
        CHECK_EQ(mat.flags, SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
        CHECK_EQ(mat.alpha_cutoff, 0.0f);
        REQUIRE(mat.combiner != nullptr);
        const sl_combiner_desc& c = d.combiner;
        CHECK_EQ(c.output, static_cast<uint8_t>(output));
        REQUIRE_EQ(c.stage_count, 2u);
        // Stage 0: C0 + (C1 - C0) * TEXC in color, A0 + (A1 - A0) * TEXA in alpha, from texture 0 at coordinates 0.
        const sl_combiner_stage& s0 = c.stages[0];
        const uint8_t color0[4] = {SL_CC_C0, SL_CC_C1, SL_CC_TEXC, SL_CC_ZERO};
        const uint8_t alpha0[4] = {SL_CA_A0, SL_CA_A1, SL_CA_TEXA, SL_CA_ZERO};
        check_unit(s0.color, color0);
        check_unit(s0.alpha, alpha0);
        CHECK_EQ(s0.texture, 0u);
        CHECK_EQ(s0.texcoord, 0u);
        CHECK_EQ(s0.channel, SL_COLOR_ZERO);
        // Stage 1: the last stage's times the rasterized color and alpha, with no texture.
        const sl_combiner_stage& s1 = c.stages[1];
        const uint8_t color1[4] = {SL_CC_ZERO, SL_CC_CPREV, SL_CC_RASC, SL_CC_ZERO};
        const uint8_t alpha1[4] = {SL_CA_ZERO, SL_CA_APREV, SL_CA_RASA, SL_CA_ZERO};
        check_unit(s1.color, color1);
        check_unit(s1.alpha, alpha1);
        CHECK_EQ(s1.texture, SL_COMBINER_NO_TEXTURE);
        CHECK_EQ(s1.channel, SL_COLOR0A0);
        for (const sl_combiner_stage* s : {&s0, &s1}) {
            CHECK_EQ(s->ras_swap, 0u);
            CHECK_EQ(s->tex_swap, 0u);
        }
        const uint8_t identity_swap[4] = {0, 1, 2, 3};
        for (const auto& table : c.swap)
            CHECK(std::memcmp(table, identity_swap, 4) == 0);
        CHECK_EQ(c.alpha_test, 0u);
        CHECK_EQ(c.fog, SL_FOG_NONE);
        CHECK_EQ(c.write, SL_COMBINER_WRITE_VALUE);
        CHECK_EQ(c.channel_count, 0u);
        CHECK_EQ(c.texgen_count, 0u);
        CHECK_EQ(c.indirect_count, 0u);
        CHECK_EQ(d.texture_count, 1u);
        sl_capture_destroy(capture);
        CHECK_EQ(problems(), 0u);
    }
}

TEST_CASE("kit jsys font: the position matrix moves every corner") {
    Fixture f;
    sl_mat34 m = identity();
    m.m[0][3] = 10.0f;
    m.m[1][3] = 20.0f;
    m.m[2][3] = 0.25f;
    const sl_gx_texture p = page();
    const Glyph g = glyph(100, 50, 108, 62);
    draw(f, p, g, 1, m);
    REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 1u);
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ(vertices(r, 0)[i].position[0], g.v[i].x + 10.0f);
        CHECK_EQ(vertices(r, 0)[i].position[1], g.v[i].y + 20.0f);
        CHECK_EQ(vertices(r, 0)[i].position[2], 0.25f);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: glyphs on one page are one run, recorded at the flush") {
    Fixture f;
    const sl_gx_texture p = page();
    const sl_mat34 m = identity();
    for (uint32_t i = 0; i < 100; ++i) {
        const float x = static_cast<float>(i % 50) * 12.0f, y = static_cast<float>(i / 50) * 16.0f;
        const Glyph g = glyph(x, y, x + 12.0f, y + 16.0f);
        REQUIRE_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, &p, g.v), SL_OK);
    }
    CHECK_EQ(f.stats().glyphs, 100u);
    CHECK_EQ(f.stats().runs, 0u);
    REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 1u);
    CHECK_EQ(r.draw_count, 1u);
    REQUIRE_EQ(r.frame_mesh_count, 1u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 400u);
    CHECK_EQ(r.frame_meshes[0].index_count, 600u);
    // The last glyph's, at its four vertices from 396.
    const uint16_t last[6] = {396, 397, 398, 396, 398, 399};
    for (int i = 0; i < 6; ++i)
        CHECK_EQ(indices(r, 0)[594 + i], last[i]);
    CHECK_EQ(vertices(r, 0)[396].position[0], 49.0f * 12.0f);
    CHECK_EQ(vertices(r, 0)[396].position[1], 16.0f);
    CHECK_EQ(f.stats().glyphs, 100u);
    CHECK_EQ(f.stats().runs, 1u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a quad between glyphs closes the run before its own view") {
    Fixture f;
    const sl_gx_texture p = page();
    const sl_mat34 m = identity();
    draw(f, p, glyph(0, 0, 8, 8), 2);
    const Box b = box(0, 0, 100, 100);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_BLEND), SL_OK);
    draw(f, p, glyph(8, 0, 16, 8));
    const sl_jsys_j2d_vertex pair[2] = {b.v[0], b.v[2]};
    REQUIRE_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 2, 0, SL_JSYS_J2D_OPAQUE), SL_OK);
    draw(f, p, glyph(16, 0, 24, 8));
    sl_jsys_j2d_end_frame(f.j2d);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 5u);
    REQUIRE_EQ(r.draw_count, 5u);
    REQUIRE_EQ(r.frame_mesh_count, 5u);
    // The run, the quad, the run, the lines, the run: each draw under its own view and on its own mesh.
    const uint32_t counts[5] = {8, 6, 4, 2, 4};
    const bool text[5] = {true, false, true, false, true};
    for (uint32_t i = 0; i < 5; ++i) {
        CHECK_EQ(r.draws[i].view.id, i + 1);
        CHECK_EQ(r.draws[i].desc.mesh.id, i + 1);
        CHECK_EQ(r.frame_meshes[i].vertex_count, counts[i]);
        CHECK_EQ(r.draws[i].desc.texture_count, text[i] ? 1u : 0u);
    }
    CHECK_EQ(vertices(r, 2)[0].position[0], 8.0f);
    CHECK_EQ(vertices(r, 4)[0].position[0], 16.0f);
    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.draws, 2u);
    CHECK_EQ(s.glyphs, 4u);
    CHECK_EQ(s.runs, 3u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a change of the port or the colors closes the run; the same values leave it open") {
    Fixture f;
    const sl_gx_texture p = page();
    const Glyph g = glyph(0, 0, 8, 8);
    const uint8_t black[4] = {0, 0, 0, 0}, white[4] = {255, 255, 255, 255};
    const uint8_t red[4] = {255, 0, 0, 255};
    draw(f, p, g);
    // The values the port and the colors already hold.
    sl_jsys_j2d_set_bounds(f.j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 480);
    sl_jsys_j2d_set_ortho(f.j2d, 0.0f, 0.0f, 640.0f, 480.0f, -1.0f, 1.0f);
    sl_jsys_font_colors(f.j2d, black, white);
    draw(f, p, g);
    CHECK_EQ(f.stats().runs, 0u);
    // Each change closes it.
    sl_jsys_j2d_set_bounds(f.j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 479);
    CHECK_EQ(f.stats().runs, 1u);
    draw(f, p, g);
    sl_jsys_j2d_set_ortho(f.j2d, 0.0f, 0.0f, 640.0f, 480.5f, -1.0f, 1.0f);
    CHECK_EQ(f.stats().runs, 2u);
    draw(f, p, g);
    sl_jsys_font_colors(f.j2d, black, red);
    CHECK_EQ(f.stats().runs, 3u);
    draw(f, p, g);
    // With nothing open, a change records nothing.
    sl_jsys_j2d_end_frame(f.j2d);
    CHECK_EQ(f.stats().runs, 4u);
    sl_jsys_j2d_set_bounds(f.j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 480);
    sl_jsys_font_colors(f.j2d, black, white);
    CHECK_EQ(f.stats().runs, 4u);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 4u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 8u);
    // Each run under the port and in the colors it was drawn under.
    CHECK_EQ(r.views[0].scissor.height, 480u);
    CHECK_EQ(r.views[1].scissor.height, 479u);
    CHECK_NEAR(r.views[1].camera.projection.m[1][1], -2.0f / 480.0f, 1e-7f);
    CHECK_NEAR(r.views[2].camera.projection.m[1][1], -2.0f / 480.5f, 1e-7f);
    CHECK_EQ(r.draws[2].desc.combiner_params->registers[2][1], 255);
    CHECK_EQ(r.draws[3].desc.combiner_params->registers[2][0], 255);
    CHECK_EQ(r.draws[3].desc.combiner_params->registers[2][1], 0);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: the colors are the next run's REG0 and REG1") {
    Fixture f;
    const sl_gx_texture p = page();
    const uint8_t black[4] = {10, 20, 30, 40}, white[4] = {200, 150, 100, 250};
    sl_jsys_font_colors(f.j2d, black, white);
    draw(f, p, glyph(0, 0, 8, 8));
    // NULLs are ignored, and close nothing.
    sl_jsys_font_colors(nullptr, black, white);
    sl_jsys_font_colors(f.j2d, nullptr, white);
    sl_jsys_font_colors(f.j2d, black, nullptr);
    CHECK_EQ(f.stats().runs, 0u);
    REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    const sl_combiner_params* params = r.draws[0].desc.combiner_params;
    REQUIRE(params != nullptr);
    sl_combiner_params expected{};
    for (int i = 0; i < 4; ++i) {
        expected.registers[1][i] = black[i];
        expected.registers[2][i] = white[i];
    }
    CHECK(std::memcmp(params, &expected, sizeof expected) == 0);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a glyph on another page, or into another frame, closes the run") {
    Fixture f;
    const sl_gx_texture a = page(0), b = page(1);
    const Glyph g = glyph(0, 0, 8, 8);
    draw(f, a, g);
    draw(f, b, g);
    // The same texels at another size are another page, as is the same pointer in another format.
    sl_gx_texture wide = a;
    wide.width = 128;
    wide.height = 32;
    draw(f, wide, g);
    sl_gx_texture i8 = a;
    i8.format = SL_GX_TF_I8;
    i8.width = 32;
    i8.height = 64;
    draw(f, i8, g);
    draw(f, a, g);
    CHECK_EQ(f.stats().runs, 4u);
    // Into the next frame, with no flush: the run's frame is no longer recorded, so core refuses it, and counts the
    // run left open past its frame's submit as a problem.
    sl_frame* first = f.frame;
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.draw_count, 4u);
    f.frame = sl_frame_begin();
    REQUIRE(f.frame != nullptr);
    REQUIRE(f.frame != first);
    draw(f, a, g);
    CHECK_EQ(f.stats().runs, 4u);
    CHECK_EQ(f.stats().refused, 1u);
    REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 4u);
    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.glyphs, 6u);
    CHECK_EQ(s.runs, 5u);
    CHECK_EQ(s.refused, 1u);
    CHECK_EQ(problems(), 1u);
}

TEST_CASE("kit jsys font: the 16385th glyph starts a second run") {
    // A full run's 65536 vertices and 98304 indices pass the default 1 MiB a frame.
    Limits limits;
    limits.frame_mesh_bytes = 4u << 20;
    Fixture f(limits);
    const sl_gx_texture p = page();
    draw(f, p, glyph(0, 0, 8, 8), 16384);
    CHECK_EQ(f.stats().runs, 0u);
    draw(f, p, glyph(8, 0, 16, 8));
    CHECK_EQ(f.stats().runs, 1u);
    sl_jsys_j2d_end_frame(f.j2d);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 65536u);
    CHECK_EQ(r.frame_meshes[0].index_count, 98304u);
    CHECK_EQ(indices(r, 0)[98303], 65535u);
    CHECK_EQ(r.frame_meshes[1].vertex_count, 4u);
    CHECK_EQ(indices(r, 1)[5], 3u);
    CHECK_EQ(vertices(r, 1)[0].position[0], 8.0f);
    CHECK_EQ(f.stats().glyphs, 16385u);
    CHECK_EQ(f.stats().runs, 2u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a page is one native texture across runs and frames") {
    Fixture f;
    const sl_gx_texture a = page(0), b = page(1);
    const sl_mat34 m = identity();
    const Glyph g = glyph(0, 0, 8, 8);
    const Box q = box(0, 0, 1, 1);
    draw(f, a, g);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, q.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    draw(f, a, g);
    draw(f, b, g);
    sl_jsys_j2d_end_frame(f.j2d);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 4u);
    const uint32_t texture = r.draws[0].desc.textures[0].texture.id;
    CHECK(texture != 0);
    CHECK_EQ(r.draws[2].desc.textures[0].texture.id, texture);
    CHECK(r.draws[3].desc.textures[0].texture.id != texture);
    f.frame = sl_frame_begin();
    REQUIRE(f.frame != nullptr);
    draw(f, a, g);
    sl_jsys_j2d_end_frame(f.j2d);
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.draws[0].desc.textures[0].texture.id, texture);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a page the kit cannot draw is refused, with nothing recorded") {
    Fixture f;
    const sl_mat34 m = identity();
    const Glyph g = glyph(0, 0, 8, 8);
    const sl_gx_texture good = page();
    std::vector<sl_gx_texture> bad;
    sl_gx_texture t = good;
    t.data = nullptr;
    bad.push_back(t);
    // The palette formats, and values past GX's formats, as C can pass them.
    for (const uint32_t format : {0x7u, 0x8u, 0x9u, 0xAu, 0xBu, 0xFu, 0x100u}) {
        t = good;
        std::memcpy(&t.format, &format, sizeof format);
        bad.push_back(t);
    }
    // Sizes out of range.
    for (const uint32_t size : {0u, 1025u}) {
        t = good;
        t.width = size;
        bad.push_back(t);
        t = good;
        t.height = size;
        bad.push_back(t);
    }
    // Fewer bytes than the size takes: a 64 x 64 I4 level is 2048, a 64 x 64 I8 level 4096.
    t = good;
    t.size = 2047;
    bad.push_back(t);
    t = good;
    t.format = SL_GX_TF_I8;
    bad.push_back(t);
    for (const sl_gx_texture& page : bad)
        CHECK_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, &page, g.v), SL_ERROR_INVALID_ARGUMENT);
    // A glyph of a run already open leaves it open.
    draw(f, good, g);
    for (const sl_gx_texture& page : bad)
        CHECK_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, &page, g.v), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(f.stats().runs, 0u);
    REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 4u);
    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.glyphs, 1u);
    CHECK_EQ(s.runs, 1u);
    CHECK_EQ(s.empty, 0u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a page the render module refuses is refused and counted") {
    // Room for the first page's texture, none for the second's.
    Limits limits;
    limits.textures = 1;
    Fixture f(limits);
    const sl_gx_texture a = page(0), b = page(1);
    const sl_mat34 m = identity();
    const Glyph g = glyph(0, 0, 8, 8);
    draw(f, a, g);
    CHECK_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, &b, g.v), SL_ERROR_BUSY);
    // The run it closed was recorded; none is open.
    CHECK_EQ(f.stats().runs, 1u);
    CHECK_EQ(f.stats().refused, 1u);
    CHECK_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.draw_count, 1u);
    CHECK_EQ(f.stats().glyphs, 1u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a port of no area, or before any ortho, draws nothing and opens no run") {
    Fixture f;
    const sl_gx_texture p = page();
    const Glyph g = glyph(0, 0, 8, 8);
    sl_jsys_j2d_set_bounds(f.j2d, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0);
    draw(f, p, g);
    sl_jsys_j2d_set_bounds(f.j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 0);
    draw(f, p, g);
    sl_jsys_j2d_set_bounds(f.j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 480);
    // An ortho whose box has no width.
    sl_jsys_j2d_set_ortho(f.j2d, 5.0f, 0.0f, 5.0f, 480.0f, -1.0f, 1.0f);
    draw(f, p, g);
    CHECK_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 0u);
    CHECK_EQ(r.draw_count, 0u);
    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.empty, 3u);
    CHECK_EQ(s.glyphs, 0u);
    CHECK_EQ(s.runs, 0u);
    CHECK_EQ(s.refused, 0u);
    // Before any ortho, on an object of its own.
    {
        const sl_jsys_j2d_desc desc{.frame_width = 640, .frame_height = 480, .output = SL_COMBINER_OUTPUT_RGBA8};
        sl_jsys_j2d* j2d = sl_jsys_j2d_create(&desc);
        REQUIRE(j2d != nullptr);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_jsys_j2d_set_bounds(j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 480);
        const sl_mat34 m = identity();
        CHECK_EQ(sl_jsys_font_glyph(j2d, frame, &m, &p, g.v), SL_OK);
        sl_jsys_j2d_end_frame(j2d);
        sl_jsys_j2d_stats before{};
        CHECK_EQ(sl_jsys_j2d_get_stats(j2d, &before), SL_OK);
        CHECK_EQ(before.empty, 1u);
        CHECK_EQ(before.runs, 0u);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
        CHECK_EQ(r.draw_count, 0u);
        sl_jsys_j2d_destroy(j2d);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys font: a frame whose views or frame meshes are full makes the flush refuse the run") {
    const sl_gx_texture p = page();
    const Glyph g = glyph(0, 0, 8, 8);
    {
        Limits limits;
        limits.views = 1;
        Fixture f(limits);
        draw(f, p, g);
        REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
        draw(f, p, g);
        CHECK_EQ(sl_jsys_j2d_flush(f.j2d), SL_ERROR_BUSY);
        // Refused once: nothing is left open.
        CHECK_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
        sl_resolved_frame r;
        f.present(r);
        CHECK_EQ(r.view_count, 1u);
        CHECK_EQ(r.frame_mesh_count, 1u);
        CHECK_EQ(r.draw_count, 1u);
        CHECK_EQ(f.stats().runs, 1u);
        CHECK_EQ(f.stats().refused, 1u);
        CHECK_EQ(overflows(), 1u);
    }
    {
        // The view stays; nothing else of the run.
        Limits limits;
        limits.frame_meshes = 1;
        Fixture f(limits);
        draw(f, p, g);
        REQUIRE_EQ(sl_jsys_j2d_flush(f.j2d), SL_OK);
        draw(f, p, g);
        CHECK_EQ(sl_jsys_j2d_flush(f.j2d), SL_ERROR_BUSY);
        sl_resolved_frame r;
        f.present(r);
        CHECK_EQ(r.view_count, 2u);
        CHECK_EQ(r.frame_mesh_count, 1u);
        CHECK_EQ(r.draw_count, 1u);
        CHECK_EQ(f.stats().runs, 1u);
        CHECK_EQ(f.stats().refused, 1u);
        CHECK_EQ(overflows(), 1u);
    }
}

TEST_CASE("kit jsys font: NULLs are invalid arguments and count nothing") {
    Fixture f;
    const sl_mat34 m = identity();
    const sl_gx_texture p = page();
    const Glyph g = glyph(0, 0, 8, 8);
    CHECK_EQ(sl_jsys_font_glyph(nullptr, f.frame, &m, &p, g.v), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_font_glyph(f.j2d, nullptr, &m, &p, g.v), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_font_glyph(f.j2d, f.frame, nullptr, &p, g.v), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, nullptr, g.v), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_font_glyph(f.j2d, f.frame, &m, &p, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_flush(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_jsys_j2d_end_frame(nullptr);
    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.glyphs, 0u);
    CHECK_EQ(s.empty, 0u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(s.runs, 0u);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.draw_count, 0u);
    CHECK_EQ(problems(), 0u);
}
