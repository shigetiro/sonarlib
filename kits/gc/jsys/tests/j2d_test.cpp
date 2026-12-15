// SPDX-License-Identifier: GPL-3.0-or-later
// J2D's kit on the null sink: a quad's view, mesh and draw, the position matrix, lines, ports that draw nothing, the
// last port drawn under, the fill rule with the fader's own port and five that keep the 2D's marks, the blends'
// materials, core's refusals, the arguments and the stats. Each expected value is worked by hand from
// J2DGrafContext.cpp and J2DOrthoGraph.cpp in the Animal Crossing decompilation and the kit's rules (jsys/j2d.h).
#include <sonar/dev/render.h>
#include <sonar/kit/jsys/j2d.h>
#include <sonar/dev/render_capture.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>

extern "C" int sl_test_jsys_j2d_c(void);
extern "C" void sl_test_jsys_j2d_unknown_blend(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                                               const sl_jsys_j2d_vertex corners[4], sl_result results[2]);

namespace {

class Library {
  public:
    explicit Library(uint32_t max_views = 0, uint32_t max_frame_meshes = 0) {
        sl_init_desc init{};
        init.app_name = "kit-jsys-j2d-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_HASH_FRAMES | SL_RENDER_CAPTURE_FRAMES;
        desc.max_views = max_views;
        desc.max_frame_meshes = max_frame_meshes;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// The kit's object for the logical frame of 640 x 480 at output, and a frame being recorded.
struct Fixture {
    explicit Fixture(uint32_t max_views = 0, uint32_t max_frame_meshes = 0,
                     sl_combiner_output output = SL_COMBINER_OUTPUT_RGBA8)
        : library(max_views, max_frame_meshes) {
        const sl_jsys_j2d_desc desc{.frame_width = 640, .frame_height = 480, .output = output};
        j2d = sl_jsys_j2d_create(&desc);
        REQUIRE(j2d != nullptr);
        frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
    }
    ~Fixture() { sl_jsys_j2d_destroy(j2d); }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    // J2DOrthoGraph(0, 0, 640, 480, -1, 1)'s port, as endGX sets it: the bounds 0, 0, 640 x 480, the scissor of the
    // whole frame, and the ortho of the box.
    void frame_port() {
        sl_jsys_j2d_set_bounds(j2d, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 480);
        sl_jsys_j2d_set_ortho(j2d, 0.0f, 0.0f, 640.0f, 480.0f, -1.0f, 1.0f);
    }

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

sl_mat34 identity() { return sl_mat34_identity(); }

sl_mat34 translation(float x, float y) {
    sl_mat34 m = sl_mat34_identity();
    m.m[0][3] = x;
    m.m[1][3] = y;
    return m;
}

sl_jsys_j2d_vertex vertex(float x, float y, uint8_t r = 255, uint8_t g = 255, uint8_t b = 255, uint8_t a = 255) {
    sl_jsys_j2d_vertex v{};
    v.x = x;
    v.y = y;
    v.z = 0.0f;
    v.color[0] = r;
    v.color[1] = g;
    v.color[2] = b;
    v.color[3] = a;
    return v;
}

// fillBox's corners of (x0, y0) to (x1, y1): top left, top right, bottom right, bottom left, in one color.
struct Box {
    sl_jsys_j2d_vertex v[4];
};
Box box(float x0, float y0, float x1, float y1, uint8_t a = 255) {
    return Box{{vertex(x0, y0, 0, 0, 0, a), vertex(x1, y0, 0, 0, 0, a), vertex(x1, y1, 0, 0, 0, a),
                vertex(x0, y1, 0, 0, 0, a)}};
}

// A frame mesh's vertex as the kit lays it out: the position, then the color.
struct Vertex {
    float position[3];
    uint8_t color[4];
};
static_assert(sizeof(Vertex) == 16, "16 bytes");
static_assert(sizeof(sl_jsys_j2d_blend) == sizeof(int), "the enum is an int, as the unknown blend below is written");

const Vertex* vertices(const sl_resolved_frame& r, uint32_t mesh) {
    return static_cast<const Vertex*>(r.frame_meshes[mesh].vertices);
}

void check_projection(const sl_mat44& p, const float (&expected)[4][4]) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            CHECK_NEAR(p.m[row][col], expected[row][col], 1e-6f);
}

} // namespace

TEST_CASE("j2d.h compiles as C") { CHECK_EQ(sl_test_jsys_j2d_c(), 0); }

TEST_CASE("kit jsys j2d: a quad is a 2D view, a frame mesh of its two triangles and a white draw") {
    Fixture f;
    f.frame_port();
    const sl_mat34 m = identity();
    const sl_jsys_j2d_vertex corners[4] = {vertex(100, 50, 255, 0, 0, 255), vertex(200, 50, 0, 255, 0, 255),
                                           vertex(200, 150, 0, 0, 255, 255), vertex(100, 150, 10, 20, 30, 255)};
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, corners, SL_JSYS_J2D_OPAQUE), SL_OK);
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
    // C_MTXOrtho(0, 480, 0, 640, -1, 1) with its depth moved by one: 2/640, -1; 2/-480, 1; -1/2, 1/2.
    const float ortho[4][4] = {{2.0f / 640.0f, 0, 0, -1}, {0, -2.0f / 480.0f, 0, 1}, {0, 0, -0.5f, 0.5f}, {0, 0, 0, 1}};
    check_projection(v.camera.projection, ortho);
    CHECK_EQ(v.viewport.x, 0.0f);
    CHECK_EQ(v.viewport.y, 0.0f);
    CHECK_EQ(v.viewport.width, 640.0f);
    CHECK_EQ(v.viewport.height, 480.0f);
    CHECK_EQ(v.viewport.min_depth, 0.0f);
    CHECK_EQ(v.viewport.max_depth, 1.0f);
    CHECK_EQ(v.scissor.x, 0);
    CHECK_EQ(v.scissor.y, 0);
    CHECK_EQ(v.scissor.width, 640u);
    CHECK_EQ(v.scissor.height, 480u);

    REQUIRE_EQ(r.frame_mesh_count, 1u);
    const sl_mesh_desc& mesh = r.frame_meshes[0];
    CHECK_EQ(mesh.vertex_count, 6u);
    CHECK_EQ(mesh.vertex_stride, 16u);
    CHECK_EQ(mesh.attribute_count, 2u);
    CHECK_EQ(static_cast<int>(mesh.primitive), SL_PRIMITIVE_TRIANGLES);
    CHECK_EQ(static_cast<int>(mesh.index_format), SL_INDEX_NONE);
    CHECK_EQ(static_cast<int>(mesh.attributes[0].semantic), SL_VERTEX_POSITION);
    CHECK_EQ(static_cast<int>(mesh.attributes[0].format), SL_VERTEX_FLOAT3);
    CHECK_EQ(static_cast<int>(mesh.attributes[1].semantic), SL_VERTEX_COLOR);
    CHECK_EQ(static_cast<int>(mesh.attributes[1].format), SL_VERTEX_UNORM8X4);
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; ++i) {
        const Vertex& got = vertices(r, 0)[i];
        const sl_jsys_j2d_vertex& want = corners[order[i]];
        CHECK_EQ(got.position[0], want.x);
        CHECK_EQ(got.position[1], want.y);
        CHECK_EQ(got.position[2], 0.0f);
        CHECK(std::memcmp(got.color, want.color, 4) == 0);
    }

    REQUIRE_EQ(r.draw_count, 1u);
    const sl_draw_desc& d = r.draws[0].desc;
    CHECK_EQ(r.draws[0].view.id, 1u);
    CHECK_EQ(d.mesh.id, 1u);
    CHECK_EQ(d.color.x, 1.0f);
    CHECK_EQ(d.color.y, 1.0f);
    CHECK_EQ(d.color.z, 1.0f);
    CHECK_EQ(d.color.w, 1.0f);
    CHECK_EQ(static_cast<int>(d.cls), SL_DRAW_CLASS_UNKNOWN);
    CHECK_EQ(static_cast<int>(d.anchor), 0);
    CHECK_EQ(d.texture_count, 0u);
    CHECK_EQ(d.xform_count, 0u);

    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 1u);
    const sl_material_desc& mat = capture->draws[0].material;
    CHECK_EQ(static_cast<int>(mat.blend), SL_BLEND_OPAQUE);
    CHECK_EQ(static_cast<int>(mat.cull), SL_CULL_NONE);
    // The capture leaves SL_MATERIAL_UNLIT out, which no sink reads.
    CHECK_EQ(mat.flags, SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
    CHECK_EQ(mat.alpha_cutoff, 0.0f);
    CHECK(mat.combiner == nullptr);
    // The triangles in clip space: the quad's top left (100, 50) at x 100/320 - 1, y 1 - 50/240, depth 1/2.
    REQUIRE_EQ(capture->triangle_count, 2u);
    CHECK_NEAR(capture->triangles[0].v[0].clip[0], 100.0f / 320.0f - 1.0f, 1e-6f);
    CHECK_NEAR(capture->triangles[0].v[0].clip[1], 1.0f - 50.0f / 240.0f, 1e-6f);
    CHECK_NEAR(capture->triangles[0].v[0].clip[2], 0.5f, 1e-6f);
    CHECK_EQ(capture->triangles[0].v[0].color[0][0], 255);
    sl_capture_destroy(capture);

    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.draws, 1u);
    CHECK_EQ(s.empty, 0u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(s.glyphs, 0u);
    CHECK_EQ(s.runs, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: the position matrix moves every vertex") {
    Fixture f;
    f.frame_port();
    const sl_mat34 m = translation(10, 20);
    const Box b = box(100, 50, 200, 150);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    const sl_jsys_j2d_vertex pair[2] = {vertex(1, 2), vertex(3, 4)};
    REQUIRE_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 2, 0, SL_JSYS_J2D_OPAQUE), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ(vertices(r, 0)[i].position[0], b.v[order[i]].x + 10.0f);
        CHECK_EQ(vertices(r, 0)[i].position[1], b.v[order[i]].y + 20.0f);
    }
    CHECK_EQ(vertices(r, 1)[0].position[0], 11.0f);
    CHECK_EQ(vertices(r, 1)[0].position[1], 22.0f);
    CHECK_EQ(vertices(r, 1)[1].position[0], 13.0f);
    CHECK_EQ(vertices(r, 1)[1].position[1], 24.0f);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: lines in pairs, and a strip whose every vertex after the first ends a line") {
    Fixture f;
    f.frame_port();
    const sl_mat34 m = identity();
    const sl_jsys_j2d_vertex pairs[6] = {vertex(0, 0), vertex(1, 0), vertex(2, 0),
                                         vertex(3, 0), vertex(4, 0), vertex(5, 0)};
    REQUIRE_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pairs, 6, 0, SL_JSYS_J2D_OPAQUE), SL_OK);
    // drawFrame's strip of five, back to the first corner: four lines.
    const Box b = box(10, 20, 30, 40);
    const sl_jsys_j2d_vertex strip[5] = {b.v[0], b.v[1], b.v[2], b.v[3], b.v[0]};
    REQUIRE_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, strip, 5, 1, SL_JSYS_J2D_BLEND), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 2u);
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 6u);
    CHECK_EQ(static_cast<int>(r.frame_meshes[0].primitive), SL_PRIMITIVE_LINES);
    for (int i = 0; i < 6; ++i)
        CHECK_EQ(vertices(r, 0)[i].position[0], static_cast<float>(i));
    CHECK_EQ(r.frame_meshes[1].vertex_count, 8u);
    CHECK_EQ(static_cast<int>(r.frame_meshes[1].primitive), SL_PRIMITIVE_LINES);
    const int order[8] = {0, 1, 1, 2, 2, 3, 3, 4};
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ(vertices(r, 1)[i].position[0], strip[order[i]].x);
        CHECK_EQ(vertices(r, 1)[i].position[1], strip[order[i]].y);
    }
    // Lines keep the 2D's marks: the fill rule is a quad's.
    CHECK_EQ(r.views[1].flags, SL_VIEW_2D);
    CHECK_EQ(f.stats().draws, 2u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: a port of no area or no projection draws nothing; the last port set is drawn under") {
    Fixture f;
    const sl_mat34 m = identity();
    const Box b = box(0, 0, 10, 10);
    const sl_jsys_j2d_vertex pair[2] = {vertex(0, 0), vertex(1, 1)};
    // Before any ortho, with bounds of area.
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 640, 480);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 2, 0, SL_JSYS_J2D_OPAQUE), SL_OK);
    // jc_gport's port: the ortho of the EFB, bounds 0, 0, 0 x 0, and the scissor setScissor makes of them.
    sl_jsys_j2d_set_ortho(f.j2d, 0, 0, 640, 480.5f, -1, 1);
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 0, 0, 0, 0, 0, 0);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    // A scissor of no width, and one of no height.
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 0, 479);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 640, 0);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    // An ortho whose box has no width.
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 640, 480);
    sl_jsys_j2d_set_ortho(f.j2d, 5, 0, 5, 480, -1, 1);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    CHECK_EQ(f.stats().empty, 6u);
    CHECK_EQ(f.stats().draws, 0u);

    // Two contexts' ports, one after the other: the second's is drawn under.
    sl_jsys_j2d_set_ortho(f.j2d, 0, 0, 640, 480, -1, 1);
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 640, 479);
    sl_jsys_j2d_set_bounds(f.j2d, 20, 30, 100, 200, 20, 30, 100, 199);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 1u);
    CHECK_EQ(r.draw_count, 1u);
    CHECK_EQ(r.frame_mesh_count, 1u);
    CHECK_EQ(r.views[0].viewport.x, 20.0f);
    CHECK_EQ(r.views[0].viewport.y, 30.0f);
    CHECK_EQ(r.views[0].viewport.width, 100.0f);
    CHECK_EQ(r.views[0].viewport.height, 200.0f);
    CHECK_EQ(r.views[0].scissor.height, 199u);
    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.draws, 1u);
    CHECK_EQ(s.empty, 6u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: the fader's quad fills the display; quads of part of the frame keep the 2D's marks") {
    Fixture f;
    const sl_mat34 m = identity();
    // The fader: endGX's port, the viewport 0, 0, 640 x 480, setScissor's 0, 0, 640 x 479 and the ortho's bottom
    // 480 + 0.5, its quad of mViewBox in black at alpha 128. Its bottom is at 480 * 480 / 480.5 = 479.5005 rows.
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 640, 479);
    sl_jsys_j2d_set_ortho(f.j2d, 0, 0, 640, 480.5f, -1, 1);
    const Box fader = box(0, 0, 640, 480, 128);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, fader.v, SL_JSYS_J2D_BLEND), SL_OK);
    // Part of the width.
    const Box half = box(0, 0, 320, 480);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, half.v, SL_JSYS_J2D_BLEND), SL_OK);
    // The fader's quad in a scissor of part of the width.
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 320, 479);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, fader.v, SL_JSYS_J2D_BLEND), SL_OK);
    // A viewport of half the frame's height, the box the same: the quad covers only its rows.
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 240, 0, 0, 640, 240);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, fader.v, SL_JSYS_J2D_BLEND), SL_OK);
    // The frame's port, and a quad whose bottom, 479.4, leaves the last row's centers out.
    sl_jsys_j2d_set_bounds(f.j2d, 0, 0, 640, 480, 0, 0, 640, 480);
    sl_jsys_j2d_set_ortho(f.j2d, 0, 0, 640, 480, -1, 1);
    const Box short_box = box(0, 0, 640, 479.4f);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, short_box.v, SL_JSYS_J2D_BLEND), SL_OK);
    // The fader's quad turned by 10 degrees about the frame's middle.
    const float c = std::cos(10.0f * 3.14159265f / 180.0f), s = std::sin(10.0f * 3.14159265f / 180.0f);
    sl_mat34 turned = identity();
    turned.m[0][0] = c;
    turned.m[0][1] = -s;
    turned.m[1][0] = s;
    turned.m[1][1] = c;
    turned.m[0][3] = 320.0f - (c * 320.0f - s * 240.0f);
    turned.m[1][3] = 240.0f - (s * 320.0f + c * 240.0f);
    const Box big = box(-200, -200, 840, 680);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &turned, big.v, SL_JSYS_J2D_BLEND), SL_OK);
    // The frame's port and the whole frame: stretched too.
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, fader.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.view_count, 7u);
    REQUIRE_EQ(r.draw_count, 7u);
    const bool stretched[7] = {true, false, false, false, false, false, true};
    for (uint32_t i = 0; i < 7; ++i) {
        const int anchor = stretched[i] ? SL_ANCHOR_STRETCH : SL_ANCHOR_CENTER;
        CHECK_EQ(static_cast<int>(r.views[i].anchor), anchor);
        CHECK_EQ(r.views[i].flags, stretched[i] ? 0u : SL_VIEW_2D);
        CHECK_EQ(r.draws[i].view.id, i + 1);
        CHECK_EQ(static_cast<int>(r.draws[i].desc.anchor), anchor);
    }
    // The row the scissor leaves out stays out.
    CHECK_EQ(r.views[0].scissor.height, 479u);
    CHECK_EQ(vertices(r, 0)[0].color[3], 128);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: each blend draws in its material; an unknown one is refused") {
    Fixture f;
    f.frame_port();
    const sl_mat34 m = identity();
    const Box b = box(0, 0, 10, 10, 64);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_BLEND), SL_OK);
    REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
    const sl_jsys_j2d_vertex pair[2] = {vertex(0, 0), vertex(1, 1)};
    REQUIRE_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 2, 0, SL_JSYS_J2D_BLEND), SL_OK);
    // A value past the enum's two, passed from C, which can pass one: in C++ its load is undefined.
    sl_result unknown[2] = {SL_OK, SL_OK};
    sl_test_jsys_j2d_unknown_blend(f.j2d, f.frame, &m, b.v, unknown);
    CHECK_EQ(unknown[0], SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(unknown[1], SL_ERROR_INVALID_ARGUMENT);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.draw_count, 3u);
    CHECK(r.draws[0].desc.material.id != r.draws[1].desc.material.id);
    CHECK_EQ(r.draws[0].desc.material.id, r.draws[2].desc.material.id);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 3u);
    const sl_material_desc& blend = capture->draws[0].material;
    CHECK_EQ(static_cast<int>(blend.blend), SL_BLEND_CUSTOM);
    CHECK_EQ(blend.blend_equation.color_src, SL_BLEND_FACTOR_SRC_ALPHA);
    CHECK_EQ(blend.blend_equation.color_dst, SL_BLEND_FACTOR_INV_SRC_ALPHA);
    CHECK_EQ(blend.blend_equation.color_op, SL_BLEND_OP_ADD);
    CHECK_EQ(blend.blend_equation.alpha_src, SL_BLEND_FACTOR_SRC_ALPHA);
    CHECK_EQ(blend.blend_equation.alpha_dst, SL_BLEND_FACTOR_INV_SRC_ALPHA);
    CHECK_EQ(blend.blend_equation.alpha_op, SL_BLEND_OP_ADD);
    CHECK_EQ(static_cast<int>(blend.cull), SL_CULL_NONE);
    CHECK_EQ(blend.flags, SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
    CHECK(blend.combiner == nullptr);
    CHECK_EQ(static_cast<int>(capture->draws[1].material.blend), SL_BLEND_OPAQUE);
    CHECK_EQ(static_cast<int>(capture->draws[2].primitive), SL_PRIMITIVE_LINES);
    sl_capture_destroy(capture);
    CHECK_EQ(f.stats().draws, 3u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: an output that quantizes draws through one stage that passes the color at it") {
    const sl_combiner_output outputs[2] = {SL_COMBINER_OUTPUT_RGBA6, SL_COMBINER_OUTPUT_RGBA6_DITHER};
    for (const sl_combiner_output output : outputs) {
        Fixture f(0, 0, output);
        f.frame_port();
        const sl_mat34 m = identity();
        const Box b = box(0, 0, 10, 10, 64);
        REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_BLEND), SL_OK);
        REQUIRE_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
        sl_resolved_frame r;
        f.present(r);
        REQUIRE_EQ(r.draw_count, 2u);
        CHECK(r.draws[0].desc.material.id != r.draws[1].desc.material.id);
        sl_capture* capture = sl_capture_take();
        REQUIRE(capture != nullptr);
        REQUIRE_EQ(capture->draw_count, 2u);
        CHECK_EQ(static_cast<int>(capture->draws[0].material.blend), SL_BLEND_CUSTOM);
        CHECK_EQ(capture->draws[0].material.blend_equation.alpha_dst, SL_BLEND_FACTOR_INV_SRC_ALPHA);
        CHECK_EQ(static_cast<int>(capture->draws[1].material.blend), SL_BLEND_OPAQUE);
        for (uint32_t i = 0; i < 2; ++i) {
            const sl_capture_draw& d = capture->draws[i];
            CHECK_EQ(static_cast<int>(d.material.cull), SL_CULL_NONE);
            CHECK_EQ(d.material.flags, SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
            REQUIRE(d.material.combiner != nullptr);
            const sl_combiner_desc& c = d.combiner;
            CHECK_EQ(c.output, static_cast<uint8_t>(output));
            REQUIRE_EQ(c.stage_count, 1u);
            const sl_combiner_stage& st = c.stages[0];
            // d, the rasterized color and alpha, with a, b and c zero: d + (a(1 - c) + bc), unscaled and clamped.
            const uint8_t color[4] = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC};
            const uint8_t alpha[4] = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA};
            CHECK(std::memcmp(&st.color.a, color, 4) == 0);
            CHECK(std::memcmp(&st.alpha.a, alpha, 4) == 0);
            const sl_combiner_unit* units[2] = {&st.color, &st.alpha};
            for (const sl_combiner_unit* u : units) {
                CHECK_EQ(u->op, SL_TEV_ADD);
                CHECK_EQ(u->bias, SL_TB_ZERO);
                CHECK_EQ(u->scale, SL_CS_SCALE_1);
                CHECK_EQ(u->clamp, 1u);
                CHECK_EQ(u->dest, SL_TEVPREV);
            }
            CHECK_EQ(st.texture, SL_COMBINER_NO_TEXTURE);
            CHECK_EQ(st.channel, SL_COLOR0A0);
            CHECK_EQ(st.ras_swap, 0u);
            const uint8_t identity_swap[4] = {0, 1, 2, 3};
            CHECK(std::memcmp(c.swap[0], identity_swap, 4) == 0);
            CHECK_EQ(c.alpha_test, 0u);
            CHECK_EQ(c.fog, SL_FOG_NONE);
            CHECK_EQ(c.constant_alpha, 0u);
            CHECK_EQ(c.write, SL_COMBINER_WRITE_VALUE);
            CHECK_EQ(c.channel_count, 0u);
            CHECK_EQ(c.texgen_count, 0u);
            CHECK_EQ(c.indirect_count, 0u);
            CHECK_EQ(d.texture_count, 0u);
        }
        sl_capture_destroy(capture);
        CHECK_EQ(vertices(r, 0)[0].color[3], 64);
        CHECK_EQ(problems(), 0u);
    }
}

TEST_CASE("kit jsys j2d: an unknown output is refused") {
    Library library;
    // A value past the enum's, as C code can pass one.
    const int three = 3;
    sl_combiner_output unknown;
    std::memcpy(&unknown, &three, sizeof three);
    const sl_jsys_j2d_desc desc{.frame_width = 640, .frame_height = 480, .output = unknown};
    CHECK(sl_jsys_j2d_create(&desc) == nullptr);
    CHECK(sl_jsys_j2d_create(nullptr) == nullptr);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: a frame whose views or frame meshes are full refuses the draw") {
    const sl_mat34 m = identity();
    const Box b = box(0, 0, 10, 10);
    {
        Fixture f(1, 0);
        f.frame_port();
        CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
        CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_ERROR_BUSY);
        sl_resolved_frame r;
        f.present(r);
        CHECK_EQ(r.view_count, 1u);
        CHECK_EQ(r.frame_mesh_count, 1u);
        CHECK_EQ(r.draw_count, 1u);
        CHECK_EQ(f.stats().draws, 1u);
        CHECK_EQ(f.stats().refused, 1u);
        CHECK_EQ(overflows(), 1u);
    }
    {
        // The view stays; nothing else of the draw.
        Fixture f(0, 1);
        f.frame_port();
        const sl_jsys_j2d_vertex pair[2] = {vertex(0, 0), vertex(1, 1)};
        CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, b.v, SL_JSYS_J2D_OPAQUE), SL_OK);
        CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 2, 0, SL_JSYS_J2D_OPAQUE), SL_ERROR_BUSY);
        sl_resolved_frame r;
        f.present(r);
        CHECK_EQ(r.view_count, 2u);
        CHECK_EQ(r.frame_mesh_count, 1u);
        CHECK_EQ(r.draw_count, 1u);
        CHECK_EQ(f.stats().draws, 1u);
        CHECK_EQ(f.stats().refused, 1u);
        CHECK_EQ(overflows(), 1u);
    }
}

TEST_CASE("kit jsys j2d: NULLs, counts of lines it cannot draw and unknown blends are invalid arguments") {
    Fixture f;
    f.frame_port();
    const sl_mat34 m = identity();
    const Box b = box(0, 0, 10, 10);
    const sl_jsys_j2d_vertex pair[3] = {vertex(0, 0), vertex(1, 1), vertex(2, 2)};
    const sl_jsys_j2d_blend opaque = SL_JSYS_J2D_OPAQUE;
    CHECK_EQ(sl_jsys_j2d_quad(nullptr, f.frame, &m, b.v, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, nullptr, &m, b.v, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, nullptr, b.v, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_quad(f.j2d, f.frame, &m, nullptr, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(nullptr, f.frame, &m, pair, 2, 0, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, nullptr, &m, pair, 2, 0, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, nullptr, pair, 2, 0, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, nullptr, 2, 0, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 0, 0, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 3, 0, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 1, 1, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 0, 1, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 65537, 1, opaque), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 65538, 0, opaque), SL_ERROR_INVALID_ARGUMENT);
    // A strip of three is two lines.
    CHECK_EQ(sl_jsys_j2d_lines(f.j2d, f.frame, &m, pair, 3, 1, opaque), SL_OK);
    // Nothing invalid counts, and the setters ignore a NULL object.
    sl_jsys_j2d_set_bounds(nullptr, 0, 0, 1, 1, 0, 0, 1, 1);
    sl_jsys_j2d_set_ortho(nullptr, 0, 0, 1, 1, -1, 1);
    CHECK_EQ(sl_jsys_j2d_get_stats(f.j2d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_jsys_j2d_stats unsized{};
    unsized.struct_size = 0;
    CHECK_EQ(sl_jsys_j2d_get_stats(f.j2d, &unsized), SL_ERROR_INVALID_ARGUMENT);
    sl_jsys_j2d_stats zero{.draws = 1, .empty = 1, .refused = 1, .glyphs = 1, .runs = 1};
    CHECK_EQ(sl_jsys_j2d_get_stats(nullptr, &zero), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(zero.draws, 0u);
    CHECK_EQ(zero.empty, 0u);
    CHECK_EQ(zero.refused, 0u);
    CHECK_EQ(zero.glyphs, 0u);
    CHECK_EQ(zero.runs, 0u);
    const sl_jsys_j2d_stats s = f.stats();
    CHECK_EQ(s.draws, 1u);
    CHECK_EQ(s.empty, 0u);
    CHECK_EQ(s.refused, 0u);
    sl_resolved_frame r;
    f.present(r);
    REQUIRE_EQ(r.frame_mesh_count, 1u);
    CHECK_EQ(r.frame_meshes[0].vertex_count, 4u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys j2d: the object needs the render module") {
    sl_init_desc init{};
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    const sl_jsys_j2d_desc desc{.frame_width = 640, .frame_height = 480, .output = SL_COMBINER_OUTPUT_RGBA8};
    CHECK(sl_jsys_j2d_create(&desc) == nullptr);
    sl_jsys_j2d_destroy(nullptr);
    sl_shutdown();
}
