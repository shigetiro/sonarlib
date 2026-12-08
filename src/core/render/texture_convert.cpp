// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/texture_convert.hpp"

#include <cstddef>

namespace sonar::render {
namespace {

struct Rgba {
    uint8_t r, g, b, a;
};

uint16_t load_le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

Rgba expand565(uint16_t v) {
    const uint32_t r = uint32_t{v} >> 11, g = (uint32_t{v} >> 5) & 63u, b = uint32_t{v} & 31u;
    return {static_cast<uint8_t>((r << 3) | (r >> 2)), static_cast<uint8_t>((g << 2) | (g >> 4)),
            static_cast<uint8_t>((b << 3) | (b >> 2)), 255};
}

// (weight_a * a + weight_b * b) / (weight_a + weight_b), rounded to nearest.
uint8_t mix(uint8_t a, uint8_t b, uint32_t weight_a, uint32_t weight_b) {
    const uint32_t total = weight_a + weight_b;
    return static_cast<uint8_t>((weight_a * a + weight_b * b + total / 2) / total);
}

Rgba mix(Rgba a, Rgba b, uint32_t weight_a, uint32_t weight_b) {
    return {mix(a.r, b.r, weight_a, weight_b), mix(a.g, b.g, weight_a, weight_b), mix(a.b, b.b, weight_a, weight_b),
            255};
}

void store(uint8_t* out, Rgba c) {
    out[0] = c.r;
    out[1] = c.g;
    out[2] = c.b;
    out[3] = c.a;
}

// A BC1 color block's 16 texels, row by row: two RGB565 endpoints, then 2 bits a texel, the first in the lowest bits.
// When the first endpoint is larger, or always with four_colors (BC2's and BC3's), the other two colors lie a third
// and two thirds of the way to the second; otherwise the third is halfway and the fourth transparent black.
void color_block(const uint8_t* block, bool four_colors, Rgba* texels) {
    const uint16_t e0 = load_le16(block), e1 = load_le16(block + 2);
    Rgba colors[4] = {expand565(e0), expand565(e1), {}, {}};
    if (four_colors || e0 > e1) {
        colors[2] = mix(colors[0], colors[1], 2, 1);
        colors[3] = mix(colors[0], colors[1], 1, 2);
    } else {
        colors[2] = mix(colors[0], colors[1], 1, 1);
        colors[3] = {0, 0, 0, 0};
    }
    for (uint32_t i = 0; i < 16; ++i)
        texels[i] = colors[(block[4 + i / 4] >> (2 * (i % 4))) & 3u];
}

// One level's 4 x 4 blocks of block_bytes each, row by row, decoded by decode(block, texels) into RGBA8, the texels
// of edge blocks past the level's sides dropped.
template <class Decode>
void decode_blocks(const uint8_t* in, uint32_t block_bytes, uint32_t width, uint32_t height, uint8_t* out,
                   Decode decode) {
    const uint32_t blocks_x = (width + 3) / 4, blocks_y = (height + 3) / 4;
    Rgba texels[16];
    for (uint32_t by = 0; by < blocks_y; ++by)
        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            decode(in + (size_t{by} * blocks_x + bx) * block_bytes, texels);
            for (uint32_t y = 0; y < 4 && by * 4 + y < height; ++y)
                for (uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x)
                    store(out + ((size_t{by} * 4 + y) * width + bx * 4 + x) * 4, texels[y * 4 + x]);
        }
}

} // namespace

void rgb565_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    const size_t count = size_t{width} * height;
    for (size_t i = 0; i < count; ++i)
        store(out + i * 4, expand565(load_le16(in + i * 2)));
}

void rgba4444_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    const size_t count = size_t{width} * height;
    for (size_t i = 0; i < count; ++i) {
        const uint16_t v = load_le16(in + i * 2);
        const auto r = static_cast<uint8_t>(((v >> 12) & 0xFu) * 17u);
        const auto g = static_cast<uint8_t>(((v >> 8) & 0xFu) * 17u);
        const auto b = static_cast<uint8_t>(((v >> 4) & 0xFu) * 17u);
        const auto a = static_cast<uint8_t>((v & 0xFu) * 17u);
        store(out + i * 4, {r, g, b, a});
    }
}

void rgb5a1_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    const size_t count = size_t{width} * height;
    for (size_t i = 0; i < count; ++i) {
        const uint16_t v = load_le16(in + i * 2);
        const uint32_t r = (uint32_t{v} >> 11) & 31u;
        const uint32_t g = (uint32_t{v} >> 6) & 31u;
        const uint32_t b = (uint32_t{v} >> 1) & 31u;
        const uint8_t a = (v & 1u) ? 255 : 0;
        store(out + i * 4, {static_cast<uint8_t>((r << 3) | (r >> 2)), static_cast<uint8_t>((g << 3) | (g >> 2)),
                            static_cast<uint8_t>((b << 3) | (b >> 2)), a});
    }
}

void bc1_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    decode_blocks(in, 8, width, height, out,
                  [](const uint8_t* block, Rgba* texels) { color_block(block, false, texels); });
}

void bc2_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    decode_blocks(in, 16, width, height, out, [](const uint8_t* block, Rgba* texels) {
        color_block(block + 8, true, texels);
        uint8_t alphas[16];
        bc2_alphas(block, alphas);
        for (uint32_t i = 0; i < 16; ++i)
            texels[i].a = alphas[i];
    });
}

void bc3_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    decode_blocks(in, 16, width, height, out, [](const uint8_t* block, Rgba* texels) {
        color_block(block + 8, true, texels);
        uint8_t alphas[16];
        bc3_alphas(block, alphas);
        for (uint32_t i = 0; i < 16; ++i)
            texels[i].a = alphas[i];
    });
}

void bc1_alphas(const uint8_t* block, uint8_t* alphas) {
    const bool four_colors = load_le16(block) > load_le16(block + 2);
    for (uint32_t i = 0; i < 16; ++i)
        alphas[i] = !four_colors && ((block[4 + i / 4] >> (2 * (i % 4))) & 3u) == 3u ? 0 : 255;
}

void bc2_alphas(const uint8_t* block, uint8_t* alphas) {
    for (uint32_t i = 0; i < 16; ++i)
        alphas[i] = static_cast<uint8_t>(((block[i / 2] >> (4 * (i & 1))) & 15u) * 17);
}

void bc3_alphas(const uint8_t* block, uint8_t* alphas) {
    const uint8_t a0 = block[0], a1 = block[1];
    uint8_t values[8] = {a0, a1};
    if (a0 > a1) {
        for (uint32_t i = 2; i < 8; ++i)
            values[i] = mix(a0, a1, 8 - i, i - 1);
    } else {
        for (uint32_t i = 2; i < 6; ++i)
            values[i] = mix(a0, a1, 6 - i, i - 1);
        values[6] = 0;
        values[7] = 255;
    }
    uint64_t indices = 0;
    for (uint32_t i = 0; i < 6; ++i)
        indices |= uint64_t{block[2 + i]} << (8 * i);
    for (uint32_t i = 0; i < 16; ++i)
        alphas[i] = values[(indices >> (3 * i)) & 7u];
}

} // namespace sonar::render
