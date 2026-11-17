// The effect scene: one frame of what bloom and ambient occlusion change (render.h, sl_render_set_bloom and
// sl_render_set_ambient_occlusion; rendering.md, The effects), shown in a window with each effect, both, and both at
// 4 samples a pixel, and with neither (validation.md, Synthetic scenes). Its goldens are of the Liberty tier and were
// checked by eye once: the white quad glows and the grey one, the box and the 2D quad do not; the creases along the
// box's and the quads' feet are darkened and the open floor is not.
#include "scene.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

using namespace sonar::scenes;
using sonar::Mat34;
using sonar::Vec3;

namespace {

constexpr float pi = 3.14159265f;

struct Box {
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;

    // A face of four corners in order around it, in one shade.
    void face(const Vec3 (&corners)[4], float shade) {
        const auto base = static_cast<uint16_t>(vertices.size());
        for (const Vec3& c : corners)
            vertices.push_back({c.x, c.y, c.z, shade, shade, shade, 1});
        for (const int i : {0, 1, 2, 0, 2, 3})
            indices.push_back(static_cast<uint16_t>(base + i));
    }
};

// A box standing on the floor at (x, z), `half` a side across and `height` high, turned by `turn` about the upright,
// its top and sides in shades below the bloom's threshold.
sl_mesh box(float x, float z, float half, float floor_y, float height, float turn) {
    const float c = std::cos(turn), s = std::sin(turn);
    Vec3 corners[8];
    for (int i = 0; i < 8; ++i) {
        const float dx = (i & 1) ? half : -half, dz = (i & 2) ? half : -half;
        corners[i] = {x + dx * c + dz * s, (i & 4) ? floor_y + height : floor_y, z - dx * s + dz * c};
    }
    Box b;
    b.face({corners[4], corners[5], corners[7], corners[6]}, 0.40f); // the top
    b.face({corners[2], corners[3], corners[7], corners[6]}, 0.34f); // +z
    b.face({corners[0], corners[1], corners[5], corners[4]}, 0.30f); // -z
    b.face({corners[1], corners[3], corners[7], corners[5]}, 0.30f); // +x
    b.face({corners[0], corners[2], corners[6], corners[4]}, 0.26f); // -x
    return mesh(b.vertices.data(), static_cast<uint32_t>(b.vertices.size()), b.indices.data(),
                static_cast<uint32_t>(b.indices.size()), SL_INDEX_U16);
}

// An upright quad facing the camera, its foot on the floor.
sl_mesh upright(float x0, float x1, float floor_y, float top, float z, float shade) {
    return rect(x0, floor_y, x1, top, z, {shade, shade, shade, 1});
}

} // namespace

// The camera a unit above a dark floor, looking 12 degrees down: a white quad on the left and a grey one on the right,
// upright 7 units ahead, and between them, nearer, a box turned to show two sides. Then a view of the game's 2D, a
// white quad at the top right, which comes after the effect point.
static void sl_scene_effects() {
    const float floor_y = -1.0f;
    const sl_mesh floor = mesh({{-60, floor_y, 0, 0.20f, 0.22f, 0.26f, 1},
                                {60, floor_y, 0, 0.20f, 0.22f, 0.26f, 1},
                                {60, floor_y, -40, 0.20f, 0.22f, 0.26f, 1},
                                {-60, floor_y, -40, 0.20f, 0.22f, 0.26f, 1}},
                               {0, 1, 2, 0, 2, 3});
    const sl_mesh white = upright(-3.4f, -1.8f, floor_y, 0.7f, -7.0f, 1.0f);
    const sl_mesh grey = upright(1.8f, 3.4f, floor_y, 0.7f, -7.0f, 0.35f);
    const sl_mesh block = box(0.0f, -5.0f, 0.7f, floor_y, 1.3f, 35.0f * pi / 180.0f);
    const sl_mesh corner = rect(0.55f, 0.55f, 0.9f, 0.9f, 0.5f, {1, 1, 1, 1});

    // Unlit: each shade is the one drawn.
    const sl_material opaque = material(SL_BLEND_OPAQUE, SL_CULL_NONE, SL_MATERIAL_UNLIT);
    const sl_material overlay = material(SL_BLEND_OPAQUE, SL_CULL_NONE, SL_MATERIAL_UNLIT | SL_MATERIAL_NO_DEPTH_TEST);
    frame([&](sl_frame* f) {
        sl_view_desc scene = view({0.05f, 0.06f, 0.10f, 1});
        scene.camera.view = Mat34::from_axis_angle(Vec3{1.0f, 0.0f, 0.0f}, 12.0f * pi / 180.0f);
        scene.camera.projection = perspective(55.0f * pi / 180.0f, 4.0f / 3.0f, 0.5f, 60.0f);
        const sl_view v = sl_frame_view(f, &scene);
        draw(f, v, {floor, opaque});
        draw(f, v, {white, opaque});
        draw(f, v, {grey, opaque});
        draw(f, v, {block, opaque});

        sl_view_desc game_2d = view({0, 0, 0, 1});
        game_2d.flags = SL_VIEW_2D;
        draw(f, sl_frame_view(f, &game_2d), {corner, overlay});
    });
}

// A window of 320 x 240, twice the logical size, its target the window's box: each effect, both, and both at 4
// samples a pixel. A GPU without 4 is compared with the golden of the count it draws, effects_both at one. And the
// effects off, the picture the others are looked at against.
SCENE_SHOWN(effects, bloom, 320, 240, "sonar.video.bloom=strong")
SCENE_SHOWN(effects, occlusion, 320, 240, "sonar.video.ambient_occlusion=true")
SCENE_SHOWN(effects, both, 320, 240, "sonar.video.bloom=strong", "sonar.video.ambient_occlusion=true")
SCENE_SAMPLED(effects, both, 4, 320, 240, "sonar.video.bloom=strong", "sonar.video.ambient_occlusion=true")
SCENE_SHOWN(effects, off, 320, 240)
