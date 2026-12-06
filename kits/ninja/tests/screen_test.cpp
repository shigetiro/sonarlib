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

#include "screen_backdrop.hpp"
#include "sl_test.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

extern "C" int sl_test_ninja_screen_c(void);
extern "C" int sl_test_ninja_screen_world_c(void);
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

TEST_CASE("ninja/screen.h compiles as C") {
    CHECK_EQ(sl_test_ninja_screen_c(), 0);
    CHECK_EQ(sl_test_ninja_screen_world_c(), 0);
}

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
    CHECK(v.id != 0); // its kind's, the first of it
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
    CHECK_EQ(static_cast<int>(d.cls), SL_DRAW_CLASS_HUD);
    CHECK_EQ(d.flags, SL_DRAW_SMOOTH_2D);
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
    CHECK_EQ(st.views_over, 0u);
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

TEST_CASE("kit ninja screen: the state's TEV mode: GX_DECAL keeps the vertex alpha, GX_PASSCLR reads no texture") {
    // As draw_screen_quad draws the frame's copy back over it: GX_DECAL of an RGB565 copy, whose alpha is 1, is the
    // copy's color at the vertex alpha. Another mode is another material, which closes the run.
    Fixture f;
    Texture t;
    sl_ninja_screen_state s = base_state();
    s.texture = t.texture;
    s.tev_mode = SL_NINJA_TEV_DECAL;
    draw_quad(f, s, quad(0, 0, 10, 10));
    s.tev_mode = SL_NINJA_TEV_PASSCLR;
    draw_quad(f, s, quad(0, 0, 10, 10));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 2u);
    CHECK_EQ(r.draws[0].desc.texture_count, 1u);
    CHECK_EQ(r.draws[1].desc.texture_count, 0u);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 2u);
    const sl_combiner_desc& decal = capture->draws[0].combiner;
    REQUIRE_EQ(decal.stage_count, 1u);
    CHECK_EQ(decal.stages[0].texture, 0u);
    CHECK_EQ(decal.stages[0].color.a, SL_CC_RASC);
    CHECK_EQ(decal.stages[0].color.b, SL_CC_TEXC);
    CHECK_EQ(decal.stages[0].color.c, SL_CC_TEXA);
    CHECK_EQ(decal.stages[0].color.d, SL_CC_ZERO);
    CHECK_EQ(decal.stages[0].alpha.b, SL_CA_ZERO);
    CHECK_EQ(decal.stages[0].alpha.d, SL_CA_RASA);
    const sl_combiner_desc& passclr = capture->draws[1].combiner;
    REQUIRE_EQ(passclr.stage_count, 1u);
    CHECK_EQ(passclr.stages[0].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(passclr.stages[0].color.d, SL_CC_RASC);
    CHECK_EQ(passclr.stages[0].alpha.d, SL_CA_RASA);
    sl_capture_destroy(capture);
    CHECK_EQ(f.stats().runs, 2u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a state sized before the TEV mode is GX_MODULATE, whatever follows it") {
    Fixture f;
    Texture t;
    sl_ninja_screen_state s = base_state();
    s.texture = t.texture;
    s.struct_size = offsetof(sl_ninja_screen_state, tev_mode);
    s.tev_mode = SL_NINJA_TEV_PASSCLR + 1; // past the struct the caller knows: not read
    draw_quad(f, s, quad(0, 0, 10, 10));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.draws[0].desc.texture_count, 1u);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 1u);
    CHECK_EQ(capture->draws[0].combiner.stages[0].color.b, SL_CC_TEXC);
    CHECK_EQ(capture->draws[0].combiner.stages[0].color.c, SL_CC_RASC);
    sl_capture_destroy(capture);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: GX's swap reads stage 0's colors through their tables, in a material of its own") {
    // As set_tev_swap_channels(3, 3, 3, 3) sets it: both the rasterized color and the sample read alpha in every
    // channel. Unswapped, the same state draws as before; the swap is a material of its own, which closes the run.
    Fixture f;
    Texture t;
    sl_ninja_screen_state s = base_state();
    s.texture = t.texture;
    draw_quad(f, s, quad(0, 0, 10, 10));
    s.swapped = 1;
    const uint8_t alpha[4] = {3, 3, 3, 3}, green[4] = {1, 1, 1, 3};
    std::memcpy(s.ras_swap, alpha, sizeof alpha);
    std::memcpy(s.texture_swap, green, sizeof green);
    draw_quad(f, s, quad(20, 0, 30, 10));
    // Unswapped again, the swaps are not read: a table past 3 draws as the first.
    sl_ninja_screen_state unswapped = s;
    unswapped.swapped = 0;
    unswapped.ras_swap[0] = 9;
    draw_quad(f, unswapped, quad(40, 0, 50, 10));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 3u);
    CHECK(r.draws[0].desc.material.id != r.draws[1].desc.material.id);
    CHECK_EQ(r.draws[2].desc.material.id, r.draws[0].desc.material.id);

    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 3u);
    const sl_combiner_desc& plain = capture->draws[0].combiner;
    CHECK_EQ(plain.stages[0].ras_swap, 0u);
    CHECK_EQ(plain.stages[0].tex_swap, 0u);
    const sl_combiner_desc& c = capture->draws[1].combiner;
    REQUIRE_EQ(c.stage_count, 1u);
    CHECK_EQ(c.stages[0].color.b, SL_CC_TEXC); // still GX_MODULATE
    CHECK_EQ(c.stages[0].color.c, SL_CC_RASC);
    const uint8_t ras = c.stages[0].ras_swap, tex = c.stages[0].tex_swap;
    REQUIRE(ras < 4);
    REQUIRE(tex < 4);
    CHECK(std::memcmp(c.swap[ras], alpha, sizeof alpha) == 0);
    CHECK(std::memcmp(c.swap[tex], green, sizeof green) == 0);
    sl_capture_destroy(capture);

    // A caller built before the swap fields reads as unswapped: the state's size ends before them.
    sl_ninja_screen_state old = s;
    old.struct_size = static_cast<uint32_t>(offsetof(sl_ninja_screen_state, swapped));
    f.frame = sl_frame_begin();
    REQUIRE(f.frame != nullptr);
    draw_quad(f, old, quad(40, 0, 50, 10));
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 1u);
    CHECK_EQ(capture->draws[0].combiner.stages[0].ras_swap, 0u);
    CHECK_EQ(capture->draws[0].combiner.stages[0].tex_swap, 0u);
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

TEST_CASE("kit ninja screen: an anchor places the game's 2D view against its edge, its draws HUD") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    draw_quad(f, s, quad(10, 10, 100, 40)); // view 1: centered
    s.anchor = SL_ANCHOR_LEFT | SL_ANCHOR_TOP;
    draw_quad(f, s, quad(10, 10, 100, 40)); // view 2: TWindowSimpleStatus's corner
    s.anchor = SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM;
    draw_quad(f, s, quad(500, 400, 630, 470)); // view 3: TWindowActionPalette's
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 3u);
    const int anchors[3] = {SL_ANCHOR_CENTER, SL_ANCHOR_LEFT | SL_ANCHOR_TOP, SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM};
    REQUIRE_EQ(r.draw_count, 3u);
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(r.views[i].flags, SL_VIEW_2D);
        CHECK_EQ(static_cast<int>(r.views[i].anchor), anchors[i]);
        CHECK_EQ(static_cast<int>(r.draws[i].desc.cls), SL_DRAW_CLASS_HUD);
        CHECK_EQ(static_cast<int>(r.draws[i].desc.anchor), SL_ANCHOR_CENTER); // a 2D view's draws are its own
    }
    // Views of three kinds, each the first of its kind.
    CHECK(r.views[0].id != r.views[1].id);
    CHECK(r.views[1].id != r.views[2].id);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the state's UI scale and offset go to its 2D view, which they split from the rest") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.anchor = SL_ANCHOR_LEFT | SL_ANCHOR_TOP;
    draw_quad(f, s, quad(10, 10, 100, 40)); // view 1: the display's rule
    s.ui_scale = 100;
    s.ui_offset_x = -3;
    s.ui_offset_y = 12;
    draw_quad(f, s, quad(10, 50, 100, 80)); // view 2: a menu at its own size, moved under the HUD
    s.anchor = SL_ANCHOR_STRETCH;
    draw_quad(f, s, quad(0, 0, 640, 70)); // view 3: stretched, which takes no scale
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 3u);
    CHECK_EQ(r.views[0].ui_scale, 0u);
    CHECK_EQ(r.views[0].ui_offset_x, 0);
    CHECK_EQ(r.views[0].ui_offset_y, 0);
    CHECK_EQ(r.views[1].ui_scale, 100u);
    CHECK_EQ(r.views[1].ui_offset_x, -3);
    CHECK_EQ(r.views[1].ui_offset_y, 12);
    CHECK_EQ(static_cast<int>(r.views[1].anchor), SL_ANCHOR_LEFT | SL_ANCHOR_TOP);
    CHECK_EQ(r.views[2].ui_scale, 0u);
    CHECK_EQ(r.views[2].ui_offset_y, 0);
    // Views of one kind, in order.
    CHECK(r.views[0].id != r.views[1].id);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a stretch mark stretches what covers part of the frame, as a fill") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.anchor = SL_ANCHOR_STRETCH;
    draw_quad(f, s, quad(0, 0, 640, 70)); // TCineCtrl's top bar
    draw_quad(f, s, quad(0, 410, 640, 480));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    CHECK_EQ(r.views[0].flags, 0u);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), SL_ANCHOR_STRETCH);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 12u);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.cls), SL_DRAW_CLASS_UNKNOWN);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the fill rule wins over the marks") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.anchor = SL_ANCHOR_RIGHT;
    s.kind = SL_NINJA_SCREEN_OVER_SCENE;
    draw_quad(f, s, quad(0, 0, 640, 480));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    CHECK_EQ(r.views[0].flags, 0u);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), SL_ANCHOR_STRETCH);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: over the scene is a stretched view, its draws anchored by the mark") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.kind = SL_NINJA_SCREEN_OVER_SCENE;
    draw_quad(f, s, quad(300, 200, 340, 240)); // a flare where the scene's projection puts it
    s.anchor = SL_ANCHOR_RIGHT | SL_ANCHOR_TOP;
    draw_quad(f, s, quad(560, 10, 630, 80)); // another run of the same view
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    CHECK_EQ(r.views[0].flags, SL_VIEW_OVER_SCENE);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), SL_ANCHOR_STRETCH);
    REQUIRE_EQ(r.draw_count, 2u);
    CHECK_EQ(r.draws[0].view.id, r.draws[1].view.id);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), SL_ANCHOR_CENTER);
    CHECK_EQ(static_cast<int>(r.draws[1].desc.anchor), SL_ANCHOR_RIGHT | SL_ANCHOR_TOP);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.cls), SL_DRAW_CLASS_UNKNOWN);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.runs, 2u);
    CHECK_EQ(st.views, 1u);
    CHECK_EQ(problems(), 0u);
}

namespace {

// The least and greatest x and y of a mesh's vertices first to first + count.
struct Box {
    float x0, y0, x1, y1;
};
Box box_of(const sl_ninja_screen_vertex* v, uint32_t first, uint32_t count) {
    Box b{v[first].position[0], v[first].position[1], v[first].position[0], v[first].position[1]};
    for (uint32_t i = first; i < first + count; ++i) {
        b.x0 = std::min(b.x0, v[i].position[0]);
        b.y0 = std::min(b.y0, v[i].position[1]);
        b.x1 = std::max(b.x1, v[i].position[0]);
        b.y1 = std::max(b.y1, v[i].position[1]);
    }
    return b;
}

void check_box(const Box& b, float x0, float y0, float x1, float y1) {
    CHECK_NEAR(b.x0, x0, 1e-3f);
    CHECK_NEAR(b.y0, y0, 1e-3f);
    CHECK_NEAR(b.x1, x1, 1e-3f);
    CHECK_NEAR(b.y1, y1, 1e-3f);
}

} // namespace

TEST_CASE("kit ninja screen: the 2D at a point of the scene is a stretched 2D view, scaled about the point") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.kind = SL_NINJA_SCREEN_IN_SCENE;
    s.anchor = SL_ANCHOR_RIGHT; // not read
    s.point[0] = 400.0f;        // a speaker's head, as GXProject gave it
    s.point[1] = 120.0f;
    draw_quad(f, s, quad(380, 60, 460, 110)); // the display's rule: 100 on the null sink, the game's vertices
    s.ui_scale = 50;
    draw_quad(f, s, quad(380, 60, 460, 110)); // half its distance from the head on each side
    s.ui_scale = 100;
    draw_quad(f, s, quad(380, 60, 460, 110));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    CHECK_EQ(r.views[0].flags, SL_VIEW_2D);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(r.views[0].ui_scale, 0u);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), SL_ANCHOR_CENTER);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.cls), SL_DRAW_CLASS_HUD);
    REQUIRE_EQ(r.frame_meshes[0].vertex_count, 18u);
    const sl_ninja_screen_vertex* v = mesh_vertices(r, 0);
    check_box(box_of(v, 0, 6), 380, 60, 460, 110);
    check_box(box_of(v, 6, 6), 390, 90, 430, 115);
    // At 100 the vertices are the game's, bit for bit.
    for (uint32_t i = 0; i < 6; ++i)
        CHECK(std::memcmp(v[12 + i].position, v[i].position, sizeof v[i].position) == 0);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the point of the scene is held within the display, and is the middle where not finite") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.kind = SL_NINJA_SCREEN_IN_SCENE;
    s.ui_scale = 50;
    s.point[0] = -200.0f; // past the left edge and the bottom: held at the bottom left corner
    s.point[1] = 700.0f;
    draw_quad(f, s, quad(100, 100, 200, 200));
    s.point[0] = std::numeric_limits<float>::quiet_NaN();
    s.point[1] = std::numeric_limits<float>::infinity();
    draw_quad(f, s, quad(300, 200, 340, 240));
    // The point in the frame's pixels through a viewport of the right half: its middle is the frame's (480, 240).
    s.viewport = sl_viewport{320.0f, 0.0f, 320.0f, 480.0f, 0.0f, 1.0f};
    s.point[0] = 480.0f;
    s.point[1] = 240.0f;
    draw_quad(f, s, quad(300, 200, 340, 240));
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    REQUIRE_EQ(r.frame_meshes[0].vertex_count, 12u);
    const sl_ninja_screen_vertex* v = mesh_vertices(r, 0);
    check_box(box_of(v, 0, 6), 50, 290, 100, 340);
    check_box(box_of(v, 6, 6), 310, 220, 330, 240);
    // The projection's middle is the viewport's: the logical (320, 240) of the projection.
    check_box(box_of(mesh_vertices(r, 1), 0, 6), 310, 220, 330, 240);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the 2D at a point of the scene in a perspective scales on the screen at each depth") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.kind = SL_NINJA_SCREEN_IN_SCENE;
    s.ui_scale = 50;
    s.orthographic = 0;
    // GX's frustum: x = m00 x + m02 z and y = m11 y + m12 z over w = -z.
    s.projection = sl_mat44{};
    s.projection.m[0][0] = 1.5f;
    s.projection.m[0][2] = 0.25f;
    s.projection.m[1][1] = 2.0f;
    s.projection.m[1][2] = -0.5f;
    s.projection.m[2][2] = -0.01f;
    s.projection.m[2][3] = -1.0f;
    s.point[0] = 160.0f; // clip x -0.5 and y 0.5
    s.point[1] = 120.0f;
    sl_ninja_screen_vertex q[4] = {vertex(-2, -1, -4), vertex(-2, 3, -4), vertex(1, 3, -8), vertex(1, -1, -8)};
    REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_QUADS, q, 4), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 1u);
    const sl_ninja_screen_vertex* v = mesh_vertices(r, 0);
    const auto ndc = [&](const float p[3], int axis) {
        const float m = axis == 0 ? 1.5f : 2.0f, z = axis == 0 ? 0.25f : -0.5f;
        return (m * p[axis] + z * p[2]) / -p[2];
    };
    // Each corner stands half its distance from the point on the screen, its depth kept.
    const int corner[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; ++i) {
        const float* was = q[corner[i]].position;
        CHECK_EQ(v[i].position[2], was[2]);
        CHECK_NEAR(ndc(v[i].position, 0), 0.5f * ndc(was, 0) + 0.5f * -0.5f, 1e-5f);
        CHECK_NEAR(ndc(v[i].position, 1), 0.5f * ndc(was, 1) + 0.5f * 0.5f, 1e-5f);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the edges' kind is the game's 2D with SL_VIEW_EDGES, of a view kind of its own") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    draw_quad(f, s, quad(300, 200, 340, 240)); // view 1: the automatic kind's
    s.kind = SL_NINJA_SCREEN_EDGES;
    draw_quad(f, s, quad(396, 32, 640, 34)); // view 2: a rule to the right edge
    s.anchor = SL_ANCHOR_STRETCH;
    draw_quad(f, s, quad(0, 0, 640, 64)); // view 3: a bar, stretched without the flag
    s.anchor = 0;
    draw_quad(f, s, quad(0, 0, 640, 480)); // a fill: view 3's, which is the fills' too
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 3u);
    CHECK_EQ(r.views[0].flags, SL_VIEW_2D);
    CHECK_EQ(r.views[1].flags, SL_VIEW_2D | SL_VIEW_EDGES);
    CHECK_EQ(static_cast<int>(r.views[1].anchor), SL_ANCHOR_CENTER);
    CHECK_EQ(r.views[2].flags, 0u);
    CHECK_EQ(static_cast<int>(r.views[2].anchor), SL_ANCHOR_STRETCH);
    REQUIRE_EQ(r.draw_count, 4u);
    CHECK_EQ(r.draws[3].view.id, r.draws[2].view.id);
    CHECK_EQ(static_cast<int>(r.draws[1].desc.anchor), SL_ANCHOR_CENTER); // anchored 0, as a 2D view's draws are
    CHECK_EQ(static_cast<int>(r.draws[1].desc.cls), SL_DRAW_CLASS_HUD);
    CHECK_EQ(static_cast<int>(r.draws[2].desc.anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(static_cast<int>(r.draws[3].desc.anchor), SL_ANCHOR_STRETCH);
    // The edges' view is a kind of its own: the first of it, its id apart from the automatic kind's first.
    CHECK(r.views[1].id != 0);
    CHECK(r.views[1].id != r.views[0].id);
    CHECK_EQ(f.stats().views_over, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a backdrop is a stretched 2D view at the frame's height, its draws HUD, never a fill") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.anchor = SL_ANCHOR_LEFT; // not read
    s.ui_scale = 80;           // nor this
    const uint8_t kinds[6] = {SL_NINJA_SCREEN_BACKDROP,           SL_NINJA_SCREEN_BACKDROP_REPEATED,
                              SL_NINJA_SCREEN_BACKDROP_MIRRORED,  SL_NINJA_SCREEN_BACKDROP_HELD,
                              SL_NINJA_SCREEN_BACKDROP_FEATHERED, SL_NINJA_SCREEN_BACKDROP_BLENDED};
    for (const uint8_t kind : kinds) {
        s.kind = kind;
        draw_quad(f, s, quad(0, 0, 640, 480)); // the whole frame, which a fill would be: no added columns, no copies
    }
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    CHECK_EQ(r.views[0].flags, SL_VIEW_2D);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(r.views[0].ui_scale, 0u);
    CHECK_EQ(r.views[0].ui_offset_x, 0);
    REQUIRE_EQ(r.draw_count, 1u); // the kinds' draws join one run
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), SL_ANCHOR_CENTER);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.cls), SL_DRAW_CLASS_HUD);
    REQUIRE_EQ(r.frame_meshes[0].vertex_count, 36u);
    const sl_ninja_screen_vertex* v = mesh_vertices(r, 0);
    for (uint32_t k = 0; k < 6; ++k)
        check_box(box_of(v, 6 * k, 6), 0, 0, 640, 480);
    CHECK_EQ(problems(), 0u);
}

namespace {

using sonar::ninja::Backdrop;
using sonar::ninja::Reach;

// The base state's projection and viewport, of the frame 640 wide, on a display that shows reach of its width.
Backdrop backdrop(uint32_t kind, double reach) {
    const sl_ninja_screen_state s = base_state();
    return sonar::ninja::backdrop_of(kind, true, s.projection, s.viewport, 640, reach);
}

// q's two triangles as the kit expands them, 0-1-2 and 0-2-3, into out.
void triangles(const Quad& q, sl_ninja_screen_vertex out[6]) {
    static constexpr int corner[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; ++i)
        out[i] = q.v[corner[i]];
}

double turn(const sl_ninja_screen_vertex* t) {
    return (double{t[1].position[0]} - t[0].position[0]) * (double{t[2].position[1]} - t[0].position[1]) -
           (double{t[1].position[1]} - t[0].position[1]) * (double{t[2].position[0]} - t[0].position[0]);
}

} // namespace

TEST_CASE("kit ninja screen: a backdrop's reach is the display's columns in the frame's, through its projection") {
    // 1.5 frames wide: the display shows the frame's columns -160 to 800, eye x 1 a column from 0.
    Backdrop b = backdrop(SL_NINJA_SCREEN_BACKDROP_REPEATED, 1.5);
    CHECK(b.reach == Reach::repeated);
    CHECK_EQ(b.width, 640.0);
    CHECK_NEAR(b.low, -160.0, 1e-6);
    CHECK_NEAR(b.high, 800.0, 1e-6);
    // The projection is float: 2 / 640 a column to a few parts in 1e8.
    double column = 0.0;
    const float at[3] = {100.0f, 20.0f, -1.0f};
    REQUIRE(sonar::ninja::backdrop_column(b, at, column));
    CHECK_NEAR(column, 100.0, 1e-5);
    CHECK_NEAR(sonar::ninja::backdrop_eye_x(b, at, -160.0), -160.0f, 1e-3f);
    CHECK(backdrop(SL_NINJA_SCREEN_BACKDROP_MIRRORED, 1.5).reach == Reach::mirrored);
    CHECK(backdrop(SL_NINJA_SCREEN_BACKDROP_HELD, 1.5).reach == Reach::held);
    // None for the plain kind, a display no wider than the frame, or a projection that puts no x on the screen.
    CHECK(backdrop(SL_NINJA_SCREEN_BACKDROP, 1.5).reach == Reach::as_drawn);
    CHECK(backdrop(SL_NINJA_SCREEN_BACKDROP_HELD, 1.0).reach == Reach::as_drawn);
    const sl_ninja_screen_state s = base_state();
    sl_mat44 flat = s.projection;
    flat.m[0][0] = 0.0f;
    CHECK(sonar::ninja::backdrop_of(SL_NINJA_SCREEN_BACKDROP_HELD, true, flat, s.viewport, 640, 1.5).reach ==
          Reach::as_drawn);
    // The frame's projection, 640 eye columns, over a viewport of the right half: eye x 0 at column 320, half a
    // column each; the widened clip x of the viewport reaches columns 240 to 720.
    const sl_mat44 half = gx_ortho(0.0f, 480.0f, 0.0f, 640.0f, 0.0f, 100.0f);
    const sl_viewport right{320.0f, 0.0f, 320.0f, 480.0f, 0.0f, 1.0f};
    b = sonar::ninja::backdrop_of(SL_NINJA_SCREEN_BACKDROP_REPEATED, true, half, right, 640, 1.5);
    CHECK(b.reach == Reach::repeated);
    const float origin[3] = {0.0f, 0.0f, -1.0f}, two[3] = {2.0f, 0.0f, -1.0f};
    REQUIRE(sonar::ninja::backdrop_column(b, origin, column));
    CHECK_NEAR(column, 320.0, 1e-5);
    REQUIRE(sonar::ninja::backdrop_column(b, two, column));
    CHECK_NEAR(column, 321.0, 1e-5);
    CHECK_NEAR(b.low, 240.0, 1e-5);
    CHECK_NEAR(b.high, 720.0, 1e-5);
}

namespace {

// A perspective as GX reads its six values: x m[0][0] x + m[0][2] z over -z, so at depth -100 the frame's 640
// columns are eye x -100 to 100, 3.2 columns each, and at -200 -200 to 200.
sl_mat44 gx_perspective() {
    sl_mat44 p{};
    p.m[0][0] = 1.0f;
    p.m[1][1] = 0.75f;
    p.m[2][2] = -1.0f;
    p.m[2][3] = -1.0f;
    p.m[3][2] = -1.0f;
    return p;
}

// q at depth z.
Quad at_depth(Quad q, float z) {
    for (sl_ninja_screen_vertex& v : q.v)
        v.position[2] = z;
    return q;
}

} // namespace

TEST_CASE("kit ninja screen: a backdrop drawn through a perspective fills the display's columns at its own depth") {
    const sl_ninja_screen_state s = base_state();
    const sl_mat44 p = gx_perspective();
    // Behind the eye there is no column.
    Backdrop b = sonar::ninja::backdrop_of(SL_NINJA_SCREEN_BACKDROP_REPEATED, false, p, s.viewport, 640, 1.5);
    REQUIRE(b.reach == Reach::repeated);
    double column = 0.0;
    const float behind[3] = {0.0f, 0.0f, 1.0f}, near_edge[3] = {-100.0f, 0.0f, -100.0f};
    CHECK(!sonar::ninja::backdrop_column(b, behind, column));
    REQUIRE(sonar::ninja::backdrop_column(b, near_edge, column));
    CHECK_NEAR(column, 0.0, 1e-9);
    // The frame's width at -100, and at -200, each copied a frame's width over at its own depth.
    sl_ninja_screen_vertex in[12];
    triangles(at_depth(quad(-100, 0, 100, 100), -100.0f), in);
    triangles(at_depth(quad(-200, 0, 200, 100), -200.0f), in + 6);
    sl_ninja_screen_vertex out[64];
    REQUIRE_EQ(sonar::ninja::backdrop_bound(b, false, 12), 24u);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 12, out), 24u);
    check_box(box_of(out, 0, 6), -300, 0, -100, 100);
    check_box(box_of(out, 6, 6), -600, 0, -200, 100);
    check_box(box_of(out, 12, 6), 100, 0, 300, 100);
    check_box(box_of(out, 18, 6), 200, 0, 600, 100);
    for (int i = 0; i < 24; ++i)
        CHECK_EQ(out[i].position[2], in[i % 12].position[2]);
    // Held: the plate at -100 swept to the display's sides, columns -160 and 800, eye x -150 and 150, half a column
    // in of its 640 columns of u 0 to 1.
    b = sonar::ninja::backdrop_of(SL_NINJA_SCREEN_BACKDROP_HELD, false, p, s.viewport, 640, 1.5);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 12u);
    check_box(box_of(out, 0, 6), -150, 0, -100, 100);
    check_box(box_of(out, 6, 6), 100, 0, 150, 100);
    for (int i = 0; i < 6; ++i) {
        CHECK_NEAR(out[i].uv[0], 0.5f / 640.0f, 1e-6f);
        CHECK_NEAR(out[6 + i].uv[0], 1.0f - 0.5f / 640.0f, 1e-6f);
    }
    CHECK((turn(out) > 0.0) == (turn(in) > 0.0));
    CHECK((turn(out + 6) > 0.0) == (turn(in) > 0.0));
}

TEST_CASE("kit ninja screen: a repeated backdrop is drawn again at each frame's width over, where the display shows") {
    sl_ninja_screen_vertex in[6];
    triangles(quad(0, 0, 640, 480), in);
    sl_ninja_screen_vertex out[64];
    // 1.5 frames wide: one copy each side.
    Backdrop b = backdrop(SL_NINJA_SCREEN_BACKDROP_REPEATED, 1.5);
    REQUIRE_EQ(sonar::ninja::backdrop_bound(b, false, 6), 12u);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 12u);
    check_box(box_of(out, 0, 6), -640, 0, 0, 480);
    check_box(box_of(out, 6, 6), 640, 0, 1280, 480);
    for (int i = 0; i < 6; ++i) {
        CHECK(std::memcmp(out[i].uv, in[i].uv, sizeof in[i].uv) == 0);
        CHECK(std::memcmp(out[i].color, in[i].color, sizeof in[i].color) == 0);
        CHECK_EQ(out[i].position[1], in[i].position[1]);
        CHECK_EQ(out[i].position[2], in[i].position[2]);
    }
    // 3.5 frames wide, columns -800 to 1440: two each side, of which a quad of the left half shows in three; at
    // -1280 to -960 it is past the display's side.
    b = backdrop(SL_NINJA_SCREEN_BACKDROP_REPEATED, 3.5);
    REQUIRE_EQ(sonar::ninja::backdrop_bound(b, false, 6), 24u);
    triangles(quad(0, 0, 320, 480), in);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 18u);
    check_box(box_of(out, 0, 6), -640, 0, -320, 480);
    check_box(box_of(out, 6, 6), 640, 0, 960, 480);
    check_box(box_of(out, 12, 6), 1280, 0, 1600, 480);
    // Lines are copied as they are: at 1880 a line from column 600 is past the display's side.
    const sl_ninja_screen_vertex line[2] = {vertex(600, 10), vertex(640, 10)};
    REQUIRE_EQ(sonar::ninja::backdrop_bound(b, true, 2), 8u);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, true, line, 2, out), 6u);
    const float expected[6] = {-680.0f, -640.0f, -40.0f, 0.0f, 1240.0f, 1280.0f};
    for (int i = 0; i < 6; ++i)
        CHECK_NEAR(out[i].position[0], expected[i], 1e-3f); // through the float projection's scale
}

TEST_CASE("kit ninja screen: a mirrored backdrop is mirrored about each of the frame's sides, its winding kept") {
    sl_ninja_screen_vertex in[6];
    triangles(quad(0, 0, 320, 480), in);
    sl_ninja_screen_vertex out[64];
    const Backdrop b = backdrop(SL_NINJA_SCREEN_BACKDROP_MIRRORED, 3.5);
    REQUIRE_EQ(sonar::ninja::backdrop_bound(b, false, 6), 24u);
    // Copy -1 mirrored about column 0, copy 1 about 640, copy 2 that about 1280; copy -2 is past the side.
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 18u);
    check_box(box_of(out, 0, 6), -320, 0, 0, 480);
    check_box(box_of(out, 6, 6), 960, 0, 1280, 480);
    check_box(box_of(out, 12, 6), 1280, 0, 1600, 480);
    for (int t = 0; t < 3; ++t) {
        CHECK((turn(out + 6 * t) > 0.0) == (turn(in) > 0.0));
        CHECK((turn(out + 6 * t + 3) > 0.0) == (turn(in + 3) > 0.0));
    }
    // A mirrored vertex keeps its coordinate: the frame's left edge, u 0, is at the mirror's right edge.
    for (int i = 0; i < 6; ++i)
        CHECK_EQ(out[i].uv[0], out[i].position[0] == 0.0f ? 0.0f : 1.0f);
    // The even copy is moved, not mirrored: the vertices in the order handed.
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ(out[12 + i].position[0], in[i].position[0] + 1280.0f);
        CHECK_EQ(out[12 + i].uv[0], in[i].uv[0]);
    }
}

TEST_CASE("kit ninja screen: a held backdrop sweeps its edges on the frame's sides out to the display's") {
    sl_ninja_screen_vertex out[64];
    const Backdrop b = backdrop(SL_NINJA_SCREEN_BACKDROP_HELD, 1.5);
    REQUIRE_EQ(sonar::ninja::backdrop_bound(b, false, 6), 36u);
    REQUIRE_EQ(sonar::ninja::backdrop_bound(b, true, 6), 0u);
    // A logo's tile at the left side, 256 columns of u 0 to 1: its left edge swept to column -160, read half a
    // column in.
    sl_ninja_screen_vertex in[6];
    triangles(quad(0, 0, 256, 256), in);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 6u);
    check_box(box_of(out, 0, 6), -160, 0, 0, 256);
    for (int i = 0; i < 6; ++i) {
        CHECK_NEAR(out[i].uv[0], 0.5f / 256.0f, 1e-7f);
        CHECK(out[i].uv[1] == 0.0f || out[i].uv[1] == 1.0f);
        CHECK(std::memcmp(out[i].color, in[0].color, sizeof in[0].color) == 0);
    }
    CHECK((turn(out) > 0.0) == (turn(in) > 0.0));
    CHECK((turn(out + 3) > 0.0) == (turn(in) > 0.0));
    // A plate of columns 0 to 639, as the console's flat polygon: both edges, the right within a column of the side.
    triangles(quad(0, 0, 639, 479), in);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 12u);
    check_box(box_of(out, 0, 12), -160, 0, 800, 479);
    // A tile in the middle, and lines, add nothing.
    triangles(quad(256, 0, 512, 256), in);
    CHECK_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 0u);
    const sl_ninja_screen_vertex line[2] = {vertex(0, 10), vertex(0, 20)};
    CHECK_EQ(sonar::ninja::backdrop_extend(b, true, line, 2, out), 0u);
    // A draw past the frame's side sweeps from its own leftmost column.
    triangles(quad(-8, 0, 100, 100), in);
    REQUIRE_EQ(sonar::ninja::backdrop_extend(b, false, in, 6, out), 6u);
    check_box(box_of(out, 0, 6), -160, 0, -8, 100);
}

TEST_CASE("kit ninja screen: feathered and blended backdrops mirror across wings with smooth cosine falloff") {
    sl_ninja_screen_vertex in[6];
    Quad q = quad(0, 0, 640, 480);
    for (sl_ninja_screen_vertex& v : q.v) {
        v.color[0] = 200;
        v.color[1] = 160;
        v.color[2] = 120;
        v.color[3] = 240;
    }
    triangles(q, in);

    // 2.0 frames wide: columns -320 to 960 (320-column wings, beyond the 200-column cosine fade width).
    const Backdrop feathered = backdrop(SL_NINJA_SCREEN_BACKDROP_FEATHERED, 2.0);
    REQUIRE(feathered.reach == Reach::feathered);
    const uint32_t fbound = sonar::ninja::backdrop_bound(feathered, false, 6);
    REQUIRE(fbound > 0u);
    sl_ninja_screen_vertex fout[1024];
    REQUIRE(fbound <= 1024u);
    const uint32_t fcount = sonar::ninja::backdrop_extend(feathered, false, in, 6, fout);
    REQUIRE(fcount > 0u);
    REQUIRE(fcount <= fbound);
    CHECK_EQ(fcount % 3u, 0u);
    // Feathered omits primitives past the 200-column fade region; vertices at seams keep exact alpha and RGB, and
    // outer vertices at 200 columns fade to alpha 0 while keeping RGB unchanged.
    bool saw_seam = false, saw_outer = false;
    for (uint32_t i = 0; i < fcount; i += 3) {
        CHECK((turn(fout + i) > 0.0) == (turn(in) > 0.0));
        for (uint32_t j = 0; j < 3; ++j) {
            const sl_ninja_screen_vertex& v = fout[i + j];
            CHECK(v.position[0] >= -200.1f);
            CHECK(v.position[0] <= 840.1f);
            CHECK_EQ(v.color[0], 200);
            CHECK_EQ(v.color[1], 160);
            CHECK_EQ(v.color[2], 120);
            if (v.position[0] > -0.1f && v.position[0] < 0.1f) {
                CHECK_EQ(v.color[3], 240);
                saw_seam = true;
            }
            if (v.position[0] < -199.9f || v.position[0] > 839.9f) {
                CHECK_EQ(v.color[3], 0);
                saw_outer = true;
            }
        }
    }
    CHECK(saw_seam);
    CHECK(saw_outer);

    // Blended keeps alpha untouched and vignettes RGB smoothly to 0, covering past the fade region to the display edge.
    const Backdrop blended = backdrop(SL_NINJA_SCREEN_BACKDROP_BLENDED, 2.0);
    REQUIRE(blended.reach == Reach::blended);
    const uint32_t bbound = sonar::ninja::backdrop_bound(blended, false, 6);
    REQUIRE(bbound <= 1024u);
    const uint32_t bcount = sonar::ninja::backdrop_extend(blended, false, in, 6, fout);
    REQUIRE(bcount > 0u);
    REQUIRE(bcount <= bbound);
    bool saw_dark_outer = false;
    for (uint32_t i = 0; i < bcount; ++i) {
        const sl_ninja_screen_vertex& v = fout[i];
        CHECK_EQ(v.color[3], 240);
        if (v.position[0] > -0.1f && v.position[0] < 0.1f) {
            CHECK_EQ(v.color[0], 200);
            CHECK_EQ(v.color[1], 160);
            CHECK_EQ(v.color[2], 120);
        }
        if (v.position[0] < -200.1f || v.position[0] > 840.1f) {
            CHECK_EQ(v.color[0], 0);
            CHECK_EQ(v.color[1], 0);
            CHECK_EQ(v.color[2], 0);
            saw_dark_outer = true;
        }
    }
    CHECK(saw_dark_outer);
}

TEST_CASE("kit ninja screen: a text mark gives its draws SL_DRAW_TEXT, in runs of their own") {
    Fixture f;
    sl_ninja_screen_state s = base_state();
    s.text = 1;
    draw_quad(f, s, quad(0, 0, 8, 12));
    draw_quad(f, s, quad(8, 0, 16, 12)); // the same run
    s.text = 0;
    draw_quad(f, s, quad(16, 0, 24, 12)); // a window's frame: a run of its own, in the same view
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    REQUIRE_EQ(r.draw_count, 2u);
    CHECK_EQ(r.draws[0].desc.flags, SL_DRAW_SMOOTH_2D | SL_DRAW_TEXT);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 12u);
    CHECK_EQ(r.draws[1].desc.flags, SL_DRAW_SMOOTH_2D);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a run pairs with the last frame's that drew the same, while smooth motion is on") {
    Fixture f;
    Texture t;
    REQUIRE_EQ(sl_render_set_smooth_motion(1), SL_OK);
    sl_ninja_screen_state plain = base_state();
    sl_ninja_screen_state textured = base_state();
    textured.texture = t.texture;
    // Each frame: a quad that moves and fades, a textured one between, and the first's like again, a run of its own
    // with the same signature; in the third frame the second quad's coordinates scroll.
    const auto record = [&](int frame_no) {
        const float x = 10.0f * static_cast<float>(frame_no);
        Quad moving = quad(100 + x, 50, 200 + x, 150);
        for (sl_ninja_screen_vertex& v : moving.v)
            v.color[3] = static_cast<uint8_t>(255 - 50 * frame_no);
        draw_quad(f, plain, moving);
        Quad scrolled = quad(300, 50, 400, 150);
        if (frame_no == 2)
            for (sl_ninja_screen_vertex& v : scrolled.v)
                v.uv[0] += 0.25f;
        draw_quad(f, textured, scrolled);
        draw_quad(f, plain, quad(500, 50, 600, 150));
    };
    sl_snap_cause snaps[3][3] = {};
    for (int frame_no = 0; frame_no < 3; ++frame_no) {
        if (frame_no != 0) {
            f.frame = sl_frame_begin();
            REQUIRE(f.frame != nullptr);
        }
        record(frame_no);
        sl_ninja_screen_end_frame(f.screen);
        REQUIRE_EQ(sl_frame_submit(f.frame), SL_OK);
        f.frame = nullptr;
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(0.5f, &r), SL_OK);
        REQUIRE_EQ(r.frame_mesh_count, 3u);
        for (uint32_t i = 0; i < 3; ++i) {
            snaps[frame_no][i] = static_cast<sl_snap_cause>(r.frame_mesh_snaps[i]);
            CHECK_EQ(r.draws[i].desc.flags, SL_DRAW_SMOOTH_2D);
        }
        if (frame_no == 1) {
            // The moving quad blends from where the last frame drew it, its colors with it.
            REQUIRE_EQ(r.previous_frame_meshes[0].vertex_count, 6u);
            const auto* before = static_cast<const sl_ninja_screen_vertex*>(r.previous_frame_meshes[0].vertices);
            CHECK_EQ(before[0].position[0], 100.0f);
            CHECK_EQ(mesh_vertices(r, 0)[0].position[0], 110.0f);
            CHECK_EQ(before[0].color[3], 255);
            CHECK_EQ(mesh_vertices(r, 0)[0].color[3], 205);
        }
    }
    for (uint32_t i = 0; i < 3; ++i)
        CHECK(snaps[0][i] != SL_SNAP_NONE); // the first frame has none before it
    for (uint32_t i = 0; i < 3; ++i)
        CHECK_EQ(static_cast<int>(snaps[1][i]), SL_SNAP_NONE); // the two alike told apart by their order
    CHECK_EQ(static_cast<int>(snaps[2][0]), SL_SNAP_NONE);
    CHECK_EQ(static_cast<int>(snaps[2][1]), SL_SNAP_UNMATCHED); // its coordinates scrolled
    CHECK_EQ(static_cast<int>(snaps[2][2]), SL_SNAP_NONE);

    // Off, a run pairs with nothing and shows as recorded.
    REQUIRE_EQ(sl_render_set_smooth_motion(0), SL_OK);
    f.frame = sl_frame_begin();
    REQUIRE(f.frame != nullptr);
    record(2);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 3u);
    for (uint32_t i = 0; i < 3; ++i)
        CHECK_EQ(static_cast<int>(r.frame_mesh_snaps[i]), SL_SNAP_UNMATCHED);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: unordered draws are a run that pairs with none, while smooth motion is on") {
    Fixture f;
    REQUIRE_EQ(sl_render_set_smooth_motion(1), SL_OK);
    sl_ninja_screen_state sprites = base_state(), plain = base_state();
    sprites.unordered = 1;
    // Each frame: a list of two sprites alike that the game rebuilt in another order, then a quad of the same
    // signature unmarked. Quad 0 of the second frame is not the first frame's quad 0. Inside an owner, whose count
    // would give a run of the id 0 the same id each frame, the runs recorded before it ends.
    const auto record = [&](int frame_no) {
        const float a = frame_no == 0 ? 100.0f : 400.0f, b = frame_no == 0 ? 400.0f : 105.0f;
        sl_owner_begin(f.frame, 0x51);
        draw_quad(f, sprites, quad(a, 50, a + 20, 70));
        draw_quad(f, sprites, quad(b, 50, b + 20, 70));
        draw_quad(f, plain, quad(500, 50, 520, 70));
        REQUIRE_EQ(sl_ninja_screen_flush(f.screen), SL_OK);
        sl_owner_end(f.frame);
    };
    for (int frame_no = 0; frame_no < 2; ++frame_no) {
        if (frame_no != 0) {
            f.frame = sl_frame_begin();
            REQUIRE(f.frame != nullptr);
        }
        record(frame_no);
        sl_ninja_screen_end_frame(f.screen);
        REQUIRE_EQ(sl_frame_submit(f.frame), SL_OK);
        f.frame = nullptr;
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(0.5f, &r), SL_OK);
        // The mark closes the run: the sprites' run, then the quad's.
        REQUIRE_EQ(r.frame_mesh_count, 2u);
        CHECK_EQ(r.frame_meshes[0].vertex_count, 12u);
        // The sprites' run is not marked SL_DRAW_SMOOTH_2D, so core pairs it by no place either.
        CHECK_EQ(r.draws[0].desc.flags, 0u);
        CHECK_EQ(r.draws[1].desc.flags, SL_DRAW_SMOOTH_2D);
        if (frame_no == 1) {
            // The sprites show as recorded, blended with none, though they lie where the last frame's did; the
            // unmarked quad pairs by its signature.
            CHECK_EQ(static_cast<int>(r.frame_mesh_snaps[0]), SL_SNAP_UNMATCHED);
            CHECK_EQ(r.previous_frame_meshes[0].vertex_count, 0u);
            CHECK_EQ(mesh_vertices(r, 0)[0].position[0], 400.0f);
            CHECK_EQ(static_cast<int>(r.frame_mesh_snaps[1]), SL_SNAP_NONE);
        }
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a view's id is its kind's order, the same from frame to frame") {
    Fixture f;
    sl_ninja_screen_state centered = base_state(), corner = base_state();
    corner.anchor = SL_ANCHOR_LEFT | SL_ANCHOR_TOP;
    // Frame 1: centered, corner, centered. Frame 2: the corner first, a centered view dropped.
    draw_quad(f, centered, quad(0, 0, 1, 1));
    draw_quad(f, corner, quad(0, 0, 1, 1));
    draw_quad(f, centered, quad(0, 0, 1, 1));
    sl_resolved_frame r1;
    f.present(r1);
    REQUIRE_EQ(r1.view_count, 3u);
    const uint64_t first = r1.views[0].id, second = r1.views[2].id, left = r1.views[1].id;
    CHECK(first != 0);
    CHECK(second != 0);
    CHECK(first != second);
    CHECK(left != first);
    CHECK(left != second);
    f.frame = sl_frame_begin();
    REQUIRE(f.frame != nullptr);
    draw_quad(f, corner, quad(0, 0, 1, 1));
    draw_quad(f, centered, quad(0, 0, 1, 1));
    sl_resolved_frame r2;
    f.present(r2);
    REQUIRE_EQ(r2.view_count, 2u);
    CHECK_EQ(r2.views[0].id, left);
    CHECK_EQ(r2.views[1].id, first);
    CHECK_EQ(f.stats().views_over, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: past 16 kinds of view in a frame a view has the id 0, counted") {
    Fixture f(32); // room for 18 views
    // Nine anchors of the game's 2D, each with GX's orthographic projection and with a perspective one: 18 kinds.
    const uint8_t columns[3] = {SL_ANCHOR_CENTER, SL_ANCHOR_LEFT, SL_ANCHOR_RIGHT};
    const uint8_t rows[3] = {0, SL_ANCHOR_TOP, SL_ANCHOR_BOTTOM};
    for (int perspective = 0; perspective < 2; ++perspective)
        for (const uint8_t column : columns)
            for (const uint8_t row : rows) {
                sl_ninja_screen_state s = base_state();
                if (perspective) {
                    s.orthographic = 0;
                    s.projection = sl_mat44{};
                    s.projection.m[0][0] = 1.5f;
                    s.projection.m[1][1] = 2.0f;
                    s.projection.m[2][2] = -0.5f;
                    s.projection.m[2][3] = -1.5f;
                }
                s.anchor = static_cast<uint8_t>(column | row);
                const sl_ninja_screen_vertex tri[3] = {vertex(0, 0, -2), vertex(1, 0, -2), vertex(0, 1, -2)};
                REQUIRE_EQ(sl_ninja_screen_draw(f.screen, f.frame, &s, SL_NINJA_SCREEN_TRIANGLES, tri, 3), SL_OK);
            }
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 18u);
    for (uint32_t i = 0; i < 16; ++i) {
        CHECK(r.views[i].id != 0);
        for (uint32_t j = 0; j < i; ++j)
            CHECK(r.views[i].id != r.views[j].id);
    }
    CHECK_EQ(r.views[16].id, 0u);
    CHECK_EQ(r.views[17].id, 0u);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.views, 18u);
    CHECK_EQ(st.views_over, 2u);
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
    // A strip or fan of fewer than three vertices and a line strip of one make no primitive on GX.
    CHECK_EQ(sl_ninja_screen_draw(f.screen, f.frame, &base, SL_NINJA_SCREEN_TRIANGLE_STRIP, q.v, 2), SL_OK);
    CHECK_EQ(sl_ninja_screen_draw(f.screen, f.frame, &base, SL_NINJA_SCREEN_TRIANGLE_FAN, q.v, 1), SL_OK);
    CHECK_EQ(sl_ninja_screen_draw(f.screen, f.frame, &base, SL_NINJA_SCREEN_LINE_STRIP, q.v, 1), SL_OK);
    draw_quad(f, base, q); // joins the open run
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 1u);
    CHECK_EQ(r.draw_count, 1u);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.empty, 9u);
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
    // The marks: a column past SL_ANCHOR_STRETCH, a bit of no row, both rows; a kind and a text mark past theirs.
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.anchor = 4; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.anchor = 0x40; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.anchor = SL_ANCHOR_TOP | SL_ANCHOR_BOTTOM; }),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.ui_scale = 49; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.ui_scale = 151; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.kind = 10; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.text = 2; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.swapped = 2; }), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.swapped = 1, t.ras_swap[2] = 4; }),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.swapped = 1, t.texture_swap[3] = 4; }),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out_of_range([](sl_ninja_screen_state& t) { t.tev_mode = SL_NINJA_TEV_PASSCLR + 1; }),
             SL_ERROR_INVALID_ARGUMENT);
    sl_result unknown[2] = {SL_OK, SL_OK};
    sl_test_ninja_screen_unknown_primitive(f.screen, f.frame, &base, many, unknown);
    CHECK_EQ(unknown[0], SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(unknown[1], SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_QUADS, many, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_QUADS, many, 6), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_TRIANGLES, many, 4), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draw(&base, SL_NINJA_SCREEN_LINES, many, 3), SL_ERROR_INVALID_ARGUMENT);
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

namespace {

// A scene view of the frame, as a port records one: the main target, the view matrix v, any projection, the whole
// frame, and its id.
sl_view scene_view(sl_frame* frame, const sl_mat34& v, uint64_t id = 0x5ce4e) {
    sl_view_desc d{};
    d.target = SL_TARGET_MAIN;
    d.camera.view = v;
    d.camera.projection = sl_mat44_identity();
    d.camera.projection.m[3][2] = -1.0f;
    d.camera.projection.m[3][3] = 0.0f;
    d.viewport = sl_viewport{0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    d.scissor = sl_rect{0, 0, 640, 480};
    d.id = id;
    const sl_view view = sl_frame_view(frame, &d);
    REQUIRE(view.id != 0);
    return view;
}

// GX's perspective of near 1 and far 3, a square frustum of 90 degrees: m22 -n / (f - n), m23 -f n / (f - n).
sl_ninja_screen_state perspective_state() {
    sl_ninja_screen_state s = base_state();
    s.orthographic = 0;
    s.projection = sl_mat44{};
    s.projection.m[0][0] = 1.0f;
    s.projection.m[1][1] = 1.0f;
    s.projection.m[2][2] = -0.5f;
    s.projection.m[2][3] = -1.5f;
    s.depth_compare = SL_GX_LEQUAL;
    return s;
}

sl_ninja_screen_world world_of(const sl_mat34* view, uint64_t id, uint32_t line_width = 0,
                               sl_draw_class cls = SL_DRAW_CLASS_EFFECT) {
    sl_ninja_screen_world w{};
    w.view = view;
    w.id = id;
    w.line_width = line_width;
    w.cls = cls;
    return w;
}

// The draw of the frame that draws frame mesh `mesh` (its index).
const sl_draw_desc* draw_of_mesh(const sl_resolved_frame& r, uint32_t mesh, sl_view* view = nullptr) {
    for (uint32_t i = 0; i < r.draw_count; ++i)
        if (r.draws[i].desc.mesh.id == mesh + 1) {
            if (view)
                *view = r.draws[i].view;
            return &r.draws[i].desc;
        }
    return nullptr;
}

} // namespace

TEST_CASE("kit ninja screen: the game's 3D is a frame mesh of its id in the scene's view, in the view's world") {
    Fixture f;
    draw_quad(f, base_state(), quad(0, 0, 10, 10)); // the open run, 2D before the 3D
    // The port flushes before it records the scene's view; the world draw records into it.
    REQUIRE_EQ(sl_ninja_screen_flush(f.screen), SL_OK);
    // The view matrix: a quarter turn about y and a move; the position matrix that view times a move of (1, 2, 3):
    // R (1, 2, 3) = (3, 2, -1), plus the view's (2, 3, -5).
    const sl_mat34 v = {{{0, 0, 1, 2}, {0, 1, 0, 3}, {-1, 0, 0, -5}}};
    const sl_view scene = scene_view(f.frame, v);
    sl_ninja_screen_state s = perspective_state();
    s.position = sl_mat34{{{0, 0, 1, 5}, {0, 1, 0, 5}, {-1, 0, 0, -6}}};
    const sl_ninja_screen_vertex strip[4] = {vertex(0, 0, -2, 0, 0), vertex(1, 0, -2, 1, 0), vertex(0, 1, -2, 0, 1),
                                             vertex(1, 1, -2, 1, 1)};
    const sl_ninja_screen_world w = world_of(&v, 0xabc);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_TRIANGLE_STRIP, strip, 4),
               SL_OK);
    draw_quad(f, base_state(), quad(0, 0, 10, 10)); // 2D after, in a view of its own after the scene's
    sl_resolved_frame r;
    f.present(r);

    REQUIRE_EQ(r.view_count, 3u);
    CHECK_EQ(r.views[0].flags, SL_VIEW_2D);
    CHECK_EQ(r.views[1].id, uint64_t{0x5ce4e});
    CHECK_EQ(r.views[2].flags, SL_VIEW_2D);
    REQUIRE_EQ(r.frame_mesh_count, 3u);
    const sl_mesh_desc& mesh = r.frame_meshes[1];
    CHECK_EQ(mesh.vertex_count, 6u);
    CHECK_EQ(mesh.vertex_stride, 24u);
    CHECK_EQ(mesh.attribute_count, 3u);
    CHECK_EQ(static_cast<int>(mesh.primitive), SL_PRIMITIVE_TRIANGLES);
    // The strip's triangles 0 1 2 and 2 1 3, each vertex moved by (1, 2, 3) into the view's world.
    const int order[6] = {0, 1, 2, 2, 1, 3};
    for (int i = 0; i < 6; ++i) {
        const sl_ninja_screen_vertex& got = mesh_vertices(r, 1)[i];
        const sl_ninja_screen_vertex& want = strip[order[i]];
        CHECK_NEAR(got.position[0], want.position[0] + 1.0f, 1e-5f);
        CHECK_NEAR(got.position[1], want.position[1] + 2.0f, 1e-5f);
        CHECK_NEAR(got.position[2], want.position[2] + 3.0f, 1e-5f);
        CHECK(std::memcmp(got.color, want.color, sizeof got.color) == 0);
        CHECK_EQ(got.uv[0], want.uv[0]);
        CHECK_EQ(got.uv[1], want.uv[1]);
    }
    sl_view drawn{};
    const sl_draw_desc* d = draw_of_mesh(r, 1, &drawn);
    REQUIRE(d != nullptr);
    CHECK_EQ(drawn.id, 2u); // the resolved frame's second view, the scene's
    CHECK_EQ(static_cast<int>(d->cls), SL_DRAW_CLASS_EFFECT);
    CHECK_EQ(d->color.x, 1.0f);
    CHECK_EQ(d->texture_count, 0u);
    CHECK_EQ(d->xform_count, 0u);

    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.draws, 3u);
    CHECK_EQ(st.runs, 3u);
    CHECK_EQ(st.views, 2u); // the two 2D views; the scene's is the port's
    CHECK_EQ(st.vertices, 18u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the game's 3D under its view's own matrix is as handed, and its id pairs it") {
    Library library;
    const sl_ninja_screen_desc desc{.frame_width = 640, .frame_height = 480};
    sl_ninja_screen* screen = sl_ninja_screen_create(&desc);
    REQUIRE(screen != nullptr);
    const sl_mat34 v = {{{0.6f, 0, 0.8f, 2}, {0, 1, 0, 3}, {-0.8f, 0, 0.6f, -5}}};
    sl_ninja_screen_state s = perspective_state();
    s.position = v;
    Texture t;
    s.texture = t.texture;
    sl_ninja_screen_vertex fan[4] = {vertex(0.1f, 0.2f, -2), vertex(1, 0, -2), vertex(1, 1, -2), vertex(0, 1, -2)};
    // Three frames: the same id twice, then another.
    const uint64_t ids[3] = {7, 7, 8};
    sl_snap_cause snaps[3] = {};
    uint32_t previous[3] = {};
    for (int frame_no = 0; frame_no < 3; ++frame_no) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view scene = scene_view(frame, v);
        const sl_ninja_screen_world w = world_of(&v, ids[frame_no]);
        fan[0].position[0] = 0.1f * static_cast<float>(frame_no + 1);
        REQUIRE_EQ(sl_ninja_screen_draw_world(screen, frame, scene, &w, &s, SL_NINJA_SCREEN_TRIANGLE_FAN, fan, 4),
                   SL_OK);
        sl_ninja_screen_end_frame(screen);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(0.5f, &r), SL_OK);
        REQUIRE_EQ(r.frame_mesh_count, 1u);
        snaps[frame_no] = static_cast<sl_snap_cause>(r.frame_mesh_snaps[0]);
        previous[frame_no] = r.previous_frame_meshes[0].vertex_count;
        // The fan's triangles 0 1 2 and 0 2 3, exactly as handed.
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int i = 0; i < 6; ++i)
            CHECK(std::memcmp(mesh_vertices(r, 0)[i].position, fan[order[i]].position, sizeof fan[0].position) == 0);
        REQUIRE_EQ(r.draw_count, 1u);
        REQUIRE_EQ(r.draws[0].desc.texture_count, 1u);
        CHECK_EQ(r.draws[0].desc.textures[0].texture.id, t.texture.id);
    }
    CHECK_EQ(previous[1], 6u); // the same id: blends from the last frame's
    CHECK_EQ(static_cast<int>(snaps[1]), SL_SNAP_NONE);
    CHECK_EQ(previous[2], 0u); // another: unmatched
    CHECK_EQ(static_cast<int>(snaps[2]), SL_SNAP_UNMATCHED);
    sl_ninja_screen_destroy(screen);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a draw over the scene in its eye space is in the scene's world, shown by its camera") {
    Fixture f;
    REQUIRE_EQ(sl_render_set_smooth_motion(1), SL_OK);
    // The scene's camera turned a quarter about y, R (x, y, z) = (-z, y, x), and moved by (5, -2, 3); a tick later
    // moved by 2 more along x.
    const sl_mat34 v1 = {{{0, 0, -1, 5}, {0, 1, 0, -2}, {1, 0, 0, 3}}};
    const sl_mat34 v2 = {{{0, 0, -1, 7}, {0, 1, 0, -2}, {1, 0, 0, 3}}};
    sl_ninja_screen_state sprite = perspective_state(), glare = perspective_state();
    sprite.kind = glare.kind = SL_NINJA_SCREEN_OVER_SCENE;
    sprite.unordered = 1;
    // The sprite's corners in the eye's space, as the game projected them from the world with the tick's camera.
    sprite.position = glare.position = sl_mat34{{{1, 0, 0, 10}, {0, 1, 0, 20}, {0, 0, 1, -30}}};
    // Tick 1: the scene and a glare at its place on the screen. Tick 2: the scene, the sprite placed by the tick's
    // camera, new, and the glare.
    (void)scene_view(f.frame, v1);
    draw_quad(f, glare, quad(1, 2, 3, 4));
    sl_resolved_frame r1;
    f.present(r1);
    REQUIRE_EQ(r1.view_count, 2u);
    const uint64_t glare_id = r1.views[1].id; // the resolved frame's views are the presenter's, until the next present
    f.frame = sl_frame_begin();
    REQUIRE(f.frame != nullptr);
    (void)scene_view(f.frame, v2);
    sprite.scene_view = &v2;
    draw_quad(f, sprite, quad(1, 2, 3, 4));
    draw_quad(f, glare, quad(1, 2, 3, 4));
    // A scene view matrix with no inverse is refused.
    const sl_mat34 flat = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0, 0}}};
    sl_ninja_screen_state refused = sprite;
    refused.scene_view = &flat;
    const Quad q = quad(1, 2, 3, 4);
    CHECK_EQ(sl_ninja_screen_draw(f.screen, f.frame, &refused, SL_NINJA_SCREEN_QUADS, q.v, 4),
             SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_screen_end_frame(f.screen);
    REQUIRE_EQ(sl_frame_submit(f.frame), SL_OK);
    f.frame = nullptr;
    sl_resolved_frame r;
    REQUIRE_EQ(sl_render_present_resolved(0.5f, &r), SL_OK);

    REQUIRE_EQ(r.view_count, 3u);
    CHECK_EQ(r.views[1].flags, SL_VIEW_OVER_SCENE);
    CHECK_EQ(r.views[2].flags, SL_VIEW_OVER_SCENE);
    // The sprite's view is of another kind than the glare's, whose id pairs with tick 1's.
    CHECK(r.views[1].id != r.views[2].id);
    CHECK_EQ(r.views[2].id, glare_id);
    // Its corners in the scene's world: the camera's inverse times the position matrix times each, so the tick's
    // camera puts them where the game did. (1, 2, -1) is (11, 22, -31) in the eye, (-34, 24, -4) in the world.
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    CHECK_NEAR(mesh_vertices(r, 0)[0].position[0], -34.0f, 1e-4f);
    CHECK_NEAR(mesh_vertices(r, 0)[0].position[1], 24.0f, 1e-4f);
    CHECK_NEAR(mesh_vertices(r, 0)[0].position[2], -4.0f, 1e-4f);
    for (uint32_t i = 0; i < r.frame_meshes[0].vertex_count; ++i) {
        const float* w = mesh_vertices(r, 0)[i].position;
        const float* e = mesh_vertices(r, 1)[i].position; // the glare's, the same corners in the eye
        for (int k = 0; k < 3; ++k)
            CHECK_NEAR(v2.m[k][0] * w[0] + v2.m[k][1] * w[1] + v2.m[k][2] * w[2] + v2.m[k][3], e[k], 1e-4f);
    }
    // Halfway between the ticks the scene shows its camera blended, and the sprite's view, new, shows the same: the
    // sprite stays where the world shows it. The glare's view keeps the identity.
    CHECK_NEAR(r.views[0].camera.view.m[0][3], 6.0f, 1e-4f);
    CHECK(std::memcmp(&r.views[1].camera.view, &r.views[0].camera.view, sizeof(sl_mat34)) == 0);
    const sl_mat34 identity = sl_mat34_identity();
    CHECK(std::memcmp(&r.views[2].camera.view, &identity, sizeof identity) == 0);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a wide line is two triangles across its longer axis, half its width on each side") {
    Fixture f;
    const sl_view scene = scene_view(f.frame, sl_mat34_identity());
    // render_debug_text's ortho of the 640 x 480 frame, where a pixel is a unit: a width of 12 sixths is 2 pixels.
    sl_ninja_screen_state s = base_state();
    const sl_ninja_screen_vertex wide[2] = {vertex(100, 100), vertex(200, 110)}; // wider than tall: up and down
    const sl_ninja_screen_vertex tall[2] = {vertex(300, 100), vertex(305, 200)}; // taller: left and right
    const sl_ninja_screen_world w = world_of(nullptr, 0, 12);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_LINES, wide, 2), SL_OK);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_LINES, tall, 2), SL_OK);
    const sl_ninja_screen_vertex three[3] = {vertex(0, 0), vertex(50, 0), vertex(50, 50)};
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_LINE_STRIP, three, 3),
               SL_OK);
    const sl_ninja_screen_world narrow = world_of(nullptr, 0, 0);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &narrow, &s, SL_NINJA_SCREEN_LINES, wide, 2),
               SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 4u);
    // a - o, a + o, b + o and a - o, b + o, b - o; the ortho's y runs down, so +o is up the screen's y.
    const float wide_y[6] = {101, 99, 109, 101, 109, 111};
    const float wide_x[6] = {100, 100, 200, 100, 200, 200};
    REQUIRE_EQ(r.frame_meshes[0].vertex_count, 6u);
    CHECK_EQ(static_cast<int>(r.frame_meshes[0].primitive), SL_PRIMITIVE_TRIANGLES);
    for (int i = 0; i < 6; ++i) {
        CHECK_NEAR(mesh_vertices(r, 0)[i].position[0], wide_x[i], 1e-4f);
        CHECK_NEAR(mesh_vertices(r, 0)[i].position[1], wide_y[i], 1e-4f);
    }
    const float tall_x[6] = {299, 301, 306, 299, 306, 304};
    for (int i = 0; i < 6; ++i)
        CHECK_NEAR(mesh_vertices(r, 1)[i].position[0], tall_x[i], 1e-4f);
    CHECK_EQ(r.frame_meshes[2].vertex_count, 12u); // two segments
    CHECK_EQ(static_cast<int>(r.frame_meshes[3].primitive), SL_PRIMITIVE_LINES);
    CHECK_EQ(r.frame_meshes[3].vertex_count, 2u);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE(capture->draw_count >= 1u);
    CHECK_EQ(static_cast<int>(capture->draws[0].material.cull), SL_CULL_NONE);
    sl_capture_destroy(capture);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a wide line in perspective widens by its depth, cut at the near plane") {
    Fixture f;
    const sl_view scene = scene_view(f.frame, sl_mat34_identity());
    const sl_ninja_screen_state s = perspective_state();
    // At w 2 a pixel is 2 / 240 of the eye's y: 2 pixels wide, 1 each side, is 1/120.
    const sl_ninja_screen_vertex far[2] = {vertex(0, 0, -2), vertex(1, 0, -2)};
    // From in front of the near plane (z -1) to behind the eye: cut at z -1, the color halfway at the cut.
    sl_ninja_screen_vertex crossing[2] = {vertex(0, 0, -2), vertex(0, 1, 0)};
    crossing[1].color[0] = 210;
    const sl_ninja_screen_vertex nearer[2] = {vertex(0, 0, -0.5f), vertex(0.25f, 0, 0.5f)}; // wholly nearer
    const sl_ninja_screen_world w = world_of(nullptr, 0, 12);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_LINES, far, 2), SL_OK);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_LINES, crossing, 2), SL_OK);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_LINES, nearer, 2), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 3u);
    const float far_y[6] = {1.0f / 120, -1.0f / 120, -1.0f / 120, 1.0f / 120, -1.0f / 120, 1.0f / 120};
    for (int i = 0; i < 6; ++i) {
        CHECK_NEAR(mesh_vertices(r, 0)[i].position[1], -far_y[i], 1e-6f);
        CHECK_EQ(mesh_vertices(r, 0)[i].position[2], -2.0f);
    }
    // The cut end: z -1 halfway, y 0.5, its color halfway from 10 to 210. Widened in x: 1/320 each side at w 1, the
    // cut end, and 1/160 at w 2.
    const sl_ninja_screen_vertex* cut = mesh_vertices(r, 1);
    CHECK_NEAR(cut[2].position[2], -1.0f, 1e-6f);
    CHECK_NEAR(cut[2].position[1], 0.5f, 1e-6f);
    CHECK_EQ(cut[2].color[0], 110);
    CHECK_NEAR(cut[2].position[0] - cut[5].position[0], 2.0f / 320, 1e-6f);
    CHECK_NEAR(cut[1].position[0] - cut[0].position[0], 2.0f / 160, 1e-6f);
    // Wholly nearer: six vertices at its first end.
    for (int i = 0; i < 6; ++i)
        CHECK(std::memcmp(&mesh_vertices(r, 2)[i], &nearer[0], sizeof nearer[0]) == 0);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: the game's 3D's arguments, what draws nothing and what core refuses") {
    Fixture f;
    const sl_view scene = scene_view(f.frame, sl_mat34_identity());
    const sl_ninja_screen_state base = base_state();
    const Quad q = quad(0, 0, 1, 1);
    draw_quad(f, base, q); // the open run, which nothing below but the refused draw closes
    const sl_ninja_screen_world w = world_of(nullptr, 1);
    const auto world = [&](const sl_ninja_screen_world* wp, sl_view v, const sl_ninja_screen_state* s) {
        return sl_ninja_screen_draw_world(f.screen, f.frame, v, wp, s, SL_NINJA_SCREEN_QUADS, q.v, 4);
    };
    CHECK_EQ(sl_ninja_screen_draw_world(nullptr, f.frame, scene, &w, &base, SL_NINJA_SCREEN_QUADS, q.v, 4),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_screen_draw_world(f.screen, nullptr, scene, &w, &base, SL_NINJA_SCREEN_QUADS, q.v, 4),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &base, SL_NINJA_SCREEN_QUADS, nullptr, 4),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &base, SL_NINJA_SCREEN_QUADS, q.v, 3),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(world(nullptr, scene, &base), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(world(&w, sl_view{0}, &base), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(world(&w, scene, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_screen_world bad = w;
    bad.struct_size = 0;
    CHECK_EQ(world(&bad, scene, &base), SL_ERROR_INVALID_ARGUMENT);
    const sl_mat34 flat{}; // no inverse
    bad = world_of(&flat, 1);
    CHECK_EQ(world(&bad, scene, &base), SL_ERROR_INVALID_ARGUMENT);
    // A class past the last, as a C caller can pass it: C++ forbids the constant cast (-Wconversion), so its bytes.
    bad = world_of(nullptr, 1);
    const int past_hud = SL_DRAW_CLASS_HUD + 1;
    static_assert(sizeof bad.cls == sizeof past_hud);
    std::memcpy(&bad.cls, &past_hud, sizeof past_hud);
    CHECK_EQ(world(&bad, scene, &base), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_screen_state s = base;
    s.blend_mode = 4;
    CHECK_EQ(world(&w, scene, &s), SL_ERROR_INVALID_ARGUMENT);
    // What draws nothing: counted, and the open run left open.
    s = base;
    s.cull = SL_GX_CULL_ALL;
    CHECK_EQ(world(&w, scene, &s), SL_OK);
    s = base;
    s.depth_compare = SL_GX_NEVER;
    CHECK_EQ(world(&w, scene, &s), SL_OK);
    CHECK_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &base, SL_NINJA_SCREEN_TRIANGLE_STRIP, q.v, 2),
             SL_OK);
    sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.empty, 3u);
    CHECK_EQ(st.runs, 0u);
    // A view not of this frame: core refuses the draw, counted; the open run is recorded first.
    CHECK_EQ(world(&w, sl_view{scene.id + 100}, &base), SL_ERROR_BUSY);
    st = f.stats();
    CHECK_EQ(st.refused, 1u);
    CHECK_EQ(st.runs, 1u);
    CHECK_EQ(st.draws, 1u);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.draw_count, 1u);
}

namespace {

// The telepipe's refraction as TTelepipeMarker::render sets GX: stage 0 the state's texture, stage 1 DECAL of a copy
// of the frame at map 1, its coordinates 1 the position through texture matrix 0, projected, offset through indirect
// matrix 0 by an I8 texture at map 5 read at coordinates 0.
struct Refraction {
    sl_ninja_ginja_stage stage{};
    sl_ninja_ginja_texgen texgen{};
    sl_mat34 texture_matrix{};
    sl_ninja_indirect_stage indirect{};
    sl_ninja_tev_indirect use{};
    sl_ninja_screen_tev tev{};

    Refraction(sl_texture copy, sl_texture lookup) {
        stage.stage = 1;
        stage.texcoord = 1;
        stage.texture_map = 1;
        stage.channel = 4; // GX_COLOR0A0
        stage.mode = SL_NINJA_TEV_DECAL;
        stage.texture.texture = copy;
        texgen.texcoord = 1;
        texgen.function = 0; // GX_TG_MTX3x4
        texgen.source = 0;   // GX_TG_POS
        texgen.matrix = 30;  // GX_TEXMTX0
        texture_matrix = sl_mat34{{{0.5f, 0, 0, 0.5f}, {0, -0.5f, 0, 0.5f}, {0, 0, 1, 0}}};
        indirect.texcoord = 0;
        indirect.texture_map = 5;
        indirect.texture.texture = lookup;
        use.stage = 1;
        use.matrix = 1; // GX_ITM_0
        tev.stage_count = 2;
        tev.texgen_count = 2;
        tev.indirect_count = 1;
        tev.stages = &stage;
        tev.stage_entries = 1;
        tev.texgens = &texgen;
        tev.texgen_entries = 1;
        tev.texture_matrices = &texture_matrix;
        tev.texture_matrix_count = 1;
        tev.indirects = &indirect;
        tev.stage_indirects = &use;
        tev.stage_indirect_count = 1;
        // 512, -256, 1024 wrapped to -1024; NaN 0, 1022.976 truncated, 0.
        const float m[2][3] = {{0.5f, -0.25f, 1.0f}, {std::numeric_limits<float>::quiet_NaN(), 0.999f, 0.0f}};
        std::memcpy(tev.indirect_matrices[0], m, sizeof m);
        tev.indirect_scale_exp[0] = -2;
        const uint16_t sizes[8][2] = {{32, 32}, {640, 480}, {}, {}, {}, {64, 64}, {}, {}};
        std::memcpy(tev.map_sizes, sizes, sizeof sizes);
    }
    Refraction(const Refraction&) = delete;
    Refraction& operator=(const Refraction&) = delete;
};

} // namespace

TEST_CASE("kit ninja screen: the game's 3D with a tev draws its stages, generators and indirect stages as GX's") {
    Fixture f;
    const Texture particle, copy, lookup;
    const sl_mat34 v = {{{0, 0, 1, 2}, {0, 1, 0, 3}, {-1, 0, 0, -5}}};
    const sl_view scene = scene_view(f.frame, v);
    sl_ninja_screen_state s = perspective_state();
    s.position = sl_mat34{{{0, 0, 1, 5}, {0, 1, 0, 5}, {-1, 0, 0, -6}}}; // the view times a move of (1, 2, 3)
    s.texture = particle.texture;
    const Refraction refraction(copy.texture, lookup.texture);
    sl_ninja_screen_world w = world_of(&v, 0xabc);
    w.tev = &refraction.tev;
    const Quad q = quad(0, 0, 1, 1);
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_OK);

    // A second stage that samples no texture, without indirect: the Ginja key alone, and no values.
    sl_ninja_ginja_stage passclr = refraction.stage;
    passclr.mode = SL_NINJA_TEV_PASSCLR;
    passclr.texture = sl_texture_binding{};
    sl_ninja_screen_tev plain{};
    plain.stage_count = 2;
    plain.texgen_count = 1;
    plain.stages = &passclr;
    plain.stage_entries = 1;
    sl_ninja_screen_world pw = world_of(&v, 0xabd);
    pw.tev = &plain;
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &pw, &s, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_OK);

    // A lookup whose map holds no texture draws nothing.
    sl_ninja_screen_tev missing = refraction.tev;
    sl_ninja_indirect_stage none = refraction.indirect;
    none.texture = sl_texture_binding{};
    missing.indirects = &none;
    sl_ninja_screen_world mw = world_of(&v, 0xabe);
    mw.tev = &missing;
    REQUIRE_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &mw, &s, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_OK);
    CHECK_EQ(f.stats().empty, 1u);

    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 2u);
    const sl_draw_desc& d = r.draws[0].desc;
    // Bindings by first use: the state's at map 0, the copy at map 1, the lookup at map 5.
    REQUIRE_EQ(d.texture_count, 3u);
    CHECK_EQ(d.textures[0].texture.id, particle.texture.id);
    CHECK_EQ(d.textures[1].texture.id, copy.texture.id);
    CHECK_EQ(d.textures[2].texture.id, lookup.texture.id);
    // Generator 1's matrix: texture matrix 0 times the move back from the view's world, (-1, -2, -3).
    REQUIRE_EQ(d.texture_xform_count, 2u);
    CHECK_EQ(d.texture_xforms[0].id, 0u);
    const sl_mat34& x = r.xforms[sl_frame_number(d.texture_xforms[1].id) - 1];
    const float want[3][4] = {{0.5f, 0, 0, 0}, {0, -0.5f, 0, 1.5f}, {0, 0, 1, -3}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            CHECK_NEAR(x.m[i][j], want[i][j], 1e-5f);
    // The indirect matrix as GXSetIndTexMtx takes it, and each coordinate's size as GX's last stage reading it sets
    // it: 0 the state's stage's map 0, over the lookup's map 5.
    REQUIRE(d.combiner_params != nullptr);
    const sl_combiner_params& p = *d.combiner_params;
    const int16_t matrix[2][3] = {{512, -256, -1024}, {0, 1022, 0}};
    CHECK(std::memcmp(p.ind_matrix[0], matrix, sizeof matrix) == 0);
    CHECK_EQ(p.ind_scale_exp[0], -2);
    CHECK_EQ(p.texcoord_size[0][0], 32u);
    CHECK_EQ(p.texcoord_size[1][0], 640u);
    CHECK_EQ(p.texcoord_size[1][1], 480u);
    CHECK_EQ(p.texcoord_size[2][0], 0u);
    const sl_draw_desc& pd = r.draws[1].desc;
    CHECK_EQ(pd.texture_count, 1u);
    CHECK_EQ(pd.texture_xform_count, 0u);
    CHECK(pd.combiner_params == nullptr);

    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 2u);
    const sl_combiner_desc& c = capture->draws[0].combiner;
    REQUIRE_EQ(c.stage_count, 2u);
    CHECK_EQ(c.stages[0].texture, 0u);
    CHECK_EQ(c.stages[0].color.b, SL_CC_TEXC);
    CHECK_EQ(c.stages[1].texture, 1u);
    CHECK_EQ(c.stages[1].texcoord, 1u);
    CHECK_EQ(c.stages[1].color.a, SL_CC_CPREV);
    CHECK_EQ(c.stages[1].color.b, SL_CC_TEXC);
    CHECK_EQ(c.stages[1].color.c, SL_CC_TEXA);
    // The capture bakes the generators into its coordinates: generator 1 shows in the transforms above.
    REQUIRE_EQ(c.indirect_count, 1u);
    CHECK_EQ(c.indirects[0].texture, 2u);
    CHECK_EQ(c.indirects[0].texcoord, 0u);
    CHECK_EQ(c.stages[0].indirect.matrix, SL_ITM_OFF);
    CHECK_EQ(c.stages[1].indirect.lookup, 0u);
    CHECK_EQ(c.stages[1].indirect.matrix, SL_ITM_0);
    const sl_combiner_desc& pc = capture->draws[1].combiner;
    CHECK_EQ(pc.stage_count, 2u);
    CHECK_EQ(pc.indirect_count, 0u);
    CHECK_EQ(pc.stages[1].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(pc.stages[1].color.d, SL_CC_CPREV);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit ninja screen: a tev GX would misread is refused") {
    Fixture f;
    const Texture copy, lookup;
    const sl_view scene = scene_view(f.frame, sl_mat34_identity());
    const sl_ninja_screen_state s = base_state();
    const Quad q = quad(0, 0, 1, 1);
    const Refraction refraction(copy.texture, lookup.texture);
    const auto world = [&](const sl_ninja_screen_tev& tev) {
        sl_ninja_screen_world w = world_of(nullptr, 1);
        w.tev = &tev;
        return sl_ninja_screen_draw_world(f.screen, f.frame, scene, &w, &s, SL_NINJA_SCREEN_QUADS, q.v, 4);
    };
    sl_ninja_screen_tev t = refraction.tev;
    t.struct_size = 0;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    t = refraction.tev;
    t.stage_count = 0;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    t = refraction.tev;
    t.indirects = nullptr;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    t = refraction.tev;
    t.indirect_scale_exp[1] = 15;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    t = refraction.tev;
    t.texture_matrix_count = 11;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_tev_indirect use = refraction.use;
    use.matrix = 4; // no GXIndTexMtxID
    t = refraction.tev;
    t.stage_indirects = &use;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    const sl_ninja_tev_indirect twice[2] = {refraction.use, refraction.use};
    t = refraction.tev;
    t.stage_indirects = twice;
    t.stage_indirect_count = 2;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_indirect_stage far = refraction.indirect;
    far.scale_s = 9;
    t = refraction.tev;
    t.indirects = &far;
    CHECK_EQ(world(t), SL_ERROR_INVALID_ARGUMENT);
    const sl_ninja_screen_stats st = f.stats();
    CHECK_EQ(st.draws, 0u);
    CHECK_EQ(st.empty, 0u);
    // A world of the size before tev draws the state's stage alone, whatever lies past it.
    sl_ninja_screen_world old = world_of(nullptr, 1);
    old.struct_size = offsetof(sl_ninja_screen_world, tev);
    t.struct_size = 0;
    old.tev = &t;
    CHECK_EQ(sl_ninja_screen_draw_world(f.screen, f.frame, scene, &old, &s, SL_NINJA_SCREEN_QUADS, q.v, 4), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.draws[0].desc.texture_count, 0u);
    CHECK(r.draws[0].desc.combiner_params == nullptr);
}
