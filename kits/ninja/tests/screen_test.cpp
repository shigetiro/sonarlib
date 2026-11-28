// SPDX-License-Identifier: GPL-3.0-or-later
// The Ninja kit's screen draws on the null sink: a textured quad's view, mesh, draw and material, GX's projections
// with row 3 added to row 2, the scissor box offset, the primitives expanded, runs and views joined and closed,
// flush and end_frame, the fill rule, GX's blend, depth, alpha test and cull as core's, the draws that draw nothing,
// core's refusals, the arguments and the stats. Each expected value is worked by hand from GX's state as the kit's
// rules (ninja/screen.h) take it.
#include <sonar/dev/render.h>
#include <sonar/dev/render_capture.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/kit/ninja/screen.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>

extern "C" int sl_test_ninja_screen_c(void);
extern "C" void sl_test_ninja_screen_unknown_primitive(sl_ninja_screen* screen, sl_frame* frame,
                                                       const sl_ninja_screen_state* state,
                                                       const sl_ninja_screen_vertex vertices[4], sl_result results[2]);

namespace {

class Library {
  public:
    explicit Library(uint32_t max_views = 0) {
        sl_init_desc init{};
        init.app_name = "kit-ninja-screen-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_HASH_FRAMES | SL_RENDER_CAPTURE_FRAMES;
        desc.max_views = max_views;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// The kit's object for the logical frame of 640 x 480, and a frame being recorded.
struct Fixture {
    explicit Fixture(uint32_t max_views = 0) : library(max_views) {
        const sl_ninja_screen_desc desc{.frame_width = 640, .frame_height = 480};
        screen = sl_ninja_screen_create(&desc);
        REQUIRE(screen != nullptr);
        frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
    }
    ~Fixture() { sl_ninja_screen_destroy(screen); }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    // The frame ended, submitted and presented into r at alpha 1, the frame as recorded.
    void present(sl_resolved_frame& r) {
        sl_ninja_screen_end_frame(screen);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        frame = nullptr;
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
    }

    sl_ninja_screen_stats stats() const {
        sl_ninja_screen_stats s{};
        CHECK_EQ(sl_ninja_screen_get_stats(screen, &s), SL_OK);
        return s;
    }

    Library library;
    sl_ninja_screen* screen = nullptr;
    sl_frame* frame = nullptr;
};

// A 2 x 2 RGBA8 texture.
class Texture {
  public:
    Texture() {
        static const uint8_t texels[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128};
        sl_texture_desc desc{};
        desc.width = 2;
        desc.height = 2;
        desc.format = SL_TEXTURE_RGBA8;
        desc.data = texels;
        texture = sl_texture_create(&desc);
        REQUIRE(texture.id != 0);
    }
    ~Texture() { sl_texture_release(texture); }
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    sl_texture texture{};
};

uint64_t problems() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.problems + s.frames_invalid;
}

// C_MTXOrtho(t, b, l, r, n, f), as GXSetProjection takes it.
sl_mat44 gx_ortho(float t, float b, float l, float r, float n, float f) {
    sl_mat44 p{};
    p.m[0][0] = 2.0f / (r - l);
    p.m[0][3] = -(r + l) / (r - l);
    p.m[1][1] = 2.0f / (t - b);
    p.m[1][3] = -(t + b) / (t - b);
    p.m[2][2] = -1.0f / (f - n);
    p.m[2][3] = -f / (f - n);
    p.m[3][3] = 1.0f;
    return p;
}

// render_debug_text's state: C_MTXOrtho(0, 480, 0, 640, 0, 100), the identity position matrix, the whole frame's
// viewport and scissor, alpha blending, the depth test ALWAYS without a write (set_depth_buffer_settings_2), the alpha
// test that keeps all and no cull.
sl_ninja_screen_state base_state() {
    sl_ninja_screen_state s{};
    s.position = sl_mat34_identity();
    s.projection = gx_ortho(0.0f, 480.0f, 0.0f, 640.0f, 0.0f, 100.0f);
    s.viewport = sl_viewport{0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    s.scissor = sl_rect{0, 0, 640, 480};
    s.orthographic = 1;
    s.blend_mode = SL_GX_BM_BLEND;
    s.blend_source = SL_GX_BL_SRCALPHA;
    s.blend_destination = SL_GX_BL_INVSRCALPHA;
    s.logic_op = SL_GX_LO_CLEAR;
    s.depth_test = 1;
    s.depth_compare = SL_GX_ALWAYS;
    s.depth_write = 0;
    s.cull = SL_GX_CULL_NONE;
    s.alpha_compare[0] = SL_GX_ALWAYS;
    s.alpha_compare[1] = SL_GX_ALWAYS;
    s.alpha_op = SL_GX_AOP_AND;
    return s;
}

sl_ninja_screen_vertex vertex(float x, float y, float z = -1.0f, float u = 0.0f, float v = 0.0f, uint8_t a = 255) {
    sl_ninja_screen_vertex out{};
    out.position[0] = x;
    out.position[1] = y;
    out.position[2] = z;
    out.color[0] = 10;
    out.color[1] = 20;
    out.color[2] = 30;
    out.color[3] = a;
    out.uv[0] = u;
    out.uv[1] = v;
    return out;
}

// draw_textured_quad_at_depth's corners of (x0, y0) to (x1, y1): (x0, y0), (x0, y1), (x1, y1), (x1, y0).
struct Quad {
    sl_ninja_screen_vertex v[4];
};
Quad quad(float x0, float y0, float x1, float y1) {
    return Quad{{vertex(x0, y0, -1.0f, 0.0f, 0.0f), vertex(x0, y1, -1.0f, 0.0f, 1.0f),
                 vertex(x1, y1, -1.0f, 1.0f, 1.0f), vertex(x1, y0, -1.0f, 1.0f, 0.0f)}};
}

const sl_ninja_screen_vertex* mesh_vertices(const sl_resolved_frame& r, uint32_t mesh) {
    return static_cast<const sl_ninja_screen_vertex*>(r.frame_meshes[mesh].vertices);
}

void check_matrix(const sl_mat44& p, const float (&expected)[4][4]) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            CHECK_NEAR(p.m[row][col], expected[row][col], 1e-6f);
}

// Draws q in s as quads, checked taken.
void draw_quad(Fixture& f, const sl_ninja_screen_state& s, const Quad& q) {
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_OK);
}

} // namespace

TEST_CASE("ninja/screen.h compiles as C") { CHECK_EQ(sl_test_ninja_screen_c(), 0); }

TEST_CASE("kit ninja screen: a textured quad is a 2D view of GX's camera, its two triangles and GX_MODULATE") {
    Fixture f;
    Texture t;
    sl_ninja_screen_state s = base_state();
    s.texture = t.texture;
    s.sampler.wrap_u = SL_WRAP_CLAMP;
    s.sampler.wrap_v = SL_WRAP_CLAMP;
    s.sampler.min_filter = SL_FILTER_NEAREST;
    const Quad q = quad(100, 50, 200, 150);
    draw_quad(f, s, q);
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
    // GX's ortho with row 3, 0 0 0 1, added to row 2: depth -1/100 and 1 - 1.
    const float ortho[4][4] = {{2.0f / 640.0f, 0, 0, -1}, {0, -2.0f / 480.0f, 0, 1}, {0, 0, -0.01f, 0}, {0, 0, 0, 1}};
    check_matrix(v.camera.projection, ortho);
    CHECK_EQ(v.viewport.width, 640.0f);
    CHECK_EQ(v.viewport.height, 480.0f);
    CHECK_EQ(v.viewport.max_depth, 1.0f);
    CHECK_EQ(v.scissor.width, 640u);
    CHECK_EQ(v.scissor.height, 480u);

    REQUIRE_EQ(r.frame_mesh_count, 1u);
    const sl_mesh_desc& mesh = r.frame_meshes[0];
    CHECK_EQ(mesh.vertex_count, 6u);
    CHECK_EQ(mesh.vertex_stride, 24u);
    REQUIRE_EQ(mesh.attribute_count, 3u);
    CHECK_EQ(static_cast<int>(mesh.attributes[2].semantic), SL_VERTEX_TEXCOORD);
    CHECK_EQ(static_cast<int>(mesh.attributes[2].format), SL_VERTEX_FLOAT2);
    CHECK_EQ(mesh.attributes[2].offset, 16u);
    CHECK_EQ(static_cast<int>(mesh.primitive), SL_PRIMITIVE_TRIANGLES);
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; ++i) {
        const sl_ninja_screen_vertex& got = mesh_vertices(r, 0)[i];
        const sl_ninja_screen_vertex& want = q.v[order[i]];
        CHECK(std::memcmp(&got, &want, sizeof got) == 0);
    }

    REQUIRE_EQ(r.draw_count, 1u);
    const sl_draw_desc& d = r.draws[0].desc;
    CHECK_EQ(d.color.x, 1.0f);
    CHECK_EQ(d.color.w, 1.0f);
    CHECK_EQ(static_cast<int>(d.cls), SL_DRAW_CLASS_UNKNOWN);
    CHECK_EQ(static_cast<int>(d.anchor), SL_ANCHOR_CENTER);
    REQUIRE_EQ(d.texture_count, 1u);
    CHECK_EQ(d.textures[0].texture.id, t.texture.id);
    CHECK_EQ(static_cast<int>(d.textures[0].sampler.wrap_u), SL_WRAP_CLAMP);
    CHECK_EQ(static_cast<int>(d.textures[0].sampler.min_filter), SL_FILTER_NEAREST);

    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 1u);
    const sl_material_desc& mat = capture->draws[0].material;
    CHECK_EQ(static_cast<int>(mat.blend), SL_BLEND_CUSTOM);
    CHECK_EQ(mat.blend_equation.color_src, SL_BLEND_FACTOR_SRC_ALPHA);
    CHECK_EQ(mat.blend_equation.color_dst, SL_BLEND_FACTOR_INV_SRC_ALPHA);
    CHECK_EQ(mat.blend_equation.color_op, SL_BLEND_OP_ADD);
    CHECK_EQ(static_cast<int>(mat.cull), SL_CULL_NONE);
    CHECK_EQ(mat.flags, SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
    const sl_combiner_desc& c = capture->draws[0].combiner;
    REQUIRE_EQ(c.stage_count, 1u);
    CHECK_EQ(c.stages[0].texture, 0u);
    CHECK_EQ(c.stages[0].texcoord, 0u);
    CHECK_EQ(c.stages[0].channel, SL_COLOR0A0);
    CHECK_EQ(c.stages[0].color.b, SL_CC_TEXC);
    CHECK_EQ(c.stages[0].color.c, SL_CC_RASC);
    CHECK_EQ(c.stages[0].alpha.b, SL_CA_TEXA);
    CHECK_EQ(c.stages[0].alpha.c, SL_CA_RASA);
    CHECK_EQ(c.alpha_test, 0u);
    CHECK_EQ(c.fog, SL_FOG_NONE);
    // The capture applies the coordinates generated and the channels to its vertices. (100, 50) at z -1: x 100/320
    // - 1, y 1 - 50/240, depth 1/100, its texture coordinate as handed and its vertex color unlit.
    REQUIRE_EQ(capture->triangle_count, 2u);
    const sl_capture_vertex& first = capture->triangles[0].v[0];
    CHECK_NEAR(first.clip[0], 100.0f / 320.0f - 1.0f, 1e-6f);
    CHECK_NEAR(first.clip[1], 1.0f - 50.0f / 240.0f, 1e-6f);
    CHECK_NEAR(first.clip[2], 0.01f, 1e-6f);
    CHECK_EQ(first.color[0][0], 10);
    CHECK_EQ(first.color[0][3], 255);
    CHECK_EQ(first.texcoord[0][0], 0.0f);
    CHECK_EQ(capture->triangles[0].v[1].texcoord[0][1], 1.0f);
    sl_capture_destroy(capture);

    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.draws, 1u);
    CHECK_EQ(st.runs, 1u);
    CHECK_EQ(st.views, 1u);
    CHECK_EQ(st.vertices, 6u);
    CHECK_EQ(st.empty, 0u);
    CHECK_EQ(st.refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: no texture is GX_PASSCLR of the vertex color, unlit") {
    Fixture f;
    draw_quad(f, base_state(), quad(10, 10, 20, 20));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.draws[0].desc.texture_count, 0u);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 1u);
    const sl_combiner_desc& c = capture->draws[0].combiner;
    REQUIRE_EQ(c.stage_count, 1u);
    CHECK_EQ(c.stages[0].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(c.stages[0].color.d, SL_CC_RASC);
    CHECK_EQ(c.stages[0].color.b, SL_CC_ZERO);
    CHECK_EQ(c.stages[0].alpha.d, SL_CA_RASA);
    // The vertex color through the unlit channel, as the capture rasterizes it.
    CHECK_EQ(capture->triangles[0].v[0].color[0][0], 10);
    CHECK_EQ(capture->triangles[0].v[0].color[0][1], 20);
    CHECK_EQ(capture->triangles[0].v[0].color[0][2], 30);
    sl_capture_destroy(capture);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a perspective projection gets row 3 added to row 2, for depth 0 near to 1 far") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    // GX's perspective of near 1 and far 3: m22 -n / (f - n), m23 -f n / (f - n), row 3 0 0 -1 0, which the kit
    // does not read.
    s.orthographic = 0;
    s.projection = sl_mat44{};
    s.projection.m[0][0] = 1.5f;
    s.projection.m[0][2] = 0.25f;
    s.projection.m[1][1] = 2.0f;
    s.projection.m[1][2] = -0.125f;
    s.projection.m[2][2] = -0.5f;
    s.projection.m[2][3] = -1.5f;
    s.projection.m[3][0] = 9.0f; // ignored
    const sl_ninja_screen_vertex tri[3] = {vertex(0, 0, -1), vertex(1, 0, -3), vertex(0, 1, -2)};
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_TRIANGLES, tri, 3), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    const float expected[4][4] = {{1.5f, 0, 0.25f, 0}, {0, 2.0f, -0.125f, 0}, {0, 0, -1.5f, -1.5f}, {0, 0, -1, 0}};
    check_matrix(r.views[0].camera.projection, expected);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->triangle_count, 1u);
    const sl_capture_triangle& t = capture->triangles[0];
    CHECK_NEAR(t.v[0].clip[2] / t.v[0].clip[3], 0.0f, 1e-6f); // the near plane
    CHECK_NEAR(t.v[1].clip[2] / t.v[1].clip[3], 1.0f, 1e-6f); // the far plane
    sl_capture_destroy(capture);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the position matrix moves every vertex and the scissor box offset moves the view") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.position = sl_mat34_identity();
    s.position.m[0][3] = 10.0f;
    s.position.m[1][3] = 20.0f;
    s.viewport = sl_viewport{4.0f, 8.0f, 320.0f, 240.0f, 0.25f, 0.75f};
    s.scissor = sl_rect{4, 8, 320, 240};
    s.scissor_offset_x = 3;  // GX keeps 2
    s.scissor_offset_y = -5; // and -6
    draw_quad(f, s, quad(0, 0, 5, 5));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    const sl_view_desc& v = r.views[0];
    CHECK_EQ(v.viewport.x, 2.0f);
    CHECK_EQ(v.viewport.y, 14.0f);
    CHECK_EQ(v.viewport.width, 320.0f);
    CHECK_EQ(v.viewport.min_depth, 0.25f);
    CHECK_EQ(v.viewport.max_depth, 0.75f);
    CHECK_EQ(v.scissor.x, 2);
    CHECK_EQ(v.scissor.y, 14);
    CHECK_EQ(v.scissor.width, 320u);
    REQUIRE_EQ(r.frame_mesh_count, 1u);
    CHECK_EQ(mesh_vertices(r, 0)[0].position[0], 10.0f);
    CHECK_EQ(mesh_vertices(r, 0)[0].position[1], 20.0f);
    CHECK_EQ(mesh_vertices(r, 0)[2].position[0], 15.0f);
    CHECK_EQ(mesh_vertices(r, 0)[2].position[1], 25.0f);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: strips, fans and line strips are expanded to triangles and lines in GX's order") {
    Fixture f;
    const sl_ninja_screen_state s = base_state();
    sl_ninja_screen_vertex five[5];
    for (int i = 0; i < 5; ++i)
        five[i] = vertex(static_cast<float>(i), 0.0f);
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_TRIANGLE_STRIP, five, 5), SL_OK);
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_TRIANGLE_FAN, five, 5), SL_OK);
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_LINE_STRIP, five, 3), SL_OK);
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_LINES, five, 4), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    // The strip and the fan share a run; the lines are another, in the same view.
    REQUIRE_EQ(r.view_count, 1u);
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    REQUIRE_EQ(r.frame_meshes[0].vertex_count, 18u);
    const float triangles[18] = {0, 1, 2, 2, 1, 3, 2, 3, 4, 0, 1, 2, 0, 2, 3, 0, 3, 4};
    for (int i = 0; i < 18; ++i)
        CHECK_EQ(mesh_vertices(r, 0)[i].position[0], triangles[i]);
    CHECK_EQ(static_cast<int>(r.frame_meshes[1].primitive), SL_PRIMITIVE_LINES);
    REQUIRE_EQ(r.frame_meshes[1].vertex_count, 8u);
    const float lines[8] = {0, 1, 1, 2, 0, 1, 2, 3};
    for (int i = 0; i < 8; ++i)
        CHECK_EQ(mesh_vertices(r, 1)[i].position[0], lines[i]);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.draws, 4u);
    CHECK_EQ(st.runs, 2u);
    CHECK_EQ(st.views, 1u);
    CHECK_EQ(st.vertices, 26u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: draws of one state join a run; another material, texture or view closes it") {
    Fixture f;
    Texture a, b;
    sl_ninja_screen_state s = base_state();
    s.texture = a.texture;
    draw_quad(f, s, quad(0, 0, 1, 1));
    draw_quad(f, s, quad(1, 0, 2, 1));
    draw_quad(f, s, quad(2, 0, 3, 1)); // run 1: three quads
    s.texture = b.texture;
    draw_quad(f, s, quad(3, 0, 4, 1)); // run 2: another texture
    s.sampler.wrap_u = SL_WRAP_MIRROR;
    draw_quad(f, s, quad(4, 0, 5, 1)); // run 3: another sampler
    s.blend_mode = SL_GX_BM_NONE;
    draw_quad(f, s, quad(5, 0, 6, 1)); // run 4: another material, all four in view 1
    s.scissor = sl_rect{0, 0, 320, 240};
    draw_quad(f, s, quad(6, 0, 7, 1)); // run 5: view 2
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 2u);
    CHECK_EQ(r.views[1].scissor.width, 320u);
    REQUIRE_EQ(r.frame_mesh_count, 5u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 18u);
    REQUIRE_EQ(r.draw_count, 5u);
    CHECK_EQ(r.draws[0].view.id, 1u);
    CHECK_EQ(r.draws[3].view.id, 1u);
    CHECK_EQ(r.draws[4].view.id, 2u);
    CHECK_EQ(r.draws[0].desc.textures[0].texture.id, a.texture.id);
    CHECK_EQ(r.draws[1].desc.textures[0].texture.id, b.texture.id);
    CHECK_EQ(static_cast<int>(r.draws[2].desc.textures[0].sampler.wrap_u), SL_WRAP_MIRROR);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.draws, 7u);
    CHECK_EQ(st.runs, 5u);
    CHECK_EQ(st.views, 2u);
    CHECK_EQ(st.vertices, 42u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: flush closes the run and forgets the view, so the draw after records its own") {
    Fixture f;
    const sl_ninja_screen_state s = base_state();
    draw_quad(f, s, quad(0, 0, 1, 1));
    CHECK_EQ(sl_ninja_screen_flush(f.screen), SL_OK);
    CHECK_EQ(sl_ninja_screen_flush(f.screen), SL_OK); // none open
    draw_quad(f, s, quad(0, 0, 1, 1));
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 2u);
    CHECK_EQ(r.draw_count, 2u);
    CHECK_EQ(f.stats().views, 2u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: each frame records views of its own, and its material is kept across frames") {
    Fixture f;
    const sl_ninja_screen_state s = base_state();
    uint32_t material = 0;
    for (int i = 0; i < 3; ++i) {
        if (!f.frame) {
            f.frame = sl_frame_begin();
            REQUIRE(f.frame != nullptr);
        }
        draw_quad(f, s, quad(0, 0, 1, 1));
        sl_resolved_frame r;
        f.present(r);
        CHECK_EQ(r.view_count, 1u);
        REQUIRE_EQ(r.draw_count, 1u);
        if (i == 0)
            material = r.draws[0].desc.material.id;
        CHECK_EQ(r.draws[0].desc.material.id, material);
    }
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.views, 3u);
    CHECK_EQ(st.runs, 3u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a quad that covers the frame is a stretched fill, and nothing short of it is") {
    Fixture f;
    const sl_ninja_screen_state s = base_state();
    draw_quad(f, s, quad(0, 0, 640, 480));     // the fill: view 1
    draw_quad(f, s, quad(-50, -50, 700, 500)); // clipped to the viewport, a fill too
    draw_quad(f, s, quad(1, 0, 640, 480));     // a column short: view 2, the 2D
    const Quad left = quad(0, 0, 320, 480), right = quad(320, 0, 640, 480);
    sl_ninja_screen_vertex halves[8];
    std::memcpy(halves, left.v, sizeof left.v);
    std::memcpy(halves + 4, right.v, sizeof right.v);
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_QUADS, halves, 8), SL_OK); // eight
    sl_ninja_screen_vertex strip[4] = {vertex(0, 0), vertex(0, 480), vertex(640, 0), vertex(640, 480)};
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_TRIANGLE_STRIP, strip, 4), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 3u);
    CHECK_EQ(r.views[0].flags, 0u);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(r.views[1].flags, SL_VIEW_2D);
    CHECK_EQ(static_cast<int>(r.views[1].anchor), SL_ANCHOR_CENTER);
    CHECK_EQ(r.views[2].flags, 0u); // the strip
    REQUIRE_EQ(r.draw_count, 3u);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 12u);
    CHECK_EQ(static_cast<int>(r.draws[1].desc.anchor), SL_ANCHOR_CENTER);
    CHECK_EQ(r.frame_meshes[1].vertex_count, 18u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: GX's blend modes, depth and alpha test as core's") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.blend_mode = SL_GX_BM_NONE;
    s.depth_compare = SL_GX_LEQUAL; // set_depth_buffer_settings_1
    draw_quad(f, s, quad(0, 0, 1, 1));
    s.blend_mode = SL_GX_BM_SUBTRACT;
    s.depth_compare = SL_GX_LESS; // set_depth_buffer_settings_3: early, written, alpha keeps all
    s.depth_write = 1;
    s.early_depth = 1;
    draw_quad(f, s, quad(0, 0, 1, 1));
    s.blend_mode = SL_GX_BM_LOGIC;
    s.logic_op = SL_GX_LO_CLEAR;
    s.depth_compare = SL_GX_LEQUAL; // setup_alpha_test_render_state(ref 8)
    s.early_depth = 0;
    s.alpha_compare[0] = SL_GX_GREATER;
    s.alpha_reference[0] = 8;
    draw_quad(f, s, quad(0, 0, 1, 1));
    s.depth_test = 0;
    s.early_depth = 1;
    draw_quad(f, s, quad(0, 0, 1, 1));
    sl_resolved_frame r;
    f.present(r);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 4u);
    const sl_capture_draw* d = capture->draws;
    CHECK_EQ(static_cast<int>(d[0].material.blend), SL_BLEND_OPAQUE);
    CHECK_EQ(static_cast<int>(d[0].material.depth_compare), SL_DEPTH_LEQUAL);
    CHECK_EQ(d[0].material.flags, SL_MATERIAL_NO_DEPTH_WRITE);
    CHECK_EQ(d[0].combiner.early_depth, 0u);
    CHECK_EQ(static_cast<int>(d[1].material.blend), SL_BLEND_CUSTOM);
    CHECK_EQ(d[1].material.blend_equation.color_op, SL_BLEND_OP_SUBTRACT);
    CHECK_EQ(static_cast<int>(d[1].material.depth_compare), SL_DEPTH_LESS);
    CHECK_EQ(d[1].material.flags, 0u);
    CHECK_EQ(d[1].combiner.alpha_test, 0u);
    CHECK_EQ(d[1].combiner.early_depth, 0u); // early or late are alike without an alpha test
    CHECK_EQ(d[2].combiner.write, SL_COMBINER_WRITE_ZERO);
    CHECK_EQ(d[2].combiner.alpha_test, 1u);
    CHECK_EQ(d[2].combiner.alpha_comp[0], SL_GX_GREATER);
    CHECK_EQ(d[2].combiner.alpha_ref[0], 8u);
    CHECK_EQ(d[2].combiner.alpha_comp[1], SL_GX_ALWAYS);
    CHECK_EQ(d[3].material.flags, SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
    CHECK_EQ(d[3].combiner.early_depth, 0u); // nothing tested
    sl_capture_destroy(capture);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: GX's cull as core's for triangles, never for lines") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.cull = SL_GX_CULL_BACK;
    const sl_ninja_screen_vertex tri[3] = {vertex(0, 0), vertex(0, 10), vertex(10, 10)};
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_TRIANGLES, tri, 3), SL_OK);
    s.cull = SL_GX_CULL_ALL;
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_LINES, tri, 2), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 2u);
    CHECK_EQ(static_cast<int>(capture->draws[0].material.cull), SL_CULL_FRONT);
    CHECK_EQ(static_cast<int>(capture->draws[1].material.cull), SL_CULL_NONE);
    sl_capture_destroy(capture);
    CHECK_EQ(f.stats().empty, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: what draws nothing records nothing and closes no run") {
    Fixture f;
    const Quad q = quad(0, 0, 1, 1);
    const sl_ninja_screen_state base = base_state();
    draw_quad(f, base, q); // the open run
    sl_ninja_screen_state s = base;
    s.viewport.width = 0.0f;
    draw_quad(f, s, q);
    s = base;
    s.scissor.height = 0;
    draw_quad(f, s, q);
    s = base;
    s.cull = SL_GX_CULL_ALL;
    draw_quad(f, s, q);
    s = base;
    s.depth_compare = SL_GX_NEVER;
    draw_quad(f, s, q);
    s = base;
    s.blend_source = SL_GX_BL_ZERO; // the destination kept, and no depth written
    s.blend_destination = SL_GX_BL_ONE;
    draw_quad(f, s, q);
    s = base;
    s.blend_mode = SL_GX_BM_LOGIC;
    s.logic_op = SL_GX_LO_NOOP;
    draw_quad(f, s, q);
    draw_quad(f, base, q); // joins the open run
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 1u);
    CHECK_EQ(r.draw_count, 1u);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.empty, 6u);
    CHECK_EQ(st.draws, 2u);
    CHECK_EQ(st.runs, 1u);
    CHECK_EQ(st.vertices, 12u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a run core refuses is counted, and the draw that closed it taken") {
    Fixture f(1);
    sl_ninja_screen_state s = base_state();
    draw_quad(f, s, quad(0, 0, 1, 1));
    s.scissor.width = 320;
    draw_quad(f, s, quad(0, 0, 1, 1)); // closes run 1 into view 1
    s.scissor.width = 160;
    CHECK_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_QUADS, quad(0, 0, 1, 1).v, 4),
             SL_ERROR_BUSY); // run 2's view refused
    CHECK_EQ(sl_ninja_screen_flush(f.screen), SL_ERROR_BUSY);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 1u);
    CHECK_EQ(r.draw_count, 1u);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.draws, 3u);
    CHECK_EQ(st.runs, 1u);
    CHECK_EQ(st.refused, 2u);
}

TEST_CASE("kit ninja screen: arguments out of range are refused and nothing is taken") {
    Fixture f;
    const sl_ninja_screen_state base = base_state();
    const Quad q = quad(0, 0, 1, 1);
    sl_ninja_screen_vertex many[8] = {};
    const auto draw = [&f](const sl_ninja_screen_state* s, sl_ninja_screen_primitive primitive,
                           const sl_ninja_screen_vertex* v,
                           uint32_t count) { return sl_ninja_screen_draw(f.screen, f.frame, s, primitive, v, count); };
    CHECK_EQ(sl_ninja_screen_draw(nullptr, f.frame, &base, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_screen_draw(f.screen, nullptr, &base, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(nullptr, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_QUADS, nullptr, 4), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_screen_state s = base;
    s.struct_size = 0;
    CHECK_EQ(draw(&s, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_ERROR_INVALID_ARGUMENT);
    const auto out_of_range = [&](auto set) {
        sl_ninja_screen_state t = base;
        set(t);
        return draw(&t, SL_NINJA_SCREEN_QUADS, q.v, 4);
    };
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.orthographic = 2; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.blend_mode = 4; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.blend_source = 8; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.logic_op = 16; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.depth_compare = 8; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.early_depth = 2; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.cull = 4; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.alpha_compare[1] = 8; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.alpha_op = 4; }), SL_ERROR_INVALID_ARGUMENT);
    sl_result unknown[2] = {SL_OK, SL_OK};
    sl_test_ninja_screen_unknown_primitive(f.screen, f.frame, &base, many, unknown);
    CHECK_EQ(unknown[0], SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(unknown[1], SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_QUADS, many, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_QUADS, many, 6), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_TRIANGLES, many, 4), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_TRIANGLE_STRIP, many, 2), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_TRIANGLE_FAN, many, 2), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_LINES, many, 3), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_LINE_STRIP, many, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_LINES, many, 65536), SL_ERROR_INVALID_ARGUMENT);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.draw_count, 0u);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.draws, 0u);
    CHECK_EQ(st.empty, 0u);
}

TEST_CASE("kit ninja screen: create, a NULL screen and the stats' arguments") {
    {
        const sl_ninja_screen_desc desc{.frame_width = 640, .frame_height = 480};
        CHECK(sl_ninja_screen_create(&desc) == nullptr); // the render module is not running
    }
    Library library;
    CHECK(sl_ninja_screen_create(nullptr) == nullptr);
    sl_ninja_screen_desc unsized{};
    unsized.struct_size = 0;
    CHECK(sl_ninja_screen_create(&unsized) == nullptr);
    sl_ninja_screen_destroy(nullptr);
    sl_ninja_screen_end_frame(nullptr);
    CHECK_EQ(sl_ninja_screen_flush(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_screen_stats st{};
    st.draws = 7;
    CHECK_EQ(sl_ninja_screen_get_stats(nullptr, &st), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(st.draws, 0u);
    const sl_ninja_screen_desc desc{.frame_width = 640, .frame_height = 480};
    sl_ninja_screen* screen = sl_ninja_screen_create(&desc);
    REQUIRE(screen != nullptr);
    CHECK_EQ(sl_ninja_screen_get_stats(screen, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_screen_stats bad{};
    bad.struct_size = 0;
    CHECK_EQ(sl_ninja_screen_get_stats(screen, &bad), SL_ERROR_INVALID_ARGUMENT);
    // An open run is dropped at destroy.
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_ninja_screen_state s = base_state();
    REQUIRE_EQ(sl_ninja_screen_draw(screen, frame, &s, SL_NINJA_SCREEN_QUADS, quad(0, 0, 1, 1).v, 4), SL_OK);
    sl_ninja_screen_destroy(screen);
    CHECK_EQ(sl_frame_submit(frame), SL_OK);
}
