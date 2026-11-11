// The picture scene: one frame of what a window's picture settings change, shown in a window once in each mode
// (validation.md, Synthetic scenes). Its goldens are what the window showed, the main target through the post chain
// the settings choose (window.h, sl_window_settings_bind), so the scene has none of the main target alone.
#include "scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace sonar::scenes;
using sonar::Mat34;
using sonar::Vec3;

namespace {

constexpr float pi = 3.14159265f;

// Pixels from the target's top left to clip space.
float clip_x(float px) { return px / (static_cast<float>(width) * 0.5f) - 1.0f; }
float clip_y(float py) { return 1.0f - py / (static_cast<float>(height) * 0.5f); }

struct TexturedVertex {
    float x, y, z;
    float u, v;
};

// A quad of four corners in order around it, drawn as two triangles.
sl_mesh textured_quad(const TexturedVertex (&corners)[4]) {
    static const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12},
    };
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc desc{};
    desc.vertex_count = 4;
    desc.vertex_stride = sizeof(TexturedVertex);
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.index_count = 6;
    desc.index_format = SL_INDEX_U16;
    desc.vertices = corners;
    desc.indices = indices;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_texture_binding point_sampled(sl_texture texture, sl_wrap wrap) {
    sl_texture_binding b{};
    b.texture = texture;
    b.sampler.wrap_u = b.sampler.wrap_v = wrap;
    b.sampler.min_filter = b.sampler.mag_filter = b.sampler.mip_filter = SL_FILTER_NEAREST;
    return b;
}

void put(std::vector<uint8_t>& texels, int r, int g, int b) {
    for (const int c : {r, g, b, 255})
        texels.push_back(static_cast<uint8_t>(c));
}

// White bars a logical pixel thick in a fan about (8, 44), from 8 pixels out to the panel's edge: slopes from
// nearly level to nearly upright.
sl_mesh bars() {
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    for (const float degrees : {4.0f, 12.0f, 22.0f, 35.0f, 50.0f, 68.0f, 84.0f}) {
        const float angle = degrees * pi / 180.0f;
        const float dx = std::cos(angle), dy = -std::sin(angle); // pixels: up is -y
        const float reach = std::min(80.0f / dx, 38.0f / -dy);
        const float ax = 8.0f + 8.0f * dx, ay = 44.0f + 8.0f * dy;
        const float bx = 8.0f + reach * dx, by = 44.0f + reach * dy;
        const float nx = -dy * 0.5f, ny = dx * 0.5f; // half the thickness across the bar
        const auto base = static_cast<uint16_t>(vertices.size());
        const float corners[4][2] = {{ax - nx, ay - ny}, {bx - nx, by - ny}, {bx + nx, by + ny}, {ax + nx, ay + ny}};
        for (const auto& c : corners)
            vertices.push_back({clip_x(c[0]), clip_y(c[1]), 0.25f, 1, 1, 1, 1});
        for (const int i : {0, 1, 2, 0, 2, 3})
            indices.push_back(static_cast<uint16_t>(base + i));
    }
    return mesh(vertices.data(), static_cast<uint32_t>(vertices.size()), indices.data(),
                static_cast<uint32_t>(indices.size()), SL_INDEX_U16);
}

// 12 x 12 texels in four quarters: a checker of single texels, stripes of the six primary and secondary colors, a
// diagonal of single texels, and rings.
std::vector<uint8_t> block_texels() {
    const int stripes[6][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}, {255, 0, 255}, {0, 255, 255}};
    std::vector<uint8_t> texels;
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 12; ++x) {
            const int qx = x % 6, qy = y % 6;
            if (x < 6 && y < 6) {
                const int level = (qx + qy) % 2 ? 255 : 0;
                put(texels, level, level, level);
            } else if (y < 6) {
                put(texels, stripes[qx][0], stripes[qx][1], stripes[qx][2]);
            } else if (x < 6) {
                if (qx == qy)
                    put(texels, 255, 255, 255);
                else
                    put(texels, 16, 32, 96);
            } else {
                const int ring = std::max(std::abs(2 * qx - 5), std::abs(2 * qy - 5)) / 2;
                if (ring % 2)
                    put(texels, 32, 24, 16);
                else
                    put(texels, 255, 144, 0);
            }
        }
    return texels;
}

// A strip of the hues from red to blue along its top, falling to black along its bottom.
sl_mesh ramp(float x, float y, float w, float h) {
    const float hues[5][3] = {{1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 1, 1}, {0, 0, 1}};
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    for (int i = 0; i < 5; ++i) {
        const float cx = clip_x(x + w * static_cast<float>(i) / 4.0f);
        vertices.push_back({cx, clip_y(y + h), 0.5f, 0, 0, 0, 1});
        vertices.push_back({cx, clip_y(y), 0.5f, hues[i][0], hues[i][1], hues[i][2], 1});
    }
    for (int i = 0; i < 4; ++i)
        for (const int k : {0, 2, 3, 0, 3, 1})
            indices.push_back(static_cast<uint16_t>(2 * i + k));
    return mesh(vertices.data(), static_cast<uint32_t>(vertices.size()), indices.data(),
                static_cast<uint32_t>(indices.size()), SL_INDEX_U16);
}

} // namespace

// In the logical frame's 160 x 120: the bars on a black panel at the top left, the block of single texels, 4 logical
// pixels each, at the top right, the ramp across the middle, and in the rows from 70 a checker floor to the horizon,
// point sampled, its squares 20 pixels wide at the bottom and far below a pixel at the top.
static void sl_scene_picture() {
    const sl_mesh panel = rect(clip_x(4), clip_y(48), clip_x(92), clip_y(4), 0.5f, {0, 0, 0, 1});
    const sl_mesh fan = bars();
    const sl_mesh hues = ramp(4, 52, 152, 14);

    const std::vector<uint8_t> texels = block_texels();
    const sl_texture block_texture = texture(12, 12, SL_TEXTURE_RGBA8, texels.data());
    const float bx0 = clip_x(104), bx1 = clip_x(152), by0 = clip_y(50), by1 = clip_y(2);
    const TexturedVertex block_corners[4] = {
        {bx0, by0, 0.5f, 0, 1}, {bx1, by0, 0.5f, 1, 1}, {bx1, by1, 0.5f, 1, 0}, {bx0, by1, 0.5f, 0, 0}};
    const sl_mesh block = textured_quad(block_corners);

    // The floor a unit below the camera, a texel half a unit: a 2 x 2 checker repeated.
    std::vector<uint8_t> checker;
    put(checker, 240, 240, 240);
    put(checker, 20, 30, 60);
    put(checker, 20, 30, 60);
    put(checker, 240, 240, 240);
    const sl_texture checker_texture = texture(2, 2, SL_TEXTURE_RGBA8, checker.data());
    const float side = 40.0f, far_edge = -60.0f;
    const TexturedVertex floor_corners[4] = {{-side, -1.0f, 0.0f, -side, 0.0f},
                                             {side, -1.0f, 0.0f, side, 0.0f},
                                             {side, -1.0f, far_edge, side, far_edge},
                                             {-side, -1.0f, far_edge, -side, far_edge}};
    const sl_mesh floor = textured_quad(floor_corners);

    const sl_material opaque = material(SL_BLEND_OPAQUE, SL_CULL_NONE);
    frame([&](sl_frame* f) {
        const sl_view_desc flat = view({0.10f, 0.12f, 0.18f, 1});
        const sl_view v = sl_frame_view(f, &flat);
        draw(f, v, {panel, opaque});
        draw(f, v, {fan, opaque});
        draw(f, v, {hues, opaque});
        Draw texel_block{block, opaque};
        texel_block.texture = point_sampled(block_texture, SL_WRAP_CLAMP);
        draw(f, v, texel_block);

        // The camera looks 20 degrees down, 50 degrees high: the horizon is near the view's top.
        sl_view_desc ground = view({0.45f, 0.62f, 0.85f, 1});
        ground.viewport = {0, 70, 160, 50, 0.0f, 0.0f};
        ground.camera.view = Mat34::from_axis_angle(Vec3{1.0f, 0.0f, 0.0f}, 20.0f * pi / 180.0f);
        ground.camera.projection = perspective(50.0f * pi / 180.0f, 160.0f / 50.0f, 0.25f, 80.0f);
        Draw checker_floor{floor, opaque};
        checker_floor.texture = point_sampled(checker_texture, SL_WRAP_REPEAT);
        draw(f, sl_frame_view(f, &ground), checker_floor);
    });
}

// A window of 400 x 300, two and a half times the logical size. At render scale 1 each filter scales the 160 x 120
// target up, FSR 1 with its sharpening too, and SMAA smooths it first, at both presets.
SCENE_SHOWN(picture, bilinear, 400, 300, "sonar.video.render_scale=1")
SCENE_SHOWN(picture, point, 400, 300, "sonar.video.render_scale=1", "sonar.video.upscale=point")
SCENE_SHOWN(picture, sharp_bilinear, 400, 300, "sonar.video.render_scale=1", "sonar.video.upscale=sharp_bilinear")
SCENE_SHOWN(picture, bicubic, 400, 300, "sonar.video.render_scale=1", "sonar.video.upscale=bicubic")
SCENE_SHOWN(picture, fsr1, 400, 300, "sonar.video.render_scale=1", "sonar.video.upscale=fsr1")
SCENE_SHOWN(picture, fsr1_rcas, 400, 300, "sonar.video.render_scale=1", "sonar.video.upscale=fsr1",
            "sonar.video.sharpen=rcas")
SCENE_SHOWN(picture, smaa, 400, 300, "sonar.video.render_scale=1", "sonar.video.antialiasing=smaa")
SCENE_SHOWN(picture, smaa_ultra, 400, 300, "sonar.video.render_scale=1", "sonar.video.antialiasing=smaa_ultra")
// A target of 640 x 480 averaged down by the filter a player chooses for it.
SCENE_SHOWN(picture, area, 400, 300, "sonar.video.render_scale=4", "sonar.video.upscale=area")
// Every setting at its default: the target is the window's box, 400 x 300, drawn at its own size.
SCENE_SHOWN(picture, default, 400, 300)
// A render scale of 3, the default's picture before the target followed the box: 480 x 360 filtered into the window.
SCENE_SHOWN(picture, scale3, 400, 300, "sonar.video.render_scale=3")
// A factor of 2: a scale of 5, 800 x 600, averaged to the window's 400 x 300.
SCENE_SHOWN(picture, supersampled, 400, 300, "sonar.video.supersampling=2")
// At render scale 1 again, with 2, 4 and 8 samples a pixel: the shapes' edges are smoothed in the 160 x 120 target,
// which bilinear scales up as before, and the texels inside a shape stay as they were. A GPU without a count is
// compared with the golden of the count it draws, picture_bilinear at one sample.
SCENE_SAMPLED(picture, bilinear, 2, 400, 300, "sonar.video.render_scale=1")
SCENE_SAMPLED(picture, bilinear, 4, 400, 300, "sonar.video.render_scale=1")
SCENE_SAMPLED(picture, bilinear, 8, 400, 300, "sonar.video.render_scale=1")
