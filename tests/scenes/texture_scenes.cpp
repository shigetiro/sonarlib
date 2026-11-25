// SPDX-License-Identifier: GPL-3.0-or-later
// The texture scenes: draws that sample texture 0 on the fixed-function path, where a fragment is the vertex color
// times the draw color times the texel. They cover each format, wrap mode, filter and level choice, and the alpha
// cutoff after the multiply. Placed in pixels, so texel edges fall between pixel centers and nearest sampling
// cannot tie.
#include "scene.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

using namespace sonar::scenes;

namespace {

const sl_vec4 white{1, 1, 1, 1};

// Pixels from the target's top left to clip space.
float clip_x(float px) { return px / (static_cast<float>(width) * 0.5f) - 1.0f; }
float clip_y(float py) { return 1.0f - py / (static_cast<float>(height) * 0.5f); }

struct Corners {
    sl_vec4 top_left, top_right, bottom_right, bottom_left;
};

// Texture coordinates at a rectangle's top left and bottom right.
struct UvRect {
    float u0, v0, u1, v1;
};

struct TexturedVertex {
    float x, y, z;
    float r, g, b, a;
    float u, v;
};

const sl_vertex_attribute colored_attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
    {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12},
    {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 28},
};
// The same vertices without their color, which then draw white.
const sl_vertex_attribute uncolored_attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
    {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 28},
};

sl_mesh textured_mesh(const std::vector<TexturedVertex>& vertices, const std::vector<uint16_t>& indices, bool colored,
                      sl_primitive primitive = SL_PRIMITIVE_TRIANGLES) {
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(vertices.size());
    desc.vertex_stride = sizeof(TexturedVertex);
    desc.attributes = colored ? colored_attributes : uncolored_attributes;
    desc.attribute_count = colored ? 3 : 2;
    desc.index_count = static_cast<uint32_t>(indices.size());
    desc.index_format = indices.empty() ? SL_INDEX_NONE : SL_INDEX_U16;
    desc.primitive = primitive;
    desc.vertices = vertices.data();
    desc.indices = indices.empty() ? nullptr : indices.data();
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// A w x h pixel rectangle with its top left at (x, y), wound counter-clockwise. With corner colors the mesh has the
// color attribute; without, it has none.
sl_mesh quad(float x, float y, float w, float h, UvRect uv = {0, 0, 1, 1}, const Corners* colors = nullptr) {
    const Corners c = colors ? *colors : Corners{white, white, white, white};
    const float x0 = clip_x(x), x1 = clip_x(x + w), y0 = clip_y(y + h), y1 = clip_y(y);
    const auto vertex = [](float vx, float vy, sl_vec4 color, float u, float v) {
        return TexturedVertex{vx, vy, 0.5f, color.x, color.y, color.z, color.w, u, v};
    };
    return textured_mesh({vertex(x0, y0, c.bottom_left, uv.u0, uv.v1), vertex(x1, y0, c.bottom_right, uv.u1, uv.v1),
                          vertex(x1, y1, c.top_right, uv.u1, uv.v0), vertex(x0, y1, c.top_left, uv.u0, uv.v0)},
                         {0, 1, 2, 0, 2, 3}, colors != nullptr);
}

// The same rectangle with SNORM16X2 texture coordinates, 0 to 1 as 0 to 32767.
sl_mesh snorm_quad(float x, float y, float w, float h) {
    struct SnormVertex {
        float x, y, z;
        int16_t u, v;
    };
    static const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_SNORM16X2, 12},
    };
    const float x0 = clip_x(x), x1 = clip_x(x + w), y0 = clip_y(y + h), y1 = clip_y(y);
    const SnormVertex vertices[] = {
        {x0, y0, 0.5f, 0, 32767}, {x1, y0, 0.5f, 32767, 32767}, {x1, y1, 0.5f, 32767, 0}, {x0, y1, 0.5f, 0, 0}};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc desc{};
    desc.vertex_count = 4;
    desc.vertex_stride = sizeof(SnormVertex);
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

sl_texture_binding bind(sl_texture texture, sl_filter filter = SL_FILTER_NEAREST, sl_wrap wrap = SL_WRAP_CLAMP) {
    sl_texture_binding b{};
    b.texture = texture;
    b.sampler.wrap_u = b.sampler.wrap_v = wrap;
    b.sampler.min_filter = b.sampler.mag_filter = b.sampler.mip_filter = filter;
    return b;
}

uint8_t byte(int value) { return static_cast<uint8_t>(value); }

void put_565(std::vector<uint8_t>& out, uint32_t r5, uint32_t g6, uint32_t b5) {
    const uint32_t v = r5 << 11 | g6 << 5 | b5;
    out.push_back(static_cast<uint8_t>(v & 0xffu));
    out.push_back(static_cast<uint8_t>(v >> 8));
}

// One BC1 block: two RGB565 endpoints, then a 2-bit index per texel, row by row from the top left.
void put_block(std::vector<uint8_t>& out, uint16_t e0, uint16_t e1, const uint8_t (&indices)[16]) {
    out.push_back(static_cast<uint8_t>(e0 & 0xffu));
    out.push_back(static_cast<uint8_t>(e0 >> 8));
    out.push_back(static_cast<uint8_t>(e1 & 0xffu));
    out.push_back(static_cast<uint8_t>(e1 >> 8));
    for (uint32_t row = 0; row < 4; ++row) {
        uint32_t bits = 0;
        for (uint32_t col = 0; col < 4; ++col)
            bits |= uint32_t{indices[row * 4 + col]} << (2 * col);
        out.push_back(static_cast<uint8_t>(bits));
    }
}

void put_rgba(std::vector<uint8_t>& out, int r, int g, int b, int a) {
    out.push_back(byte(r));
    out.push_back(byte(g));
    out.push_back(byte(b));
    out.push_back(byte(a));
}

// 4 x 4 texels: red rising to the right, green rising downwards, and a white top left that shows which way the
// texture faces.
std::vector<uint8_t> ramps() {
    std::vector<uint8_t> texels;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            if (x == 0 && y == 0)
                put_rgba(texels, 255, 255, 255, 255);
            else
                put_rgba(texels, 63 + 64 * x, 63 + 64 * y, 0, 255);
        }
    return texels;
}

void draw_textured(sl_frame* frame, sl_view view, sl_mesh mesh, sl_material material, sl_texture_binding texture,
                   sl_vec4 color = white) {
    Draw d{mesh, material, color};
    d.texture = texture;
    draw(frame, view, d);
}

} // namespace

// Each format in a cell of its own, magnified with nearest filtering and blended over the clear color so that alpha
// shows. Top: RGBA8 (the last row's alpha falling to the right), R8 (a ramp in every channel, alpha too) and RG8 (red
// rising to the right in r, g and b, alpha falling downwards). Bottom: RGB565 (red, green and blue ramps, then white,
// yellow, cyan and magenta), BC1 in four blocks (red to blue, a white and green checker, a three-color block with
// its transparent texels on the diagonals, and cyan fading to black by rows), and RGBA8 again through SNORM16X2
// texture coordinates.
SCENE(texture_formats) {
    std::vector<uint8_t> rgba;
    const int colors[8][3] = {{255, 0, 0},   {0, 255, 0},   {0, 0, 255},   {255, 255, 255},
                              {0, 255, 255}, {255, 0, 255}, {255, 255, 0}, {0, 0, 0}};
    for (const auto& c : colors)
        put_rgba(rgba, c[0], c[1], c[2], 255);
    for (int x = 0; x < 4; ++x)
        put_rgba(rgba, 64 * (x + 1) - 1, 64 * (x + 1) - 1, 64 * (x + 1) - 1, 255);
    for (const int alpha : {255, 191, 128, 64})
        put_rgba(rgba, 255, 128, 0, alpha);

    std::vector<uint8_t> r8, rg8, rgb565, bc1;
    for (int i = 0; i < 16; ++i)
        r8.push_back(byte(i * 17));
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            rg8.push_back(byte(x * 85));
            rg8.push_back(byte(255 - y * 64));
        }
    const uint32_t ramp5[4] = {0, 10, 21, 31}, ramp6[4] = {0, 21, 42, 63};
    for (uint32_t x = 0; x < 4; ++x)
        put_565(rgb565, ramp5[x], 0, 0);
    for (uint32_t x = 0; x < 4; ++x)
        put_565(rgb565, 0, ramp6[x], 0);
    for (uint32_t x = 0; x < 4; ++x)
        put_565(rgb565, 0, 0, ramp5[x]);
    put_565(rgb565, 31, 63, 31);
    put_565(rgb565, 31, 63, 0);
    put_565(rgb565, 0, 63, 31);
    put_565(rgb565, 31, 0, 31);

    // In four-color blocks the first endpoint is the larger: 0 and 1 are the ends, 2 and 3 a third and two thirds of
    // the way. In three-color blocks it is not: 2 is halfway and 3 is transparent black.
    const uint8_t gradient[16] = {0, 2, 3, 1, 0, 2, 3, 1, 0, 2, 3, 1, 0, 2, 3, 1};
    const uint8_t checker[16] = {0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0};
    const uint8_t diagonals[16] = {3, 0, 0, 3, 1, 3, 3, 1, 1, 3, 3, 1, 3, 2, 2, 3};
    const uint8_t rows[16] = {0, 0, 0, 0, 2, 2, 2, 2, 3, 3, 3, 3, 1, 1, 1, 1};
    put_block(bc1, 0xf800, 0x001f, gradient);  // red to blue
    put_block(bc1, 0xffff, 0x07e0, checker);   // white and green
    put_block(bc1, 0x001f, 0xffe0, diagonals); // blue, yellow, gray halfway, transparent
    put_block(bc1, 0x07ff, 0x0000, rows);      // cyan to black

    const sl_texture textures[] = {
        texture(4, 4, SL_TEXTURE_RGBA8, rgba.data()), texture(4, 4, SL_TEXTURE_R8, r8.data()),
        texture(4, 4, SL_TEXTURE_RG8, rg8.data()),    texture(4, 4, SL_TEXTURE_RGB565, rgb565.data()),
        texture(8, 8, SL_TEXTURE_BC1, bc1.data()),    texture(4, 4, SL_TEXTURE_RGBA8, rgba.data()),
    };
    const float columns[3] = {4, 56, 108}, tops[2] = {8, 64};
    sl_mesh meshes[6];
    for (int i = 0; i < 6; ++i)
        meshes[i] =
            i == 5 ? snorm_quad(columns[i % 3], tops[i / 3], 48, 48) : quad(columns[i % 3], tops[i / 3], 48, 48);
    const sl_material blended = material(SL_BLEND_ALPHA);
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view({0.2f, 0.3f, 0.4f, 1});
        const sl_view v = sl_frame_view(f, &desc);
        for (int i = 0; i < 6; ++i)
            draw_textured(f, v, meshes[i], blended, bind(textures[i]));
    });
}

// The same 4 x 4 texture three times over in each direction, its coordinates running from -1 to 2: repeat at the top
// left, clamp at the top right, mirror at the bottom left, and at the bottom right clamp across and repeat down.
SCENE(texture_wraps) {
    const std::vector<uint8_t> texels = ramps();
    const sl_texture t = texture(4, 4, SL_TEXTURE_RGBA8, texels.data());
    const UvRect beyond{-1, -1, 2, 2};
    const sl_mesh cells[4] = {quad(6, 8, 72, 48, beyond), quad(82, 8, 72, 48, beyond), quad(6, 64, 72, 48, beyond),
                              quad(82, 64, 72, 48, beyond)};
    sl_texture_binding bindings[4] = {
        bind(t, SL_FILTER_NEAREST, SL_WRAP_REPEAT), bind(t, SL_FILTER_NEAREST, SL_WRAP_CLAMP),
        bind(t, SL_FILTER_NEAREST, SL_WRAP_MIRROR), bind(t, SL_FILTER_NEAREST, SL_WRAP_CLAMP)};
    bindings[3].sampler.wrap_v = SL_WRAP_REPEAT;
    const sl_material opaque = material();
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        for (int i = 0; i < 4; ++i)
            draw_textured(f, v, cells[i], opaque, bindings[i]);
    });
}

// A 4 x 4 texture magnified twelve times: nearest on the left, linear in the middle, and on the right nearest when
// minified but linear when magnified, which is what applies here.
SCENE(texture_filters, 2, 0.02) {
    const std::vector<uint8_t> texels = ramps();
    const sl_texture t = texture(4, 4, SL_TEXTURE_RGBA8, texels.data());
    const sl_mesh cells[3] = {quad(4, 36, 48, 48), quad(56, 36, 48, 48), quad(108, 36, 48, 48)};
    sl_texture_binding bindings[3] = {bind(t, SL_FILTER_NEAREST), bind(t, SL_FILTER_LINEAR),
                                      bind(t, SL_FILTER_NEAREST)};
    bindings[2].sampler.mag_filter = SL_FILTER_LINEAR;
    const sl_material opaque = material();
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        for (int i = 0; i < 3; ++i)
            draw_textured(f, v, cells[i], opaque, bindings[i]);
    });
}

// A 64 x 64 texture whose seven levels are each one color: red, green, blue, yellow, magenta, cyan, white. The top
// row draws it at 64, 32, 16, 8 and 4 pixels, so levels 0 to 4. The bottom row draws 32-pixel squares, level 1 by
// size, with a bias of 1 (blue), a bias of -1 (red) and a smallest level of 3 (yellow); then an 8-pixel square held to
// levels 0 and 1 (green) and a 16-pixel one blending levels 2 and 3 halfway (gray).
SCENE(texture_mips) {
    const int colors[7][3] = {{255, 0, 0},   {0, 255, 0},   {0, 0, 255},    {255, 255, 0},
                              {255, 0, 255}, {0, 255, 255}, {255, 255, 255}};
    std::vector<uint8_t> texels;
    for (uint32_t level = 0, side = 64; level < 7; ++level, side /= 2)
        for (uint32_t i = 0; i < side * side; ++i)
            put_rgba(texels, colors[level][0], colors[level][1], colors[level][2], 255);
    const sl_texture t = texture(64, 64, SL_TEXTURE_RGBA8, texels.data(), 7);

    struct Cell {
        float x, y, side;
        float bias, min_lod, max_lod;
        sl_filter mip_filter;
    };
    const Cell cells[] = {
        {4, 4, 64, 0, 0, 0, SL_FILTER_NEAREST},    {76, 4, 32, 0, 0, 0, SL_FILTER_NEAREST},
        {116, 4, 16, 0, 0, 0, SL_FILTER_NEAREST},  {140, 4, 8, 0, 0, 0, SL_FILTER_NEAREST},
        {152, 4, 4, 0, 0, 0, SL_FILTER_NEAREST},   {4, 80, 32, 1, 0, 0, SL_FILTER_NEAREST},
        {40, 80, 32, -1, 0, 0, SL_FILTER_NEAREST}, {76, 80, 32, 0, 3, 6, SL_FILTER_NEAREST},
        {112, 80, 8, 0, 0, 1, SL_FILTER_NEAREST},  {128, 80, 16, 0.5f, 0, 0, SL_FILTER_LINEAR},
    };
    constexpr int count = static_cast<int>(sizeof cells / sizeof cells[0]);
    sl_mesh meshes[count];
    sl_texture_binding bindings[count];
    for (int i = 0; i < count; ++i) {
        meshes[i] = quad(cells[i].x, cells[i].y, cells[i].side, cells[i].side);
        bindings[i] = bind(t, SL_FILTER_LINEAR);
        bindings[i].sampler.mip_filter = cells[i].mip_filter;
        bindings[i].sampler.lod_bias = cells[i].bias;
        bindings[i].sampler.min_lod = cells[i].min_lod;
        bindings[i].sampler.max_lod = cells[i].max_lod;
    }
    const sl_material opaque = material();
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view({0.15f, 0.15f, 0.15f, 1});
        const sl_view v = sl_frame_view(f, &desc);
        for (int i = 0; i < count; ++i)
            draw_textured(f, v, meshes[i], opaque, bindings[i]);
    });
}

// A white and gray checker times color: on the left a quad's vertex colors (red, green, blue and white corners), on
// the right a draw color of orange. Below, two rows of single-pixel points, each sampling the checker at its own
// coordinates: yellow ones with a color attribute, then white ones without.
SCENE(texture_modulation, 2, 0.01) {
    std::vector<uint8_t> texels;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const int v = (x + y) % 2 ? 128 : 255;
            put_rgba(texels, v, v, v, 255);
        }
    const sl_texture t = texture(4, 4, SL_TEXTURE_RGBA8, texels.data());
    const Corners corners{{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
    const sl_mesh left = quad(4, 8, 72, 72, {0, 0, 1, 1}, &corners), right = quad(84, 8, 72, 72);
    const auto points = [](float y, bool colored) {
        std::vector<TexturedVertex> vertices;
        for (int i = 0; i < 32; ++i) {
            const float x = 4.5f + 5.0f * static_cast<float>(i);
            const float u = (static_cast<float>(i % 4) + 0.5f) / 4.0f;
            vertices.push_back({clip_x(x), clip_y(y + 0.5f), 0.5f, 1, 1, 0, 1, u, 0.125f});
        }
        return textured_mesh(vertices, {}, colored, SL_PRIMITIVE_POINTS);
    };
    const sl_mesh yellow = points(96, true), plain = points(106, false);
    const sl_material opaque = material();
    const sl_texture_binding b = bind(t);
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(f, &desc);
        draw_textured(f, v, left, opaque, b);
        draw_textured(f, v, right, opaque, b, {1, 0.5f, 0, 1});
        draw_textured(f, v, yellow, opaque, b);
        draw_textured(f, v, plain, opaque, b);
    });
}

// An 8 x 8 disc whose middle is opaque and whose ring has alpha 0.4, around texels of alpha 0. Left: opaque, cut
// below 0.5, so the middle alone. Middle: blended and cut below 0.25, so the ring blends. Right: the same with a
// draw color of alpha 0.6, so the ring's 0.24 is cut and the middle blends at 0.6.
SCENE(texture_alpha_cutoff) {
    std::vector<uint8_t> texels;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            const float d = std::hypot(static_cast<float>(x) - 3.5f, static_cast<float>(y) - 3.5f);
            put_rgba(texels, 255, 200, 64, d < 2.0f ? 255 : d < 3.6f ? 102 : 0);
        }
    const sl_texture t = texture(8, 8, SL_TEXTURE_RGBA8, texels.data());
    const sl_mesh cells[3] = {quad(4, 36, 48, 48), quad(56, 36, 48, 48), quad(108, 36, 48, 48)};
    const sl_material cut = material(SL_BLEND_OPAQUE, SL_CULL_BACK, 0, 0.5f),
                      blended = material(SL_BLEND_ALPHA, SL_CULL_BACK, 0, 0.25f);
    const sl_texture_binding b = bind(t);
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view({0.3f, 0.0f, 0.3f, 1});
        const sl_view v = sl_frame_view(f, &desc);
        draw_textured(f, v, cells[0], cut, b);
        draw_textured(f, v, cells[1], blended, b);
        draw_textured(f, v, cells[2], blended, b, {1, 1, 1, 0.6f});
    });
}
