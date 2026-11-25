// SPDX-License-Identifier: GPL-3.0-or-later
// The basic synthetic scenes: fixed-function draws through the native API. Each covers one part of
// the GPU sink that must look the same on every backend.
#include "scene.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

using namespace sonar::scenes;
using sonar::Mat34;
using sonar::Vec3;

namespace {

constexpr float pi = 3.14159265f;

const sl_vec4 red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1}, white{1, 1, 1, 1};

// A cube of side 1 around the origin, each face its own color: +x red, -x cyan, +y green, -y magenta, +z blue,
// -z yellow. Faces are wound counter-clockwise from outside.
sl_mesh cube() {
    struct Face {
        Vec3 normal, u, v;
        sl_vec4 color;
    };
    const Face faces[] = {
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}, {1, 0, 0, 1}}, {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}, {0, 1, 1, 1}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0, 1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, {1, 0, 1, 1}},
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1, 1}},  {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}, {1, 1, 0, 1}},
    };
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    for (const Face& f : faces) {
        const auto base = static_cast<uint16_t>(vertices.size());
        const float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (const auto& c : corners) {
            const Vec3 p = f.normal * 0.5f + f.u * (0.5f * c[0]) + f.v * (0.5f * c[1]);
            // A corner darker than the others shows the interpolation across each face.
            const float shade = c[0] < 0 && c[1] < 0 ? 0.5f : 1.0f;
            vertices.push_back({p.x, p.y, p.z, f.color.x * shade, f.color.y * shade, f.color.z * shade, 1.0f});
        }
        for (int i : {0, 1, 2, 0, 2, 3})
            indices.push_back(static_cast<uint16_t>(base + i));
    }
    return mesh(vertices.data(), static_cast<uint32_t>(vertices.size()), indices.data(),
                static_cast<uint32_t>(indices.size()), SL_INDEX_U16);
}

// The camera of the 3D scenes: 3.5 units back along +z, 60 degrees high.
sl_view_desc camera_view(sl_vec4 clear = {0.1f, 0.1f, 0.15f, 1}) {
    sl_view_desc v = view(clear);
    v.camera.view = Mat34::from_translation(Vec3{0.0f, 0.0f, -3.5f});
    v.camera.projection = perspective(pi / 3.0f, 4.0f / 3.0f, 0.5f, 10.0f);
    return v;
}

sl_viewport pixels(float x, float y, float w, float h) { return {x, y, w, h, 0.0f, 0.0f}; }

} // namespace

// Each view clears only its viewport, and a scissor confines a clear further.
SCENE(clear_viewports) {
    frame([](sl_frame* f) {
        const sl_vec4 colors[] = {red, green, blue, white};
        for (uint32_t i = 0; i < 4; ++i) {
            sl_view_desc v = view(colors[i]);
            v.viewport = pixels(static_cast<float>(i % 2) * 80.0f, static_cast<float>(i / 2) * 60.0f, 80, 60);
            sl_frame_view(f, &v);
        }
        sl_view_desc gray = view({0.5f, 0.5f, 0.5f, 1});
        gray.scissor = {60, 40, 40, 40};
        sl_frame_view(f, &gray);
    });
}

SCENE_SCALED(clear_viewports, 2)

// Columns cull back faces, front faces and none; the top row winds counter-clockwise (front), the bottom clockwise.
SCENE(winding_and_culling) {
    const sl_material materials[] = {material(SL_BLEND_OPAQUE, SL_CULL_BACK), material(SL_BLEND_OPAQUE, SL_CULL_FRONT),
                                     material(SL_BLEND_OPAQUE, SL_CULL_NONE)};
    std::vector<sl_mesh> meshes;
    for (int column = 0; column < 3; ++column) {
        const float cx = -0.66f + 0.66f * static_cast<float>(column);
        for (int row = 0; row < 2; ++row) {
            const float cy = row == 0 ? 0.45f : -0.45f;
            const Vertex a{cx - 0.25f, cy - 0.35f, 0.5f, 1, 0, 0, 1}, b{cx + 0.25f, cy - 0.35f, 0.5f, 0, 1, 0, 1},
                c{cx, cy + 0.35f, 0.5f, 0, 0, 1, 1};
            meshes.push_back(row == 0 ? mesh({a, b, c}) : mesh({a, c, b}));
        }
    }
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        for (size_t i = 0; i < meshes.size(); ++i)
            draw(f, v, {meshes[i], materials[i / 2]});
    });
}

// Two slanted rectangles cross where their depths meet. Below, a strip that does not write depth is covered by a
// farther one; above, a strip that skips the test covers a nearer one.
SCENE(depth_crossing) {
    const sl_mesh rising = mesh({{-0.9f, -0.5f, 0.1f, 1, 0, 0, 1},
                                 {0.9f, -0.5f, 0.9f, 1, 0, 0, 1},
                                 {0.9f, 0.5f, 0.9f, 1, 0.5f, 0, 1},
                                 {-0.9f, 0.5f, 0.1f, 1, 0.5f, 0, 1}},
                                {0, 1, 2, 0, 2, 3});
    const sl_mesh falling = mesh({{-0.9f, -0.3f, 0.9f, 0, 0, 1, 1},
                                  {0.9f, -0.3f, 0.1f, 0, 0, 1, 1},
                                  {0.9f, 0.3f, 0.1f, 0, 0.5f, 1, 1},
                                  {-0.9f, 0.3f, 0.9f, 0, 0.5f, 1, 1}},
                                 {0, 1, 2, 0, 2, 3});
    const sl_mesh low_near = rect(-0.9f, -0.95f, 0.2f, -0.65f, 0.05f, {1, 1, 0, 1});
    const sl_mesh low_far = rect(-0.2f, -0.9f, 0.9f, -0.7f, 0.5f, {1, 0, 1, 1});
    const sl_mesh high_near = rect(-0.9f, 0.65f, 0.2f, 0.95f, 0.05f, white);
    const sl_mesh high_far = rect(-0.2f, 0.7f, 0.9f, 0.9f, 0.99f, {0, 1, 1, 1});
    const sl_material opaque = material(),
                      no_write = material(SL_BLEND_OPAQUE, SL_CULL_BACK, SL_MATERIAL_NO_DEPTH_WRITE),
                      no_test = material(SL_BLEND_OPAQUE, SL_CULL_BACK, SL_MATERIAL_NO_DEPTH_TEST);
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        draw(f, v, {rising, opaque});
        draw(f, v, {falling, opaque});
        draw(f, v, {low_near, no_write});
        draw(f, v, {low_far, opaque});
        draw(f, v, {high_near, opaque});
        draw(f, v, {high_far, no_test});
    });
}

// Rows over a dark-blue-to-orange gradient: opaque, alpha, add and multiply, each drawing the same half-transparent
// color.
SCENE(blend_modes) {
    const sl_mesh background = mesh({{-1, -1, 0.9f, 0, 0, 0.5f, 1},
                                     {1, -1, 0.9f, 1, 0.5f, 0, 1},
                                     {1, 1, 0.9f, 1, 0.5f, 0, 1},
                                     {-1, 1, 0.9f, 0, 0, 0.5f, 1}},
                                    {0, 1, 2, 0, 2, 3});
    const sl_blend blends[] = {SL_BLEND_OPAQUE, SL_BLEND_ALPHA, SL_BLEND_ADD, SL_BLEND_MULTIPLY};
    sl_mesh bands[4];
    sl_material materials[4];
    for (int i = 0; i < 4; ++i) {
        const float top = 0.9f - 0.45f * static_cast<float>(i);
        bands[i] = rect(-0.8f, top - 0.35f, 0.8f, top, 0.5f);
        materials[i] = material(blends[i]);
    }
    const sl_material opaque = material();
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        draw(f, v, {background, opaque});
        for (int i = 0; i < 4; ++i)
            draw(f, v, {bands[i], materials[i], {0.2f, 0.8f, 0.4f, i == 0 ? 1.0f : 0.5f}});
    });
}

// Colors interpolate across a quad with 16-bit indices and a fan with 32-bit indices; a range draws two of a strip's
// four triangles, and the draw color tints the fan.
SCENE(vertex_colors_and_ranges) {
    const sl_mesh quad = mesh({{-0.95f, 0.05f, 0.5f, 1, 0, 0, 1},
                               {-0.05f, 0.05f, 0.5f, 0, 1, 0, 1},
                               {-0.05f, 0.95f, 0.5f, 0, 0, 1, 1},
                               {-0.95f, 0.95f, 0.5f, 1, 1, 0, 1}},
                              {0, 1, 2, 0, 2, 3});
    std::vector<Vertex> fan{{0.5f, 0.5f, 0.5f, 1, 1, 1, 1}};
    std::vector<uint32_t> fan_indices;
    for (uint32_t i = 0; i < 6; ++i) {
        const float angle = 2.0f * pi * static_cast<float>(i) / 6.0f;
        const float hue = static_cast<float>(i) / 6.0f;
        fan.push_back({0.5f + 0.4f * std::cos(angle), 0.5f + 0.4f * std::sin(angle) * 4.0f / 3.0f, 0.5f, hue,
                       1.0f - hue, 0.5f, 1});
        fan_indices.insert(fan_indices.end(), {0, i + 1, (i + 1) % 6 + 1});
    }
    const sl_mesh hexagon = mesh(fan.data(), static_cast<uint32_t>(fan.size()), fan_indices.data(),
                                 static_cast<uint32_t>(fan_indices.size()), SL_INDEX_U32);
    std::vector<Vertex> strip;
    for (int i = 0; i < 6; ++i) {
        const float x = -0.9f + 0.36f * static_cast<float>(i);
        strip.push_back({x, -0.9f, 0.5f, 0, 0.5f, 1, 1});
        strip.push_back({x, -0.3f, 0.5f, 1, 1, 1, 1});
    }
    std::vector<uint16_t> strip_indices;
    for (uint16_t i = 0; i < 4; ++i)
        strip_indices.insert(strip_indices.end(), {static_cast<uint16_t>(2 * i), static_cast<uint16_t>(2 * i + 2),
                                                   static_cast<uint16_t>(2 * i + 1)});
    const sl_mesh bars = mesh(strip.data(), static_cast<uint32_t>(strip.size()), strip_indices.data(),
                              static_cast<uint32_t>(strip_indices.size()), SL_INDEX_U16);
    const sl_material opaque = material(SL_BLEND_OPAQUE, SL_CULL_NONE);
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        draw(f, v, {quad, opaque});
        draw(f, v, {hexagon, opaque, {1, 0.8f, 0.8f, 1}});
        draw(f, v, {bars, opaque, white, {0}, {3, 6}});
    });
}

// Two cubes under a perspective camera, the nearer overlapping the farther.
SCENE(perspective_cubes) {
    const sl_mesh box = cube();
    const sl_material opaque = material();
    frame([&](sl_frame* f) {
        const sl_view_desc desc = camera_view();
        const sl_view v = sl_frame_view(f, &desc);
        const Mat34 far_world =
            Mat34::from_translation(Vec3{0.6f, 0.2f, -1.5f}) * Mat34::from_axis_angle(Vec3{0.3f, 1.0f, 0.1f}, 0.9f);
        const Mat34 near_world =
            Mat34::from_translation(Vec3{-0.5f, -0.2f, 0.5f}) * Mat34::from_axis_angle(Vec3{1.0f, 1.0f, 0.0f}, 0.6f);
        draw(f, v, {box, opaque, white, sl_xform_set(f, 1, &far_world, 0)});
        draw(f, v, {box, opaque, white, sl_xform_set(f, 2, &near_world, 0)});
    });
}

// A star of lines from the center and a grid of points, each one pixel wide.
SCENE(lines_and_points, 2, 0.03) {
    std::vector<Vertex> star;
    for (int i = 0; i < 16; ++i) {
        const float angle = 2.0f * pi * static_cast<float>(i) / 16.0f;
        star.push_back({0, 0, 0.5f, 1, 1, 1, 1});
        star.push_back({0.85f * std::cos(angle), 0.85f * std::sin(angle), 0.5f, static_cast<float>(i) / 16.0f, 0.5f,
                        1.0f - static_cast<float>(i) / 16.0f, 1});
    }
    const sl_mesh lines =
        mesh(star.data(), static_cast<uint32_t>(star.size()), nullptr, 0, SL_INDEX_NONE, SL_PRIMITIVE_LINES);
    std::vector<Vertex> grid;
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 8; ++x)
            grid.push_back(
                {-0.875f + 0.25f * static_cast<float>(x), -0.875f + 0.35f * static_cast<float>(y), 0.6f, 1, 1, 0, 1});
    const sl_mesh points =
        mesh(grid.data(), static_cast<uint32_t>(grid.size()), nullptr, 0, SL_INDEX_NONE, SL_PRIMITIVE_POINTS);
    const sl_material opaque = material();
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        draw(f, v, {lines, opaque});
        draw(f, v, {points, opaque});
    });
}

// Alpha rising from left to right: the top row blends and discards below 0.5, the bottom row is opaque and
// discards below 0.25.
SCENE(alpha_cutoff, 2, 0.01) {
    const auto ramp = [](float y0, float y1) {
        return mesh({{-0.9f, y0, 0.5f, 0, 1, 0.3f, 0},
                     {0.9f, y0, 0.5f, 0, 1, 0.3f, 1},
                     {0.9f, y1, 0.5f, 0, 1, 0.3f, 1},
                     {-0.9f, y1, 0.5f, 0, 1, 0.3f, 0}},
                    {0, 1, 2, 0, 2, 3});
    };
    const sl_mesh top = ramp(0.1f, 0.8f), bottom = ramp(-0.8f, -0.1f);
    const sl_material blended = material(SL_BLEND_ALPHA, SL_CULL_BACK, 0, 0.5f),
                      opaque = material(SL_BLEND_OPAQUE, SL_CULL_BACK, 0, 0.25f);
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view({0.3f, 0.0f, 0.3f, 1});
        const sl_view v = sl_frame_view(f, &desc);
        draw(f, v, {top, blended});
        draw(f, v, {bottom, opaque});
    });
}

// One cube in three viewports: the left two thirds, a scissored top right, and a bottom right whose depth range
// puts a later view's rectangle behind the cube.
SCENE(viewports_and_depth_ranges) {
    const sl_mesh box = cube();
    const sl_mesh wall = rect(-1, -1, 1, 1, 0.5f, {0.8f, 0.8f, 0.8f, 1});
    const sl_material opaque = material();
    frame([&](sl_frame* f) {
        const Mat34 world = Mat34::from_axis_angle(Vec3{1.0f, 1.0f, 0.0f}, 0.7f);
        const sl_xform xform = sl_xform_set(f, 1, &world, 0);

        sl_view_desc big = camera_view();
        big.viewport = pixels(0, 0, 106, 120);
        draw(f, sl_frame_view(f, &big), {box, opaque, white, xform});

        sl_view_desc small = camera_view({0.2f, 0.1f, 0.1f, 1});
        small.viewport = pixels(106, 0, 54, 60);
        small.scissor = {114, 8, 38, 44};
        draw(f, sl_frame_view(f, &small), {box, opaque, white, xform});

        sl_view_desc ranged = camera_view({0.1f, 0.2f, 0.1f, 1});
        ranged.viewport = {106, 60, 54, 60, 0.0f, 0.5f};
        draw(f, sl_frame_view(f, &ranged), {box, opaque, white, xform});
        // The same pixels, without a clear, at depth 0.5 to 1: the wall lands behind the cube's 0 to 0.5.
        sl_view_desc behind = view();
        behind.flags = 0;
        behind.viewport = {106, 60, 54, 60, 0.5f, 1.0f};
        draw(f, sl_frame_view(f, &behind), {wall, opaque});
    });
}

SCENE_SCALED(viewports_and_depth_ranges, 2)

// A cube turned 0 then 90 degrees and moved across two ticks, presented halfway: 45 degrees, in the middle.
SCENE(interpolated_motion) {
    const sl_mesh box = cube();
    const sl_material opaque = material();
    for (int tick = 0; tick < 2; ++tick) {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f != nullptr);
        const sl_view_desc desc = camera_view();
        const sl_view v = sl_frame_view(f, &desc);
        const float t = static_cast<float>(tick);
        const Mat34 world = Mat34::from_translation(Vec3{-1.0f + 2.0f * t, 0.0f, 0.0f}) *
                            Mat34::from_axis_angle(Vec3{0.0f, 1.0f, 0.0f}, 0.5f * pi * t) *
                            Mat34::from_axis_angle(Vec3{1.0f, 0.0f, 0.0f}, 0.4f);
        draw(f, v, {box, opaque, white, sl_xform_set(f, 1, &world, 0)});
        REQUIRE_EQ(sl_frame_submit(f), SL_OK);
    }
    REQUIRE_EQ(sl_render_present(0.5f, nullptr), SL_OK);
}
