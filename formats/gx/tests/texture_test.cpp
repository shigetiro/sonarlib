// SPDX-License-Identifier: GPL-3.0-or-later
// GX texture decoding (texture.h): tile sizes, texel placement across tiles and padding, each format's values to
// RGBA8 and to its native target, palettes, CMPR as the GameCube decodes it and as BC1, refused arguments, and
// texture maps from the registers.
#include <sonar/fmt/gx/texture.h>

#include "sl_test.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

extern "C" int sl_test_gx_texture_c(void);

namespace {

struct Rgba {
    int r, g, b, a;
    bool operator==(const Rgba&) const = default;
};

sl_gx_texture texture(sl_gx_texture_format format, uint32_t width, uint32_t height, const std::vector<uint8_t>& data) {
    sl_gx_texture t{};
    t.format = format;
    t.width = width;
    t.height = height;
    t.data = data.data();
    t.size = data.size();
    return t;
}

std::vector<uint8_t> decode(const sl_gx_texture& t, sl_gx_target target) {
    const size_t size = sl_gx_texture_decoded_size(&t, target);
    REQUIRE(size != 0);
    std::vector<uint8_t> out(size);
    REQUIRE_EQ(sl_gx_texture_decode(&t, target, out.data(), out.size()), size);
    return out;
}

Rgba at(const std::vector<uint8_t>& rgba, uint32_t width, uint32_t x, uint32_t y) {
    const uint8_t* p = rgba.data() + (size_t{y} * width + x) * 4;
    return {p[0], p[1], p[2], p[3]};
}

// A palette of big-endian 16-bit entries.
std::vector<uint8_t> be16s(std::initializer_list<uint16_t> values) {
    std::vector<uint8_t> out;
    for (uint16_t v : values) {
        out.push_back(static_cast<uint8_t>(v >> 8));
        out.push_back(static_cast<uint8_t>(v));
    }
    return out;
}

// One texel of a 16-bit format decoded to RGBA8.
Rgba rgba16(sl_gx_texture_format format, uint16_t value) {
    std::vector<uint8_t> data(32);
    data[0] = static_cast<uint8_t>(value >> 8);
    data[1] = static_cast<uint8_t>(value);
    const auto out = decode(texture(format, 1, 1, data), SL_GX_TARGET_RGBA8);
    return at(out, 1, 0, 0);
}

} // namespace

TEST_CASE("gx texture: sizes round up to whole tiles") {
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_I4, 1, 1), size_t{32});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_I4, 9, 8), size_t{64});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_I8, 8, 5), size_t{64});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_IA4, 16, 4), size_t{64});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_IA8, 5, 4), size_t{64});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_RGB565, 4, 4), size_t{32});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_RGB5A3, 8, 8), size_t{128});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_RGBA8, 4, 4), size_t{64});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_RGBA8, 5, 5), size_t{256});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_CI4, 8, 9), size_t{64});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_CI8, 8, 4), size_t{32});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_CI14X2, 4, 8), size_t{64});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_CMPR, 16, 16), size_t{128});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_CMPR, 1024, 1024), size_t{1024 * 1024 / 2});
    CHECK_EQ(sl_gx_texture_size(static_cast<sl_gx_texture_format>(7), 4, 4), size_t{0});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_I8, 0, 4), size_t{0});
    CHECK_EQ(sl_gx_texture_size(SL_GX_TF_I8, 4, 1025), size_t{0});
}

TEST_CASE("gx texture: each format's native target") {
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_I4), SL_GX_TARGET_R8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_I8), SL_GX_TARGET_R8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_IA4), SL_GX_TARGET_RG8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_IA8), SL_GX_TARGET_RG8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_RGB565), SL_GX_TARGET_RGB565);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_RGB5A3), SL_GX_TARGET_RGBA8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_RGBA8), SL_GX_TARGET_RGBA8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_CI4), SL_GX_TARGET_INDEX8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_CI8), SL_GX_TARGET_INDEX8);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_CI14X2), SL_GX_TARGET_INDEX16);
    CHECK_EQ(sl_gx_native_target(SL_GX_TF_CMPR), SL_GX_TARGET_BC1);
}

TEST_CASE("gx texture: I4 places nibbles left to right, tile by tile") {
    std::vector<uint8_t> data(64);
    data[0] = 0x1F;  // (0, 0) and (1, 0)
    data[4] = 0x20;  // (0, 1)
    data[31] = 0x0C; // (7, 7)
    data[32] = 0x80; // the second tile's (8, 0)
    const sl_gx_texture t = texture(SL_GX_TF_I4, 16, 8, data);
    const auto r8 = decode(t, SL_GX_TARGET_R8);
    CHECK_EQ(r8.size(), size_t{128});
    CHECK_EQ(r8[0], 0x11);
    CHECK_EQ(r8[1], 0xFF);
    CHECK_EQ(r8[16], 0x22);
    CHECK_EQ(r8[7 * 16 + 7], 0xCC);
    CHECK_EQ(r8[8], 0x88);
    CHECK_EQ(r8[9], 0x00);
    // To RGBA8 the intensity is in every channel, alpha too, as GX samples it.
    const auto rgba = decode(t, SL_GX_TARGET_RGBA8);
    CHECK(at(rgba, 16, 1, 0) == (Rgba{0xFF, 0xFF, 0xFF, 0xFF}));
    CHECK(at(rgba, 16, 8, 0) == (Rgba{0x88, 0x88, 0x88, 0x88}));
}

TEST_CASE("gx texture: texels in a tile's padding are skipped") {
    // 5 x 3 of I8 is one 8 x 4 tile; texel (x, y) is byte y * 8 + x.
    std::vector<uint8_t> data(32);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<uint8_t>(i);
    const auto r8 = decode(texture(SL_GX_TF_I8, 5, 3, data), SL_GX_TARGET_R8);
    REQUIRE_EQ(r8.size(), size_t{15});
    for (uint32_t y = 0; y < 3; ++y)
        for (uint32_t x = 0; x < 5; ++x)
            CHECK_EQ(r8[y * 5 + x], y * 8 + x);

    // 6 x 5 of RGB565 is 2 x 2 tiles of 4 x 4; the value is the texel's tile and place in it.
    std::vector<uint8_t> tiles(128);
    for (uint32_t tile = 0; tile < 4; ++tile)
        for (uint32_t i = 0; i < 16; ++i)
            tiles[tile * 32 + i * 2 + 1] = static_cast<uint8_t>(tile << 4 | i);
    const auto rgb = decode(texture(SL_GX_TF_RGB565, 6, 5, tiles), SL_GX_TARGET_RGB565);
    REQUIRE_EQ(rgb.size(), size_t{60});
    for (uint32_t y = 0; y < 5; ++y) {
        for (uint32_t x = 0; x < 6; ++x) {
            const uint32_t tile = (y / 4) * 2 + x / 4, i = (y % 4) * 4 + x % 4;
            CHECK_EQ(rgb[(y * 6 + x) * 2], tile << 4 | i);
            CHECK_EQ(rgb[(y * 6 + x) * 2 + 1], 0);
        }
    }
}

TEST_CASE("gx texture: IA4 and IA8 keep alpha first in the encoding, second in RG8") {
    std::vector<uint8_t> ia4(32);
    ia4[0] = 0x3C; // alpha 3, intensity C
    const sl_gx_texture t4 = texture(SL_GX_TF_IA4, 1, 1, ia4);
    const auto rg4 = decode(t4, SL_GX_TARGET_RG8);
    CHECK_EQ(rg4[0], 0xCC);
    CHECK_EQ(rg4[1], 0x33);
    CHECK(at(decode(t4, SL_GX_TARGET_RGBA8), 1, 0, 0) == (Rgba{0xCC, 0xCC, 0xCC, 0x33}));

    std::vector<uint8_t> ia8(32);
    ia8[2] = 0x40; // the second texel: alpha 0x40, intensity 0x90
    ia8[3] = 0x90;
    const sl_gx_texture t8 = texture(SL_GX_TF_IA8, 2, 1, ia8);
    const auto rg8 = decode(t8, SL_GX_TARGET_RG8);
    CHECK_EQ(rg8[2], 0x90);
    CHECK_EQ(rg8[3], 0x40);
    CHECK(at(decode(t8, SL_GX_TARGET_RGBA8), 2, 1, 0) == (Rgba{0x90, 0x90, 0x90, 0x40}));
}

TEST_CASE("gx texture: RGB565 expands to 8 bits and keeps its bits in the native target") {
    CHECK(rgba16(SL_GX_TF_RGB565, 0xF800) == (Rgba{255, 0, 0, 255}));
    CHECK(rgba16(SL_GX_TF_RGB565, 0x07E0) == (Rgba{0, 255, 0, 255}));
    CHECK(rgba16(SL_GX_TF_RGB565, 0x001F) == (Rgba{0, 0, 255, 255}));
    CHECK(rgba16(SL_GX_TF_RGB565, 0x8410) == (Rgba{132, 130, 132, 255}));
    const std::vector<uint8_t> data = [] {
        std::vector<uint8_t> d(32);
        d[0] = 0xF8;
        d[1] = 0x1F;
        return d;
    }();
    const auto native = decode(texture(SL_GX_TF_RGB565, 1, 1, data), SL_GX_TARGET_RGB565);
    CHECK_EQ(native[0], 0x1F);
    CHECK_EQ(native[1], 0xF8);
}

TEST_CASE("gx texture: RGB5A3 is RGB555 opaque, or 3 bits of alpha and RGB444") {
    CHECK(rgba16(SL_GX_TF_RGB5A3, 0xFC00) == (Rgba{255, 0, 0, 255}));
    CHECK(rgba16(SL_GX_TF_RGB5A3, 0x8421) == (Rgba{8, 8, 8, 255}));
    CHECK(rgba16(SL_GX_TF_RGB5A3, 0x7F00) == (Rgba{255, 0, 0, 255}));
    CHECK(rgba16(SL_GX_TF_RGB5A3, 0x3ABC) == (Rgba{170, 187, 204, 109}));
    CHECK(rgba16(SL_GX_TF_RGB5A3, 0x1000) == (Rgba{0, 0, 0, 36}));
    CHECK(rgba16(SL_GX_TF_RGB5A3, 0x0000) == (Rgba{0, 0, 0, 0}));
}

TEST_CASE("gx texture: RGBA8 reads AR pairs, then GB pairs, in each 64-byte tile") {
    std::vector<uint8_t> data(128);
    // Texel 0 of the first tile, texel 5 (1, 1) of it, and texel 0 of the second, at (4, 0).
    const auto set = [&](size_t tile, size_t i, Rgba c) {
        uint8_t* p = data.data() + tile * 64;
        p[2 * i] = static_cast<uint8_t>(c.a);
        p[2 * i + 1] = static_cast<uint8_t>(c.r);
        p[32 + 2 * i] = static_cast<uint8_t>(c.g);
        p[32 + 2 * i + 1] = static_cast<uint8_t>(c.b);
    };
    set(0, 0, {0x22, 0x33, 0x44, 0x11});
    set(0, 5, {1, 2, 3, 4});
    set(1, 0, {0xAA, 0xBB, 0xCC, 0xDD});
    const auto rgba = decode(texture(SL_GX_TF_RGBA8, 8, 4, data), SL_GX_TARGET_RGBA8);
    CHECK(at(rgba, 8, 0, 0) == (Rgba{0x22, 0x33, 0x44, 0x11}));
    CHECK(at(rgba, 8, 1, 1) == (Rgba{1, 2, 3, 4}));
    CHECK(at(rgba, 8, 4, 0) == (Rgba{0xAA, 0xBB, 0xCC, 0xDD}));
    CHECK(at(rgba, 8, 3, 0) == (Rgba{0, 0, 0, 0}));
}

TEST_CASE("gx texture: CI formats decode to indices, or through a palette") {
    std::vector<uint8_t> ci4(32);
    ci4[0] = 0x12; // indices 1 and 2
    ci4[1] = 0x30; // 3 is past the palette
    sl_gx_texture t = texture(SL_GX_TF_CI4, 4, 1, ci4);
    CHECK_EQ(sl_gx_texture_decoded_size(&t, SL_GX_TARGET_RGBA8), size_t{0}); // no palette
    const auto index8 = decode(t, SL_GX_TARGET_INDEX8);
    CHECK_EQ(index8[0], 1);
    CHECK_EQ(index8[1], 2);
    CHECK_EQ(index8[2], 3);

    const auto palette = be16s({0x0000, 0xF800, 0x8000});
    t.tlut = palette.data();
    t.tlut_format = SL_GX_TL_RGB565;
    t.tlut_count = 3;
    const auto rgba = decode(t, SL_GX_TARGET_RGBA8);
    CHECK(at(rgba, 4, 0, 0) == (Rgba{255, 0, 0, 255}));
    CHECK(at(rgba, 4, 1, 0) == (Rgba{132, 0, 0, 255}));
    CHECK(at(rgba, 4, 2, 0) == (Rgba{0, 0, 0, 0})); // past the last entry
    CHECK(at(rgba, 4, 3, 0) == (Rgba{0, 0, 0, 255}));
    t.tlut_format = SL_GX_TL_RGB5A3;
    CHECK(at(decode(t, SL_GX_TARGET_RGBA8), 4, 1, 0) == (Rgba{0, 0, 0, 255}));

    std::vector<uint8_t> ci8(32);
    ci8[1] = 0x01;
    sl_gx_texture t8 = texture(SL_GX_TF_CI8, 2, 1, ci8);
    const auto ia = be16s({0x0000, 0x40C0});
    t8.tlut = ia.data();
    t8.tlut_format = SL_GX_TL_IA8;
    t8.tlut_count = 2;
    CHECK(at(decode(t8, SL_GX_TARGET_RGBA8), 2, 1, 0) == (Rgba{0xC0, 0xC0, 0xC0, 0x40}));

    // CI14X2 ignores the top 2 bits.
    std::vector<uint8_t> ci14(32);
    ci14[0] = 0xC0;
    ci14[1] = 0x05;
    ci14[2] = 0x3F;
    ci14[3] = 0xFF;
    const auto index16 = decode(texture(SL_GX_TF_CI14X2, 2, 1, ci14), SL_GX_TARGET_INDEX16);
    CHECK_EQ(index16[0], 0x05);
    CHECK_EQ(index16[1], 0x00);
    CHECK_EQ(index16[2], 0xFF);
    CHECK_EQ(index16[3], 0x3F);
}

TEST_CASE("gx texture: CI4 and CI8 fast RGBA8 paths match INDEX8 + TLUT across all formats and edge sizes") {
    const sl_gx_tlut_format tlut_fmts[] = {SL_GX_TL_IA8, SL_GX_TL_RGB565, SL_GX_TL_RGB5A3};
    const std::pair<uint32_t, uint32_t> dims[] = {{8, 8}, {16, 8}, {5, 7}, {11, 5}};

    // 200-entry palette (< 256) so CI8 exercises out-of-range indices >= tlut_count too; CI4 uses 12 entries.
    std::vector<uint8_t> pal_bytes(200 * 2);
    for (uint32_t i = 0; i < 200; ++i) {
        const uint16_t v = static_cast<uint16_t>((i * 0x1357u + 0x0246u) ^ (i & 1u ? 0x8000u : 0x0000u));
        pal_bytes[2 * i] = static_cast<uint8_t>(v >> 8);
        pal_bytes[2 * i + 1] = static_cast<uint8_t>(v);
    }

    for (sl_gx_tlut_format tfmt : tlut_fmts) {
        std::vector<uint8_t> pal_rgba(200 * 4);
        REQUIRE_EQ(sl_gx_tlut_decode(tfmt, pal_bytes.data(), 200, pal_rgba.data(), pal_rgba.size()), pal_rgba.size());

        for (auto [w, h] : dims) {
            for (sl_gx_texture_format fmt : {SL_GX_TF_CI4, SL_GX_TF_CI8}) {
                const size_t sz = sl_gx_texture_size(fmt, w, h);
                std::vector<uint8_t> src(sz);
                for (size_t i = 0; i < sz; ++i)
                    src[i] = static_cast<uint8_t>((i * 37u + w * 13u + h * 7u) & 0xFFu);

                sl_gx_texture t = texture(fmt, w, h, src);
                t.tlut = pal_bytes.data();
                t.tlut_format = tfmt;
                t.tlut_count = (fmt == SL_GX_TF_CI4) ? 12u : 200u;

                const auto indices = decode(t, SL_GX_TARGET_INDEX8);
                const auto rgba = decode(t, SL_GX_TARGET_RGBA8);
                REQUIRE_EQ(indices.size(), size_t{w} * h);
                REQUIRE_EQ(rgba.size(), size_t{w} * h * 4);

                for (size_t p = 0; p < indices.size(); ++p) {
                    const uint32_t idx = indices[p];
                    const Rgba got{rgba[p * 4], rgba[p * 4 + 1], rgba[p * 4 + 2], rgba[p * 4 + 3]};
                    const Rgba want = idx < t.tlut_count ? Rgba{pal_rgba[idx * 4], pal_rgba[idx * 4 + 1],
                                                                pal_rgba[idx * 4 + 2], pal_rgba[idx * 4 + 3]}
                                                         : Rgba{0, 0, 0, 0};
                    CHECK(got == want);
                }
            }
        }
    }
}

TEST_CASE("gx texture: palettes decode to RGBA8") {
    const auto entries = be16s({0x80FF, 0x07E0, 0x3ABC});
    std::array<uint8_t, 12> out{};
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_IA8, entries.data(), 1, out.data(), out.size()), size_t{4});
    CHECK((Rgba{out[0], out[1], out[2], out[3]}) == (Rgba{0xFF, 0xFF, 0xFF, 0x80}));
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_RGB565, entries.data(), 2, out.data(), out.size()), size_t{8});
    CHECK((Rgba{out[4], out[5], out[6], out[7]}) == (Rgba{0, 255, 0, 255}));
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_RGB5A3, entries.data(), 3, out.data(), out.size()), size_t{12});
    CHECK((Rgba{out[8], out[9], out[10], out[11]}) == (Rgba{170, 187, 204, 109}));

    out.fill(0x5A);
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_RGB5A3, entries.data(), 3, out.data(), 11), size_t{0});
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_RGB5A3, entries.data(), 0, out.data(), out.size()), size_t{0});
    CHECK_EQ(sl_gx_tlut_decode(static_cast<sl_gx_tlut_format>(3), entries.data(), 1, out.data(), out.size()),
             size_t{0});
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_IA8, nullptr, 1, out.data(), out.size()), size_t{0});
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_IA8, entries.data(), 1, nullptr, out.size()), size_t{0});
    CHECK_EQ(sl_gx_tlut_decode(SL_GX_TL_IA8, entries.data(), SL_GX_TLUT_MAX_ENTRIES + 1, out.data(), SIZE_MAX),
             size_t{0});
    CHECK_EQ(out[0], 0x5A);
}

namespace {

// CMPR test blocks: red to blue with 5:3 blends, and blue to red, whose 3-color mode averages and makes its last
// color transparent. Each row's indices are 0, 1, 2, 3 from the left.
constexpr std::array<uint8_t, 8> four_color = {0xF8, 0x00, 0x00, 0x1F, 0x1B, 0x1B, 0x1B, 0x1B};
constexpr std::array<uint8_t, 8> three_color = {0x00, 0x1F, 0xF8, 0x00, 0x1B, 0x1B, 0x1B, 0x1B};
// A block of c0 alone, with its rows' first texel index 1.
constexpr std::array<uint8_t, 8> solid(uint8_t hi, uint8_t lo) { return {hi, lo, 0x00, 0x00, 0x40, 0x40, 0x40, 0x40}; }

std::vector<uint8_t> cmpr_tile(const std::array<std::array<uint8_t, 8>, 4>& blocks) {
    std::vector<uint8_t> tile;
    for (const auto& b : blocks)
        tile.insert(tile.end(), b.begin(), b.end());
    return tile;
}

// The 2-bit index of texel (x, y) of a BC1 block, and its endpoints.
uint32_t bc1_index(const uint8_t* block, uint32_t x, uint32_t y) { return (block[4 + y] >> (2 * x)) & 3; }
uint32_t bc1_color(const uint8_t* block, int which) { return block[2 * which] | uint32_t{block[2 * which + 1]} << 8; }

} // namespace

TEST_CASE("gx texture: CMPR decodes as the GameCube blends its colors") {
    const auto data = cmpr_tile({four_color, three_color, solid(0x07, 0xE0), solid(0xFF, 0xFF)});
    const auto rgba = decode(texture(SL_GX_TF_CMPR, 8, 8, data), SL_GX_TARGET_RGBA8);
    // Top left: red, blue, then 5/8 and 3/8 of red.
    for (uint32_t y = 0; y < 4; ++y) {
        CHECK(at(rgba, 8, 0, y) == (Rgba{255, 0, 0, 255}));
        CHECK(at(rgba, 8, 1, y) == (Rgba{0, 0, 255, 255}));
        CHECK(at(rgba, 8, 2, y) == (Rgba{159, 0, 95, 255}));
        CHECK(at(rgba, 8, 3, y) == (Rgba{95, 0, 159, 255}));
    }
    // Top right: blue, red, the average, and the average transparent.
    CHECK(at(rgba, 8, 4, 0) == (Rgba{0, 0, 255, 255}));
    CHECK(at(rgba, 8, 5, 0) == (Rgba{255, 0, 0, 255}));
    CHECK(at(rgba, 8, 6, 0) == (Rgba{127, 0, 127, 255}));
    CHECK(at(rgba, 8, 7, 3) == (Rgba{127, 0, 127, 0}));
    // Bottom left is green, bottom right white; their c1 is black, at index 1.
    CHECK(at(rgba, 8, 0, 4) == (Rgba{0, 0, 0, 255}));
    CHECK(at(rgba, 8, 1, 4) == (Rgba{0, 255, 0, 255}));
    CHECK(at(rgba, 8, 7, 7) == (Rgba{255, 255, 255, 255}));

    // Partial-edge CMPR (5x5 and 7x6) matches the top-left crop of the full 8x8 tile.
    for (auto [w, h] : std::array<std::pair<uint32_t, uint32_t>, 2>{{{5, 5}, {7, 6}}}) {
        const auto crop = decode(texture(SL_GX_TF_CMPR, w, h, data), SL_GX_TARGET_RGBA8);
        REQUIRE_EQ(crop.size(), size_t{w} * h * 4);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
                CHECK(at(crop, w, x, y) == at(rgba, 8, x, y));
    }
}

TEST_CASE("gx texture: CMPR transcodes to BC1 block by block") {
    // 12 x 4: the first tile's top blocks, then the second's top left; the rest is padding.
    std::vector<uint8_t> data = cmpr_tile({four_color, three_color, solid(0x11, 0x11), solid(0x22, 0x22)});
    const auto second = cmpr_tile({solid(0x07, 0xE0), solid(0x33, 0x33), solid(0x44, 0x44), solid(0x55, 0x55)});
    data.insert(data.end(), second.begin(), second.end());
    const auto bc1 = decode(texture(SL_GX_TF_CMPR, 12, 4, data), SL_GX_TARGET_BC1);
    REQUIRE_EQ(bc1.size(), size_t{24});

    const uint8_t* first = bc1.data();
    CHECK_EQ(bc1_color(first, 0), 0xF800u);
    CHECK_EQ(bc1_color(first, 1), 0x001Fu);
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 4; ++x)
            CHECK_EQ(bc1_index(first, x, y), x);
    // BC1 keeps the order of the endpoints, and so the block's mode.
    CHECK_EQ(bc1_color(bc1.data() + 8, 0), 0x001Fu);
    CHECK_EQ(bc1_color(bc1.data() + 8, 1), 0xF800u);
    const uint8_t* third = bc1.data() + 16;
    CHECK_EQ(bc1_color(third, 0), 0x07E0u);
    CHECK_EQ(bc1_index(third, 0, 2), 1u);
    CHECK_EQ(bc1_index(third, 1, 2), 0u);

    // 5 x 5 needs 2 x 2 BC1 blocks, all four of the tile's.
    const auto square =
        decode(texture(SL_GX_TF_CMPR, 5, 5, cmpr_tile({four_color, three_color, solid(0x11, 0x11), solid(0x22, 0x22)})),
               SL_GX_TARGET_BC1);
    REQUIRE_EQ(square.size(), size_t{32});
    CHECK_EQ(bc1_color(square.data() + 16, 0), 0x1111u);
    CHECK_EQ(bc1_color(square.data() + 24, 0), 0x2222u);
}

TEST_CASE("gx texture: invalid textures and targets decode nothing") {
    std::vector<uint8_t> data(32, 0x77);
    std::vector<uint8_t> out(64, 0x5A);
    sl_gx_texture t = texture(SL_GX_TF_I8, 8, 4, data);
    CHECK_EQ(sl_gx_texture_decoded_size(&t, SL_GX_TARGET_R8), size_t{32});
    CHECK_EQ(sl_gx_texture_decoded_size(&t, SL_GX_TARGET_RGBA8), size_t{128});
    CHECK_EQ(sl_gx_texture_decoded_size(&t, SL_GX_TARGET_RG8), size_t{0});
    CHECK_EQ(sl_gx_texture_decoded_size(&t, SL_GX_TARGET_BC1), size_t{0});
    CHECK_EQ(sl_gx_texture_decoded_size(&t, static_cast<sl_gx_target>(7)), size_t{0});
    CHECK_EQ(sl_gx_texture_decoded_size(nullptr, SL_GX_TARGET_R8), size_t{0});
    CHECK_EQ(sl_gx_texture_decode(&t, SL_GX_TARGET_R8, out.data(), 31), size_t{0});
    CHECK_EQ(sl_gx_texture_decode(&t, SL_GX_TARGET_R8, nullptr, 64), size_t{0});
    CHECK_EQ(out[0], 0x5A);

    t.size = 31;
    CHECK_EQ(sl_gx_texture_decode(&t, SL_GX_TARGET_R8, out.data(), out.size()), size_t{0});
    t.size = 32;
    t.height = 5; // two tiles' worth
    CHECK_EQ(sl_gx_texture_decode(&t, SL_GX_TARGET_R8, out.data(), out.size()), size_t{0});
    t.height = 4;
    t.data = nullptr;
    CHECK_EQ(sl_gx_texture_decode(&t, SL_GX_TARGET_R8, out.data(), out.size()), size_t{0});
    CHECK_EQ(out[0], 0x5A);

    // A palette larger than CI14X2 addresses, or of an unknown format.
    sl_gx_texture ci = texture(SL_GX_TF_CI8, 8, 4, data);
    const std::vector<uint8_t> palette(2 * 256);
    ci.tlut = palette.data();
    ci.tlut_count = SL_GX_TLUT_MAX_ENTRIES + 1;
    CHECK_EQ(sl_gx_texture_decoded_size(&ci, SL_GX_TARGET_RGBA8), size_t{0});
    ci.tlut_count = 256;
    ci.tlut_format = static_cast<sl_gx_tlut_format>(3);
    CHECK_EQ(sl_gx_texture_decoded_size(&ci, SL_GX_TARGET_RGBA8), size_t{0});
    ci.tlut_format = SL_GX_TL_IA8;
    CHECK_EQ(sl_gx_texture_decoded_size(&ci, SL_GX_TARGET_RGBA8), size_t{128});
}

TEST_CASE("gx texture: texture maps decode from the BP registers") {
    sl_gx_register_state state;
    sl_gx_register_state_init(&state);
    sl_gx_texmap m;
    REQUIRE_EQ(sl_gx_texmap_decode(&state, 0, &m), 1);
    CHECK_EQ(m.width, 1u);
    CHECK_EQ(m.height, 1u);
    CHECK_EQ(m.levels, 1);
    CHECK_EQ(m.wrap_s, SL_GX_CLAMP);
    CHECK_EQ(m.min_filter, SL_GX_NEAR);

    // Map 5, from 0xA1: a 256 x 64 CMPR texture at 0x123460 with a palette's TMEM address, repeating in s and
    // mirrored in t, trilinear, biased by -1.5 and clamped, 4 anisotropic samples, LOD 1 to 10, preloaded.
    const auto bp = [&](uint32_t reg, uint32_t value) { sl_gx_register_bp_write(&state, reg << 24 | value); };
    bp(0xA1, 1u | 2u << 2 | 1u << 4 | 6u << 5 | 0xD0u << 9 | 2u << 19 | 1u << 21);
    bp(0xA5, 0x10u | 0xA0u << 8);
    bp(0xA9, 255u | 63u << 10 | 0xEu << 20);
    bp(0xAD, 0x100u | 1u << 21);
    bp(0xB1, 0x200u);
    bp(0xB5, 0x123460u >> 5);
    bp(0xB9, 0x3C1u | 2u << 10);
    REQUIRE_EQ(sl_gx_texmap_decode(&state, 5, &m), 1);
    CHECK_EQ(m.address, 0x123460u);
    CHECK_EQ(m.width, 256u);
    CHECK_EQ(m.height, 64u);
    CHECK_EQ(m.format, SL_GX_TF_CMPR);
    CHECK_EQ(m.wrap_s, SL_GX_REPEAT);
    CHECK_EQ(m.wrap_t, SL_GX_MIRROR);
    CHECK_EQ(m.mag_filter, SL_GX_LINEAR);
    CHECK_EQ(m.min_filter, SL_GX_LIN_MIP_LIN);
    CHECK_EQ(m.diagonal_lod, 0);
    CHECK_EQ(m.lod_bias, -1.5f);
    CHECK_EQ(m.lod_clamp, 1);
    CHECK_EQ(m.max_aniso, 2);
    CHECK_EQ(m.min_lod, 1.0f);
    CHECK_EQ(m.max_lod, 10.0f);
    CHECK_EQ(m.levels, 9); // max_lod allows 11, a 256-texel side has 9
    CHECK_EQ(m.preloaded, 1);
    CHECK_EQ(m.tmem_even, 0x2000u);
    CHECK_EQ(m.tmem_odd, 0x4000u);
    CHECK_EQ(m.tlut_address, 0x3C1u << 9);
    CHECK_EQ(m.tlut_format, SL_GX_TL_RGB5A3);
    sl_gx_texmap other;
    REQUIRE_EQ(sl_gx_texmap_decode(&state, 1, &other), 1); // map 1's registers are 0x81 and on
    CHECK_EQ(other.width, 1u);

    // The minifying filter's 3 bits: the MIP filter in the low 2 (3 picks the nearest level, as 1 does), linear in
    // the top one.
    const uint8_t filters[8] = {SL_GX_NEAR,   SL_GX_NEAR_MIP_NEAR, SL_GX_NEAR_MIP_LIN, SL_GX_NEAR_MIP_NEAR,
                                SL_GX_LINEAR, SL_GX_LIN_MIP_NEAR,  SL_GX_LIN_MIP_LIN,  SL_GX_LIN_MIP_NEAR};
    for (uint32_t hw = 0; hw < 8; ++hw) {
        bp(0x80, hw << 5);
        REQUIRE_EQ(sl_gx_texmap_decode(&state, 0, &m), 1);
        CHECK_EQ(m.min_filter, filters[hw]);
    }
    // Levels: max_lod rounds up, plus the first level; without a MIP filter, one.
    bp(0x88, 127u | 127u << 10);
    bp(0x84, 0x08u << 8);
    bp(0x80, 1u << 5);
    REQUIRE_EQ(sl_gx_texmap_decode(&state, 0, &m), 1);
    CHECK_EQ(m.levels, 2);
    bp(0x80, 0);
    REQUIRE_EQ(sl_gx_texmap_decode(&state, 0, &m), 1);
    CHECK_EQ(m.levels, 1);
    // A positive bias, in 32nds.
    bp(0x80, 0x7Fu << 9);
    REQUIRE_EQ(sl_gx_texmap_decode(&state, 0, &m), 1);
    CHECK_EQ(m.lod_bias, 127.0f / 32.0f);

    CHECK_EQ(sl_gx_texmap_decode(&state, 8, &m), 0);
    CHECK_EQ(m.width, 0u);
    CHECK_EQ(sl_gx_texmap_decode(nullptr, 0, &m), 0);
    CHECK_EQ(sl_gx_texmap_decode(&state, 0, nullptr), 0);
}

namespace {

// The SDK's GXGetTexBufferSize and its __GXGetTexTileShift, transcribed from its GXTexture.c as the oracle, statement
// for statement, but for the asserts and the power-of-2 lines that only feed them. A port with the SDK's own source
// compiles it as the oracle too (pre:burst's preburst_frame_sdk).
void sdk_tile_shift(uint32_t fmt, uint32_t* row, uint32_t* col) {
    switch (fmt) {
    case 0x0:
    case 0x8:
    case 0xE:
    case 0x20:
    case 0x30:
        *row = 3;
        *col = 3;
        break;
    case 0x1:
    case 0x2:
    case 0x9:
    case 0x11:
    case 0x22:
    case 0x27:
    case 0x28:
    case 0x29:
    case 0x2A:
    case 0x39:
    case 0x3A:
        *row = 3;
        *col = 2;
        break;
    case 0x3:
    case 0x4:
    case 0x5:
    case 0x6:
    case 0xA:
    case 0x13:
    case 0x16:
    case 0x23:
    case 0x2B:
    case 0x2C:
    case 0x3C:
        *row = 2;
        *col = 2;
        break;
    default: *row = *col = 0; break;
    }
}

uint32_t sdk_buffer_size(uint16_t width, uint16_t height, uint32_t format, uint8_t mipmap, uint8_t max_lod) {
    uint32_t tileShiftX, tileShiftY, tileBytes, bufferSize, nx, ny, level;
    sdk_tile_shift(format, &tileShiftX, &tileShiftY);
    if (format == 0x6 || format == 0x16)
        tileBytes = 64;
    else
        tileBytes = 32;
    if (mipmap == 1) {
        bufferSize = 0;
        for (level = 0; level < max_lod; level++) {
            nx = (width + (1 << tileShiftX) - 1) >> tileShiftX;
            ny = (height + (1 << tileShiftY) - 1) >> tileShiftY;
            bufferSize += tileBytes * (nx * ny);
            if (width == 1 && height == 1)
                break;
            width = (width > 1) ? width >> 1 : 1;
            height = (height > 1) ? height >> 1 : 1;
        }
    } else {
        nx = (width + (1 << tileShiftX) - 1) >> tileShiftX;
        ny = (height + (1 << tileShiftY) - 1) >> tileShiftY;
        bufferSize = nx * ny * tileBytes;
    }
    return bufferSize;
}

} // namespace

TEST_CASE("gx texture: buffer sizes are GXGetTexBufferSize's") {
    // By hand: a 640 x 480 RGBA8 copy, as a game sizes its capture; a 256 x 256 CMPR with every level; a CI8 with
    // none; the 1 x 1 level ends the sum; an unknown format's tile is one texel.
    CHECK_EQ(sl_gx_texture_buffer_size(640, 480, 6, 0, 0), 160u * 120u * 64u);
    CHECK_EQ(sl_gx_texture_buffer_size(256, 256, 0xE, 1, 100), 32u * (1024 + 256 + 64 + 16 + 4 + 1 + 1 + 1 + 1));
    CHECK_EQ(sl_gx_texture_buffer_size(64, 64, 9, 1, 0), 0u);
    CHECK_EQ(sl_gx_texture_buffer_size(1, 1, 3, 1, 255), 32u);
    CHECK_EQ(sl_gx_texture_buffer_size(3, 5, 0x7, 0, 0), 15u * 32u);
    // The size wraps as the SDK's u32: an unknown format's 65535 x 65535 tiles of 32 bytes.
    CHECK_EQ(sl_gx_texture_buffer_size(65535, 65535, 0xFFFFFFFFu, 0, 0), 65535u * 65535u * 32u);

    const uint16_t sizes[] = {0,  1,  2,   3,   4,   5,   7,   8,   9,   15,   16,   17,   31,   32,   33,
                              63, 64, 100, 127, 128, 256, 511, 512, 640, 1023, 1024, 1025, 4096, 65535};
    const uint8_t mipmaps[] = {0, 1, 2, 255};
    const uint8_t lods[] = {0, 1, 2, 5, 11, 100, 255};
    uint32_t formats[65];
    for (uint32_t f = 0; f < 64; ++f)
        formats[f] = f;
    formats[64] = 0xFFFFFFFFu;
    uint64_t compared = 0, differ = 0;
    for (uint32_t format : formats)
        for (uint16_t w : sizes)
            for (uint16_t h : sizes)
                for (uint8_t mipmap : mipmaps)
                    for (uint8_t lod : lods) {
                        const uint32_t want = sdk_buffer_size(w, h, format, mipmap, lod);
                        const uint32_t got = sl_gx_texture_buffer_size(w, h, format, mipmap, lod);
                        ++compared;
                        if (got != want && ++differ <= 8)
                            std::printf("differs at format %u %ux%u mipmap %u lod %u: %u, the SDK's %u\n", format,
                                        unsigned{w}, unsigned{h}, unsigned{mipmap}, unsigned{lod}, got, want);
                    }
    CHECK_EQ(differ, 0u);
    CHECK_EQ(compared, 65u * 29u * 29u * 4u * 7u);
}

TEST_CASE("gx texture: the header is valid C") { CHECK_EQ(sl_test_gx_texture_c(), 0); }
