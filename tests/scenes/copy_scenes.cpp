// SPDX-License-Identifier: GPL-3.0-or-later
// The copy scenes: rectangles of the main target copied into textures, as GX copies its framebuffer, then drawn in
// a later view. Each copy is shown as a 16-pixel square in a grid of 20-pixel cells, eight to a row from the top left,
// magnified with nearest filtering; the comment on each gives the red, green, blue and alpha it must come to, worked
// out from the source.
#include "scene.hpp"

#include <cstdint>
#include <vector>

using namespace sonar::scenes;

namespace {

// Pixels from the target's top left to clip space.
float clip_x(float px) { return px / (static_cast<float>(width) * 0.5f) - 1.0f; }
float clip_y(float py) { return 1.0f - py / (static_cast<float>(height) * 0.5f); }

sl_vec4 bytes(int r, int g, int b, int a) {
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f,
            static_cast<float>(a) / 255.0f};
}

// A w x h pixel rectangle with its top left at (x, y), at depth z.
sl_mesh pixels(float x, float y, float w, float h, float z) {
    return rect(clip_x(x), clip_y(y + h), clip_x(x + w), clip_y(y), z);
}

// Cell i's 16-pixel square, textured from 0 to 1.
sl_mesh cell_quad(int index) {
    struct TexturedVertex {
        float x, y, z;
        float u, v;
    };
    static const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12},
    };
    const float x = static_cast<float>(index % 8 * 20 + 2), y = static_cast<float>(index / 8 * 20 + 2);
    const float x0 = clip_x(x), x1 = clip_x(x + 16), y0 = clip_y(y + 16), y1 = clip_y(y);
    const TexturedVertex vertices[] = {
        {x0, y0, 0.5f, 0, 1}, {x1, y0, 0.5f, 1, 1}, {x1, y1, 0.5f, 1, 0}, {x0, y1, 0.5f, 0, 0}};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc desc{};
    desc.vertex_count = 4;
    desc.vertex_stride = sizeof(TexturedVertex);
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.index_count = 6;
    desc.index_format = SL_INDEX_U16;
    desc.vertices = vertices;
    desc.indices = indices;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_texture copy_target(uint32_t w, uint32_t h) {
    sl_texture_desc desc{};
    desc.width = w;
    desc.height = h;
    desc.format = SL_TEXTURE_RGBA8;
    desc.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture t = sl_texture_create(&desc);
    REQUIRE(t.id != 0);
    return t;
}

struct Copy {
    sl_rect source;
    sl_copy_format format = SL_COPY_RGBA8;
    uint32_t flags = 0;
    uint8_t filter[3] = {0, 64, 0};
    float gamma = 0.0f;
    sl_vec4 clear_color = {0, 0, 0, 0};
    float clear_depth = 0.0f;
};

} // namespace

// The first view draws the sources in the top row over a clear of 51, 77, 102, 255: cell 0 in 200, 100, 50, 160;
// cell 1 in rows of red on even lines and blue on odd ones; cell 2 in 90, 30, 220 at depth 0.75, 0xBFFFFF in 24
// bits; cell 3 in 10, 200, 90; cell 4 in 240 at depth 0.25. Its copies, shown from cell 8 on, read the middle 8 x 8
// of a source unless noted. Row 2: RGBA8; RGB565; RGB5A3, whose alpha below 224 keeps 4 bits of color and 3 of
// alpha; RGB5A3 without alpha, 5 bits of each color; R4; RA4; RA8; A8. Row 3: R8, G8, B8, RG8, GB8; XFB, alpha 255;
// RGBA8 as Y, U and V; R8 as Y, the 1 that repeats 8. Row 4: gamma 2.2; a filter of 20, 30 and 10; one of 126, 189
// and 126, whose 9 bits wrap green to 177; RGB565 halved, 4 x 4; the rows halved and filtered with 16, 32 and 16,
// red and blue averaged to 127; the rows unfiltered, alternating; then all of cell 0 at 1:1, filtered from the row
// above, whose first row reads the clear color, and the same with the top clamped. Row 5: all of cell 0 filtered
// from the row below with the bottom clamped; cell 2's depth; its depth halved as R8; the clear's depth, 1; all of
// cell 3, then cleared to yellow; cell 3 again after the clear; and cell 4, then its depth cleared to 0.75. The
// second view clears nothing and draws the copies, then magenta at depth 0.5 over cell 4, which only the depth
// clear lets through.
SCENE(copies, 0) {
    const sl_rect a{6, 6, 8, 8}, a_all{2, 2, 16, 16}, rows{26, 6, 8, 8}, depth{46, 6, 8, 8}, clear{146, 6, 8, 8};
    std::vector<Copy> copies;
    for (const sl_copy_format f : {SL_COPY_RGBA8, SL_COPY_RGB565, SL_COPY_RGB5A3})
        copies.push_back({a, f});
    copies.push_back({a, SL_COPY_RGB5A3, SL_COPY_FLAG_NO_ALPHA});
    for (const sl_copy_format f : {SL_COPY_R4, SL_COPY_RA4, SL_COPY_RA8, SL_COPY_A8, SL_COPY_R8, SL_COPY_G8, SL_COPY_B8,
                                   SL_COPY_RG8, SL_COPY_GB8, SL_COPY_XFB})
        copies.push_back({a, f});
    copies.push_back({a, SL_COPY_RGBA8, SL_COPY_FLAG_INTENSITY});
    copies.push_back({a, SL_COPY_R8_1, SL_COPY_FLAG_INTENSITY});
    copies.push_back({a, SL_COPY_RGBA8, 0, {0, 64, 0}, 2.2f});
    copies.push_back({a, SL_COPY_RGBA8, SL_COPY_FLAG_FILTER, {20, 30, 10}});
    copies.push_back({a, SL_COPY_RGBA8, SL_COPY_FLAG_FILTER, {126, 189, 126}});
    copies.push_back({a, SL_COPY_RGB565, SL_COPY_FLAG_HALF});
    copies.push_back({rows, SL_COPY_RGBA8, SL_COPY_FLAG_HALF | SL_COPY_FLAG_FILTER, {16, 32, 16}});
    copies.push_back({rows, SL_COPY_RGBA8});
    copies.push_back({a_all, SL_COPY_RGBA8, SL_COPY_FLAG_FILTER, {64, 0, 0}});
    copies.push_back({a_all, SL_COPY_RGBA8, SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_TOP, {64, 0, 0}});
    copies.push_back({a_all, SL_COPY_RGBA8, SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_BOTTOM, {0, 0, 64}});
    copies.push_back({depth, SL_COPY_RGBA8, SL_COPY_FLAG_DEPTH});
    copies.push_back({depth, SL_COPY_R8, SL_COPY_FLAG_DEPTH | SL_COPY_FLAG_HALF});
    copies.push_back({clear, SL_COPY_RGBA8, SL_COPY_FLAG_DEPTH});
    copies.push_back({{62, 2, 16, 16}, SL_COPY_RGBA8, SL_COPY_FLAG_CLEAR_COLOR, {0, 64, 0}, 0.0f, {1, 1, 0, 1}});
    copies.push_back({{62, 2, 16, 16}, SL_COPY_RGBA8});
    copies.push_back({{82, 2, 16, 16}, SL_COPY_RGBA8, SL_COPY_FLAG_CLEAR_DEPTH, {0, 64, 0}, 0.0f, {0, 0, 0, 0}, 0.75f});

    std::vector<sl_texture> textures;
    std::vector<sl_mesh> quads;
    for (size_t i = 0; i < copies.size(); ++i) {
        const Copy& c = copies[i];
        const uint32_t shift = (c.flags & SL_COPY_FLAG_HALF) ? 1 : 0;
        textures.push_back(copy_target(c.source.width >> shift, c.source.height >> shift));
        quads.push_back(cell_quad(static_cast<int>(i) + 8));
    }
    std::vector<sl_mesh> sources = {pixels(2, 2, 16, 16, 0.5f), pixels(42, 2, 16, 16, 0.75f),
                                    pixels(62, 2, 16, 16, 0.5f), pixels(82, 2, 16, 16, 0.25f)};
    for (int y = 0; y < 16; ++y)
        sources.push_back(pixels(22, static_cast<float>(2 + y), 16, 1, 0.5f));
    const sl_mesh cover = pixels(82, 2, 16, 16, 0.5f);
    const sl_material opaque = material();

    frame([&](sl_frame* f) {
        const sl_view_desc first_desc = view(bytes(51, 77, 102, 255));
        const sl_view first = sl_frame_view(f, &first_desc);
        draw(f, first, {sources[0], opaque, bytes(200, 100, 50, 160)});
        draw(f, first, {sources[1], opaque, bytes(90, 30, 220, 255)});
        draw(f, first, {sources[2], opaque, bytes(10, 200, 90, 255)});
        draw(f, first, {sources[3], opaque, bytes(240, 240, 240, 255)});
        for (int y = 0; y < 16; ++y)
            draw(f, first,
                 {sources[4 + static_cast<size_t>(y)], opaque,
                  y % 2 == 0 ? bytes(255, 0, 0, 255) : bytes(0, 0, 255, 255)});
        for (size_t i = 0; i < copies.size(); ++i) {
            const Copy& c = copies[i];
            sl_copy_desc desc{};
            desc.view = first;
            desc.source = c.source;
            desc.texture = textures[i];
            desc.format = c.format;
            desc.flags = c.flags;
            for (int row = 0; row < 3; ++row)
                desc.filter[row] = c.filter[row];
            desc.gamma = c.gamma;
            desc.clear_color = c.clear_color;
            desc.clear_depth = c.clear_depth;
            REQUIRE_EQ(sl_frame_copy(f, &desc), SL_OK);
        }

        sl_view_desc second_desc = view();
        second_desc.flags = 0;
        const sl_view second = sl_frame_view(f, &second_desc);
        for (size_t i = 0; i < copies.size(); ++i) {
            Draw d{quads[i], opaque};
            d.texture.texture = textures[i];
            d.texture.sampler.wrap_u = d.texture.sampler.wrap_v = SL_WRAP_CLAMP;
            d.texture.sampler.min_filter = d.texture.sampler.mag_filter = d.texture.sampler.mip_filter =
                SL_FILTER_NEAREST;
            draw(f, second, d);
        }
        draw(f, second, {cover, opaque, bytes(255, 0, 255, 255)});
    });
}

SCENE_SCALED(copies, 2, 0)
