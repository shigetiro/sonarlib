// SPDX-License-Identifier: GPL-3.0-or-later
// The GX front end (gx_frontend.h): GX streams recorded as native frames on the null sink, the views each change of
// projection, viewport or scissor starts, the draws that merge, those that transform on the CPU and those dropped, the
// materials, combiners and textures, and the projection, viewport, scissor and texture coordinates as Dolphin computes
// them.
#include <sonar/dev/gx_frontend.h>
#include <sonar/dev/render.h>
#include <sonar/dev/render_capture.h>
#include <sonar/sonar.h>

#include "dff_log.hpp"
#include "sl_test.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int sl_test_gx_frontend_c(void);

namespace {

// GX command bytes, big-endian.
struct List {
    std::vector<uint8_t> bytes;

    List& u8(uint32_t v) {
        bytes.push_back(static_cast<uint8_t>(v));
        return *this;
    }
    List& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    List& u32(uint32_t v) { return u16(v >> 16).u16(v); }
    List& f32(float v) { return u32(std::bit_cast<uint32_t>(v)); }
    List& bp(uint32_t value) { return u8(0x61).u32(value); }
    List& cp(uint32_t reg, uint32_t value) { return u8(0x08).u8(reg).u32(value); }
    List& xf(uint32_t address, std::initializer_list<float> values) {
        u8(0x10).u32(static_cast<uint32_t>(values.size() - 1) << 16 | address);
        for (float v : values)
            f32(v);
        return *this;
    }
    List& draw(uint32_t primitive, uint32_t count) { return u8(primitive).u16(count); }
    // A vertex of format 0: an XYZ float position and an RGBA8 color.
    List& vertex(float x, float y, float z, uint32_t rgba = 0xFFFFFFFF) { return f32(x).f32(y).f32(z).u32(rgba); }
};

// sl_init and the null sink's render module for one test case; sl_shutdown at its end.
class Library {
  public:
    explicit Library(uint32_t render_flags = 0) {
        sl_init_desc init{};
        init.app_name = "gx-frontend-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = render_flags;
        REQUIRE_EQ(sl_render_init(render_flags != 0 ? &desc : nullptr), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// C_MTXPerspective's depth terms for a near plane at 0.1 and a far one at 10.
const float near_term = -0.1f / 9.9f, far_term = -1.0f / 9.9f;

void set_xf(sl_gx_register_state& r, uint32_t address, float value) {
    r.xf[address - 0x1000] = std::bit_cast<uint32_t>(value);
}

// GX after GXInit and a 640 x 480 render mode: the viewport, scissor and offset of the whole EFB, a perspective
// projection, color and depth written, depth tested LEQUAL and back faces culled.
sl_gx_register_state standard_registers() {
    sl_gx_register_state r;
    sl_gx_register_state_init(&r);
    r.bp[0x00] = 1u << 14;               // cull back faces, as the GPU numbers them
    r.bp[0x40] = 1u | 3u << 1 | 1u << 4; // depth test LEQUAL, depth write
    r.bp[0x41] = 1u << 3;                // color write
    r.bp[0x20] = 342u << 12 | 342u;      // scissor top left
    r.bp[0x21] = 981u << 12 | 821u;      // bottom right, inclusive
    r.bp[0x59] = 171u << 10 | 171u;      // scissor offset, halved
    r.bp[0x4F] = 0x8010u;                // clear alpha 0x80, red 0x10
    r.bp[0x50] = 0x2030u;                // clear green 0x20, blue 0x30
    r.bp[0x51] = 0xFFFFFFu;              // clear depth: far
    set_xf(r, 0x101A, 320.0f);
    set_xf(r, 0x101B, -240.0f);
    set_xf(r, 0x101C, 16777215.0f);
    set_xf(r, 0x101D, 342.0f + 320.0f);
    set_xf(r, 0x101E, 342.0f + 240.0f);
    set_xf(r, 0x101F, 16777215.0f);
    const float perspective[6] = {1.5f, 0.25f, 2.0f, -0.5f, near_term, far_term};
    for (uint32_t i = 0; i < 6; ++i)
        set_xf(r, 0x1020 + i, perspective[i]);
    return r;
}

// Format 0: direct positions (and position matrix indices, when asked) and colors.
sl_gx_vertex_state standard_vertex(bool matrix_index = false) {
    sl_gx_vertex_state v{};
    v.vcd_lo = 1u << 9 | 1u << 13 | (matrix_index ? 1u : 0u);
    v.vat_a[0] = 1u | 4u << 1 | 1u << 13 | 5u << 14; // XYZ float, RGBA8
    return v;
}

// XF memory with a translation in each of the first position matrices: matrix n moves x by n + 1.
std::vector<uint32_t> standard_xf_memory() {
    std::vector<uint32_t> words(SL_GXF_XF_MEMORY_WORDS);
    for (uint32_t n = 0; n < 8; ++n) {
        const float m[12] = {1, 0, 0, static_cast<float>(n + 1), 0, 1, 0, 0, 0, 0, 1, -5};
        for (uint32_t i = 0; i < 12; ++i)
            words[n * 12 + i] = std::bit_cast<uint32_t>(m[i]);
    }
    return words;
}

sl_gxf* standard_frontend(bool matrix_index = false, const sl_gxf_desc* desc = nullptr) {
    sl_gxf* gxf = sl_gxf_create(desc);
    REQUIRE(gxf != nullptr);
    const sl_gx_register_state r = standard_registers();
    const sl_gx_vertex_state v = standard_vertex(matrix_index);
    const std::vector<uint32_t> xf = standard_xf_memory();
    sl_gxf_set_state(gxf, &r, &v, xf.data());
    return gxf;
}

sl_gx_dl_result run(sl_gxf* gxf, const List& list, size_t* offset = nullptr) {
    return sl_gxf_commands(gxf, list.bytes.data(), list.bytes.size(), offset);
}

// Records the gathered draws, submits them and presents the frame.
sl_resolved_frame record(sl_gxf* gxf, sl_result expected = SL_OK) {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    CHECK_EQ(sl_gxf_record(gxf, frame), expected);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    sl_resolved_frame resolved{};
    REQUIRE_EQ(sl_render_present_resolved(1.0f, &resolved), SL_OK);
    return resolved;
}

sl_render_stats stats() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s;
}

bool same(const sl_mat44& a, const sl_mat44& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// The frame's clear view: the whole display, with no viewport and no scissor, under the identity camera and
// projection, clearing colour and depth.
void check_clear_view(const sl_view_desc& v) {
    CHECK_EQ(v.flags, SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH);
    CHECK_EQ(v.target, uint32_t{SL_TARGET_MAIN});
    CHECK_EQ(static_cast<int>(v.anchor), static_cast<int>(SL_ANCHOR_STRETCH));
    CHECK_EQ(v.viewport.width, 0.0f);
    CHECK_EQ(v.viewport.height, 0.0f);
    CHECK_EQ(v.scissor.width, 0u);
    CHECK_EQ(v.scissor.height, 0u);
    const sl_mat34 camera = sl_mat34_identity();
    CHECK_EQ(std::memcmp(&v.camera.view, &camera, sizeof camera), 0);
    CHECK(same(v.camera.projection, sl_mat44_identity()));
}

sl_gx_material drawing_material() {
    sl_gx_material m{};
    m.color_write = 1;
    m.depth_test = 1;
    m.depth_func = SL_GX_LEQUAL;
    m.depth_write = 1;
    m.alpha_comp0 = m.alpha_comp1 = SL_GX_ALWAYS;
    return m;
}

} // namespace

TEST_CASE("gx front end: a stream's draws record as views, meshes and transformed draws") {
    Library library;
    sl_gxf* gxf = standard_frontend();
    List list;
    // Two triangles with the same state merge; a matrix loaded into XF memory moves the first.
    list.xf(0x0000, {1, 0, 0, 10, 0, 1, 0, 20, 0, 0, 1, 30});
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0x11223344).vertex(1, 0, 0).vertex(0, 1, 0);
    list.draw(SL_GX_TRIANGLE_FAN, 3).vertex(2, 0, 0).vertex(3, 0, 0).vertex(2, 1, 0);
    // Alpha blending starts a draw in the same view; an orthographic projection starts a view.
    list.bp(0x41000000u | 1u | 1u << 3 | 5u << 5 | 4u << 8);
    list.draw(SL_GX_QUADS, 4).vertex(0, 0, 1).vertex(1, 0, 1).vertex(1, 1, 1).vertex(0, 1, 1);
    list.xf(0x1026, {std::bit_cast<float>(1u)});
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 2).vertex(1, 0, 2).vertex(0, 1, 2);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.view_count, 3u); // the frame's clear view, then the two gathered
    REQUIRE_EQ(f.draw_count, 3u);
    sl_gx_register_state r = standard_registers();
    CHECK(same(f.views[1].camera.projection, sl_gxf_projection(&r)));
    r.xf[0x26] = 1;
    CHECK(same(f.views[2].camera.projection, sl_gxf_projection(&r)));
    check_clear_view(f.views[0]);
    CHECK_EQ(f.views[1].flags, 0u);
    CHECK_EQ(f.views[2].flags, 0u);
    CHECK_EQ(f.views[0].clear_color.x, 16.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.y, 32.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.z, 48.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.w, 1.0f); // RGB8 keeps no alpha: 255
    CHECK_EQ(f.views[0].clear_depth, 1.0f);
    CHECK_EQ(f.views[1].viewport.width, 640.0f);
    CHECK_EQ(f.views[1].scissor.height, 480u);

    CHECK_EQ(f.draws[0].view.id, 2u);
    CHECK_EQ(f.draws[0].desc.range.first, 0u);
    CHECK_EQ(f.draws[0].desc.range.count, 6u);
    REQUIRE_EQ(f.draws[0].desc.xform_count, 1u);
    const sl_mat34& world = f.xforms[f.draws[0].desc.xforms[0].id - 1];
    CHECK_EQ(world.m[0][3], 10.0f);
    CHECK_EQ(world.m[2][3], 30.0f);
    CHECK_EQ(f.draws[1].view.id, 2u);
    CHECK_EQ(f.draws[1].desc.range.first, 6u);
    CHECK_EQ(f.draws[1].desc.range.count, 6u); // a quad's two triangles
    CHECK(f.draws[1].desc.material.id != f.draws[0].desc.material.id);
    CHECK_EQ(f.draws[2].view.id, 3u);
    CHECK_EQ(f.draws[2].desc.mesh.id, f.draws[0].desc.mesh.id);
    CHECK_EQ(f.draws[2].desc.material.id, f.draws[1].desc.material.id);

    const sl_gxf_vertex* vertices = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &vertices), 13u);
    CHECK_EQ(vertices[3].position[0], 2.0f); // model space: the draw's transform moves it
    CHECK_EQ(vertices[0].color[0][0], 0x11);
    CHECK_EQ(vertices[0].color[0][3], 0x44);
    CHECK_EQ(vertices[0].color[1][0], 0x11); // without a channel, both colors are the vertex's
    CHECK_EQ(vertices[12].position[2], 2.0f);
    CHECK_EQ(stats().problems, 0u);
    CHECK_EQ(stats().materials, 2u);

    // The next frame starts empty: its one view is the clear view.
    const sl_resolved_frame empty = record(gxf);
    CHECK_EQ(empty.view_count, 1u);
    CHECK_EQ(empty.draw_count, 0u);
    CHECK_EQ(sl_gxf_recorded_vertices(gxf, &vertices), 0u);
    sl_gxf_destroy(gxf);
    CHECK_EQ(stats().problems, 0u);
}

TEST_CASE("gx front end: a recorded draw's material takes its depth test's compare") {
    Library library(SL_RENDER_CAPTURE_FRAMES);
    sl_gxf* gxf = standard_frontend();
    List list;
    // GXInit's LEQUAL, then LESS: two materials that differ only in their compare.
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
    list.bp(0x40000000u | 1u | 1u << 1 | 1u << 4);
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 1).vertex(1, 0, 1).vertex(0, 1, 1);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.draw_count, 2u);
    CHECK(f.draws[0].desc.material.id != f.draws[1].desc.material.id);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 2u);
    CHECK_EQ(int{capture->draws[0].material.depth_compare}, int{SL_DEPTH_LEQUAL});
    CHECK_EQ(int{capture->draws[1].material.depth_compare}, int{SL_DEPTH_LESS});
    CHECK_EQ(capture->draws[1].material.flags & (SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE), 0u);
    sl_capture_free(capture);
    sl_gxf_destroy(gxf);
    CHECK_EQ(stats().problems, 0u);
}

TEST_CASE("gx front end: a frame shared with another recorder takes later records after the first") {
    Library library;
    sl_gxf* gxf = standard_frontend();
    // Two draws in two views: the second an orthographic projection's.
    const auto two_draws = [](float z) {
        List list;
        list.xf(0x1026, {std::bit_cast<float>(0u)});
        list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, z).vertex(1, 0, z).vertex(0, 1, z);
        list.xf(0x1026, {std::bit_cast<float>(1u)});
        list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, z).vertex(1, 0, z).vertex(0, 1, z);
        return list;
    };
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    REQUIRE_EQ(run(gxf, two_draws(0)), SL_GX_DL_OK);
    CHECK_EQ(sl_gxf_record(gxf, frame), SL_OK);
    // Another recorder's view, between the records.
    sl_view_desc other{};
    other.target = SL_TARGET_MAIN;
    other.camera.view = sl_mat34_identity();
    other.camera.projection = sl_mat44_identity();
    other.viewport = {0.0f, 0.0f, 320.0f, 240.0f, 0.0f, 1.0f};
    other.scissor = {0, 0, 320, 240};
    REQUIRE(sl_frame_view(frame, &other).id != 0);
    REQUIRE_EQ(run(gxf, two_draws(1)), SL_GX_DL_OK);
    CHECK_EQ(sl_gxf_record_more(gxf, frame), SL_OK);
    const sl_gxf_vertex* vertices = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &vertices), 6u); // the last record's
    CHECK_EQ(vertices[0].position[2], 1.0f);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    sl_resolved_frame f{};
    REQUIRE_EQ(sl_render_present_resolved(1.0f, &f), SL_OK);

    // The first record's clear view and its two, the other recorder's, then the later record's two with no clear.
    REQUIRE_EQ(f.view_count, 6u);
    check_clear_view(f.views[0]);
    for (uint32_t i = 1; i < 6; ++i)
        CHECK_EQ(f.views[i].flags, 0u);
    CHECK_EQ(f.views[3].viewport.width, 320.0f); // the other recorder's, in the order recorded
    CHECK_EQ(f.views[4].viewport.width, 640.0f);
    sl_gx_register_state r = standard_registers();
    CHECK(same(f.views[4].camera.projection, sl_gxf_projection(&r)));
    r.xf[0x26] = 1;
    CHECK(same(f.views[5].camera.projection, sl_gxf_projection(&r)));
    REQUIRE_EQ(f.draw_count, 4u);
    CHECK_EQ(f.draws[0].view.id, 2u);
    CHECK_EQ(f.draws[1].view.id, 3u);
    CHECK_EQ(f.draws[2].view.id, 5u);
    CHECK_EQ(f.draws[3].view.id, 6u);
    CHECK_EQ(f.draws[0].desc.mesh.id, f.draws[1].desc.mesh.id);
    CHECK(f.draws[2].desc.mesh.id != f.draws[0].desc.mesh.id); // each record's own mesh, both kept to submit
    CHECK_EQ(f.draws[2].desc.mesh.id, f.draws[3].desc.mesh.id);
    CHECK_EQ(stats().meshes, 2u);
    CHECK_EQ(stats().frames_invalid, 0u);
    CHECK_EQ(stats().problems, 0u);

    // The next frame's sl_gxf_record releases both; the render module destroys them once no frame draws them.
    record(gxf);
    CHECK_EQ(stats().pending_releases, 2u);
    for (uint32_t i = 0; i < 3; ++i)
        record(gxf);
    CHECK_EQ(stats().meshes, 0u);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: a frame's first record clears the display") {
    Library library;
    sl_gxf* gxf = standard_frontend();
    // Two draws in two views, a perspective of the whole frame and an orthographic one.
    List list;
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
    list.xf(0x1026, {std::bit_cast<float>(1u)});
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 1).vertex(1, 0, 1).vertex(0, 1, 1);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);
    sl_resolved_frame f = record(gxf);
    // The clear view first, with the copy clear's colour and depth; the gathered views after it clear nothing and
    // are centered, whatever their shape.
    REQUIRE_EQ(f.view_count, 3u);
    check_clear_view(f.views[0]);
    CHECK_EQ(f.views[0].clear_color.x, 16.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.y, 32.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.z, 48.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.w, 1.0f);
    CHECK_EQ(f.views[0].clear_depth, 1.0f);
    sl_gx_register_state r = standard_registers();
    CHECK(same(f.views[1].camera.projection, sl_gxf_projection(&r)));
    for (uint32_t i = 1; i < 3; ++i) {
        CHECK_EQ(f.views[i].flags, 0u);
        CHECK_EQ(static_cast<int>(f.views[i].anchor), static_cast<int>(SL_ANCHOR_CENTER));
        CHECK_EQ(f.views[i].viewport.x, 0.0f);
        CHECK_EQ(f.views[i].viewport.width, 640.0f);
        CHECK_EQ(f.views[i].viewport.height, 480.0f);
        CHECK_EQ(f.views[i].scissor.width, 640u);
        CHECK_EQ(f.views[i].scissor.height, 480u);
    }
    REQUIRE_EQ(f.draw_count, 2u);
    CHECK_EQ(f.draws[0].view.id, 2u); // no draw is in the clear view
    CHECK_EQ(f.draws[1].view.id, 3u);

    // With nothing gathered the clear view is the only view the record adds, and a later record adds none.
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    CHECK_EQ(sl_gxf_record(gxf, frame), SL_OK);
    CHECK_EQ(sl_gxf_record_more(gxf, frame), SL_OK);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present_resolved(1.0f, &f), SL_OK);
    REQUIRE_EQ(f.view_count, 1u);
    CHECK_EQ(f.draw_count, 0u);
    check_clear_view(f.views[0]);
    CHECK_EQ(f.views[0].clear_color.x, 16.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.y, 32.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.z, 48.0f / 255.0f);
    CHECK_EQ(f.views[0].clear_color.w, 1.0f);
    CHECK_EQ(f.views[0].clear_depth, 1.0f);

    // NULL arguments.
    frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    CHECK_EQ(sl_gxf_record(nullptr, frame), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_gxf_record_more(nullptr, frame), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_gxf_record(gxf, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_gxf_record_more(gxf, nullptr), SL_ERROR_INVALID_ARGUMENT);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: vertices with their own matrices transform on the CPU, by primitive kind") {
    Library library;
    sl_gxf* gxf = standard_frontend(true);
    List list;
    // A vertex's own matrix index comes first: matrices 0 and 1 (XF row 3) move x by 1 and 2, and z by -5.
    list.draw(SL_GX_TRIANGLES, 3).u8(0).vertex(0, 0, 0).u8(3).vertex(1, 0, 0).u8(3).vertex(0, 1, 0);
    list.draw(SL_GX_TRIANGLES, 3).u8(0).vertex(0, 0, 0).u8(0).vertex(1, 0, 0).u8(0).vertex(0, 1, 0);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.view_count, 2u); // the clear view and the draws'
    REQUIRE_EQ(f.draw_count, 2u);
    CHECK_EQ(f.draws[0].desc.xform_count, 0u); // positions are in view space already
    CHECK_EQ(f.draws[1].desc.xform_count, 1u); // all three share matrix 0
    CHECK_EQ(f.draws[1].desc.mesh.id, f.draws[0].desc.mesh.id);
    const sl_gxf_vertex* v = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &v), 6u);
    CHECK_EQ(v[0].position[0], 1.0f);
    CHECK_EQ(v[0].position[2], -5.0f);
    CHECK_EQ(v[1].position[0], 3.0f);
    CHECK_EQ(v[4].position[0], 1.0f); // the shared draw keeps model space
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: one front end's state, given to another, decodes the same draws from the same bytes") {
    Library library(SL_RENDER_CAPTURE_FRAMES);
    sl_gxf* first = standard_frontend();
    // Commands that set a register (alpha blending), a vertex format (a matrix index first) and XF memory
    // (matrix 2 moves x by 7).
    List setup;
    setup.bp(0x41000000u | 1u | 1u << 3 | 5u << 5 | 4u << 8);
    setup.cp(0x50, standard_vertex(true).vcd_lo);
    setup.xf(0x0018, {1, 0, 0, 7, 0, 1, 0, 0, 0, 0, 1, -5});
    REQUIRE_EQ(run(first, setup), SL_GX_DL_OK);

    sl_gx_register_state r{};
    sl_gx_vertex_state v{};
    std::vector<uint32_t> xf(SL_GXF_XF_MEMORY_WORDS);
    sl_gxf_get_state(first, &r, &v, xf.data());
    CHECK_EQ(v.vcd_lo, standard_vertex(true).vcd_lo);
    CHECK_EQ(xf[0x18 + 3], std::bit_cast<uint32_t>(7.0f));
    sl_gxf* second = sl_gxf_create(nullptr);
    REQUIRE(second != nullptr);
    sl_gxf_set_state(second, &r, &v, xf.data());

    // One draw transformed on the CPU by matrices 2 and 0, one sharing matrix 0.
    List list;
    list.draw(SL_GX_TRIANGLES, 3).u8(6).vertex(0, 0, 0).u8(0).vertex(1, 0, 0).u8(6).vertex(0, 1, 0);
    list.draw(SL_GX_TRIANGLES, 3).u8(0).vertex(0, 0, 1).u8(0).vertex(1, 0, 1).u8(0).vertex(0, 1, 1);
    REQUIRE_EQ(run(first, list), SL_GX_DL_OK);
    REQUIRE_EQ(run(second, list), SL_GX_DL_OK);

    // Each front end makes its own materials, so the draws compare by their captures, which describe them.
    struct Draw {
        uint32_t view, first, count, xform_count, cls, flags;
        sl_mat34 world;
    };
    const auto draws = [](const sl_resolved_frame& f) {
        std::vector<Draw> out;
        for (uint32_t i = 0; i < f.draw_count; ++i) {
            const sl_draw_desc& d = f.draws[i].desc;
            Draw draw{f.draws[i].view.id,           d.range.first, d.range.count,      d.xform_count,
                      static_cast<uint32_t>(d.cls), d.flags,       sl_mat34_identity()};
            if (d.xform_count == 1)
                draw.world = f.xforms[d.xforms[0].id - 1];
            out.push_back(draw);
        }
        return out;
    };
    const std::vector<Draw> a = draws(record(first));
    sl_capture* ca = sl_capture_take();
    const sl_gxf_vertex* vertices = nullptr;
    const uint32_t count = sl_gxf_recorded_vertices(first, &vertices);
    const std::vector<sl_gxf_vertex> va(vertices, vertices + count);
    const std::vector<Draw> b = draws(record(second));
    sl_capture* cb = sl_capture_take();
    REQUIRE(ca != nullptr);
    REQUIRE(cb != nullptr);
    CHECK_EQ(ca->triangle_count, 2u);
    sl_capture_difference difference{};
    CHECK_EQ(sl_capture_compare(ca, cb, nullptr, &difference), 1);
    sl_capture_free(ca);
    sl_capture_free(cb);
    REQUIRE_EQ(sl_gxf_recorded_vertices(second, &vertices), 6u);
    REQUIRE_EQ(count, 6u);
    CHECK_EQ(std::memcmp(va.data(), vertices, sizeof(sl_gxf_vertex) * count), 0);
    CHECK_EQ(va[0].position[0], 7.0f); // matrix 2's
    REQUIRE_EQ(a.size(), 2u);
    REQUIRE_EQ(b.size(), a.size());
    for (size_t i = 0; i < a.size(); ++i) {
        CHECK_EQ(a[i].view, b[i].view);
        CHECK_EQ(a[i].first, b[i].first);
        CHECK_EQ(a[i].count, b[i].count);
        CHECK_EQ(a[i].xform_count, b[i].xform_count);
        CHECK_EQ(a[i].cls, b[i].cls);
        CHECK_EQ(a[i].flags, b[i].flags);
        CHECK(std::memcmp(&a[i].world, &b[i].world, sizeof(sl_mat34)) == 0);
    }
    CHECK_EQ(a[0].xform_count, 0u);
    CHECK_EQ(a[1].xform_count, 1u);

    // NULL outputs are skipped, and a NULL front end leaves the outputs as they are.
    sl_gx_vertex_state only{};
    sl_gxf_get_state(first, nullptr, &only, nullptr);
    CHECK_EQ(only.vcd_lo, v.vcd_lo);
    sl_gx_register_state untouched{};
    untouched.bp[0x41] = 0x12345678u;
    sl_gx_vertex_state untouched_vertex{};
    untouched_vertex.vcd_lo = 0x1234u;
    std::vector<uint32_t> untouched_xf(SL_GXF_XF_MEMORY_WORDS, 0xABCDu);
    sl_gxf_get_state(nullptr, &untouched, &untouched_vertex, untouched_xf.data());
    CHECK_EQ(untouched.bp[0x41], 0x12345678u);
    CHECK_EQ(untouched.bp[0x40], 0u);
    CHECK_EQ(untouched_vertex.vcd_lo, 0x1234u);
    CHECK_EQ(untouched_xf[0], 0xABCDu);
    CHECK_EQ(untouched_xf[SL_GXF_XF_MEMORY_WORDS - 1], 0xABCDu);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(second);
    sl_gxf_destroy(first);
}

TEST_CASE("gx front end: lines and points draw as quads of their width and size, as Dolphin expands them") {
    Library library;
    sl_gxf* gxf = standard_frontend(true);
    List list;
    // Width and size 0 draw nothing. Then lines 2 pixels wide and points 3 pixels across.
    list.draw(SL_GX_LINES, 2).u8(0).vertex(0, 0, 0).u8(0).vertex(1, 0, 0);
    list.draw(SL_GX_POINTS, 1).u8(0).vertex(0, 0, 0);
    list.bp(0x22u << 24 | 12u | 18u << 8);
    // A line wider on screen than tall widens up and down, one taller than wide left and right. The point's
    // matrix 1 moves its x by 2.
    list.draw(SL_GX_LINES, 4).u8(0).vertex(0, 0, 0).u8(0).vertex(1, 0, 0).u8(0).vertex(0, 0, 0).u8(0).vertex(0, 1, 0);
    list.draw(SL_GX_POINTS, 1).u8(3).vertex(5, 5, 0);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.view_count, 2u); // the clear view and the draw's
    REQUIRE_EQ(f.draw_count, 1u); // lines and points are view-space triangles, not culled, so they merge
    CHECK_EQ(f.draws[0].desc.xform_count, 0u);
    CHECK_EQ(f.draws[0].desc.range.count, 18u);
    const sl_gxf_vertex* v = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &v), 12u);
    // At w = 5, through a 640 x 480 viewport and a projection scaling x by 1.5 and y by 2, a pixel is 5 / 480
    // of view space across and 5 / 480 up. Up on screen is +y in view space.
    const float px = 5.0f / 480.0f, py = 5.0f / 480.0f;
    const auto at = [&](uint32_t i, float x, float y) {
        CHECK(std::fabs(v[i].position[0] - x) < 1e-5f);
        CHECK(std::fabs(v[i].position[1] - y) < 1e-5f);
        CHECK_EQ(v[i].position[2], -5.0f);
    };
    at(0, 1.0f, py); // the left end, above and below
    at(1, 1.0f, -py);
    at(2, 2.0f, py); // the right end
    at(3, 2.0f, -py);
    at(4, 1.0f - px, 0.0f); // the lower end, left and right
    at(5, 1.0f + px, 0.0f);
    at(6, 1.0f - px, 1.0f);
    at(7, 1.0f + px, 1.0f);
    at(8, 7.0f - 1.5f * px, 5.0f + 1.5f * py); // the point's top left, top right, bottom left and bottom right
    at(9, 7.0f + 1.5f * px, 5.0f + 1.5f * py);
    at(10, 7.0f - 1.5f * px, 5.0f - 1.5f * py);
    at(11, 7.0f + 1.5f * px, 5.0f - 1.5f * py);
    CHECK_EQ(v[11].color[0][0], 0xFF);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: colors come from the vertex or the channels' material registers") {
    Library library;
    sl_gxf* gxf = standard_frontend();
    List list;
    // One channel: COLOR0 from its material register, ALPHA0 from the vertex.
    list.xf(0x1009, {std::bit_cast<float>(1u)});
    list.xf(0x100C, {std::bit_cast<float>(0x11223344u)});
    list.xf(0x100E, {std::bit_cast<float>(0u)});
    list.xf(0x1010, {std::bit_cast<float>(1u)});
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0xAABBCCDD).vertex(1, 0, 0).vertex(0, 1, 0);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);
    (void)record(gxf);
    const sl_gxf_vertex* v = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &v), 3u);
    CHECK_EQ(v[0].color[0][0], 0x11);
    CHECK_EQ(v[0].color[0][2], 0x33);
    CHECK_EQ(v[0].color[0][3], 0xDD);
    CHECK_EQ(std::memcmp(v[0].color[1], v[0].color[0], 4), 0); // one channel stands in for COLOR1A1 too
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: both channels are lit, and a stage's channel picks one in its combiner") {
    Library library;
    sl_gxf* gxf = standard_frontend();
    List list;
    // Two channels. COLOR0 is the vertex's color lit by light 0 (no diffuse function, no attenuation) over an
    // ambient red of 64; ALPHA0 the vertex's. COLOR1 is its material register, ALPHA1 the vertex's.
    list.xf(0x1009, {std::bit_cast<float>(2u)});
    list.xf(0x100A, {std::bit_cast<float>(0x40000000u)});
    list.xf(0x100D, {std::bit_cast<float>(0x11223344u)});
    list.xf(0x100E,
            {std::bit_cast<float>(7u), std::bit_cast<float>(0u), std::bit_cast<float>(1u), std::bit_cast<float>(1u)});
    list.xf(0x603, {std::bit_cast<float>(0x80FF4000u)});
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0xC8643280).vertex(1, 0, 0).vertex(0, 1, 0);
    // Stage 0 rasterizes COLOR1A1, then the reserved selection 7, zeros: each its own material.
    list.bp(0x28u << 24 | 1u << 7);
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0xC8643280).vertex(1, 0, 0).vertex(0, 1, 0);
    list.bp(0x28u << 24 | 7u << 7);
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0xC8643280).vertex(1, 0, 0).vertex(0, 1, 0);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);
    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.draw_count, 3u);
    CHECK(f.draws[1].desc.material.id != f.draws[0].desc.material.id);
    CHECK(f.draws[2].desc.material.id != f.draws[1].desc.material.id);
    CHECK_EQ(stats().materials, 3u);
    const sl_gxf_vertex* v = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &v), 9u);
    // Red: 200 scaled by 64 + 128 = 192, read as 193 256ths; green by 255, read as 256; blue by 64.
    for (uint32_t i : {0u, 3u, 6u}) {
        CHECK_EQ(v[i].color[0][0], 150);
        CHECK_EQ(v[i].color[0][1], 100);
        CHECK_EQ(v[i].color[0][2], 12);
        CHECK_EQ(v[i].color[0][3], 0x80);
        // COLOR1A1: the vertex has no color 1, so ALPHA1 reads its color 0.
        CHECK_EQ(v[i].color[1][0], 0x11);
        CHECK_EQ(v[i].color[1][2], 0x33);
        CHECK_EQ(v[i].color[1][3], 0x80);
    }
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: draws that change nothing on screen are dropped") {
    Library library;
    sl_gxf* gxf = standard_frontend();
    const List triangle = List{}.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
    List list;
    list.bp(0x40000000u).bp(0x41000000u); // no color or depth write
    list.bytes.insert(list.bytes.end(), triangle.bytes.begin(), triangle.bytes.end());
    list.bp(0x41000008u).bp(0x00000000u | 3u << 14); // every triangle culled
    list.bytes.insert(list.bytes.end(), triangle.bytes.begin(), triangle.bytes.end());
    list.bp(0x00000000u).bp(0x21000000u | 300u << 12 | 300u); // scissor bottom right above its top left
    list.bytes.insert(list.bytes.end(), triangle.bytes.begin(), triangle.bytes.end());
    list.draw(SL_GX_TRIANGLES, 2).vertex(0, 0, 0).vertex(1, 0, 0); // no whole triangle
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);
    const sl_resolved_frame f = record(gxf);
    CHECK_EQ(f.view_count, 1u); // the frame's clear alone
    CHECK_EQ(f.draw_count, 0u);
    CHECK_EQ(stats().meshes, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: FIFO streams call display lists and skip opcodes GX does not define") {
    Library library;
    struct Memory {
        List list;
    } memory;
    memory.list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
    while (memory.list.bytes.size() % 32)
        memory.list.u8(0);
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = static_cast<Memory*>(user)->list.bytes;
        return address == 0x1000 && size <= bytes.size() ? bytes.data() : nullptr;
    };
    sl_gxf* gxf = standard_frontend(false, &desc);
    List list;
    list.u8(0x01).u8(0x44).u8(0x40).u32(0x1000).u32(static_cast<uint32_t>(memory.list.bytes.size()));
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);
    const sl_resolved_frame f = record(gxf);
    CHECK_EQ(f.draw_count, 1u);

    size_t offset = 99;
    CHECK_EQ(run(gxf, List{}.u8(0).u8(0x40).u32(0x2000).u32(32), &offset), SL_GX_DL_STOPPED);
    CHECK_EQ(offset, size_t{1});
    // More vertices than the front end holds.
    sl_gxf_desc small = desc;
    small.max_vertices = 2;
    sl_gxf* tiny = standard_frontend(false, &small);
    CHECK_EQ(run(tiny, memory.list), SL_GX_DL_TOO_MANY_VERTICES);
    CHECK_EQ(sl_gxf_commands(tiny, nullptr, 1, &offset), SL_GX_DL_INVALID_ARGUMENT);
    sl_gxf_destroy(tiny);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: preloads and palette loads copy from memory into texture memory") {
    Library library;
    std::vector<uint8_t> memory(0x400);
    for (size_t i = 0; i < memory.size(); ++i)
        memory[i] = static_cast<uint8_t>(i + 1);
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = *static_cast<std::vector<uint8_t>*>(user);
        return address >= 0x8000 && address - 0x8000 + size <= bytes.size() ? bytes.data() + (address - 0x8000)
                                                                            : nullptr;
    };
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);
    const uint8_t* tmem = sl_gxf_tmem(gxf);
    REQUIRE(tmem != nullptr);
    // GXLoadTlut: 2 lines of 32 bytes from 0x8020, the address's top bits set as some games set them, to the
    // SDK's TMEM 0xC0000. Palette offsets count from the palettes' half of TMEM, at 0x80000, and Dolphin keeps
    // them at the start of its texture memory: 0x40000.
    REQUIRE_EQ(run(gxf, List{}.bp(0x64u << 24 | 0xF00000u | 0x8020u >> 5).bp(0x65u << 24 | 2u << 10 | 0x200u)),
               SL_GX_DL_OK);
    CHECK_EQ(tmem[0x3FFFF], 0u);
    CHECK_EQ(tmem[0x40000], 0x21u);
    CHECK_EQ(tmem[0x4003F], 0x60u);
    CHECK_EQ(tmem[0x40040], 0u);
    // A load memory cannot serve copies nothing.
    REQUIRE_EQ(run(gxf, List{}.bp(0x64u << 24 | 0x100u).bp(0x65u << 24 | 1u << 10 | 0x100u)), SL_GX_DL_OK);
    CHECK_EQ(tmem[0x20000], 0u);

    // GXPreLoadEntireTexture: 2 lines from 0x8000 to TMEM 0x2000.
    REQUIRE_EQ(run(gxf, List{}.bp(0x60u << 24 | 0x8000u >> 5).bp(0x61u << 24 | 0x100u).bp(0x63u << 24 | 2u)),
               SL_GX_DL_OK);
    CHECK_EQ(tmem[0x2000], 0x01u);
    CHECK_EQ(tmem[0x203F], 0x40u);
    CHECK_EQ(tmem[0x2040], 0u);
    // RGBA8's 2 tiles, 64 bytes each: their AR lines to the even bank at 0x4000, their GB lines to the odd one at
    // 0x30000.
    REQUIRE_EQ(run(gxf, List{}
                            .bp(0x60u << 24 | 0x8000u >> 5)
                            .bp(0x61u << 24 | 0x200u)
                            .bp(0x62u << 24 | 0x1800u)
                            .bp(0x63u << 24 | 3u << 15 | 2u)),
               SL_GX_DL_OK);
    CHECK_EQ(tmem[0x4000], 0x01u);
    CHECK_EQ(tmem[0x401F], 0x20u);
    CHECK_EQ(tmem[0x4020], 0x41u);
    CHECK_EQ(tmem[0x4040], 0u);
    CHECK_EQ(tmem[0x30000], 0x21u);
    CHECK_EQ(tmem[0x30020], 0x61u);
    CHECK_EQ(tmem[0x30040], 0u);
    CHECK_EQ(sl_gxf_tmem(nullptr), nullptr);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: texture maps find their levels in memory and texture memory") {
    Library library;
    std::vector<uint8_t> memory(0x400);
    for (size_t i = 0; i < memory.size(); ++i)
        memory[i] = static_cast<uint8_t>(i + 1);
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = *static_cast<std::vector<uint8_t>*>(user);
        return address >= 0x8000 && address - 0x8000 + size <= bytes.size() ? bytes.data() + (address - 0x8000)
                                                                            : nullptr;
    };
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);
    const uint8_t* tmem = sl_gxf_tmem(gxf);
    sl_gx_texture t;

    // Map 0: an 8 x 4 I8 texture at 0x8000 with mipmaps to LOD 3, 4 levels of one 32-byte tile each.
    REQUIRE_EQ(run(gxf, List{}
                            .bp(0x80u << 24 | 1u << 5)
                            .bp(0x84u << 24 | 48u << 8)
                            .bp(0x88u << 24 | SL_GX_TF_I8 << 20 | 3u << 10 | 7u)
                            .bp(0x94u << 24 | 0x8000u >> 5)),
               SL_GX_DL_OK);
    REQUIRE_EQ(sl_gxf_texture(gxf, 0, 0, &t), 1);
    CHECK_EQ(t.format, SL_GX_TF_I8);
    CHECK_EQ(t.width, 8u);
    CHECK_EQ(t.height, 4u);
    CHECK_EQ(t.size, size_t{32});
    CHECK_EQ(t.data, static_cast<const void*>(memory.data()));
    CHECK_EQ(t.tlut, nullptr);
    REQUIRE_EQ(sl_gxf_texture(gxf, 0, 2, &t), 1);
    CHECK_EQ(t.width, 2u);
    CHECK_EQ(t.height, 1u);
    CHECK_EQ(t.data, static_cast<const void*>(memory.data() + 64));
    CHECK_EQ(sl_gxf_texture(gxf, 0, 4, &t), 0);
    CHECK_EQ(t.data, nullptr);
    // Out of memory's reach.
    REQUIRE_EQ(run(gxf, List{}.bp(0x94u << 24 | 0x9000u >> 5)), SL_GX_DL_OK);
    CHECK_EQ(sl_gxf_texture(gxf, 0, 0, &t), 0);

    // Preloaded: the levels alternate between the even bank at 0x1000 and the odd one at 0x2000.
    REQUIRE_EQ(run(gxf, List{}.bp(0x8Cu << 24 | 1u << 21 | 0x1000u >> 5).bp(0x90u << 24 | 0x2000u >> 5)), SL_GX_DL_OK);
    const uint8_t* expected[] = {tmem + 0x1000, tmem + 0x2000, tmem + 0x1020, tmem + 0x2020};
    for (uint32_t level = 0; level < 4; ++level) {
        REQUIRE_EQ(sl_gxf_texture(gxf, 0, level, &t), 1);
        CHECK_EQ(t.data, static_cast<const void*>(expected[level]));
    }

    // Map 1: a preloaded 4 x 4 RGBA8 texture, its one tile's AR line in the even bank and GB line in the odd.
    REQUIRE_EQ(run(gxf, List{}
                            .bp(0x60u << 24 | 0x8000u >> 5)
                            .bp(0x61u << 24 | 0x4000u >> 5)
                            .bp(0x62u << 24 | 0x30000u >> 5)
                            .bp(0x63u << 24 | 3u << 15 | 1u)
                            .bp(0x81u << 24 | 1u << 5)
                            .bp(0x85u << 24 | 16u << 8)
                            .bp(0x89u << 24 | SL_GX_TF_RGBA8 << 20 | 3u << 10 | 3u)
                            .bp(0x8Du << 24 | 1u << 21 | 0x4000u >> 5)
                            .bp(0x91u << 24 | 0x30000u >> 5)),
               SL_GX_DL_OK);
    REQUIRE_EQ(sl_gxf_texture(gxf, 1, 0, &t), 1);
    REQUIRE_EQ(t.size, size_t{64});
    CHECK_EQ(std::memcmp(t.data, memory.data(), 64), 0);
    CHECK_EQ(sl_gxf_texture(gxf, 1, 1, &t), 0); // only the first level is put back together

    // Map 2: a CI8 texture, its RGB5A3 palette at the palettes' offset 0x40000.
    REQUIRE_EQ(run(gxf, List{}
                            .bp(0x8Au << 24 | SL_GX_TF_CI8 << 20 | 3u << 10 | 7u)
                            .bp(0x96u << 24 | 0x8000u >> 5)
                            .bp(0x9Au << 24 | SL_GX_TL_RGB5A3 << 10 | 0x200u)),
               SL_GX_DL_OK);
    REQUIRE_EQ(sl_gxf_texture(gxf, 2, 0, &t), 1);
    CHECK_EQ(t.tlut, static_cast<const void*>(tmem + 0x40000));
    CHECK_EQ(t.tlut_format, SL_GX_TL_RGB5A3);
    CHECK_EQ(t.tlut_count, 256u);

    CHECK_EQ(sl_gxf_texture(gxf, 8, 0, &t), 0);
    CHECK_EQ(sl_gxf_texture(nullptr, 0, 0, &t), 0);
    CHECK_EQ(sl_gxf_texture(gxf, 0, 0, nullptr), 1);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: FIFO-log frames play from the log's state and memory") {
    Library library;
    using namespace sonar::gx_test;
    // The triangle log, recorded from the standard state; its second frame calls a display list an update writes.
    Log log = triangle_log();
    const sl_gx_register_state r = standard_registers();
    const std::vector<uint32_t> xf = standard_xf_memory();
    for (uint32_t i = 0; i < log.bank_counts[0]; ++i)
        log.banks[0][i] = r.bp[i];
    log.banks[1][0x30] = log.banks[1][0x40] = 0; // position matrix 0
    log.banks[2] = xf;
    for (uint32_t i = 0; i < log.bank_counts[3]; ++i)
        log.banks[3][i] = r.xf[i];
    List called;
    called.draw(SL_GX_TRIANGLES, 3).u8(0).u8(1).u8(2);
    while (called.bytes.size() % 32)
        called.u8(0);
    Frame second = log.frames[0];
    second.fifo = List{}.u8(0x40).u32(0x2000).u32(static_cast<uint32_t>(called.bytes.size())).bytes;
    second.updates.push_back(Update{0, 0x2000, SL_GX_DFF_XF_DATA, called.bytes});
    second.updates[0].position = 0;
    log.frames.push_back(second);
    const std::vector<uint8_t> bytes = log.bytes();
    sl_gx_dff dff;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);

    // The desc's memory holds nothing: the log's serves the frames.
    sl_gxf* gxf = sl_gxf_create(nullptr);
    REQUIRE(gxf != nullptr);
    sl_gxf_load_dff_state(gxf, &dff);
    // The log's texture memory, which its builder fills with each byte's offset times 7.
    REQUIRE(sl_gxf_tmem(gxf) != nullptr);
    CHECK_EQ(sl_gxf_tmem(gxf)[0x12345], static_cast<uint8_t>(0x12345 * 7));
    CHECK_EQ(sl_gxf_tmem(gxf)[SL_GXF_TMEM_BYTES - 1], static_cast<uint8_t>((SL_GXF_TMEM_BYTES - 1) * 7));
    std::vector<uint8_t> mem1(0x10000);
    sl_gx_dff_memory memory{mem1.data(), mem1.size(), nullptr, 0};
    for (uint32_t index = 0; index < 2; ++index) {
        sl_gx_dff_frame frame;
        REQUIRE_EQ(sl_gx_dff_frame_get(&dff, index, &frame), SL_GX_DFF_OK);
        REQUIRE_EQ(sl_gxf_dff_frame(gxf, &dff, &frame, &memory, nullptr), SL_GX_DL_OK);
        const sl_resolved_frame f = record(gxf);
        REQUIRE_EQ(f.view_count, 2u); // the clear view and the frame's
        CHECK(same(f.views[1].camera.projection, sl_gxf_projection(&r)));
        CHECK_EQ(f.views[1].viewport.width, 640.0f);
        REQUIRE_EQ(f.draw_count, 1u);
        REQUIRE_EQ(f.draws[0].desc.xform_count, 1u);
        CHECK_EQ(f.xforms[f.draws[0].desc.xforms[0].id - 1].m[0][3], 1.0f);
        const sl_gxf_vertex* vertices = nullptr;
        REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &vertices), 3u);
        CHECK_EQ(vertices[1].position[0], -4.0f);
        CHECK_EQ(vertices[2].position[2], -9.0f);
    }
    CHECK_EQ(stats().problems, 0u);

    // Afterwards the desc's memory serves streams again: a call it cannot reach stops.
    size_t offset = 99;
    CHECK_EQ(run(gxf, List{}.u8(0x40).u32(0x2000).u32(32), &offset), SL_GX_DL_STOPPED);
    CHECK_EQ(sl_gxf_dff_frame(gxf, &dff, nullptr, nullptr, &offset), SL_GX_DL_INVALID_ARGUMENT);
    CHECK_EQ(offset, size_t{0});
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: materials take GX's pixel state and TEV stages") {
    sl_material_desc d;
    sl_gx_material m = drawing_material();
    m.cull = SL_GX_CULL_BACK;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.blend, SL_BLEND_OPAQUE);
    CHECK_EQ(d.cull, SL_CULL_FRONT); // GX's back faces wind counter-clockwise on screen: core's front faces
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_ALPHA_WRITE); // RGB8 has no alpha
    CHECK_EQ(d.alpha_cutoff, 0.0f);
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_LINE_STRIP, &d, nullptr), 1);
    CHECK_EQ(d.cull, SL_CULL_NONE);
    m.cull = SL_GX_CULL_FRONT;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.cull, SL_CULL_BACK);
    m.cull = SL_GX_CULL_BACK;

    // Blending as Dolphin maps it: COLOR is the other side's, alpha reads alpha in its place, and destination alpha
    // is 1 but on an RGBA6 target.
    constexpr uint8_t zero = SL_BLEND_FACTOR_ZERO, one = SL_BLEND_FACTOR_ONE, src_color = SL_BLEND_FACTOR_SRC_COLOR,
                      inv_src_color = SL_BLEND_FACTOR_INV_SRC_COLOR, dst_color = SL_BLEND_FACTOR_DST_COLOR,
                      inv_dst_color = SL_BLEND_FACTOR_INV_DST_COLOR, src_alpha = SL_BLEND_FACTOR_SRC_ALPHA,
                      inv_src_alpha = SL_BLEND_FACTOR_INV_SRC_ALPHA, dst_alpha = SL_BLEND_FACTOR_DST_ALPHA,
                      inv_dst_alpha = SL_BLEND_FACTOR_INV_DST_ALPHA;
    const struct {
        uint8_t src, dst, pixel_format;
        uint8_t color_src, color_dst, alpha_src, alpha_dst;
    } blends[] = {
        {SL_GX_BL_SRCALPHA, SL_GX_BL_INVSRCALPHA, 0, src_alpha, inv_src_alpha, src_alpha, inv_src_alpha},
        {SL_GX_BL_ONE, SL_GX_BL_ONE, 0, one, one, one, one},
        {SL_GX_BL_COLOR, SL_GX_BL_ZERO, 0, dst_color, zero, dst_alpha, zero},
        {SL_GX_BL_ZERO, SL_GX_BL_COLOR, 0, zero, src_color, zero, src_alpha},
        {SL_GX_BL_INVCOLOR, SL_GX_BL_INVCOLOR, 0, inv_dst_color, inv_src_color, inv_dst_alpha, inv_src_alpha},
        {SL_GX_BL_DSTALPHA, SL_GX_BL_INVDSTALPHA, 0, one, zero, one, zero},
        {SL_GX_BL_DSTALPHA, SL_GX_BL_INVDSTALPHA, SL_GX_PF_RGBA6_Z24, dst_alpha, inv_dst_alpha, dst_alpha,
         inv_dst_alpha},
    };
    for (const auto& b : blends) {
        m = drawing_material();
        m.blend_mode = SL_GX_BM_BLEND;
        m.blend_src = b.src;
        m.blend_dst = b.dst;
        m.pixel_format = b.pixel_format;
        REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
        CHECK_EQ(d.blend, SL_BLEND_CUSTOM);
        CHECK_EQ(d.blend_equation.color_src, b.color_src);
        CHECK_EQ(d.blend_equation.color_dst, b.color_dst);
        CHECK_EQ(d.blend_equation.color_op, SL_BLEND_OP_ADD);
        CHECK_EQ(d.blend_equation.alpha_src, b.alpha_src);
        CHECK_EQ(d.blend_equation.alpha_dst, b.alpha_dst);
        CHECK_EQ(d.blend_equation.alpha_op, SL_BLEND_OP_ADD);
    }
    // Subtraction whatever the factors; alpha written to an RGBA6 target alone, as the fragment's under destination
    // alpha.
    m.pixel_format = SL_GX_PF_RGBA6_Z24;
    m.alpha_write = 1;
    m.blend_mode = SL_GX_BM_SUBTRACT;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.blend, SL_BLEND_CUSTOM);
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT);
    CHECK_EQ(d.blend_equation.color_src, one);
    CHECK_EQ(d.blend_equation.color_dst, one);
    CHECK_EQ(d.blend_equation.color_op, SL_BLEND_OP_SUBTRACT);
    CHECK_EQ(d.blend_equation.alpha_op, SL_BLEND_OP_SUBTRACT);
    m.dst_alpha_enable = 1;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.blend_equation.color_op, SL_BLEND_OP_SUBTRACT);
    CHECK_EQ(d.blend_equation.alpha_src, one);
    CHECK_EQ(d.blend_equation.alpha_dst, zero);
    CHECK_EQ(d.blend_equation.alpha_op, SL_BLEND_OP_ADD);
    m.blend_mode = SL_GX_BM_LOGIC;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.blend, SL_BLEND_OPAQUE);
    m.pixel_format = SL_GX_PF_RGB565_Z16;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_ALPHA_WRITE);
    // Without a color write, or under ZERO and ONE, a draw still writes depth.
    m = drawing_material();
    m.color_write = 0;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE);
    m.color_write = 1;
    m.blend_mode = SL_GX_BM_BLEND;
    m.blend_dst = SL_GX_BL_ONE;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE);

    m = drawing_material();
    m.depth_test = 0;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_QUADS, &d, nullptr), 1);
    CHECK_EQ(d.flags,
             SL_MATERIAL_UNLIT | SL_MATERIAL_NO_ALPHA_WRITE | SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
    m.depth_test = 1;
    m.depth_func = SL_GX_ALWAYS;
    m.depth_write = 0;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_QUADS, &d, nullptr), 1);
    CHECK_EQ(d.flags,
             SL_MATERIAL_UNLIT | SL_MATERIAL_NO_ALPHA_WRITE | SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE);
    // Each depth test between NEVER and ALWAYS is core's compare of the same name.
    const struct {
        uint8_t func;
        sl_depth_compare compare;
    } compares[] = {{SL_GX_LESS, SL_DEPTH_LESS},     {SL_GX_EQUAL, SL_DEPTH_EQUAL},
                    {SL_GX_LEQUAL, SL_DEPTH_LEQUAL}, {SL_GX_GREATER, SL_DEPTH_GREATER},
                    {SL_GX_NEQUAL, SL_DEPTH_NEQUAL}, {SL_GX_GEQUAL, SL_DEPTH_GEQUAL}};
    for (const auto& c : compares) {
        m = drawing_material();
        m.depth_func = c.func;
        REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
        CHECK_EQ(int{d.depth_compare}, int{c.compare});
        CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_ALPHA_WRITE);
    }

    // Without a combiner, an alpha test one comparison decides becomes a cutoff; one both decide is not drawn.
    m = drawing_material();
    m.alpha_comp0 = SL_GX_GEQUAL;
    m.alpha_ref0 = 128;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.alpha_cutoff, 128.0f / 255.0f);
    m.alpha_op = SL_GX_AOP_OR;
    m.alpha_comp0 = SL_GX_NEVER;
    m.alpha_comp1 = SL_GX_GREATER;
    m.alpha_ref1 = 9;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.alpha_cutoff, 10.0f / 255.0f);
    m.alpha_op = SL_GX_AOP_XOR;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    CHECK_EQ(d.alpha_cutoff, 0.0f);

    // Nothing on screen: no color, alpha or depth write (ZERO and ONE writing no color), every triangle culled, a
    // depth test never passing.
    m = drawing_material();
    m.color_write = 0;
    m.depth_write = 0;
    d.blend = SL_BLEND_ADD;
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 0);
    CHECK_EQ(d.blend, SL_BLEND_OPAQUE);
    m.alpha_write = 1; // a target without alpha
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 0);
    m = drawing_material();
    m.depth_write = 0;
    m.blend_mode = SL_GX_BM_BLEND;
    m.blend_dst = SL_GX_BL_ONE;
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 0);
    m.pixel_format = SL_GX_PF_RGBA6_Z24;
    m.alpha_write = 1;
    m.dst_alpha_enable = 1; // alpha by ONE and ZERO
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 1);
    m = drawing_material();
    m.cull = SL_GX_CULL_ALL;
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLE_STRIP, &d, nullptr), 0);
    CHECK_EQ(sl_gxf_material(&m, SL_GX_POINTS, &d, nullptr), 1);
    m = drawing_material();
    m.depth_func = SL_GX_NEVER;
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, nullptr), 0);
    CHECK_EQ(sl_gxf_material(nullptr, SL_GX_TRIANGLES, nullptr, nullptr), 0);

    // The combiner: the stages' fields as GX numbers them, a stage's texture map as its slot.
    m = drawing_material();
    m.stage_count = 2;
    m.stages[0].color = {SL_GX_CC_ZERO, SL_GX_CC_TEXC, SL_GX_CC_RASC, SL_GX_CC_ZERO, 0, 0, 0, 1, 0};
    m.stages[0].alpha = {SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_TEXA, 0, 0, 0, 1, 0};
    m.stages[0].texmap = 3;
    m.stages[0].texcoord = 1;
    m.stages[0].channel = 5;
    m.stages[1].texmap = SL_GX_TEXMAP_NULL;
    m.stages[1].konst_color = 12;
    m.stages[1].konst_alpha = 28;
    m.stages[1].ras_swap = 2;
    m.stages[1].tex_swap = 3;
    m.swap[2][0] = 3;
    sl_combiner_desc c;
    std::memset(&c, 0xEE, sizeof c);
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(d.combiner, &c);
    CHECK_EQ(c.stage_count, 2u);
    CHECK_EQ(c.stages[0].color.b, SL_GX_CC_TEXC);
    CHECK_EQ(c.stages[0].color.clamp, 1u);
    CHECK_EQ(c.stages[0].alpha.d, SL_GX_CA_TEXA);
    CHECK_EQ(c.stages[0].texture, 3u);
    CHECK_EQ(c.stages[0].texcoord, 1u);
    CHECK_EQ(c.stages[0].channel, 5u);
    CHECK_EQ(c.stages[1].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(c.stages[1].konst_color, 12u);
    CHECK_EQ(c.stages[1].konst_alpha, 28u);
    CHECK_EQ(c.stages[1].ras_swap, 2u);
    CHECK_EQ(c.stages[1].tex_swap, 3u);
    CHECK_EQ(c.stages[2].texture, 0u); // past the stages, zeroed
    CHECK_EQ(c.swap[2][0], 3u);
    CHECK_EQ(c.alpha_test, 0u); // ALWAYS and ALWAYS keep every fragment
    // The alpha test, both comparisons, goes to the combiner in place of a cutoff; one that keeps every alpha is off.
    m.alpha_op = SL_GX_AOP_XOR;
    m.alpha_comp0 = SL_GX_GREATER;
    m.alpha_ref0 = 10;
    m.alpha_comp1 = SL_GX_LESS;
    m.alpha_ref1 = 200;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(d.alpha_cutoff, 0.0f);
    CHECK_EQ(c.alpha_test, 1u);
    CHECK_EQ(c.alpha_comp[0], SL_COMPARE_GREATER);
    CHECK_EQ(c.alpha_ref[0], 10u);
    CHECK_EQ(c.alpha_comp[1], SL_COMPARE_LESS);
    CHECK_EQ(c.alpha_ref[1], 200u);
    CHECK_EQ(c.alpha_op, SL_AOP_XOR);
    m.alpha_op = SL_GX_AOP_AND;
    m.alpha_comp0 = SL_GX_GEQUAL;
    m.alpha_ref0 = 0;
    m.alpha_comp1 = SL_GX_LEQUAL;
    m.alpha_ref1 = 255;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.alpha_test, 0u);
    // A material without stages draws its first; one that draws nothing zeroes the combiner.
    m.stage_count = 0;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.stage_count, 1u);
    m.depth_test = 0;
    m.color_write = 0;
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 0);
    CHECK_EQ(c.stage_count, 0u);
    CHECK(d.combiner == nullptr);
}

TEST_CASE("gx front end: logic ops draw as Dolphin approximates them without logic ops") {
    constexpr uint8_t zero = SL_BLEND_FACTOR_ZERO, one = SL_BLEND_FACTOR_ONE,
                      inv_src_color = SL_BLEND_FACTOR_INV_SRC_COLOR, dst_color = SL_BLEND_FACTOR_DST_COLOR,
                      inv_dst_color = SL_BLEND_FACTOR_INV_DST_COLOR, inv_src_alpha = SL_BLEND_FACTOR_INV_SRC_ALPHA,
                      dst_alpha = SL_BLEND_FACTOR_DST_ALPHA, inv_dst_alpha = SL_BLEND_FACTOR_INV_DST_ALPHA,
                      add = SL_BLEND_OP_ADD, sub = SL_BLEND_OP_SUBTRACT, opaque = 0xff;
    // An op with color_src opaque draws opaque, writing its write; the rest blend, the alpha by the same factors.
    const struct {
        uint8_t op, pixel_format;
        uint8_t color_src, color_dst, alpha_src, alpha_dst, blend_op, write;
    } ops[] = {
        {SL_GX_LO_CLEAR, 0, opaque, 0, 0, 0, 0, SL_COMBINER_WRITE_ZERO},
        {SL_GX_LO_AND, 0, dst_color, zero, dst_alpha, zero, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_REVAND, 0, one, inv_src_color, one, inv_src_alpha, sub, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_COPY, 0, opaque, 0, 0, 0, 0, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_INVAND, 0, dst_color, one, dst_alpha, one, sub, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_XOR, 0, inv_dst_color, inv_src_color, inv_dst_alpha, inv_src_alpha, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_OR, 0, inv_dst_color, one, inv_dst_alpha, one, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_NOR, 0, inv_dst_color, inv_src_color, inv_dst_alpha, inv_src_alpha, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_EQUIV, 0, inv_dst_color, zero, inv_dst_alpha, zero, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_INV, 0, inv_dst_color, zero, inv_dst_alpha, zero, add, SL_COMBINER_WRITE_ONES},
        {SL_GX_LO_REVOR, 0, one, zero, one, zero, add, SL_COMBINER_WRITE_VALUE}, // no alpha reads as 1
        {SL_GX_LO_REVOR, SL_GX_PF_RGBA6_Z24, one, inv_dst_alpha, one, inv_dst_alpha, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_INVCOPY, 0, opaque, 0, 0, 0, 0, SL_COMBINER_WRITE_INVERTED},
        {SL_GX_LO_INVOR, 0, inv_dst_color, one, inv_dst_alpha, one, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_NAND, 0, inv_dst_color, inv_src_color, inv_dst_alpha, inv_src_alpha, add, SL_COMBINER_WRITE_VALUE},
        {SL_GX_LO_SET, 0, opaque, 0, 0, 0, 0, SL_COMBINER_WRITE_ONES},
    };
    sl_material_desc d;
    sl_combiner_desc c;
    for (const auto& o : ops) {
        sl_gx_material m = drawing_material();
        m.blend_mode = SL_GX_BM_LOGIC;
        m.logic_op = o.op;
        m.pixel_format = o.pixel_format;
        REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
        CHECK_EQ(int{c.write}, int{o.write});
        if (o.color_src == opaque) {
            CHECK_EQ(d.blend, SL_BLEND_OPAQUE);
            continue;
        }
        CHECK_EQ(d.blend, SL_BLEND_CUSTOM);
        CHECK_EQ(d.blend_equation.color_src, o.color_src);
        CHECK_EQ(d.blend_equation.color_dst, o.color_dst);
        CHECK_EQ(d.blend_equation.color_op, o.blend_op);
        CHECK_EQ(d.blend_equation.alpha_src, o.alpha_src);
        CHECK_EQ(d.blend_equation.alpha_dst, o.alpha_dst);
        CHECK_EQ(d.blend_equation.alpha_op, o.blend_op);
    }
    // NOOP writes no color, and destination alpha alone; with neither nor a depth write, nothing is drawn.
    sl_gx_material m = drawing_material();
    m.blend_mode = SL_GX_BM_LOGIC;
    m.logic_op = SL_GX_LO_NOOP;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(d.blend, SL_BLEND_OPAQUE);
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE);
    CHECK_EQ(int{c.write}, int{SL_COMBINER_WRITE_VALUE});
    m.pixel_format = SL_GX_PF_RGBA6_Z24;
    m.alpha_write = 1;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE);
    m.dst_alpha_enable = 1;
    m.dst_alpha = 0x40;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(d.flags, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_COLOR_WRITE);
    CHECK_EQ(c.constant_alpha, 1);
    m.depth_write = 0;
    m.dst_alpha_enable = 0;
    CHECK_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 0);
    // An approximated op under destination alpha blends alpha by ONE and ZERO and writes the constant.
    m = drawing_material();
    m.blend_mode = SL_GX_BM_LOGIC;
    m.logic_op = SL_GX_LO_OR;
    m.pixel_format = SL_GX_PF_RGBA6_Z24;
    m.alpha_write = 1;
    m.dst_alpha_enable = 1;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(d.blend_equation.color_src, inv_dst_color);
    CHECK_EQ(d.blend_equation.alpha_src, one);
    CHECK_EQ(d.blend_equation.alpha_dst, zero);
    CHECK_EQ(c.constant_alpha, 1);
}

TEST_CASE("gx front end: fog goes to the combiner, its range table in core's order") {
    // The function and the orthographic bit, 1 and 3 drawn as linear; the range adjustment only with a function.
    sl_gx_material m = drawing_material();
    sl_material_desc d;
    sl_combiner_desc c;
    const struct {
        uint8_t type, fog;
    } types[] = {
        {0, SL_FOG_NONE},
        {1, SL_FOG_LINEAR},
        {2, SL_FOG_LINEAR},
        {3, SL_FOG_LINEAR},
        {5, SL_FOG_EXP2},
        {7, SL_FOG_REVEXP2},
        {8, SL_FOG_NONE},
        {9, SL_FOG_LINEAR | SL_FOG_ORTHO},
        {12, SL_FOG_EXP | SL_FOG_ORTHO},
    };
    m.fog_range = 1;
    for (const auto& t : types) {
        m.fog_type = t.type;
        REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
        CHECK_EQ(c.fog, t.fog);
        CHECK_EQ(c.fog_range, t.fog ? 1u : 0u);
    }

    Library library;
    sl_gxf* gxf = standard_frontend();
    // A's and C's floats as the registers keep them: the sign, the exponent and the top 11 bits of the mantissa.
    const auto fog_float = [](float v) {
        const uint32_t b = std::bit_cast<uint32_t>(v);
        return (b >> 31) << 19 | (b >> 23 & 0xFFu) << 11 | (b >> 12 & 0x7FFu);
    };
    List list;
    list.bp(0xEEu << 24 | fog_float(0.5f));
    list.bp(0xEFu << 24 | 0x123456u);
    list.bp(0xF0u << 24 | 5u);
    list.bp(0xF1u << 24 | fog_float(0.25f) | 4u << 21); // EXP, perspective
    list.bp(0xF2u << 24 | 0x112233u);
    list.bp(0xE8u << 24 | 1u << 10 | (342u + 100u)); // adjusted, centered 100 pixels in
    for (uint32_t i = 0; i < 5; ++i)
        list.bp((0xE9u + i) << 24 | (200u + 2 * i + 1) << 12 | (200u + 2 * i));
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
    // A that is not a number: drawn without fog, which core would skip.
    list.bp(0xEEu << 24 | 0xFFu << 11 | 1u);
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.draw_count, 2u);
    const sl_combiner_params* p = f.draws[0].desc.combiner_params;
    REQUIRE(p != nullptr);
    CHECK_EQ(p->fog_a, 0.5f);
    CHECK_EQ(p->fog_c, 0.25f);
    CHECK_EQ(p->fog_b_magnitude, 0x123456u);
    CHECK_EQ(p->fog_b_shift, 5u);
    CHECK_EQ(p->fog_color[0], 0x11u);
    CHECK_EQ(p->fog_color[1], 0x22u);
    CHECK_EQ(p->fog_color[2], 0x33u);
    CHECK_EQ(p->fog_range_center, 100);
    // Each register's high entry first.
    CHECK_EQ(p->fog_range_k[0], 201u);
    CHECK_EQ(p->fog_range_k[1], 200u);
    CHECK_EQ(p->fog_range_k[8], 209u);
    CHECK_EQ(p->fog_range_k[9], 208u);
    CHECK(f.draws[1].desc.material.id != f.draws[0].desc.material.id);
    REQUIRE(f.draws[1].desc.combiner_params != nullptr);
    CHECK_EQ(f.draws[1].desc.combiner_params->fog_a, 0.0f);
    CHECK_EQ(stats().materials, 2u);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: z textures and the early depth test go to the combiner") {
    sl_material_desc d;
    sl_combiner_desc c;
    sl_gx_material m = drawing_material();
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(int{c.depth_texture}, int{SL_COMBINER_DEPTH_TEXTURE_OFF});
    CHECK_EQ(c.early_depth, 0u);
    const struct {
        uint8_t op, format, depth_texture, depth_format;
    } ztex[] = {
        {SL_GX_ZT_ADD, SL_GX_ZTF_Z8, SL_COMBINER_DEPTH_TEXTURE_ADD, SL_COMBINER_DEPTH_Z8},
        {SL_GX_ZT_REPLACE, SL_GX_ZTF_Z16, SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z16},
        {SL_GX_ZT_REPLACE, SL_GX_ZTF_Z24X8, SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z24X8},
        {3, SL_GX_ZTF_Z8, SL_COMBINER_DEPTH_TEXTURE_OFF, SL_COMBINER_DEPTH_Z8}, // reserved: off
        {SL_GX_ZT_ADD, 3, SL_COMBINER_DEPTH_TEXTURE_OFF, SL_COMBINER_DEPTH_Z8},
    };
    for (const auto& z : ztex) {
        m.ztex_op = z.op;
        m.ztex_format = z.format;
        REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
        CHECK_EQ(int{c.depth_texture}, int{z.depth_texture});
        CHECK_EQ(int{c.depth_format}, int{z.depth_format});
    }
    // The early test matters only with the depth test on and a z texture or an alpha test to come after it.
    m = drawing_material();
    m.early_depth = 1;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.early_depth, 0u);
    m.ztex_op = SL_GX_ZT_REPLACE;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.early_depth, 1u);
    m.depth_test = 0;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.early_depth, 0u);
    m = drawing_material();
    m.early_depth = 1;
    m.alpha_comp0 = SL_GX_GREATER;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    REQUIRE_EQ(c.alpha_test, 1u);
    CHECK_EQ(c.early_depth, 1u);

    // The bias reaches the draw's parameters.
    Library library;
    sl_gxf* gxf = standard_frontend();
    List list;
    list.bp(0xF4u << 24 | 0xABCDEFu);
    list.bp(0xF5u << 24 | SL_GX_ZT_ADD << 2 | SL_GX_ZTF_Z16);
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);
    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.draw_count, 1u);
    REQUIRE(f.draws[0].desc.combiner_params != nullptr);
    CHECK_EQ(f.draws[0].desc.combiner_params->depth_bias, 0xABCDEFu);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: the pixel format quantizes the combiner's output and the clears, and keeps alpha") {
    // RGBA6 writes 6 bits, dithered when the material dithers; the other formats write the combiner's 8.
    sl_gx_material m = drawing_material();
    sl_material_desc d;
    sl_combiner_desc c;
    const struct {
        uint8_t pixel_format, dither, output;
    } outputs[] = {
        {SL_GX_PF_RGB8_Z24, 1, SL_COMBINER_OUTPUT_RGBA8},
        {SL_GX_PF_RGBA6_Z24, 0, SL_COMBINER_OUTPUT_RGBA6},
        {SL_GX_PF_RGBA6_Z24, 1, SL_COMBINER_OUTPUT_RGBA6_DITHER},
        {SL_GX_PF_RGB565_Z16, 1, SL_COMBINER_OUTPUT_RGBA8},
    };
    for (const auto& o : outputs) {
        m.pixel_format = o.pixel_format;
        m.dither = o.dither;
        REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
        CHECK_EQ(c.output, o.output);
    }
    // Destination alpha writes its constant to an RGBA6 EFB alone, the only one with alpha.
    m.dst_alpha_enable = 1;
    m.dst_alpha = 0x40;
    for (const auto& o : outputs) {
        m.pixel_format = o.pixel_format;
        REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
        const bool rgba6 = o.pixel_format == SL_GX_PF_RGBA6_Z24;
        CHECK_EQ(c.constant_alpha, rgba6 ? 1u : 0u);
        CHECK_EQ(c.constant_alpha_value, rgba6 ? 0x40u : 0u);
    }

    // The clear color 201, 102, 51, 128 and depth 0x123456, kept as the EFB keeps them: RGBA6's 6 bits a channel and
    // RGB565's 5, 6 and 5, read back with their top bits repeated below, and Z16's top 16 bits of depth, repeated
    // in its low 8. The formats without alpha keep 255.
    const struct {
        uint32_t pixel_format;
        int r, g, b, a;
        uint32_t z;
    } clears[] = {
        {SL_GX_PF_RGB8_Z24, 201, 102, 51, 255, 0x123456u},
        {SL_GX_PF_RGBA6_Z24, 203, 101, 48, 130, 0x123456u},
        {SL_GX_PF_RGB565_Z16, 206, 101, 49, 255, 0x123412u},
    };
    Library library;
    sl_gxf* gxf = standard_frontend();
    for (const auto& e : clears) {
        List list;
        list.bp(0x43u << 24 | e.pixel_format).bp(0x4Fu << 24 | 0x80C9u).bp(0x50u << 24 | 0x6633u);
        list.bp(0x51u << 24 | 0x123456u);
        list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).vertex(1, 0, 0).vertex(0, 1, 0);
        REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);
        const sl_resolved_frame f = record(gxf);
        REQUIRE(f.view_count >= 1u);
        CHECK_EQ(f.views[0].clear_color.x, static_cast<float>(e.r) / 255.0f);
        CHECK_EQ(f.views[0].clear_color.y, static_cast<float>(e.g) / 255.0f);
        CHECK_EQ(f.views[0].clear_color.z, static_cast<float>(e.b) / 255.0f);
        CHECK_EQ(f.views[0].clear_color.w, static_cast<float>(e.a) / 255.0f);
        CHECK_EQ(f.views[0].clear_depth, static_cast<float>(e.z) / 16777215.0f);
    }
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: projection, viewport and scissor follow Dolphin's") {
    sl_gx_register_state r = standard_registers();
    sl_mat44 p = sl_gxf_projection(&r);
    // Perspective: GX's rows, with w added to z.
    CHECK_EQ(p.m[0][0], 1.5f);
    CHECK_EQ(p.m[0][2], 0.25f);
    CHECK_EQ(p.m[1][1], 2.0f);
    CHECK_EQ(p.m[1][2], -0.5f);
    CHECK_EQ(p.m[2][2], near_term - 1.0f);
    CHECK_EQ(p.m[2][3], far_term);
    CHECK_EQ(p.m[3][2], -1.0f);
    CHECK_EQ(p.m[3][3], 0.0f);
    // The near plane (z = -0.1) lands at depth 0 and the far one (z = -10) at w.
    CHECK_NEAR((p.m[2][2] * -0.1f + p.m[2][3]) / 0.1f, 0.0f, 1e-5f);
    CHECK_NEAR((p.m[2][2] * -10.0f + p.m[2][3]) / 10.0f, 1.0f, 1e-5f);

    r.xf[0x26] = 1; // orthographic
    p = sl_gxf_projection(&r);
    CHECK_EQ(p.m[0][3], 0.25f);
    CHECK_EQ(p.m[1][3], -0.5f);
    CHECK_EQ(p.m[2][2], near_term);
    CHECK_EQ(p.m[2][3], far_term + 1.0f);
    CHECK_EQ(p.m[3][3], 1.0f);

    sl_viewport v = sl_gxf_viewport(&r);
    CHECK_EQ(v.x, 0.0f);
    CHECK_EQ(v.y, 0.0f);
    CHECK_EQ(v.width, 640.0f);
    CHECK_EQ(v.height, 480.0f);
    CHECK_EQ(v.min_depth, 0.0f);
    CHECK_EQ(v.max_depth, 1.0f);
    // A depth range of the far half; a viewport moved by the scissor offset.
    set_xf(r, 0x101C, 8388607.5f);
    r.bp[0x59] = 170u << 10 | 0x3FFu; // x offset -2, y offset 340
    v = sl_gxf_viewport(&r);
    CHECK_EQ(v.x, 344.0f);
    CHECK_EQ(v.y, 2.0f);
    CHECK_NEAR(v.min_depth, 0.5f, 1e-6f);
    // A flipped viewport is drawn upright, with the projection's y flipped instead.
    r = standard_registers();
    set_xf(r, 0x101B, 240.0f);
    v = sl_gxf_viewport(&r);
    CHECK_EQ(v.y, 0.0f);
    CHECK_EQ(v.height, 480.0f);
    CHECK_EQ(sl_gxf_projection(&r).m[1][1], -2.0f);
    CHECK_EQ(sl_gxf_projection(&r).m[1][2], 0.5f);

    r = standard_registers();
    sl_rect s = sl_gxf_scissor(&r);
    CHECK_EQ(s.x, 0);
    CHECK_EQ(s.y, 0);
    CHECK_EQ(s.width, 640u);
    CHECK_EQ(s.height, 480u);
    r.bp[0x20] = 400u << 12 | 350u;
    r.bp[0x21] = 401u << 12 | 349u;
    s = sl_gxf_scissor(&r);
    CHECK_EQ(s.x, 58);
    CHECK_EQ(s.y, 8);
    CHECK_EQ(s.width, 0u); // empty
    CHECK_EQ(sl_gxf_scissor(nullptr).width, 0u);
    CHECK_EQ(sl_gxf_viewport(nullptr).width, 0.0f);
}

namespace {

// A row-major matrix of rows x 4 floats, written to XF memory at address.
void set_matrix(std::vector<uint32_t>& xf, uint32_t address, std::initializer_list<float> values) {
    for (float v : values)
        xf[address++] = std::bit_cast<uint32_t>(v);
}

} // namespace

TEST_CASE("gx front end: lighting channels light in view space as Dolphin's software renderer does") {
    std::vector<uint32_t> xf(SL_GXF_XF_MEMORY_WORDS);
    set_matrix(xf, 0, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
    set_matrix(xf, 0x400, {1, 0, 0, 0, 1, 0, 0, 0, 1});
    sl_gx_material m{};
    m.xf_channel_count = 1;
    sl_gx_channel_ctrl& c = m.channels[0];
    c.lighting = 1;
    c.material_src = SL_GX_SRC_VTX;
    c.ambient_src = SL_GX_SRC_REG;
    c.lights = 1;
    c.diffuse = SL_GX_DF_CLAMP;
    c.attenuation = SL_GX_AF_NONE;
    m.channels[2].material_src = SL_GX_SRC_REG;
    sl_gx_material_params params{};
    params.ambient[0][0] = 64;
    params.material[0][3] = 77;
    sl_gx_vertex v{};
    v.normal[2] = 2.0f; // normalized before lighting
    v.color[0][0] = 200;
    v.color[0][1] = 100;
    v.color[0][2] = 50;
    v.color[0][3] = 128;
    xf[0x603] = 0x80FF4000u;
    uint8_t out[4];
    const auto light_at = [&](float x, float y, float z) { set_matrix(xf, 0x60A, {x, y, z}); };

    // Straight along the normal: the light's whole color over the ambient's; ALPHA0 is its material register.
    light_at(0, 0, 10);
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 0, out);
    CHECK_EQ(out[0], 150); // 200 * (192 + 1) >> 8
    CHECK_EQ(out[1], 100); // 255 reads as 256
    CHECK_EQ(out[2], 12);  // 50 * 64 >> 8
    CHECK_EQ(out[3], 77);

    // At 45 degrees: each channel of the light by cos 45, the sums truncated.
    light_at(10, 0, 10);
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 0, out);
    CHECK_EQ(out[0], 121); // 64 + 90.5 = 154
    CHECK_EQ(out[1], 70);  // 180
    CHECK_EQ(out[2], 8);   // 45

    // Behind: CLAMP adds nothing; SIGN subtracts the light, and the sum stops at 0.
    light_at(0, 0, -10);
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 0, out);
    CHECK_EQ(out[0], 50);
    CHECK_EQ(out[1], 0);
    c.diffuse = SL_GX_DF_SIGN;
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 0, out);
    CHECK_EQ(out[0], 0);

    // A spotlight 8 away, lined up with its direction: its angle attenuation, the angle's cosine, is 1, and its
    // distance attenuation, 0.25 a unit, divides by 2: half its color.
    c.diffuse = SL_GX_DF_CLAMP;
    c.attenuation = SL_GX_AF_SPOT;
    light_at(0, 0, 8);
    set_matrix(xf, 0x604, {0, 1, 0, 0, 0.25f, 0});
    set_matrix(xf, 0x60D, {0, 0, 1});
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 0, out);
    CHECK_EQ(out[0], 100); // 200 * (128 + 1) >> 8
    CHECK_EQ(out[1], 49);  // 127
    CHECK_EQ(out[2], 6);   // 32
    // Outside the cone the angle attenuation is 0, and so is the light.
    set_matrix(xf, 0x60D, {0, 0, -1});
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 0, out);
    CHECK_EQ(out[0], 50);

    // Through position matrix 1, which moves the vertex to z = 8, onto a NONE light at the same place: the
    // direction falls back to the normal.
    c.attenuation = SL_GX_AF_NONE;
    v.position_matrix = 1;
    set_matrix(xf, 4, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 8});
    set_matrix(xf, 0x403, {1, 0, 0, 0, 1, 0, 0, 0, 1});
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 0, out);
    CHECK_EQ(out[0], 150);

    // Unlit, channel 1 is its material register's color; past channel 1, zeros.
    m.channels[1].material_src = SL_GX_SRC_REG;
    params.material[1][0] = 9;
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 1, out);
    CHECK_EQ(out[0], 9);
    sl_gxf_channel_color(&m, &params, xf.data(), &v, 2, out);
    CHECK_EQ(out[0], 0);
}

TEST_CASE("gx front end: texture coordinates generate as the XF unit generates them") {
    std::vector<uint32_t> xf(SL_GXF_XF_MEMORY_WORDS);
    sl_gx_material m{};
    m.xf_texgen_count = 4;
    sl_gx_vertex v{};
    v.position[0] = 2.0f;
    v.position[1] = 3.0f;
    v.position[2] = 4.0f;
    v.texcoord[1][0] = 0.25f;
    v.texcoord[1][1] = 0.75f;
    v.color[0][0] = 255;
    v.color[0][1] = 51;
    float uv[2];

    // Generator 0: TEX1 through a 2 x 4 matrix at index 30 that scales s by 2 and moves t by 0.5.
    m.texgens[0].row = SL_GX_ROW_TEX0 + 1;
    v.texture_matrix[0] = 30;
    set_matrix(xf, 120, {2, 0, 0, 0, 0, 1, 0, 0.5f});
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 0, uv);
    CHECK_EQ(uv[0], 0.5f);
    CHECK_EQ(uv[1], 1.25f);

    // Generator 1: the position, ABC1, projected through a 3 x 4 matrix at index 33: (x, y, z) / z.
    m.texgens[1].row = SL_GX_ROW_POSITION;
    m.texgens[1].abc1 = 1;
    m.texgens[1].projected = 1;
    v.texture_matrix[1] = 33;
    set_matrix(xf, 132, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 1, uv);
    CHECK_EQ(uv[0], 0.5f);
    CHECK_EQ(uv[1], 0.75f);
    // AB11 reads the position's z as 1, so q is 1 too.
    m.texgens[1].abc1 = 0;
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 1, uv);
    CHECK_EQ(uv[0], 2.0f);
    CHECK_EQ(uv[1], 3.0f);
    // A q of 0 is not divided by.
    set_matrix(xf, 140, {0, 0, 0, 0});
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 1, uv);
    CHECK_EQ(uv[0], 2.0f);

    // Generator 2 embosses generator 0, without the light's offset; generator 3 is color 0's red and green.
    m.texgens[2].type = SL_GX_TEXGEN_EMBOSS;
    m.texgens[2].emboss_source = 0;
    m.texgens[3].type = SL_GX_TEXGEN_COLOR0;
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 2, uv);
    CHECK_EQ(uv[0], 0.5f);
    CHECK_EQ(uv[1], 1.25f);
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 3, uv);
    CHECK_EQ(uv[0], 1.0f);
    CHECK_EQ(uv[1], 0.2f);
    // With params and a channel, its lit color: here channel 0 unlit, its material register's. Without channel 1, a
    // COLOR1 generator reads the vertex's color 1.
    sl_gx_material_params params{};
    params.material[0][0] = 51;
    params.material[0][1] = 255;
    m.xf_channel_count = 1;
    sl_gxf_texcoord(&m, &params, xf.data(), &v, 3, uv);
    CHECK_EQ(uv[0], 0.2f);
    CHECK_EQ(uv[1], 1.0f);
    m.texgens[3].type = SL_GX_TEXGEN_COLOR1;
    v.color[1][1] = 255;
    sl_gxf_texcoord(&m, &params, xf.data(), &v, 3, uv);
    CHECK_EQ(uv[0], 0.0f);
    CHECK_EQ(uv[1], 1.0f);
    m.xf_channel_count = 0;

    // Dual texturing: generator 0's (0.5, 1.25, 1) normalized, then through post matrix 2 at 0x508, which swaps s
    // and t and moves s by 1.
    m.dual_texture = 1;
    m.texgens[0].post_matrix = 2;
    set_matrix(xf, 0x508, {0, 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0});
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 0, uv);
    CHECK_EQ(uv[0], 2.25f);
    CHECK_EQ(uv[1], 0.5f);
    m.texgens[0].post_normalize = 1;
    const float length = std::sqrt(0.25f + 1.5625f + 1.0f);
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 0, uv);
    CHECK_NEAR(uv[0], 1.25f / length + 1.0f, 1e-6f);
    CHECK_NEAR(uv[1], 0.5f / length, 1e-6f);

    // Generators past the count, or past 7, and null arguments give (0, 0).
    uv[0] = uv[1] = 9.0f;
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 4, uv);
    CHECK_EQ(uv[0], 0.0f);
    CHECK_EQ(uv[1], 0.0f);
    uv[0] = 9.0f;
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 8, uv);
    CHECK_EQ(uv[0], 0.0f);
    uv[0] = 9.0f;
    sl_gxf_texcoord(nullptr, nullptr, xf.data(), &v, 0, uv);
    CHECK_EQ(uv[0], 0.0f);
    sl_gxf_texcoord(&m, nullptr, xf.data(), &v, 0, nullptr);
}

namespace {

// Three 4 x 4 I8 textures of one tile each from 0x8000: the second a copy of the first, the third different.
std::vector<uint8_t> texture_memory() {
    std::vector<uint8_t> memory(0x60, 0x55);
    for (size_t i = 0; i < 0x40; ++i)
        memory[i] = static_cast<uint8_t>(i % 32 * 8);
    return memory;
}

// A front end of the desc's flags over memory, whose stage 0 reads map 0, the 4 x 4 I8 texture at 0x8000, at
// coordinates 0 of a regular generator, and modulates the rasterized color by it.
sl_gxf* textured_frontend(std::vector<uint8_t>& memory, uint32_t flags = 0) {
    sl_gxf_desc desc{};
    desc.flags = flags;
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = *static_cast<std::vector<uint8_t>*>(user);
        return address >= 0x8000 && address - 0x8000 + size <= bytes.size() ? bytes.data() + (address - 0x8000)
                                                                            : nullptr;
    };
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);

    sl_gx_register_state r = standard_registers();
    r.bp[0x00] |= 1u;                                     // one generator, one stage
    r.bp[0x28] = 1u << 6;                                 // stage 0 reads map 0 at coordinates 0
    r.bp[0xC0] = 15u | 10u << 4 | 8u << 8 | 15u << 12;    // color: texture times rasterized (GX_MODULATE)
    r.bp[0xC1] = 4u << 4 | 7u << 7 | 7u << 10 | 7u << 13; // alpha: the texture's (GX_REPLACE)
    r.bp[0x80] = 1u | 2u << 2 | 1u << 4 | 1u << 7;        // repeat s, mirror t, linear filters
    r.bp[0x88] = SL_GX_TF_I8 << 20 | 3u << 10 | 3u;       // 4 x 4 I8
    r.bp[0x94] = 0x8000u >> 5;
    r.xf[0x3F] = 1;                   // one generator
    r.xf[0x40] = SL_GX_ROW_TEX0 << 7; // regular, from TEX0
    sl_gx_vertex_state v = standard_vertex();
    v.vcd_hi = 1;                      // TEX0 direct
    v.vat_a[0] |= 1u << 21 | 4u << 22; // ST floats
    v.matrix_index_a = 30u << 6;       // TEX0's matrix at XF memory 120
    std::vector<uint32_t> xf = standard_xf_memory();
    set_matrix(xf, 120, {1, 0, 0, 0, 0, 1, 0, 0});
    sl_gxf_set_state(gxf, &r, &v, xf.data());
    return gxf;
}

} // namespace

TEST_CASE("gx front end: a stage that reads a texture binds it, made once for each content") {
    Library library;
    std::vector<uint8_t> memory = texture_memory();
    sl_gxf* gxf = textured_frontend(memory);

    const auto triangle = [](List& list) {
        list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0x11223380).f32(0).f32(0);
        list.vertex(1, 0, 0, 0x11223380).f32(2).f32(0);
        list.vertex(0, 1, 0, 0x11223380).f32(0).f32(-1);
    };
    List list;
    triangle(list);
    // The copy is the same texture: the draws merge.
    list.bp(0x94u << 24 | 0x8020u >> 5);
    triangle(list);
    list.bp(0x94u << 24 | 0x8040u >> 5);
    triangle(list);
    // A stage that reads no texture draws untextured.
    list.bp(0x28u << 24);
    triangle(list);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.draw_count, 3u);
    REQUIRE_EQ(f.draws[0].desc.texture_count, 1u);
    CHECK_EQ(f.draws[0].desc.range.count, 6u);
    const sl_sampler_desc& s = f.draws[0].desc.textures[0].sampler;
    CHECK_EQ(s.wrap_u, SL_WRAP_REPEAT);
    CHECK_EQ(s.wrap_v, SL_WRAP_MIRROR);
    CHECK_EQ(s.min_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.mag_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.mip_filter, SL_FILTER_NEAREST);
    REQUIRE_EQ(f.draws[1].desc.texture_count, 1u);
    CHECK(f.draws[1].desc.textures[0].texture.id != f.draws[0].desc.textures[0].texture.id);
    CHECK_EQ(f.draws[2].desc.texture_count, 0u);
    CHECK(f.draws[2].desc.material.id != f.draws[1].desc.material.id);
    CHECK_EQ(stats().textures, 2u);
    // The registers' starting values and konst colors, as the combiner's parameters.
    REQUIRE(f.draws[0].desc.combiner_params != nullptr);
    CHECK_EQ(f.draws[0].desc.combiner_params->registers[0][0], 0);

    const sl_gxf_vertex* vertices = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &vertices), 12u);
    CHECK_EQ(vertices[1].uv[0][0], 2.0f);
    CHECK_EQ(vertices[2].uv[0][1], -1.0f);
    CHECK_EQ(vertices[1].color[0][0], 0x11); // the vertex's: the combiner modulates it
    CHECK_EQ(vertices[1].color[0][3], 0x80);
    CHECK_EQ(vertices[1].uv[1][0], 0.0f); // coordinates no stage reads
    CHECK_EQ(vertices[10].uv[0][0], 0.0f);

    // A texture no draw binds for 30 frames is released, however many later records each frame makes: each is an
    // sl_gxf_record and three sl_gxf_record_mores of an untextured triangle.
    const auto frame_of_records = [&] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        CHECK_EQ(sl_gxf_record(gxf, frame), SL_OK);
        for (uint32_t i = 0; i < 3; ++i) {
            List more;
            triangle(more);
            REQUIRE_EQ(run(gxf, more), SL_GX_DL_OK);
            CHECK_EQ(sl_gxf_record_more(gxf, frame), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        sl_resolved_frame resolved{};
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &resolved), SL_OK);
        CHECK_EQ(resolved.draw_count, 3u);
    };
    for (uint32_t i = 1; i < 30; ++i)
        frame_of_records();
    CHECK_EQ(stats().textures, 2u);
    for (uint32_t i = 0; i < 4; ++i)
        frame_of_records();
    CHECK_EQ(stats().textures, 0u);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: with SL_GXF_NO_CLEAR a frame's first record adds no clear, and still releases and ages") {
    Library library;
    std::vector<uint8_t> memory = texture_memory();
    sl_gxf* gxf = textured_frontend(memory, SL_GXF_NO_CLEAR);
    // A textured triangle in the standard view, then an untextured one under an orthographic projection.
    List list;
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0xFFFFFFFF).f32(0).f32(0);
    list.vertex(1, 0, 0, 0xFFFFFFFF).f32(1).f32(0);
    list.vertex(0, 1, 0, 0xFFFFFFFF).f32(0).f32(1);
    list.bp(0x28u << 24);
    list.xf(0x1026, {std::bit_cast<float>(1u)});
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0xFFFFFFFF).f32(0).f32(0);
    list.vertex(1, 0, 0, 0xFFFFFFFF).f32(0).f32(0);
    list.vertex(0, 1, 0, 0xFFFFFFFF).f32(0).f32(0);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    // Only the gathered draws' views: neither clears.
    sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.view_count, 2u);
    CHECK_EQ(f.views[0].flags, 0u);
    CHECK_EQ(f.views[1].flags, 0u);
    CHECK_EQ(f.views[0].viewport.width, 640.0f);
    REQUIRE_EQ(f.draw_count, 2u);
    CHECK_EQ(f.draws[0].view.id, 1u);
    CHECK_EQ(f.draws[1].view.id, 2u);
    CHECK_EQ(stats().meshes, 1u);
    CHECK_EQ(stats().textures, 1u);

    // With nothing gathered a first record adds nothing, releases the meshes of the frame before and ages the
    // texture: one no draw binds for 30 frames is released, as without the flag.
    for (uint32_t i = 1; i < 30; ++i) {
        f = record(gxf);
        CHECK_EQ(f.view_count, 0u);
        CHECK_EQ(f.draw_count, 0u);
    }
    CHECK_EQ(stats().meshes, 0u);
    CHECK_EQ(stats().textures, 1u);
    for (uint32_t i = 0; i < 4; ++i)
        record(gxf);
    CHECK_EQ(stats().textures, 0u);
    CHECK_EQ(stats().frames_invalid, 0u);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: EFB copies run after the draws before them, and bind at their address") {
    Library library;
    // An 8 x 8 RGB565 or I8 texture's texels at 0x8000, which a copy there replaces.
    std::vector<uint8_t> memory(0x80, 0x55);
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = *static_cast<std::vector<uint8_t>*>(user);
        return address >= 0x8000 && address - 0x8000 + size <= bytes.size() ? bytes.data() + (address - 0x8000)
                                                                            : nullptr;
    };
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);

    sl_gx_register_state r = standard_registers();
    r.bp[0x00] |= 1u;                                     // one generator, one stage
    r.bp[0x28] = 1u << 6;                                 // stage 0 reads map 0 at coordinates 0
    r.bp[0xC0] = 8u | 15u << 4 | 15u << 8 | 15u << 12;    // color: the texture's (GX_REPLACE)
    r.bp[0xC1] = 4u << 4 | 7u << 7 | 7u << 10 | 7u << 13; // alpha: the texture's
    r.bp[0x88] = SL_GX_TF_RGB565 << 20 | 7u << 10 | 7u;   // 8 x 8 RGB565
    r.bp[0x94] = 0x8000u >> 5;
    r.bp[0x53] = 21u << 12 | 22u << 18; // GXSetCopyFilter's default: 0, 0, 21, 22, 21, 0, 0
    r.bp[0x54] = 21u;
    r.xf[0x3F] = 1;
    r.xf[0x40] = SL_GX_ROW_TEX0 << 7;
    sl_gx_vertex_state v = standard_vertex();
    v.vcd_hi = 1;
    v.vat_a[0] |= 1u << 21 | 4u << 22;
    v.matrix_index_a = 30u << 6;
    std::vector<uint32_t> xf = standard_xf_memory();
    set_matrix(xf, 120, {1, 0, 0, 0, 0, 1, 0, 0});
    sl_gxf_set_state(gxf, &r, &v, xf.data());

    const auto triangle = [](List& list) {
        list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0).f32(0).f32(0);
        list.vertex(1, 0, 0).f32(1).f32(0);
        list.vertex(0, 1, 0).f32(0).f32(1);
    };
    // A copy of 16 x 16 pixels from (32, 16) to 0x8000, as GXCopyTex sets it up.
    const auto copy = [](List& list, uint32_t trigger) {
        list.bp(0x49u << 24 | 16u << 10 | 32u).bp(0x4Au << 24 | 15u << 10 | 15u);
        list.bp(0x4Bu << 24 | 0x8000u >> 5).bp(0x4Du << 24 | 4u).bp(0x52u << 24 | trigger);
    };
    // RGB565 (format bits 8), halved, cleared, its top clamped, at gamma 1.7.
    constexpr uint32_t rgb565 = 8u << 3, half = 1u << 9, clear = 1u << 11, clamp_top = 1u, gamma_17 = 1u << 7;
    List list;
    triangle(list);
    copy(list, rgb565 | half | clear | clamp_top | gamma_17);
    triangle(list); // the copy's texture, after it: a view of its own
    list.bp(0x88u << 24 | SL_GX_TF_I8 << 20 | 7u << 10 | 7u);
    triangle(list);                // read as another format: memory's
    copy(list, rgb565 | 1u << 14); // to the XFB: left to record
    copy(list, 11u << 3);          // format 13, which GX does not define
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.view_count, 3u); // the clear view, the view copied and the one after the copy
    REQUIRE_EQ(f.draw_count, 3u);
    REQUIRE_EQ(f.copy_count, 1u);
    const sl_copy_desc& c = f.copies[0];
    CHECK_EQ(c.view.id, f.draws[0].view.id);
    CHECK(f.draws[1].view.id != c.view.id);
    CHECK_EQ(c.source.x, 32);
    CHECK_EQ(c.source.y, 16);
    CHECK_EQ(c.source.width, 16u);
    CHECK_EQ(c.source.height, 16u);
    CHECK_EQ(c.format, SL_COPY_RGB565);
    CHECK_EQ(c.flags, SL_COPY_FILTER | SL_COPY_HALF | SL_COPY_NO_ALPHA | SL_COPY_CLAMP_TOP | SL_COPY_CLEAR_COLOR |
                          SL_COPY_CLEAR_DEPTH);
    CHECK_EQ(c.filter[0], 0);
    CHECK_EQ(c.filter[1], 64);
    CHECK_EQ(c.filter[2], 0);
    CHECK_EQ(c.gamma, 1.7f);
    CHECK_EQ(c.clear_color.x, 0x10 / 255.0f);
    CHECK_EQ(c.clear_color.w, 1.0f);
    CHECK_EQ(c.clear_depth, 1.0f);
    const uint32_t memory_texture = f.draws[0].desc.textures[0].texture.id;
    CHECK(memory_texture != 0);
    CHECK(memory_texture != c.texture.id);
    CHECK_EQ(f.draws[1].desc.textures[0].texture.id, c.texture.id);
    CHECK(f.draws[2].desc.textures[0].texture.id != 0);
    CHECK(f.draws[2].desc.textures[0].texture.id != c.texture.id);
    CHECK_EQ(stats().textures, 3u);

    // In the next frame the map reads the copy's texture before any copy: what the last one left.
    List again;
    again.bp(0x88u << 24 | SL_GX_TF_RGB565 << 20 | 7u << 10 | 7u);
    triangle(again);
    // Depth (the Z24 pixel format) as R8, read as I8, the filter's rows summed; a copy of another size is another
    // texture, and RGBA6's alpha is read.
    again.bp(0x43u << 24 | 3u)
        .bp(0x53u << 24 | 1u | 2u << 6 | 3u << 12 | 4u << 18)
        .bp(0x54u << 24 | 5u | 6u << 6 | 7u << 12);
    copy(again, 1u << 3);
    again.bp(0x43u << 24 | 1u);
    copy(again, 12u << 3 | half);
    REQUIRE_EQ(run(gxf, again), SL_GX_DL_OK);
    f = record(gxf);
    REQUIRE_EQ(f.draw_count, 1u);
    CHECK_EQ(f.draws[0].desc.textures[0].texture.id, c.texture.id);
    REQUIRE_EQ(f.copy_count, 2u);
    CHECK_EQ(f.copies[0].format, SL_COPY_R8);
    CHECK_EQ(f.copies[0].flags, SL_COPY_FILTER | SL_COPY_DEPTH | SL_COPY_NO_ALPHA);
    CHECK_EQ(f.copies[0].filter[0], 3);
    CHECK_EQ(f.copies[0].filter[1], 12);
    CHECK_EQ(f.copies[0].filter[2], 13);
    CHECK_EQ(f.copies[0].gamma, 1.0f);
    CHECK(f.copies[0].texture.id != c.texture.id);
    CHECK_EQ(f.copies[1].format, SL_COPY_RGBA8);
    CHECK_EQ(f.copies[1].flags, SL_COPY_FILTER | SL_COPY_HALF);
    CHECK_EQ(f.copies[1].texture.id, c.texture.id);
    CHECK_EQ(stats().textures, 4u);

    // Copy targets no copy or draw uses for 30 records are released, as textures are, and
    // destroyed once the frames recorded since are done.
    for (uint32_t i = 0; i < 34; ++i)
        record(gxf);
    CHECK_EQ(stats().textures, 0u);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: a stage with a texture map that reads no texel has no texture in its combiner") {
    // Stage 0 names map 2 at coordinates 1 but reads only the rasterized color and a constant, and uses lookup 0,
    // which reads map 5; stage 1 reads map 4's color, stage 2 map 6's alpha in its color, stage 3 map 7's alpha.
    sl_gx_material m = drawing_material();
    m.stage_count = 4;
    m.stages[0].color = {SL_GX_CC_ZERO, SL_GX_CC_RASC, SL_GX_CC_KONST, SL_GX_CC_ZERO, 0, 0, 0, 1, 0};
    m.stages[0].alpha = {SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_RASA, 0, 0, 0, 1, 0};
    m.stages[0].texmap = 2;
    m.stages[0].texcoord = 1;
    m.stages[0].indirect.ind_stage = 0;
    m.stages[1].color = {SL_GX_CC_ZERO, SL_GX_CC_ZERO, SL_GX_CC_ZERO, SL_GX_CC_TEXC, 0, 0, 0, 1, 0};
    m.stages[1].alpha = {SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_APREV, 0, 0, 0, 1, 0};
    m.stages[1].texmap = 4;
    m.stages[1].texcoord = 0;
    m.stages[2].color = {SL_GX_CC_ZERO, SL_GX_CC_ZERO, SL_GX_CC_ZERO, SL_GX_CC_TEXA, 0, 0, 0, 1, 0};
    m.stages[2].alpha = {SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_APREV, 0, 0, 0, 1, 0};
    m.stages[2].texmap = 6;
    m.stages[3].color = {SL_GX_CC_ZERO, SL_GX_CC_ZERO, SL_GX_CC_ZERO, SL_GX_CC_CPREV, 0, 0, 0, 1, 0};
    m.stages[3].alpha = {SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_ZERO, SL_GX_CA_TEXA, 0, 0, 0, 1, 0};
    m.stages[3].texmap = 7;
    m.indirect_count = 1;
    m.ind_stages[0] = {5, 1, 0, 0};
    sl_material_desc d;
    sl_combiner_desc c;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    REQUIRE_EQ(c.stage_count, 4u);
    CHECK_EQ(c.stages[0].texture, SL_COMBINER_NO_TEXTURE);
    CHECK_EQ(c.stages[0].texcoord, 1u); // kept: an indirect stage's offset reads it
    CHECK_EQ(c.stages[1].texture, 4u);
    CHECK_EQ(c.stages[1].texcoord, 0u);
    CHECK_EQ(c.stages[2].texture, 6u);
    CHECK_EQ(c.stages[3].texture, 7u);
    REQUIRE_EQ(c.indirect_count, 1u);
    CHECK_EQ(c.indirects[0].texture, 5u); // the lookup's own texture, unchanged
    CHECK_EQ(c.indirects[0].texcoord, 1u);

    // The same stage reading map 2's color takes it.
    m.stages[0].color.b = SL_GX_CC_TEXC;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.stages[0].texture, 2u);
    CHECK_EQ(c.stages[0].texcoord, 1u);
}

TEST_CASE("gx front end: indirect texturing goes to the combiner, its lookups' textures bound") {
    // The lookups up to the count, past 4 taking 4, and each stage's use of one, field for field.
    sl_gx_material m = drawing_material();
    m.stage_count = 2;
    m.indirect_count = 6;
    for (uint8_t j = 0; j < 4; ++j)
        m.ind_stages[j] = {static_cast<uint8_t>(7 - j), static_cast<uint8_t>(j + 1), j, static_cast<uint8_t>(15 - j)};
    m.stages[1].indirect = {3, SL_GX_ITF_5, 6, 2, 13, 4, 7, 1, 1};
    sl_material_desc d;
    sl_combiner_desc c;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.indirect_count, 4u);
    CHECK_EQ(c.indirects[0].texture, 7u);
    CHECK_EQ(c.indirects[0].texcoord, 1u);
    CHECK_EQ(c.indirects[3].scale_s, 3u);
    CHECK_EQ(c.indirects[3].scale_t, 12u);
    const sl_combiner_stage_indirect& ind = c.stages[1].indirect;
    CHECK_EQ(ind.lookup, 3u);
    CHECK_EQ(ind.format, SL_ITF_5);
    CHECK_EQ(ind.bias, 6u);
    CHECK_EQ(ind.bump_alpha, 2u);
    CHECK_EQ(ind.matrix, 13u);
    CHECK_EQ(ind.wrap_s, 4u);
    CHECK_EQ(ind.wrap_t, 7u);
    CHECK_EQ(ind.add_prev, 1u);
    CHECK_EQ(c.stages[0].indirect.matrix, 0u);
    m.indirect_count = 1;
    REQUIRE_EQ(sl_gxf_material(&m, SL_GX_TRIANGLES, &d, &c), 1);
    CHECK_EQ(c.indirect_count, 1u);
    CHECK_EQ(c.indirects[1].texture, 0u);

    // A stream whose one lookup reads texture map 1 at coordinates 1, which no stage samples.
    Library library;
    std::vector<uint8_t> memory(0x20, 0x77);
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = *static_cast<std::vector<uint8_t>*>(user);
        return address >= 0x8000 && address - 0x8000 + size <= bytes.size() ? bytes.data() + (address - 0x8000)
                                                                            : nullptr;
    };
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);
    sl_gx_register_state r = standard_registers();
    r.bp[0x00] |= 2u | 1u << 16;                        // two generators, one stage, one lookup
    r.bp[0x27] = 1u | 1u << 3;                          // lookup 0: map 1 at coordinates 1
    r.bp[0x06] = 0x200u | 0x7FFu << 11 | 2u << 22;      // matrix 0's first column: 0.5 and -1/1024
    r.bp[0x10] = 1u << 9;                               // stage 0 offsets by matrix 0
    r.bp[0xC0] = 10u | 15u << 4 | 15u << 8 | 15u << 12; // color: the rasterized one alone
    r.bp[0x81] = 0;                                     // map 1: clamped, nearest
    r.bp[0x89] = SL_GX_TF_I8 << 20 | 3u << 10 | 7u;     // 8 x 4 I8
    r.bp[0x95] = 0x8000u >> 5;
    r.bp[0x32] = 31; // coordinates 1 span 32 x 16 texels
    r.bp[0x33] = 15;
    r.xf[0x3F] = 2; // two generators, both from TEX0
    r.xf[0x40] = SL_GX_ROW_TEX0 << 7;
    r.xf[0x41] = SL_GX_ROW_TEX0 << 7;
    sl_gx_vertex_state v = standard_vertex();
    v.vcd_hi = 1;
    v.vat_a[0] |= 1u << 21 | 4u << 22;
    v.matrix_index_a = 30u << 6 | 30u << 12; // both at XF memory 120
    std::vector<uint32_t> xf = standard_xf_memory();
    set_matrix(xf, 120, {1, 0, 0, 0, 0, 1, 0, 0});
    sl_gxf_set_state(gxf, &r, &v, xf.data());
    List list;
    list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0x11223380).f32(0).f32(0);
    list.vertex(1, 0, 0, 0x11223380).f32(0.5f).f32(0);
    list.vertex(0, 1, 0, 0x11223380).f32(0).f32(0.25f);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.draw_count, 1u);
    REQUIRE_EQ(f.draws[0].desc.texture_count, 2u);
    CHECK_EQ(f.draws[0].desc.textures[0].texture.id, 0u);
    CHECK(f.draws[0].desc.textures[1].texture.id != 0u);
    const sl_combiner_params* p = f.draws[0].desc.combiner_params;
    REQUIRE(p != nullptr);
    CHECK_EQ(p->ind_matrix[0][0][0], 512);
    CHECK_EQ(p->ind_matrix[0][1][0], -1);
    CHECK_EQ(p->ind_scale_exp[0], 2 - 17);
    CHECK_EQ(p->texcoord_size[1][0], 32u);
    CHECK_EQ(p->texcoord_size[1][1], 16u);
    // Every stage's coordinates count with indirect texturing: stage 0's, 0, which spans the registers' 1 texel.
    CHECK_EQ(p->texcoord_size[0][0], 1u);
    const sl_gxf_vertex* vertices = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &vertices), 3u);
    CHECK_EQ(vertices[1].uv[1][0], 0.5f);
    CHECK_EQ(vertices[2].uv[1][1], 0.25f);
    CHECK_EQ(vertices[1].uv[0][0], 0.5f);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: the texture maps a material's stages read bind in their slots") {
    Library library;
    // A 4 x 4 I8 texture at 0x8000 and a 4 x 4 RGB565 one at 0x8020.
    std::vector<uint8_t> memory(0x40, 0x5A);
    for (size_t i = 0x20; i < 0x40; ++i)
        memory[i] = static_cast<uint8_t>(i);
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = *static_cast<std::vector<uint8_t>*>(user);
        return address >= 0x8000 && address - 0x8000 + size <= bytes.size() ? bytes.data() + (address - 0x8000)
                                                                            : nullptr;
    };
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);

    // Two generators and three stages: stage 0 reads map 2 at coordinates 1, stage 1 map 0 at coordinates 0, and
    // stage 2 only the rasterized color, though its order names map 1.
    sl_gx_register_state r = standard_registers();
    r.bp[0x00] |= 2u | 2u << 10;
    r.bp[0x28] = 2u | 1u << 3 | 1u << 6 | 0u << 12 | 0u << 15 | 1u << 18;
    r.bp[0x29] = 1u;
    constexpr uint32_t color_modulate = 15u | 10u << 4 | 8u << 8 | 15u << 12; // the texture times rasterized
    constexpr uint32_t color_pass = 10u | 15u << 4 | 15u << 8 | 15u << 12;    // the rasterized color alone
    constexpr uint32_t alpha_replace = 4u << 4 | 7u << 7 | 7u << 10 | 7u << 13;
    constexpr uint32_t alpha_pass = 5u << 4 | 7u << 7 | 7u << 10 | 7u << 13;
    r.bp[0xC0] = r.bp[0xC2] = color_modulate;
    r.bp[0xC1] = r.bp[0xC3] = alpha_replace;
    r.bp[0xC4] = color_pass;
    r.bp[0xC5] = alpha_pass;
    r.tev_color[0] = 0x123u | 1u << 12;             // register 0's red and alpha: 0x123, then 1
    r.bp[0x88] = SL_GX_TF_I8 << 20 | 3u << 10 | 3u; // map 0
    r.bp[0x94] = 0x8000u >> 5;
    r.bp[0x8A] = SL_GX_TF_RGB565 << 20 | 3u << 10 | 3u; // map 2
    r.bp[0x96] = 0x8020u >> 5;
    r.xf[0x3F] = 2;
    r.xf[0x40] = SL_GX_ROW_TEX0 << 7;
    r.xf[0x41] = SL_GX_ROW_TEX0 << 7;
    sl_gx_vertex_state v = standard_vertex();
    v.vcd_hi = 1;
    v.vat_a[0] |= 1u << 21 | 4u << 22;
    v.matrix_index_a = 30u << 6 | 33u << 12; // TEX0's matrix at XF memory 120, TEX1's at 132
    std::vector<uint32_t> xf = standard_xf_memory();
    set_matrix(xf, 120, {1, 0, 0, 0, 0, 1, 0, 0});
    set_matrix(xf, 132, {2, 0, 0, 0, 0, 2, 0, 0});
    sl_gxf_set_state(gxf, &r, &v, xf.data());

    const auto triangle = [](List& list) {
        list.draw(SL_GX_TRIANGLES, 3).vertex(0, 0, 0, 0x11223380).f32(0).f32(0);
        list.vertex(1, 0, 0, 0x11223380).f32(1).f32(0);
        list.vertex(0, 1, 0, 0x11223380).f32(0).f32(1);
    };
    List list;
    triangle(list);
    triangle(list); // the same textures and parameters: merged
    // Other starting values in register 0 start a draw with the same material and textures.
    list.bp(0xE0u << 24 | 0x044u);
    triangle(list);
    // Map 2 at an address it cannot be read from: its slot is left empty, and reads white.
    list.bp(0x96u << 24 | 0x9000u >> 5);
    triangle(list);
    REQUIRE_EQ(run(gxf, list), SL_GX_DL_OK);

    const sl_resolved_frame f = record(gxf);
    REQUIRE_EQ(f.draw_count, 3u);
    const sl_draw_desc& d = f.draws[0].desc;
    CHECK_EQ(d.range.count, 6u);
    REQUIRE_EQ(d.texture_count, 3u);
    CHECK(d.textures[0].texture.id != 0);
    CHECK_EQ(d.textures[1].texture.id, 0u); // stage 2 reads no texture
    CHECK(d.textures[2].texture.id != 0);
    CHECK(d.textures[2].texture.id != d.textures[0].texture.id);
    REQUIRE(d.combiner_params != nullptr);
    CHECK_EQ(d.combiner_params->registers[0][0], 0x123);
    CHECK_EQ(d.combiner_params->registers[0][3], 1);
    CHECK_EQ(f.draws[1].desc.material.id, d.material.id);
    CHECK_EQ(f.draws[1].desc.textures[2].texture.id, d.textures[2].texture.id);
    REQUIRE(f.draws[1].desc.combiner_params != nullptr);
    CHECK_EQ(f.draws[1].desc.combiner_params->registers[0][0], 0x44);
    REQUIRE_EQ(f.draws[2].desc.texture_count, 1u);
    CHECK_EQ(f.draws[2].desc.textures[0].texture.id, d.textures[0].texture.id);
    CHECK_EQ(stats().textures, 2u);
    CHECK_EQ(stats().materials, 1u);

    // Each vertex carries the coordinates of both generators; the colors are the vertex's, untouched.
    const sl_gxf_vertex* vertices = nullptr;
    REQUIRE_EQ(sl_gxf_recorded_vertices(gxf, &vertices), 12u);
    CHECK_EQ(vertices[1].uv[0][0], 1.0f);
    CHECK_EQ(vertices[1].uv[1][0], 2.0f);
    CHECK_EQ(vertices[2].uv[1][1], 2.0f);
    CHECK_EQ(vertices[1].uv[2][0], 0.0f);
    CHECK_EQ(vertices[1].color[0][1], 0x22);
    CHECK_EQ(vertices[1].color[0][3], 0x80);
    CHECK_EQ(stats().problems, 0u);
    sl_gxf_destroy(gxf);
}

TEST_CASE("gx front end: texture maps sample as native samplers") {
    sl_gx_texmap map{};
    map.wrap_s = 3;
    map.wrap_t = SL_GX_CLAMP;
    map.min_filter = SL_GX_NEAR_MIP_LIN;
    map.mag_filter = SL_GX_NEAR;
    map.min_lod = 1.0f;
    map.max_lod = 4.0f;
    map.lod_bias = -0.5f;
    sl_sampler_desc s;
    sl_gxf_sampler(&map, &s);
    CHECK_EQ(s.wrap_u, SL_WRAP_REPEAT);
    CHECK_EQ(s.wrap_v, SL_WRAP_CLAMP);
    CHECK_EQ(s.min_filter, SL_FILTER_NEAREST);
    CHECK_EQ(s.mag_filter, SL_FILTER_NEAREST);
    CHECK_EQ(s.mip_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.min_lod, 1.0f);
    CHECK_EQ(s.max_lod, 4.0f);
    CHECK_EQ(s.lod_bias, -0.5f);
    map.wrap_s = SL_GX_MIRROR;
    map.min_filter = SL_GX_LIN_MIP_NEAR;
    sl_gxf_sampler(&map, &s);
    CHECK_EQ(s.wrap_u, SL_WRAP_MIRROR);
    CHECK_EQ(s.min_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.mip_filter, SL_FILTER_NEAREST);
    s.min_lod = 9.0f;
    sl_gxf_sampler(nullptr, &s);
    CHECK_EQ(s.min_lod, 0.0f);
    sl_gxf_sampler(&map, nullptr);
}

TEST_CASE("gx front end: the header is valid C") {
    Library library;
    CHECK_EQ(sl_test_gx_frontend_c(), 0);
}
