// SPDX-License-Identifier: GPL-3.0-or-later
// The shadow scene: one frame of what dynamic shadows change (render.h, sl_render_set_shadows), shown in a window at
// each level of sonar.video.shadows. Its goldens are of the Liberty tier and were checked by eye once: with shadows
// off, the floor and the boxes are lit by the key light and the ambient alone; at each level the boxes and the quad
// cast onto the floor away from the key light, the quad's shadow open where its texture is clear, the boxes' sides
// away from the light dark as they are off, and the shadows' edges sharper from low to high. The mat, prelit, casts
// nothing and, where the tall box's shadow crosses it, loses the key light's share of the lit floor's light, keeping
// about a quarter of its colors as the floor in shadow keeps about a third; the quad and the rest of the mat keep
// theirs.
#include "scene.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

using namespace sonar::scenes;
using sonar::Mat34;
using sonar::Vec3;

namespace {

constexpr float pi = 3.14159265f;

struct SurfaceVertex {
    float position[3];
    float normal[3];
};

const sl_vertex_attribute surface_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};

sl_mesh surface(const std::vector<SurfaceVertex>& vertices, const std::vector<uint16_t>& indices) {
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(vertices.size());
    desc.vertex_stride = sizeof(SurfaceVertex);
    desc.attributes = surface_attributes;
    desc.attribute_count = 2;
    desc.index_count = static_cast<uint32_t>(indices.size());
    desc.index_format = SL_INDEX_U16;
    desc.primitive = SL_PRIMITIVE_TRIANGLES;
    desc.vertices = vertices.data();
    desc.indices = indices.data();
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// A face of four corners in order around it, counter-clockwise seen from outside, its normal across it.
void face(std::vector<SurfaceVertex>& vertices, std::vector<uint16_t>& indices, const Vec3 (&corners)[4]) {
    const Vec3 a = corners[1] - corners[0], b = corners[2] - corners[0];
    Vec3 n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    const float length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    n = {n.x / length, n.y / length, n.z / length};
    const auto base = static_cast<uint16_t>(vertices.size());
    for (const Vec3& c : corners)
        vertices.push_back({{c.x, c.y, c.z}, {n.x, n.y, n.z}});
    for (const int i : {0, 1, 2, 0, 2, 3})
        indices.push_back(static_cast<uint16_t>(base + i));
}

// A box standing on the floor at (x, z), `half` a side across and `height` high, turned by `turn` about the upright.
sl_mesh box(float x, float z, float half, float floor_y, float height, float turn) {
    const float c = std::cos(turn), s = std::sin(turn);
    Vec3 k[8];
    for (int i = 0; i < 8; ++i) {
        const float dx = (i & 1) ? half : -half, dz = (i & 2) ? half : -half;
        k[i] = {x + dx * c + dz * s, (i & 4) ? floor_y + height : floor_y, z - dx * s + dz * c};
    }
    std::vector<SurfaceVertex> vertices;
    std::vector<uint16_t> indices;
    face(vertices, indices, {k[6], k[7], k[5], k[4]}); // the top
    face(vertices, indices, {k[2], k[3], k[7], k[6]}); // +z
    face(vertices, indices, {k[1], k[0], k[4], k[5]}); // -z
    face(vertices, indices, {k[3], k[1], k[5], k[7]}); // +x
    face(vertices, indices, {k[0], k[2], k[6], k[4]}); // -x
    return surface(vertices, indices);
}

// A combiner of one stage: rasterized channel 0, lit by the draw's light 0 at its diffuse, or texture 0 unlit and kept
// where its alpha is above 127.
sl_material shadow_material(bool cutout) {
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    if (cutout) {
        stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD,
                       SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD,
                       SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        stage.texture = 0;
        stage.texcoord = 0;
        stage.channel = SL_COLOR_ZERO;
        combiner.alpha_test = 1;
        combiner.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
        combiner.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
        combiner.alpha_ref[0] = 127;
        combiner.alpha_op = SL_AOP_AND;
    } else {
        stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD,
                       SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                       SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        stage.texture = SL_COMBINER_NO_TEXTURE;
        stage.channel = SL_COLOR0A0;
        combiner.channel_count = 1;
        combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_SPOT};
        combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    }
    sl_material_desc desc{};
    desc.cull = SL_CULL_BACK;
    desc.combiner = &combiner;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// The lit draws' registers: an ambient of a cool grey and a material color.
sl_combiner_params lit_params(int r, int g, int b) {
    sl_combiner_params p{};
    const int ambient[4] = {56, 60, 74, 255};
    const int color[4] = {r, g, b, 255};
    for (uint32_t k = 0; k < 4; ++k) {
        p.ambient[0][k] = static_cast<uint8_t>(ambient[k]);
        p.material[0][k] = static_cast<uint8_t>(color[k]);
    }
    return p;
}

} // namespace

// The camera a unit and a fifth above a floor, looking 18 degrees down: a wide box on the left, a tall one at the
// back on the right, and nearer, between them, a quad of 4 x 4 texels held level over the floor, every other texel
// clear. The key light is far away behind them, up and to the left, so the shadows fall toward the camera and right.
// The quad's material lights no channel, so it is a character's: of the world it would cast nothing. A mat of the
// world in the same material, its 4 x 4 texels of two colors, lies on the floor to the tall box's right, across its
// shadow.
static void sl_scene_shadows() {
    const float floor_y = -2.0f;
    std::vector<SurfaceVertex> floor_vertices;
    std::vector<uint16_t> floor_indices;
    face(floor_vertices, floor_indices,
         {Vec3{-40, floor_y, 2}, Vec3{40, floor_y, 2}, Vec3{40, floor_y, -40}, Vec3{-40, floor_y, -40}});
    const sl_mesh floor = surface(floor_vertices, floor_indices);
    const sl_mesh wide = box(-1.5f, -5.6f, 0.55f, floor_y, 0.9f, 30.0f * pi / 180.0f);
    const sl_mesh tall = box(1.6f, -7.4f, 0.4f, floor_y, 2.0f, -20.0f * pi / 180.0f);

    // The quad: the square 1.2 across, 0.75 over the floor, its coordinates across it.
    const float qy = floor_y + 0.75f, qx0 = -0.35f, qx1 = 0.85f, qz0 = -3.6f, qz1 = -4.8f;
    const float quad_vertices[4][5] = {
        {qx0, qy, qz0, 0, 0}, {qx1, qy, qz0, 1, 0}, {qx1, qy, qz1, 1, 1}, {qx0, qy, qz1, 0, 1}};
    const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};
    const sl_vertex_attribute quad_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                   {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    sl_mesh_desc qd{};
    qd.vertex_count = 4;
    qd.vertex_stride = sizeof(quad_vertices[0]);
    qd.attributes = quad_attributes;
    qd.attribute_count = 2;
    qd.index_count = 6;
    qd.index_format = SL_INDEX_U16;
    qd.primitive = SL_PRIMITIVE_TRIANGLES;
    qd.vertices = quad_vertices;
    qd.indices = quad_indices;
    const sl_mesh quad = sl_mesh_create(&qd);
    REQUIRE(quad.id != 0);
    uint8_t texels[4 * 4 * 4];
    for (uint32_t t = 0; t < 16; ++t) {
        const bool clear = ((t % 4) + (t / 4)) % 2 != 0;
        texels[t * 4 + 0] = 230;
        texels[t * 4 + 1] = 210;
        texels[t * 4 + 2] = 120;
        texels[t * 4 + 3] = clear ? 0 : 255;
    }
    const sl_texture quad_texture = texture(4, 4, SL_TEXTURE_RGBA8, texels);
    sl_texture_binding binding{};
    binding.texture = quad_texture;
    binding.sampler.wrap_u = binding.sampler.wrap_v = SL_WRAP_CLAMP;
    binding.sampler.min_filter = binding.sampler.mag_filter = SL_FILTER_NEAREST;

    // The mat: 2.3 by 1, a hundredth over the floor.
    const float my = floor_y + 0.01f, mx0 = 1.6f, mx1 = 3.9f, mz0 = -5.8f, mz1 = -6.8f;
    const float mat_vertices[4][5] = {
        {mx0, my, mz0, 0, 0}, {mx1, my, mz0, 1, 0}, {mx1, my, mz1, 1, 1}, {mx0, my, mz1, 0, 1}};
    sl_mesh_desc matd = qd;
    matd.vertices = mat_vertices;
    const sl_mesh mat = sl_mesh_create(&matd);
    REQUIRE(mat.id != 0);
    uint8_t mat_texels[4 * 4 * 4];
    for (uint32_t t = 0; t < 16; ++t) {
        const bool red = ((t % 4) + (t / 4)) % 2 != 0;
        mat_texels[t * 4 + 0] = red ? 170 : 222;
        mat_texels[t * 4 + 1] = red ? 64 : 196;
        mat_texels[t * 4 + 2] = red ? 52 : 140;
        mat_texels[t * 4 + 3] = 255;
    }
    sl_texture_binding mat_binding = binding;
    mat_binding.texture = texture(4, 4, SL_TEXTURE_RGBA8, mat_texels);

    const sl_material lit = shadow_material(false);
    const sl_material cutout = shadow_material(true);
    const sl_combiner_params floor_params = lit_params(190, 196, 204);
    const sl_combiner_params box_params = lit_params(225, 150, 96);
    const sl_combiner_params quad_params{};

    const auto record = [&](sl_frame* f) {
        sl_view_desc scene = view({0.30f, 0.36f, 0.46f, 1});
        scene.camera.view = Mat34::from_axis_angle(Vec3{1.0f, 0.0f, 0.0f}, 24.0f * pi / 180.0f);
        scene.camera.projection = perspective(55.0f * pi / 180.0f, 4.0f / 3.0f, 0.5f, 60.0f);
        const sl_view v = sl_frame_view(f, &scene);
        REQUIRE(v.id != 0);

        // The key light, 100,000 from the camera toward the light: far past 100 times the view's far distance.
        const Vec3 toward{-0.60f, 0.55f, -0.58f};
        const float length = std::sqrt(toward.x * toward.x + toward.y * toward.y + toward.z * toward.z);
        const sl_mat34 key_at =
            Mat34::from_translation(Vec3{toward.x / length * 1e5f, toward.y / length * 1e5f, toward.z / length * 1e5f});
        const sl_xform key_xf = sl_xform_set(f, 0xB00u, &key_at, 0);
        REQUIRE(key_xf.id != 0);
        const sl_light_desc key_desc = {.xform = key_xf,
                                        .color = {255, 242, 214, 255},
                                        .angle_attenuation = {1, 0, 0},
                                        .distance_attenuation = {1, 0, 0}};
        const sl_light key = sl_frame_light(f, &key_desc);
        REQUIRE(key.id != 0);

        sl_draw_desc d{};
        d.color = {1, 1, 1, 1};
        d.cls = SL_DRAW_CLASS_WORLD;
        d.lights = &key;
        d.light_count = 1;
        d.mesh = floor;
        d.material = lit;
        d.combiner_params = &floor_params;
        REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
        d.combiner_params = &box_params;
        for (const sl_mesh m : {wide, tall}) {
            d.mesh = m;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
        }
        sl_draw_desc q{};
        q.color = {1, 1, 1, 1};
        q.cls = SL_DRAW_CLASS_CHARACTER;
        q.mesh = quad;
        q.material = cutout;
        q.combiner_params = &quad_params;
        q.textures = &binding;
        q.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(f, v, &q), SL_OK);
        q.cls = SL_DRAW_CLASS_WORLD;
        q.mesh = mat;
        q.textures = &mat_binding;
        REQUIRE_EQ(sl_frame_draw(f, v, &q), SL_OK);
    };
    // The window's level reaches the sink at the first present, whose frame was classified without it (render.h,
    // sl_render_set_shadows: a change of level), so the second is the one shown.
    frame(record);
    frame(record);
}

// A window of 320 x 240, twice the logical size, its target the window's box: shadows off, the picture the others are
// looked at against, and each level.
SCENE_SHOWN(shadows, off, 320, 240)
SCENE_SHOWN(shadows, low, 320, 240, "sonar.video.shadows=low")
SCENE_SHOWN(shadows, medium, 320, 240, "sonar.video.shadows=medium")
SCENE_SHOWN(shadows, high, 320, 240, "sonar.video.shadows=high")
