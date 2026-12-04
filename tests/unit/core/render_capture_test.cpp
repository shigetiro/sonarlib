// SPDX-License-Identifier: GPL-3.0-or-later
// Frame captures through their C API (render_capture.h): what a capture holds, evaluated per vertex as the GPU sink's
// vertex shader evaluates it, and how two captures compare. Every case runs on the null sink.
#include <sonar/base/math.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/dev/render_capture.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cmath>
#include <cstring>
#include <vector>

namespace {

using sonar::Mat34;
using sonar::Mat44;

// sl_init and sl_render_init for one test case; sl_shutdown at its end.
class Library {
  public:
    explicit Library(uint32_t flags = SL_RENDER_HASH_FRAMES | SL_RENDER_CAPTURE_FRAMES) {
        sl_init_desc init{};
        init.app_name = "render-capture-test";
        init.log_level = SL_LOG_ERROR; // some cases provoke the sink's warnings on purpose
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = flags;
        started_ = sl_render_init(&desc);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    sl_result started() const { return started_; }

  private:
    sl_result started_;
};

// A capture the test owns.
class Capture {
  public:
    explicit Capture(sl_capture* capture = nullptr) : capture_(capture) {}
    ~Capture() { sl_capture_destroy(capture_); }
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    const sl_capture* get() const { return capture_; }
    const sl_capture* operator->() const { return capture_; }

  private:
    sl_capture* capture_;
};

// A capture's arrays copied, to change one value and compare.
struct Copy {
    explicit Copy(const sl_capture& c)
        : views(c.views, c.views + c.view_count), draws(c.draws, c.draws + c.draw_count),
          triangles(c.triangles, c.triangles + c.triangle_count), capture(c) {}

    const sl_capture* get() {
        capture.views = views.data();
        capture.view_count = static_cast<uint32_t>(views.size());
        capture.draws = draws.data();
        capture.draw_count = static_cast<uint32_t>(draws.size());
        capture.triangles = triangles.data();
        capture.triangle_count = static_cast<uint32_t>(triangles.size());
        return &capture;
    }

    std::vector<sl_view_desc> views;
    std::vector<sl_capture_draw> draws;
    std::vector<sl_capture_triangle> triangles;
    sl_capture capture;
};

sl_capture_difference compare(const sl_capture* a, const sl_capture* b, int expected) {
    sl_capture_difference diff;
    std::memset(&diff, 0xAB, sizeof diff);
    CHECK_EQ(sl_capture_compare(a, b, nullptr, &diff), expected);
    return diff;
}

// A view whose camera is the identity: clip space is world space, with w 1.
sl_view_desc plain_view() {
    sl_view_desc desc{};
    desc.camera.view = Mat34{};
    desc.camera.projection = Mat44{};
    desc.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    return desc;
}

const sl_vertex_attribute position_only[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};

// A mesh of positions alone, unindexed when indices is NULL.
sl_mesh position_mesh(const float* positions, uint32_t vertex_count, const uint16_t* indices = nullptr,
                      uint32_t index_count = 0, sl_primitive primitive = SL_PRIMITIVE_TRIANGLES) {
    sl_mesh_desc desc{};
    desc.vertex_count = vertex_count;
    desc.vertex_stride = 12;
    desc.attributes = position_only;
    desc.attribute_count = 1;
    desc.vertices = positions;
    desc.indices = indices;
    desc.index_count = index_count;
    desc.index_format = indices ? SL_INDEX_U16 : SL_INDEX_NONE;
    desc.primitive = primitive;
    return sl_mesh_create(&desc);
}

sl_material plain_material() {
    sl_material_desc desc{};
    return sl_material_create(&desc);
}

sl_texture_binding binding(sl_texture texture) {
    sl_texture_binding b{};
    b.texture = texture;
    return b;
}

sl_texture texture(uint32_t width, uint32_t height, sl_texture_format format, const void* data, uint32_t flags = 0) {
    sl_texture_desc desc{};
    desc.width = width;
    desc.height = height;
    desc.format = format;
    desc.data = data;
    desc.flags = flags;
    return sl_texture_create(&desc);
}

// A combiner stage that passes its rasterized color on, sampling texture `slot` at set 0 or nothing.
sl_combiner_stage pass_stage(uint8_t channel, uint8_t slot) {
    sl_combiner_stage s{};
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = slot;
    s.texcoord = 0;
    s.channel = channel;
    return s;
}

sl_combiner_desc one_stage_combiner() {
    sl_combiner_desc c{};
    c.stage_count = 1;
    c.stages[0] = pass_stage(SL_COLOR0A0, 0);
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t ch = 0; ch < 4; ++ch)
            c.swap[t][ch] = ch;
    return c;
}

sl_material combiner_material(const sl_combiner_desc& combiner) {
    sl_material_desc desc{};
    desc.combiner = &combiner;
    return sl_material_create(&desc);
}

sl_draw_desc draw_desc(sl_mesh mesh, sl_material material, const sl_xform* xform) {
    sl_draw_desc d{};
    d.mesh = mesh;
    d.material = material;
    d.xforms = xform;
    d.xform_count = 1;
    d.color = {1.0f, 1.0f, 1.0f, 1.0f};
    return d;
}

// Records one frame in a plain view with an identity transform, through record(frame, view, xform), submits it
// and takes its capture.
template <class Record>
sl_capture* capture_frame(Record&& record) {
    sl_frame* f = sl_frame_begin();
    REQUIRE(f);
    const sl_view_desc vd = plain_view();
    const sl_view view = sl_frame_view(f, &vd);
    const Mat34 identity;
    const sl_xform xf = sl_xform_set(f, 0, &identity, 0);
    record(f, view, xf);
    CHECK_EQ(sl_frame_submit(f), SL_OK);
    return sl_capture_take();
}

// One triangle's positions: (0, 0, 0), (1, 0, 0) and (0, 1, 0).
const float triangle[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};

} // namespace

TEST_CASE("a skinned, lit and generated draw captures as the same triangle baked in world space") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);

    // ---- The camera, both frames' ----
    // The view moves the world 8 back: eye = (x, y, z - 8). The projection's rows give clip = (ex, ey, 1, -ez), so a
    // point at z 0 has w 8.
    sl_view_desc vd{};
    vd.camera.view = Mat34(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -8);
    vd.camera.projection = Mat44(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0);
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};

    const uint8_t texels[2 * 2 * 4] = {10, 20, 30, 255, 40, 50, 60, 255, 70, 80, 90, 255, 100, 110, 120, 255};
    const sl_texture tex = texture(2, 2, SL_TEXTURE_RGBA8, texels);
    const sl_texture_binding bound = binding(tex);

    // ---- Frame A: an instance of a model whose mesh has two joints ----
    // Joint 0 moves by (3, 0, 0); joint 1 turns 90 degrees about z, (x, y, z) to (-y, x, z). In world space:
    //   v0: (0, 0, 0) by joint 0 -> (3, 0, 0), normal (0, 0, 1)
    //   v1: (3, 0, 0) by joint 1 -> (0, 3, 0), normal (0, -0.6, 0.8) -> (0.6, 0, 0.8)
    //   v2: (-3, 0, 0) by joint 0 -> (0, 0, 0), normal (0, 0, 1)
    // The view only moves them, so the normals in view space are those, and the eye positions are (3, 0, -8),
    // (0, 3, -8) and (0, 0, -8): clip (3, 0, 1, 8), (0, 3, 1, 8) and (0, 0, 1, 8).
    struct Skinned {
        float position[3];
        float normal[3];
        uint8_t color[4];
        uint8_t joints[4];
    };
    const Skinned skinned[3] = {{{0, 0, 0}, {0, 0, 1}, {255, 255, 255, 255}, {0, 0, 0, 0}},
                                {{3, 0, 0}, {0, -0.6f, 0.8f}, {128, 64, 255, 200}, {1, 0, 0, 0}},
                                {{-3, 0, 0}, {0, 0, 1}, {255, 255, 255, 255}, {0, 0, 0, 0}}};
    const sl_vertex_attribute skinned_attributes[4] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                       {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                                       {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 24},
                                                       {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 28}};
    sl_mesh_desc md{};
    md.vertex_count = 3;
    md.vertex_stride = sizeof(Skinned);
    md.attributes = skinned_attributes;
    md.attribute_count = 4;
    md.vertices = skinned;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);

    // One stage reading color 0 and texture 0 at set 0. Channel COLOR0 is lit by light 0 with SPOT attenuation and
    // CLAMP diffuse, its ambient from the register and its material from the vertex; ALPHA0 is the vertex's alpha,
    // unlit. One projected matrix generator from the position, keeping its z.
    sl_combiner_desc lit = one_stage_combiner();
    lit.texgen_count = 1;
    lit.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_POSITION, 1, 1, 0, 0};
    lit.channel_count = 1;
    lit.lighting[0] = {1, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_REGISTER, 1, SL_DIFFUSE_CLAMP, SL_ATTENUATION_SPOT};
    lit.lighting[2] = {0, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_REGISTER, 0, SL_DIFFUSE_NONE, SL_ATTENUATION_NONE};
    const sl_material lit_material = combiner_material(lit);
    REQUIRE(lit_material.id != 0);
    sl_combiner_params params{};
    const uint8_t ambient[4] = {20, 40, 60, 0};
    std::memcpy(params.ambient[0], ambient, 4);

    sl_model_section section{};
    section.mesh = 0;
    section.material = lit_material;
    section.textures = &bound;
    section.texture_count = 1;
    section.combiner_params = &params;
    sl_model_desc model_desc{};
    model_desc.meshes = &mesh;
    model_desc.mesh_count = 1;
    model_desc.sections = &section;
    model_desc.section_count = 1;
    model_desc.joint_count = 2;
    const sl_model model = sl_model_create(&model_desc);
    REQUIRE(model.id != 0);

    // The light sits at (0, 0, 4), (0, 0, -4) in view space, and points along z, (0, 0, 1) in view space, with color
    // (210, 110, 55, 255), angle coefficients (0, 1, 0) and distance coefficients (1, 0, 0): its attenuation is
    // max(0, L . D) / 1, L the unit direction from the vertex to it.
    //   v0: to the light (-3, 0, 4), L = (-0.6, 0, 0.8); attenuation 0.8; L . N = 0.8; scale 0.64
    //   v1: to the light (0, -3, 4), L = (0, -0.6, 0.8); attenuation 0.8; L . N = 0.64; scale 0.512
    //   v2: to the light (0, 0, 4), L = (0, 0, 1); attenuation 1; L . N = 1; scale 1
    // The lit sum is ambient (20, 40, 60) plus the color times the scale, truncated; the channel is
    // (m * (l + (l >> 7))) >> 8 with m the vertex's color:
    //   v0: (154.4, 110.4, 95.2) -> (154, 110, 95); m 255: (255 * 155, 255 * 110, 255 * 95) >> 8 = (154, 109, 94)
    //   v1: (127.52, 96.32, 88.16) -> (127, 96, 88); m (128, 64, 255): (128 * 127, 64 * 96, 255 * 88) >> 8
    //       = (63, 24, 87)
    //   v2: (230, 150, 115); m 255: (255 * 231, 255 * 151, 255 * 115) >> 8 = (230, 150, 114)
    // ALPHA0 is unlit: (m * (255 + 1)) >> 8 = m, so 255, 200 and 255.
    //
    // The generator reads the world position (x, y, 0, 1). Its texture matrix's rows give s = x + 1, t = y + 2 and
    // q = 0.5 x + 1; the post matrix's give (2 s, t + 0.5, q); then s and t are divided by q:
    //   v0 (3, 0, 0): (4, 2, 2.5) -> (8, 2.5, 2.5) -> (3.2, 1)
    //   v1 (0, 3, 0): (1, 5, 1) -> (2, 5.5, 1) -> (2, 5.5)
    //   v2 (0, 0, 0): (1, 2, 1) -> (2, 2.5, 1) -> (2, 2.5)
    {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f);
        const sl_view view = sl_frame_view(f, &vd);
        const Mat34 joint0(1, 0, 0, 3, 0, 1, 0, 0, 0, 0, 1, 0), joint1(0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0);
        const sl_xform joints[2] = {sl_xform_set(f, 0, &joint0, 0), sl_xform_set(f, 0, &joint1, 0)};
        const Mat34 at(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 4);
        sl_light_desc ld{};
        ld.xform = sl_xform_set(f, 0, &at, 0);
        const uint8_t color[4] = {210, 110, 55, 255};
        std::memcpy(ld.color, color, 4);
        ld.angle_attenuation[1] = 1.0f;
        ld.distance_attenuation[0] = 1.0f;
        const sl_light light = sl_frame_light(f, &ld);
        REQUIRE(light.id != 0);
        const Mat34 texture_matrix(1, 0, 0, 1, 0, 1, 0, 2, 0.5f, 0, 0, 1), post(2, 0, 0, 0, 0, 1, 0, 0.5f, 0, 0, 1, 0);
        sl_xform matrices[SL_COMBINER_MAX_TEXGENS + 1] = {};
        matrices[0] = sl_xform_set(f, 0, &texture_matrix, SL_XFORM_LERP);
        matrices[SL_COMBINER_MAX_TEXGENS] = sl_xform_set(f, 0, &post, SL_XFORM_LERP);
        sl_instance_section is{};
        is.texture_xforms = matrices;
        is.texture_xform_count = SL_COMBINER_MAX_TEXGENS + 1;
        is.lights = &light;
        is.light_count = 1;
        sl_instance_desc id{};
        id.model = model;
        id.joints = joints;
        id.joint_count = 2;
        id.sections = &is;
        CHECK_EQ(sl_frame_instance(f, view, &id), SL_OK);
        CHECK_EQ(sl_frame_submit(f), SL_OK);
    }
    const Capture a(sl_capture_take());
    REQUIRE(a.get());
    REQUIRE_EQ(a->draw_count, 1u);
    REQUIRE_EQ(a->triangle_count, 1u);
    CHECK_EQ(a->skipped, 0u);
    CHECK_EQ(a->draws[0].normals, 1u);

    // Two of A's vertices, field by field, against the values above.
    const sl_capture_triangle& t = a->triangles[0];
    CHECK_EQ(t.vertex_count, 3u);
    const float clip0[4] = {3, 0, 1, 8}, clip1[4] = {0, 3, 1, 8};
    const float normal0[3] = {0, 0, 1}, normal1[3] = {0.6f, 0, 0.8f};
    const uint8_t color0[4] = {154, 109, 94, 255}, color1[4] = {63, 24, 87, 200};
    for (int k = 0; k < 4; ++k) {
        CHECK_NEAR(t.v[0].clip[k], clip0[k], 1e-5f);
        CHECK_NEAR(t.v[1].clip[k], clip1[k], 1e-5f);
        CHECK_EQ(t.v[0].color[0][k], color0[k]);
        CHECK_EQ(t.v[1].color[0][k], color1[k]);
        // One channel: color 1 is zero.
        CHECK_EQ(t.v[0].color[1][k], 0u);
        CHECK_EQ(t.v[1].color[1][k], 0u);
    }
    for (int k = 0; k < 3; ++k) {
        CHECK_NEAR(t.v[0].normal[k], normal0[k], 1e-5f);
        CHECK_NEAR(t.v[1].normal[k], normal1[k], 1e-5f);
    }
    CHECK_NEAR(t.v[0].texcoord[0][0], 3.2f, 1e-5f);
    CHECK_NEAR(t.v[0].texcoord[0][1], 1.0f, 1e-5f);
    CHECK_NEAR(t.v[1].texcoord[0][0], 2.0f, 1e-5f);
    CHECK_NEAR(t.v[1].texcoord[0][1], 5.5f, 1e-5f);
    // Its description: the combiner without its generators and lighting, the parameters without the ambient, and
    // set 0's size the texture's.
    const sl_capture_draw& da = a->draws[0];
    REQUIRE(da.material.combiner == &da.combiner);
    CHECK_EQ(da.combiner.texgen_count, 0u);
    CHECK_EQ(da.combiner.channel_count, 0u);
    CHECK_EQ(da.combiner.lighting[0].lit, 0u);
    CHECK_EQ(da.params.ambient[0][0], 0u);
    CHECK_EQ(da.params.texcoord_size[0][0], 2u);
    CHECK_EQ(da.params.texcoord_size[0][1], 2u);
    CHECK_EQ(da.params.texcoord_size[1][0], 0u); // nothing reads set 1
    CHECK_EQ(da.textures[0].width, 2u);
    CHECK(da.textures[0].hash != 0);

    // ---- Frame B: the same triangle baked: world positions, the channel's results and the divided coordinates ----
    struct Baked {
        float position[3];
        uint8_t color[4];
        float uv[2];
    };
    const Baked baked[3] = {{{3, 0, 0}, {154, 109, 94, 255}, {3.2f, 1.0f}},
                            {{0, 3, 0}, {63, 24, 87, 200}, {2.0f, 5.5f}},
                            {{0, 0, 0}, {230, 150, 114, 255}, {2.0f, 2.5f}}};
    const sl_vertex_attribute baked_attributes[3] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                     {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 12},
                                                     {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 16}};
    const sl_material unlit_material = combiner_material(one_stage_combiner());
    REQUIRE(unlit_material.id != 0);
    {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f);
        const sl_view view = sl_frame_view(f, &vd);
        const Mat34 identity;
        const sl_xform xf = sl_xform_set(f, 0, &identity, 0);
        sl_mesh_desc bd{};
        bd.vertex_count = 3;
        bd.vertex_stride = sizeof(Baked);
        bd.attributes = baked_attributes;
        bd.attribute_count = 3;
        bd.vertices = baked;
        const sl_mesh frame_mesh = sl_frame_mesh(f, 0, &bd);
        REQUIRE(frame_mesh.id != 0);
        sl_draw_desc d = draw_desc(frame_mesh, unlit_material, &xf);
        d.textures = &bound;
        d.texture_count = 1;
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        CHECK_EQ(sl_frame_submit(f), SL_OK);
    }
    const Capture b(sl_capture_take());
    REQUIRE(b.get());
    CHECK_EQ(b->draws[0].normals, 0u);
    // Normals are not compared: B has none.
    sl_capture_difference diff = compare(a.get(), b.get(), 1);
    CHECK_EQ(diff.field, SL_CAPTURE_SAME);
    CHECK_EQ(diff.triangle, 0u);
}

TEST_CASE("a weighted draw captures each vertex as its joints' transforms of it, blended by its weights") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    // The view moves the world 8 back and the projection's rows give clip = (ex, ey, 1, -ez): a point (x, y, 0) in
    // world space is at clip (x, y, 1, 8), and the view leaves normals as they are.
    sl_view_desc vd{};
    vd.camera.view = Mat34(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -8);
    vd.camera.projection = Mat44(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0);
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    // Joint 0 moves by (4, 0, 0); joint 1 turns 90 degrees about z, (x, y, z) to (-y, x, z).
    //   v0 (1, 0, 0), 0.25 of joint 0 and 0.75 of joint 1: 0.25 (5, 0, 0) + 0.75 (0, 1, 0) = (1.25, 0.75, 0); its
    //      normal (0, 0, 1) by both is (0, 0, 1)
    //   v1 (1, 1, 0), 1.5 of joint 1, 0 of joint 200 and -0.5 of joint 0: 1.5 (-1, 1, 0) - 0.5 (5, 1, 0) = (-4, 1, 0);
    //      its normal (1, 0, 0): 1.5 (0, 1, 0) - 0.5 (1, 0, 0) = (-0.5, 1.5, 0), which the capture gives at unit length
    //   v2, every weight 0: the origin, and no normal
    struct Weighted {
        float position[3];
        float normal[3];
        uint8_t joints[4];
        float weights[4];
    };
    const Weighted vertices[3] = {{{1, 0, 0}, {0, 0, 1}, {0, 1, 0, 0}, {0.25f, 0.75f, 0.0f, 0.0f}},
                                  {{1, 1, 0}, {1, 0, 0}, {1, 200, 0, 7}, {1.5f, 0.0f, -0.5f, 0.0f}},
                                  {{1, 1, 0}, {1, 0, 0}, {1, 1, 0, 0}, {0.0f, 0.0f, 0.0f, 0.0f}}};
    sl_vertex_attribute attributes[4] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                         {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                         {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 24},
                                         {SL_VERTEX_WEIGHTS, SL_VERTEX_FLOAT4, 28}};
    sl_mesh_desc md{};
    md.vertex_count = 3;
    md.vertex_stride = sizeof(Weighted);
    md.attributes = attributes;
    md.attribute_count = 4;
    md.vertices = vertices;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);
    // The same with UNORM8X4 weights, 64 and 191 of 255, over joints 0 and 1.
    struct Bytes {
        float position[3];
        uint8_t joints[4];
        uint8_t weights[4];
    };
    const Bytes byte_vertices[3] = {{{1, 0, 0}, {0, 1, 0, 0}, {64, 191, 0, 0}},
                                    {{0, 1, 0}, {0, 1, 0, 0}, {64, 191, 0, 0}},
                                    {{0, 0, 0}, {0, 1, 0, 0}, {64, 191, 0, 0}}};
    const sl_vertex_attribute byte_attributes[3] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                    {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 12},
                                                    {SL_VERTEX_WEIGHTS, SL_VERTEX_UNORM8X4, 16}};
    sl_mesh_desc bd = md;
    bd.vertex_stride = sizeof(Bytes);
    bd.attributes = byte_attributes;
    bd.attribute_count = 3;
    bd.vertices = byte_vertices;
    const sl_mesh byte_mesh = sl_mesh_create(&bd);
    REQUIRE(byte_mesh.id != 0);
    const sl_material material = plain_material();
    REQUIRE(material.id != 0);

    const auto capture = [&](sl_mesh drawn, uint32_t joint_count) {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f);
        const sl_view view = sl_frame_view(f, &vd);
        const Mat34 joint0(1, 0, 0, 4, 0, 1, 0, 0, 0, 0, 1, 0), joint1(0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0);
        const sl_xform joints[2] = {sl_xform_set(f, 0, &joint0, 0), sl_xform_set(f, 0, &joint1, 0)};
        sl_draw_desc d = draw_desc(drawn, material, joints);
        d.xform_count = joint_count;
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        CHECK_EQ(sl_frame_submit(f), SL_OK);
        return sl_capture_take();
    };
    {
        const Capture a(capture(mesh, 2));
        REQUIRE(a.get());
        REQUIRE_EQ(a->triangle_count, 1u);
        CHECK_EQ(a->skipped, 0u);
        const sl_capture_triangle& t = a->triangles[0];
        const float clip[3][4] = {{1.25f, 0.75f, 1, 8}, {-4, 1, 1, 8}, {0, 0, 1, 8}};
        const float length = std::sqrt(2.5f);
        const float normal[3][3] = {{0, 0, 1}, {-0.5f / length, 1.5f / length, 0}, {0, 0, 0}};
        for (uint32_t v = 0; v < 3; ++v) {
            for (int k = 0; k < 4; ++k)
                CHECK_NEAR(t.v[v].clip[k], clip[v][k], 1e-5f);
            for (int k = 0; k < 3; ++k)
                CHECK_NEAR(t.v[v].normal[k], normal[v][k], 1e-5f);
        }
    }
    {
        const Capture b(capture(byte_mesh, 2));
        REQUIRE(b.get());
        REQUIRE_EQ(b->triangle_count, 1u);
        const sl_capture_triangle& t = b->triangles[0];
        const float w0 = 64.0f / 255.0f, w1 = 191.0f / 255.0f;
        // (1, 0, 0) to (5, 0, 0) and (0, 1, 0); (0, 1, 0) to (4, 1, 0) and (-1, 0, 0); (0, 0, 0) to (4, 0, 0) and
        // the origin.
        const float x[3] = {5 * w0, 4 * w0 - w1, 4 * w0}, y[3] = {w1, w0, 0};
        for (uint32_t v = 0; v < 3; ++v) {
            CHECK_NEAR(t.v[v].clip[0], x[v], 1e-5f);
            CHECK_NEAR(t.v[v].clip[1], y[v], 1e-5f);
        }
    }
}

TEST_CASE("a draw with terms captures each vertex as the sum of its terms, each its joint's transform of its own "
          "position and normal times its weight") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    // The view and projection of the case above: a point (x, y, 0) in world space is at clip (x, y, 1, 8).
    sl_view_desc vd{};
    vd.camera.view = Mat34(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -8);
    vd.camera.projection = Mat44(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0);
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    // Joint 0 moves by (4, 0, 0); joint 1 turns 90 degrees about z, (x, y, z) to (-y, x, z). The mesh's own positions
    // and normals, (100, 100, 100) and (1, 0, 0), are not read.
    //   v0: 0.5 of joint 0 at (1, 0, 0), normal (0, 0, 1), and 0.5 of joint 1 at (2, 0, 0), normal (1, 0, 0):
    //       0.5 (5, 0, 0) + 0.5 (0, 2, 0) = (2.5, 1, 0); its normal 0.5 (0, 0, 1) + 0.5 (0, 1, 0), at unit length
    //   v1: 1 of joint 1 at (0, 1, 0), 0 of joint 7, which adds nothing, and -0.25 of joint 0 at the origin, both
    //       normals (0, 0, 1): (-1, 0, 0) - 0.25 (4, 0, 0) = (-2, 0, 0); its normal 0.75 (0, 0, 1)
    //   v2, no terms: the origin, and no normal
    struct Vertex {
        float position[3];
        float normal[3];
    };
    const Vertex vertices[3] = {
        {{100, 100, 100}, {1, 0, 0}}, {{100, 100, 100}, {1, 0, 0}}, {{100, 100, 100}, {1, 0, 0}}};
    const sl_vertex_attribute attributes[2] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
    const uint32_t starts[4] = {0, 2, 5, 5};
    const sl_mesh_term terms[5] = {{0, 0.5f, {1, 0, 0}, {0, 0, 1}},
                                   {1, 0.5f, {2, 0, 0}, {1, 0, 0}},
                                   {1, 1.0f, {0, 1, 0}, {0, 0, 1}},
                                   {7, 0.0f, {9, 9, 9}, {9, 9, 9}},
                                   {0, -0.25f, {0, 0, 0}, {0, 0, 1}}};
    sl_mesh_desc md{};
    md.vertex_count = 3;
    md.vertex_stride = sizeof(Vertex);
    md.attributes = attributes;
    md.attribute_count = 2;
    md.vertices = vertices;
    md.term_starts = starts;
    md.terms = terms;
    md.term_count = 5;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);
    const sl_material material = plain_material();
    REQUIRE(material.id != 0);

    sl_frame* f = sl_frame_begin();
    REQUIRE(f);
    const sl_view view = sl_frame_view(f, &vd);
    const Mat34 joint0(1, 0, 0, 4, 0, 1, 0, 0, 0, 0, 1, 0), joint1(0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0);
    const sl_xform joints[2] = {sl_xform_set(f, 0, &joint0, 0), sl_xform_set(f, 0, &joint1, 0)};
    sl_draw_desc d = draw_desc(mesh, material, joints);
    d.xform_count = 2;
    CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
    CHECK_EQ(sl_frame_submit(f), SL_OK);
    const Capture a(sl_capture_take());
    REQUIRE(a.get());
    REQUIRE_EQ(a->triangle_count, 1u);
    CHECK_EQ(a->skipped, 0u);
    const sl_capture_triangle& t = a->triangles[0];
    const float clip[3][4] = {{2.5f, 1, 1, 8}, {-2, 0, 1, 8}, {0, 0, 1, 8}};
    const float half = std::sqrt(0.5f);
    const float normal[3][3] = {{0, half, half}, {0, 0, 1}, {0, 0, 0}};
    for (uint32_t v = 0; v < 3; ++v) {
        for (int k = 0; k < 4; ++k)
            CHECK_NEAR(t.v[v].clip[k], clip[v][k], 1e-5f);
        for (int k = 0; k < 3; ++k)
            CHECK_NEAR(t.v[v].normal[k], normal[v][k], 1e-5f);
    }
}

TEST_CASE("a draw's morph weights move each term of a mesh with terms before the terms are summed") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    // The view, joints and terms of the case above, and one target: it moves terms 0 to 2 by (2, 0, 0) and turns
    // term 1's normal by (0, 0, 2), at weight 0.5, with SL_MESH_MORPH_NORMALIZE:
    //   v0: 0.5 of joint 0 at (2, 0, 0), normal (0, 0, 1), and 0.5 of joint 1 at (3, 0, 0), normal (1, 0, 1) at unit
    //       length: 0.5 (6, 0, 0) + 0.5 (0, 3, 0) = (3, 1.5, 0); its normal 0.5 (0, 0, 1) + 0.5 (0, 0.7071, 0.7071)
    //   v1: 1 of joint 1 at (1, 1, 0), and -0.25 of joint 0 at the origin, unmoved: (-1, 1, 0) - (1, 0, 0) = (-2, 1,
    //   0);
    //       its normal 0.75 (0, 0, 1), as no target turns it
    //   v2, no terms: the origin, and no normal
    sl_view_desc vd{};
    vd.camera.view = Mat34(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, -8);
    vd.camera.projection = Mat44(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0);
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    struct Vertex {
        float position[3];
        float normal[3];
    };
    const Vertex vertices[3] = {
        {{100, 100, 100}, {1, 0, 0}}, {{100, 100, 100}, {1, 0, 0}}, {{100, 100, 100}, {1, 0, 0}}};
    const sl_vertex_attribute attributes[2] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
    const uint32_t starts[4] = {0, 2, 5, 5};
    const sl_mesh_term terms[5] = {{0, 0.5f, {1, 0, 0}, {0, 0, 1}},
                                   {1, 0.5f, {2, 0, 0}, {1, 0, 0}},
                                   {1, 1.0f, {0, 1, 0}, {0, 0, 1}},
                                   {7, 0.0f, {9, 9, 9}, {9, 9, 9}},
                                   {0, -0.25f, {0, 0, 0}, {0, 0, 1}}};
    const float positions[5 * 3] = {2, 0, 0, 2, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0};
    const float normals[5 * 3] = {0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    sl_mesh_desc md{};
    md.vertex_count = 3;
    md.vertex_stride = sizeof(Vertex);
    md.attributes = attributes;
    md.attribute_count = 2;
    md.vertices = vertices;
    md.term_starts = starts;
    md.terms = terms;
    md.term_count = 5;
    md.morph_positions = positions;
    md.morph_normals = normals;
    md.morph_target_count = 1;
    md.morph_flags = SL_MESH_MORPH_NORMALIZE;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);
    const sl_material material = plain_material();
    REQUIRE(material.id != 0);

    sl_frame* f = sl_frame_begin();
    REQUIRE(f);
    const sl_view view = sl_frame_view(f, &vd);
    const Mat34 joint0(1, 0, 0, 4, 0, 1, 0, 0, 0, 0, 1, 0), joint1(0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0);
    const sl_xform joints[2] = {sl_xform_set(f, 0, &joint0, 0), sl_xform_set(f, 0, &joint1, 0)};
    const float weight = 0.5f;
    sl_draw_desc d = draw_desc(mesh, material, joints);
    d.xform_count = 2;
    d.morph_weights = &weight;
    d.morph_weight_count = 1;
    CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
    CHECK_EQ(sl_frame_submit(f), SL_OK);
    const Capture a(sl_capture_take());
    REQUIRE(a.get());
    REQUIRE_EQ(a->triangle_count, 1u);
    CHECK_EQ(a->skipped, 0u);
    const sl_capture_triangle& t = a->triangles[0];
    const float clip[3][4] = {{3, 1.5f, 1, 8}, {-2, 1, 1, 8}, {0, 0, 1, 8}};
    const float half = std::sqrt(0.5f);
    const float length = std::sqrt(0.5f * half * 0.5f * half + (0.5f + 0.5f * half) * (0.5f + 0.5f * half));
    const float normal[3][3] = {{0, 0.5f * half / length, (0.5f + 0.5f * half) / length}, {0, 0, 1}, {0, 0, 0}};
    for (uint32_t v = 0; v < 3; ++v) {
        for (int k = 0; k < 4; ++k)
            CHECK_NEAR(t.v[v].clip[k], clip[v][k], 1e-5f);
        for (int k = 0; k < 3; ++k)
            CHECK_NEAR(t.v[v].normal[k], normal[v][k], 1e-5f);
    }
}

TEST_CASE("a draw's morph weights move its vertices' positions and normals as the GPU sink's morphs move them") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    // The triangle with normals (0, 0, 1), but v1's (0, 1.2, 1.6), not of length 1, and two targets: target 0 moves
    // every vertex by (1, 0, 0) and v0's normal by (1, 0, 0); target 1 moves v1 by (0, 2, 0).
    struct Vertex {
        float position[3];
        float normal[3];
    };
    const Vertex vertices[3] = {{{0, 0, 0}, {0, 0, 1}}, {{1, 0, 0}, {0, 1.2f, 1.6f}}, {{0, 1, 0}, {0, 0, 1}}};
    const float positions[2 * 9] = {1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0};
    const float normals[2 * 9] = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const sl_vertex_attribute attributes[2] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
    sl_mesh_desc md{};
    md.vertex_count = 3;
    md.vertex_stride = sizeof(Vertex);
    md.attributes = attributes;
    md.attribute_count = 2;
    md.vertices = vertices;
    const sl_mesh plain = sl_mesh_create(&md);
    md.morph_positions = positions;
    md.morph_normals = normals;
    md.morph_target_count = 2;
    md.morph_flags = SL_MESH_MORPH_NORMALIZE;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);
    REQUIRE(plain.id != 0);
    const sl_material material = plain_material();
    // A third weight, past the mesh's targets, is ignored.
    const float weights[3] = {0.5f, 0.25f, 9.0f};
    const auto capture = [&](sl_mesh drawn, uint32_t count) {
        return capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
            sl_draw_desc d = draw_desc(drawn, material, &xf);
            d.morph_weights = weights;
            d.morph_weight_count = count;
            CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        });
    };
    const auto check = [](const sl_capture* c, const float (&clip)[3][3], const float (&normal)[3][3]) {
        REQUIRE(c);
        REQUIRE_EQ(c->triangle_count, 1u);
        for (uint32_t v = 0; v < 3; ++v)
            for (int k = 0; k < 3; ++k) {
                CHECK_NEAR(c->triangles[0].v[v].clip[k], clip[v][k], 1e-6f);
                CHECK_NEAR(c->triangles[0].v[v].normal[k], normal[v][k], 1e-6f);
            }
    };
    const float length = std::sqrt(1.25f);
    const float moved[3][3] = {{0.5f, 0, 0}, {1.5f, 0.5f, 0}, {0.5f, 1, 0}};
    const float turned[3][3] = {{0.5f / length, 0, 1 / length}, {0, 0.6f, 0.8f}, {0, 0, 1}};
    const float rest[3][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const float up[3][3] = {{0, 0, 1}, {0, 0.6f, 0.8f}, {0, 0, 1}};
    {
        const Capture a(capture(mesh, 3));
        check(a.get(), moved, turned);
    }
    {
        // Without weights, and a mesh without targets whatever the weights: the vertices as given.
        const Capture b(capture(mesh, 0));
        check(b.get(), rest, up);
        const Capture c(capture(plain, 3));
        check(c.get(), rest, up);
    }
    {
        // The normal before the view's normalizing, as texture coordinates (its x and y): v0's, which target 0
        // turns, at length 1; v1's, which no target turns, as given, though target 1 moves its position.
        sl_combiner_desc by_normal = one_stage_combiner();
        by_normal.texgen_count = 1;
        by_normal.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_NORMAL, 0, 0, 0, 0};
        const sl_material normal_material = combiner_material(by_normal);
        REQUIRE(normal_material.id != 0);
        const Capture d(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
            sl_draw_desc dd = draw_desc(mesh, normal_material, &xf);
            dd.morph_weights = weights;
            dd.morph_weight_count = 2;
            CHECK_EQ(sl_frame_draw(f, view, &dd), SL_OK);
        }));
        REQUIRE(d.get());
        REQUIRE_EQ(d->triangle_count, 1u);
        const sl_capture_triangle& t = d->triangles[0];
        CHECK_EQ(t.v[0].texcoord[0][0], 0.5f / length);
        CHECK_EQ(t.v[0].texcoord[0][1], 0.0f);
        CHECK_EQ(t.v[1].texcoord[0][0], 0.0f);
        CHECK_EQ(t.v[1].texcoord[0][1], 1.2f);
        CHECK_EQ(t.v[2].texcoord[0][1], 0.0f);
        sl_material_release(normal_material);
    }
}

TEST_CASE("captures name their first difference by field, triangle, vertex and index") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    // Two triangles with normals, both colors and set 0; stage 0 reads color 0 and texture 0 at set 0, stage 1
    // color 1.
    struct Vertex {
        float position[3];
        float normal[3];
        uint8_t color[4];
        uint8_t color1[4];
        float uv[2];
    };
    Vertex vertices[6];
    for (uint32_t i = 0; i < 6; ++i) {
        const float x = 0.5f * static_cast<float>(i % 3 == 1), y = 0.5f * static_cast<float>(i % 3 == 2);
        vertices[i] = {{x, y, 0.25f * static_cast<float>(i / 3)},
                       {0, 0, 1},
                       {100, 110, 120, 130},
                       {140, 150, 160, 170},
                       {0.25f * static_cast<float>(i), 0.5f}};
    }
    const sl_vertex_attribute attributes[5] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                               {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 24},
                                               {SL_VERTEX_COLOR1, SL_VERTEX_UNORM8X4, 28},
                                               {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 32}};
    sl_mesh_desc md{};
    md.vertex_count = 6;
    md.vertex_stride = sizeof(Vertex);
    md.attributes = attributes;
    md.attribute_count = 5;
    md.vertices = vertices;
    const sl_mesh mesh = sl_mesh_create(&md);
    sl_combiner_desc c = one_stage_combiner();
    c.stage_count = 2;
    c.stages[1] = pass_stage(SL_COLOR1A1, SL_COMBINER_NO_TEXTURE);
    const sl_material material = combiner_material(c);
    const uint8_t texels[4] = {1, 2, 3, 4};
    const sl_texture_binding bound = binding(texture(1, 1, SL_TEXTURE_RGBA8, texels));
    const Capture a(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        sl_draw_desc d = draw_desc(mesh, material, &xf);
        d.textures = &bound;
        d.texture_count = 1;
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
    }));
    REQUIRE(a.get());
    REQUIRE_EQ(a->triangle_count, 2u);
    CHECK_EQ(a->triangles[1].v[2].color[1][1], 150u);

    // Unchanged, it agrees with itself.
    {
        Copy b(*a.get());
        compare(a.get(), b.get(), 1);
    }
    // Color 1's green: by 2 past the default tolerance of 1, by 1 within it.
    {
        Copy b(*a.get());
        b.triangles[1].v[2].color[1][1] = 152;
        const sl_capture_difference diff = compare(a.get(), b.get(), 0);
        CHECK_EQ(diff.field, SL_CAPTURE_COLOR);
        CHECK_EQ(diff.triangle, 1u);
        CHECK_EQ(diff.vertex, 2u);
        CHECK_EQ(diff.index, 1u);
        CHECK_EQ(diff.draw[0], 0u);
        CHECK_EQ(diff.draw[1], 0u);
        b.triangles[1].v[2].color[1][1] = 151;
        compare(a.get(), b.get(), 1);
    }
    // A position: w is 1, so the tolerance is 1/1024; 2/1024 is past it, 0.5/1024 within it. No rotation of the
    // others matches either, so the difference is at the vertex itself.
    {
        Copy b(*a.get());
        b.triangles[1].v[2].clip[0] += 2.0f / 1024.0f;
        const sl_capture_difference diff = compare(a.get(), b.get(), 0);
        CHECK_EQ(diff.field, SL_CAPTURE_POSITION);
        CHECK_EQ(diff.triangle, 1u);
        CHECK_EQ(diff.vertex, 2u);
        CHECK_EQ(diff.index, 0u);
        b.triangles[1].v[2].clip[0] = a->triangles[1].v[2].clip[0] + 0.5f / 1024.0f;
        compare(a.get(), b.get(), 1);
    }
    // A texture coordinate: 2/4096 past the tolerance of 1/4096, 0.5/4096 within it.
    {
        Copy b(*a.get());
        b.triangles[0].v[1].texcoord[0][1] += 2.0f / 4096.0f;
        const sl_capture_difference diff = compare(a.get(), b.get(), 0);
        CHECK_EQ(diff.field, SL_CAPTURE_TEXCOORD);
        CHECK_EQ(diff.triangle, 0u);
        CHECK_EQ(diff.vertex, 1u);
        CHECK_EQ(diff.index, 0u);
        b.triangles[0].v[1].texcoord[0][1] = a->triangles[0].v[1].texcoord[0][1] + 0.5f / 4096.0f;
        compare(a.get(), b.get(), 1);
    }
    // A normal: 2/256 past the tolerance of 1/256, 0.5/256 within it.
    {
        Copy b(*a.get());
        b.triangles[1].v[0].normal[2] -= 2.0f / 256.0f;
        const sl_capture_difference diff = compare(a.get(), b.get(), 0);
        CHECK_EQ(diff.field, SL_CAPTURE_NORMAL);
        CHECK_EQ(diff.triangle, 1u);
        CHECK_EQ(diff.vertex, 0u);
        b.triangles[1].v[0].normal[2] = a->triangles[1].v[0].normal[2] - 0.5f / 256.0f;
        compare(a.get(), b.get(), 1);
    }
    // A sampler, compared exactly, at the first triangle of its draw.
    {
        Copy b(*a.get());
        b.draws[0].samplers[0].mag_filter = SL_FILTER_NEAREST;
        const sl_capture_difference diff = compare(a.get(), b.get(), 0);
        CHECK_EQ(diff.field, SL_CAPTURE_SAMPLER);
        CHECK_EQ(diff.triangle, 0u);
        CHECK_EQ(diff.vertex, 0u);
        CHECK_EQ(diff.index, 0u);
        // Ignored with the textures.
        sl_capture_tolerance tolerance = {1.0f / 1024.0f, 1.0f / 256.0f, 1, 1.0f / 4096.0f, SL_CAPTURE_IGNORE_TEXTURES};
        CHECK_EQ(sl_capture_compare(a.get(), b.get(), &tolerance, nullptr), 1);
    }
    // One triangle more: COUNT at the shorter's count, a past its end.
    {
        Copy b(*a.get());
        b.triangles.push_back(b.triangles.back());
        const sl_capture_difference diff = compare(a.get(), b.get(), 0);
        CHECK_EQ(diff.field, SL_CAPTURE_COUNTS_DIFFER);
        CHECK_EQ(diff.triangle, 2u);
        CHECK_EQ(diff.vertex, 0u);
        CHECK_EQ(diff.draw[0], UINT32_MAX);
        CHECK_EQ(diff.draw[1], 0u);
    }
    // Two NULL captures agree; one NULL differs at COUNT.
    {
        const sl_capture_difference same = compare(nullptr, nullptr, 1);
        CHECK_EQ(same.field, SL_CAPTURE_SAME);
        CHECK_EQ(same.draw[0], 0u);
        const sl_capture_difference diff = compare(a.get(), nullptr, 0);
        CHECK_EQ(diff.field, SL_CAPTURE_COUNTS_DIFFER);
        CHECK_EQ(diff.triangle, 0u);
        CHECK_EQ(diff.draw[0], 0u);
        CHECK_EQ(diff.draw[1], UINT32_MAX);
    }
}

TEST_CASE("a triangle agrees in any rotation that keeps its winding") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    const sl_material material = plain_material();
    const uint16_t in_order[3] = {0, 1, 2}, rotated[3] = {1, 2, 0}, reversed[3] = {0, 2, 1};
    const sl_mesh a_mesh = position_mesh(triangle, 3, in_order, 3);
    const sl_mesh b_mesh = position_mesh(triangle, 3, rotated, 3);
    const sl_mesh c_mesh = position_mesh(triangle, 3, reversed, 3);
    const auto capture_of = [&](sl_mesh mesh) {
        return capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
            const sl_draw_desc d = draw_desc(mesh, material, &xf);
            CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        });
    };
    const Capture a(capture_of(a_mesh)), b(capture_of(b_mesh)), c(capture_of(c_mesh));
    REQUIRE(a.get());
    compare(a.get(), b.get(), 1);
    // (0, 2, 1) against (0, 1, 2): no rotation agrees, and rotation 0 first disagrees at vertex 1.
    const sl_capture_difference diff = compare(a.get(), c.get(), 0);
    CHECK_EQ(diff.field, SL_CAPTURE_POSITION);
    CHECK_EQ(diff.triangle, 0u);
    CHECK_EQ(diff.vertex, 1u);
}

TEST_CASE("what no sink reads is left out: SL_MATERIAL_UNLIT, the alpha reference of a comparison always or never "
          "true, the fog's values with fog off and the depth bias without a depth texture") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    const sl_mesh mesh = position_mesh(triangle, 3);
    // One triangle drawn with a one-stage combiner that samples nothing, with the material's flags and the draw's
    // values given.
    const auto capture_of = [&](const sl_combiner_desc& c, uint32_t flags, const sl_combiner_params& params) {
        sl_material_desc md{};
        md.combiner = &c;
        md.flags = flags;
        const sl_material material = sl_material_create(&md);
        REQUIRE(material.id != 0);
        return capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
            sl_draw_desc d = draw_desc(mesh, material, &xf);
            d.combiner_params = &params;
            CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        });
    };
    sl_combiner_desc c = one_stage_combiner();
    c.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    const sl_combiner_params plain{};
    const Capture a(capture_of(c, 0, plain));
    REQUIRE(a.get());
    REQUIRE_EQ(a->draw_count, 1u);

    const Capture unlit(capture_of(c, SL_MATERIAL_UNLIT, plain));
    REQUIRE(unlit.get());
    CHECK_EQ(unlit->draws[0].material.flags, 0u);
    compare(a.get(), unlit.get(), 1);

    // Every fog value with the fog off, and the depth bias with no depth texture.
    sl_combiner_params unread{};
    unread.fog_a = 2.5f;
    unread.fog_c = 0.25f;
    unread.fog_b_magnitude = 0x40000F;
    unread.fog_range_k[3] = 0x123;
    unread.fog_range_center = 320;
    unread.fog_color[1] = 200;
    unread.fog_b_shift = 1;
    unread.depth_bias = 0x10000;
    const Capture fog_off(capture_of(c, 0, unread));
    REQUIRE(fog_off.get());
    compare(a.get(), fog_off.get(), 1);

    // With the fog on, its values are compared.
    sl_combiner_desc fogged = c;
    fogged.fog = SL_FOG_LINEAR;
    sl_combiner_params fog{};
    fog.fog_a = 1.0f;
    const Capture fog_a(capture_of(fogged, 0, fog));
    fog.fog_b_magnitude = 0x40000F;
    const Capture fog_b(capture_of(fogged, 0, fog));
    REQUIRE(fog_a.get());
    REQUIRE(fog_b.get());
    const sl_capture_difference diff = compare(fog_a.get(), fog_b.get(), 0);
    CHECK_EQ(diff.field, SL_CAPTURE_PARAMS);
    CHECK_EQ(diff.triangle, 0u);

    // The alpha reference of a comparison always or never true, while the other comparison's is compared.
    sl_combiner_desc tested = c;
    tested.alpha_test = 1;
    tested.alpha_comp[0] = SL_ALPHA_COMPARE_ALWAYS;
    tested.alpha_comp[1] = SL_ALPHA_COMPARE_GEQUAL;
    tested.alpha_ref[1] = 16;
    const Capture ref_zero(capture_of(tested, 0, plain));
    tested.alpha_ref[0] = 8;
    const Capture ref_always(capture_of(tested, 0, plain));
    REQUIRE(ref_zero.get());
    REQUIRE(ref_always.get());
    CHECK_EQ(ref_always->draws[0].combiner.alpha_ref[0], 0u);
    CHECK_EQ(ref_always->draws[0].combiner.alpha_ref[1], 16u);
    compare(ref_zero.get(), ref_always.get(), 1);
    tested.alpha_comp[0] = SL_ALPHA_COMPARE_NEVER;
    const Capture ref_never(capture_of(tested, 0, plain));
    REQUIRE(ref_never.get());
    CHECK_EQ(ref_never->draws[0].combiner.alpha_ref[0], 0u);
    tested.alpha_comp[0] = SL_ALPHA_COMPARE_ALWAYS;
    tested.alpha_ref[1] = 17;
    const Capture ref_other(capture_of(tested, 0, plain));
    REQUIRE(ref_other.get());
    const sl_capture_difference other = compare(ref_zero.get(), ref_other.get(), 0);
    CHECK_EQ(other.field, SL_CAPTURE_MATERIAL);
}

TEST_CASE("a material's depth offset is in the positions, so it agrees with vertices moved by it") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    // A view whose projection doubles w: clip z gains the offset times 2.
    sl_view_desc vd = plain_view();
    Mat44 projection;
    projection.m[3][3] = 2.0f;
    vd.camera.projection = projection;
    const auto capture_of = [&](const float* positions, float offset) {
        const sl_mesh mesh = position_mesh(positions, 3);
        REQUIRE(mesh.id != 0);
        sl_material_desc md{};
        md.depth_offset = offset;
        const sl_material material = sl_material_create(&md);
        REQUIRE(material.id != 0);
        sl_frame* f = sl_frame_begin();
        REQUIRE(f);
        const sl_view view = sl_frame_view(f, &vd);
        const Mat34 identity;
        const sl_xform xf = sl_xform_set(f, 0, &identity, 0);
        const sl_draw_desc d = draw_desc(mesh, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        CHECK_EQ(sl_frame_submit(f), SL_OK);
        return sl_capture_take();
    };
    const float at_half[9] = {0, 0, 0.5f, 1, 0, 0.5f, 0, 1, 0.5f};
    const float at_zero[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const Capture offset(capture_of(at_half, -0.25f));
    const Capture moved(capture_of(at_zero, 0.0f));
    REQUIRE(offset.get());
    REQUIRE(moved.get());
    REQUIRE_EQ(offset->triangle_count, 1u);
    CHECK_EQ(offset->draws[0].material.depth_offset, 0.0f);
    CHECK_EQ(offset->triangles[0].v[1].clip[2], 0.0f); // 0.5 - 0.25 * 2
    CHECK_EQ(offset->triangles[0].v[1].clip[3], 2.0f);
    compare(offset.get(), moved.get(), 1);

    // Offsets that differ by more than the tolerance put the triangle at other depths.
    const Capture other(capture_of(at_half, -0.25f + 0.01f));
    REQUIRE(other.get());
    const sl_capture_difference diff = compare(offset.get(), other.get(), 0);
    CHECK_EQ(diff.field, SL_CAPTURE_POSITION);
    CHECK_EQ(diff.triangle, 0u);
}

TEST_CASE("textures compare by content, whatever their format, and copy targets by size") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    const sl_material material = plain_material();
    const sl_mesh mesh = position_mesh(triangle, 3);
    const auto capture_of = [&](sl_texture slot0, sl_texture slot1) {
        return capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
            const sl_texture_binding bound[2] = {binding(slot0), binding(slot1)};
            sl_draw_desc d = draw_desc(mesh, material, &xf);
            d.textures = bound;
            d.texture_count = slot1.id ? 2 : 1;
            CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        });
    };

    // Red, green, blue and white, each exact in RGB565: 5 and 6 bits widen to 8 by repeating their top bits, so 0
    // stays 0 and all ones become 255.
    const uint8_t rgba[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    const uint8_t rgb565[8] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF}; // little-endian 16-bit texels
    const sl_texture as_rgba = texture(2, 2, SL_TEXTURE_RGBA8, rgba);
    const sl_texture as_565 = texture(2, 2, SL_TEXTURE_RGB565, rgb565);
    {
        const Capture a(capture_of(as_rgba, {0})), b(capture_of(as_565, {0}));
        REQUIRE(a.get());
        CHECK(a->draws[0].textures[0].hash != 0);
        compare(a.get(), b.get(), 1);
    }
    // R8 reads as r, r, r, r.
    const uint8_t r8[4] = {10, 20, 30, 40};
    const uint8_t rrrr[16] = {10, 10, 10, 10, 20, 20, 20, 20, 30, 30, 30, 30, 40, 40, 40, 40};
    {
        const Capture a(capture_of(texture(2, 2, SL_TEXTURE_R8, r8), {0}));
        const Capture b(capture_of(texture(2, 2, SL_TEXTURE_RGBA8, rrrr), {0}));
        compare(a.get(), b.get(), 1);
    }
    // One texel changed, in slot 1.
    uint8_t changed[16];
    std::memcpy(changed, rgba, sizeof changed);
    changed[13] = 254;
    {
        const Capture a(capture_of(as_rgba, as_rgba));
        const Capture b(capture_of(as_rgba, texture(2, 2, SL_TEXTURE_RGBA8, changed)));
        const sl_capture_difference diff = compare(a.get(), b.get(), 0);
        CHECK_EQ(diff.field, SL_CAPTURE_TEXTURE);
        CHECK_EQ(diff.index, 1u);
        CHECK_EQ(diff.vertex, 0u);
    }
    // Two copy targets of one size: hash 0, the same size and flags.
    {
        const sl_texture first = texture(4, 4, SL_TEXTURE_RGBA8, nullptr, SL_TEXTURE_COPY_TARGET);
        const sl_texture second = texture(4, 4, SL_TEXTURE_RGBA8, nullptr, SL_TEXTURE_COPY_TARGET);
        REQUIRE(first.id != 0);
        REQUIRE(second.id != 0);
        const Capture a(capture_of(first, {0})), b(capture_of(second, {0}));
        CHECK_EQ(a->draws[0].textures[0].hash, 0u);
        CHECK_EQ(a->draws[0].textures[0].flags, SL_TEXTURE_COPY_TARGET);
        compare(a.get(), b.get(), 1);
    }
}

TEST_CASE("draws compare by their triangles, so two draws agree with one that merges them") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    const sl_material material = plain_material();
    // Four triangles of a strip of quads, (i, 0) to (i + 1, 1).
    float positions[3 * 6];
    for (uint32_t i = 0; i < 6; ++i) {
        positions[i * 3] = static_cast<float>(i / 2);
        positions[i * 3 + 1] = static_cast<float>(i % 2);
        positions[i * 3 + 2] = 0.0f;
    }
    const uint16_t indices[12] = {0, 2, 1, 1, 2, 3, 2, 4, 3, 3, 4, 5};
    const sl_mesh mesh = position_mesh(positions, 6, indices, 12);
    const Capture split(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        sl_draw_desc d = draw_desc(mesh, material, &xf);
        d.range = {0, 6};
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        d.range = {6, 6};
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
    }));
    const Capture merged(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        const sl_draw_desc d = draw_desc(mesh, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
    }));
    REQUIRE(split.get());
    REQUIRE(merged.get());
    CHECK_EQ(split->draw_count, 2u);
    CHECK_EQ(merged->draw_count, 1u);
    CHECK_EQ(split->triangle_count, 4u);
    CHECK_EQ(merged->triangle_count, 4u);
    CHECK_EQ(split->triangles[2].draw, 1u);
    compare(split.get(), merged.get(), 1);
}

TEST_CASE("particle sets and refused draws are skipped, and lines and points keep their vertex counts") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    const sl_material material = plain_material();
    const sl_mesh mesh = position_mesh(triangle, 3);
    const sl_mesh line = position_mesh(triangle, 2, nullptr, 0, SL_PRIMITIVE_LINES);
    const sl_mesh point = position_mesh(triangle, 1, nullptr, 0, SL_PRIMITIVE_POINTS);
    const Capture c(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        sl_particle particles[2] = {};
        particles[1].position = {1.0f, 0.0f, 0.0f};
        const sl_mesh set = sl_frame_particles(f, 0, particles, 2);
        REQUIRE(set.id != 0);
        const sl_draw_desc particle_draw = draw_desc(set, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &particle_draw), SL_OK);
        // A range past the mesh's three vertices: recording keeps it, and the sink refuses it at submit.
        sl_draw_desc refused = draw_desc(mesh, material, &xf);
        refused.range = {3, 3};
        CHECK_EQ(sl_frame_draw(f, view, &refused), SL_OK);
        const sl_draw_desc lines = draw_desc(line, material, &xf), points = draw_desc(point, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &lines), SL_OK);
        CHECK_EQ(sl_frame_draw(f, view, &points), SL_OK);
    }));
    REQUIRE(c.get());
    CHECK_EQ(c->skipped, 2u);
    REQUIRE_EQ(c->draw_count, 2u);
    REQUIRE_EQ(c->triangle_count, 2u);
    CHECK_EQ(c->draws[0].draw, 2u); // the frame's third draw
    CHECK_EQ(c->draws[0].primitive, SL_PRIMITIVE_LINES);
    CHECK_EQ(c->draws[1].primitive, SL_PRIMITIVE_POINTS);
    CHECK_EQ(c->triangles[0].vertex_count, 2u);
    CHECK_EQ(c->triangles[1].vertex_count, 1u);
    // The point is (0, 0, 0), with w 1 under the identity camera; the line's second end (1, 0, 0).
    CHECK_EQ(c->triangles[0].v[1].clip[0], 1.0f);
    CHECK_EQ(c->triangles[1].v[0].clip[3], 1.0f);
}

TEST_CASE("draws carry the label current when they were recorded, and each frame starts at 0") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    const sl_material material = plain_material();
    const sl_mesh mesh = position_mesh(triangle, 3);
    sl_model_section sections[2] = {};
    sections[0].material = material;
    sections[1].material = material;
    sl_model_desc model_desc{};
    model_desc.meshes = &mesh;
    model_desc.mesh_count = 1;
    model_desc.sections = sections;
    model_desc.section_count = 2;
    model_desc.joint_count = 1;
    const sl_model model = sl_model_create(&model_desc);
    REQUIRE(model.id != 0);

    sl_render_stats before;
    sl_render_get_stats(&before);
    const Capture first(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        const sl_draw_desc d = draw_desc(mesh, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        sl_frame_label(f, 7);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        sl_frame_label(f, 9);
        sl_instance_desc id{};
        id.model = model;
        id.joints = &xf;
        id.joint_count = 1;
        CHECK_EQ(sl_frame_instance(f, view, &id), SL_OK);
        sl_frame_label(f, 11);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        // Ignored, and counted as a refused call.
        sl_frame_label(nullptr, 13);
    }));
    sl_render_stats after;
    sl_render_get_stats(&after);
    CHECK_EQ(after.problems, before.problems + 1);
    REQUIRE(first.get());
    REQUIRE_EQ(first->draw_count, 5u);
    const uint64_t labels[5] = {0, 7, 9, 9, 11};
    for (uint32_t i = 0; i < 5; ++i)
        CHECK_EQ(first->draws[i].label, labels[i]);

    const Capture second(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        const sl_draw_desc d = draw_desc(mesh, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
    }));
    REQUIRE(second.get());
    CHECK_EQ(second->draws[0].label, 0u);
}

TEST_CASE("unseen draws are left out of captures, instances take the mark, and each frame starts seen") {
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    const sl_material material = plain_material();
    const sl_mesh mesh = position_mesh(triangle, 3);
    sl_model_section sections[2] = {};
    sections[0].material = material;
    sections[1].material = material;
    sl_model_desc model_desc{};
    model_desc.meshes = &mesh;
    model_desc.mesh_count = 1;
    model_desc.sections = sections;
    model_desc.section_count = 2;
    model_desc.joint_count = 1;
    const sl_model model = sl_model_create(&model_desc);
    REQUIRE(model.id != 0);

    sl_render_stats before;
    sl_render_get_stats(&before);
    const Capture first(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        const sl_draw_desc d = draw_desc(mesh, material, &xf);
        sl_frame_label(f, 1);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        sl_frame_unseen(f, 1);
        sl_frame_label(f, 2);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        sl_instance_desc id{};
        id.model = model;
        id.joints = &xf;
        id.joint_count = 1;
        CHECK_EQ(sl_frame_instance(f, view, &id), SL_OK);
        sl_frame_unseen(f, 0);
        sl_frame_label(f, 3);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        sl_frame_unseen(f, 1); // nothing recorded after it
        // Ignored, and counted as a refused call.
        sl_frame_unseen(nullptr, 1);
    }));
    sl_render_stats after;
    sl_render_get_stats(&after);
    CHECK_EQ(after.problems, before.problems + 1);
    REQUIRE(first.get());
    REQUIRE_EQ(first->draw_count, 2u);
    CHECK_EQ(first->skipped, 3u);
    CHECK_EQ(first->draws[0].label, 1u);
    CHECK_EQ(first->draws[1].label, 3u);

    const Capture second(capture_frame([&](sl_frame* f, sl_view view, sl_xform xf) {
        const sl_draw_desc d = draw_desc(mesh, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
    }));
    REQUIRE(second.get());
    CHECK_EQ(second->draw_count, 1u);
    CHECK_EQ(second->skipped, 0u);
}

TEST_CASE("captures are built only with the flag, taken once, and change no frame's hash") {
    // One frame, labelled, whose hash is the same with captures and without.
    const auto record = [] {
        const sl_mesh mesh = position_mesh(triangle, 3);
        const sl_material material = plain_material();
        sl_frame* f = sl_frame_begin();
        REQUIRE(f);
        const sl_view_desc vd = plain_view();
        const sl_view view = sl_frame_view(f, &vd);
        const Mat34 identity;
        const sl_xform xf = sl_xform_set(f, 0, &identity, 0);
        sl_frame_label(f, 5);
        const sl_draw_desc d = draw_desc(mesh, material, &xf);
        CHECK_EQ(sl_frame_draw(f, view, &d), SL_OK);
        CHECK_EQ(sl_frame_submit(f), SL_OK);
        return sl_render_frame_hash();
    };
    uint64_t without = 0;
    {
        Library lib(SL_RENDER_HASH_FRAMES);
        REQUIRE_EQ(lib.started(), SL_OK);
        without = record();
        CHECK(sl_capture_take() == nullptr);
    }
    Library lib;
    REQUIRE_EQ(lib.started(), SL_OK);
    // Before the first submit.
    CHECK(sl_capture_take() == nullptr);
    CHECK_EQ(record(), without);
    {
        const Capture taken(sl_capture_take());
        REQUIRE(taken.get());
        CHECK_EQ(taken->serial, 1u);
        CHECK(sl_capture_take() == nullptr);
    }
    // Two submits: the first's capture, not taken, goes at the second's.
    record();
    record();
    const Capture last(sl_capture_take());
    REQUIRE(last.get());
    CHECK_EQ(last->serial, 3u);
    sl_capture_destroy(nullptr);
}
