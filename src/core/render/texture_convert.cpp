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

} // namespace

void rgb565_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    const size_t count = size_t{width} * height;
    for (size_t i = 0; i < count; ++i)
        store(out + i * 4, expand565(load_le16(in + i * 2)));
}

void bc1_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    const uint32_t blocks_x = (width + 3) / 4, blocks_y = (height + 3) / 4;
    for (uint32_t by = 0; by < blocks_y; ++by) {
        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            const uint8_t* block = in + (size_t{by} * blocks_x + bx) * 8;
            const uint16_t e0 = load_le16(block), e1 = load_le16(block + 2);
            Rgba colors[4] = {expand565(e0), expand565(e1), {}, {}};
            if (e0 > e1) {
                colors[2] = mix(colors[0], colors[1], 2, 1);
                colors[3] = mix(colors[0], colors[1], 1, 2);
            } else {
                colors[2] = mix(colors[0], colors[1], 1, 1);
                colors[3] = {0, 0, 0, 0};
            }
            for (uint32_t y = 0; y < 4 && by * 4 + y < height; ++y) {
                const uint32_t row = block[4 + y];
                for (uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x)
                    store(out + ((size_t{by} * 4 + y) * width + bx * 4 + x) * 4, colors[(row >> (2 * x)) & 3u]);
            }
        }
    }
}

} // namespace sonar::render
