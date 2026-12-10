// SPDX-License-Identifier: GPL-3.0-or-later
// GX texture decoding (texture.h): walks a level tile by tile, converting each texel inside the image and skipping
// the tiles' padding.
#include <sonar/fmt/gx/texture.h>

#include <sonar/endian.h>

#include <cstring>

namespace {

struct Layout {
    uint32_t tile_width, tile_height, tile_bytes;
};

constexpr bool layout(sl_gx_texture_format format, Layout& out) {
    switch (format) {
    case SL_GX_TF_I4:
    case SL_GX_TF_CI4:
    case SL_GX_TF_CMPR: out = {8, 8, 32}; return true;
    case SL_GX_TF_I8:
    case SL_GX_TF_IA4:
    case SL_GX_TF_CI8: out = {8, 4, 32}; return true;
    case SL_GX_TF_IA8:
    case SL_GX_TF_RGB565:
    case SL_GX_TF_RGB5A3:
    case SL_GX_TF_CI14X2: out = {4, 4, 32}; return true;
    case SL_GX_TF_RGBA8: out = {4, 4, 64}; return true;
    }
    return false;
}

constexpr Layout layout_of(sl_gx_texture_format format) {
    Layout l{};
    layout(format, l);
    return l;
}

bool size_valid(uint32_t width, uint32_t height) {
    return width >= 1 && height >= 1 && width <= SL_GX_TEXTURE_MAX_SIZE && height <= SL_GX_TEXTURE_MAX_SIZE;
}

bool is_palette(sl_gx_texture_format format) {
    return format == SL_GX_TF_CI4 || format == SL_GX_TF_CI8 || format == SL_GX_TF_CI14X2;
}

bool tlut_format_valid(sl_gx_tlut_format format) {
    return format == SL_GX_TL_IA8 || format == SL_GX_TL_RGB565 || format == SL_GX_TL_RGB5A3;
}

bool decodes_to(sl_gx_texture_format format, sl_gx_target target) {
    if (target == SL_GX_TARGET_RGBA8)
        return true;
    return target == sl_gx_native_target(format);
}

constexpr uint32_t texel_bytes(sl_gx_target target) {
    switch (target) {
    case SL_GX_TARGET_RGBA8: return 4;
    case SL_GX_TARGET_R8:
    case SL_GX_TARGET_INDEX8: return 1;
    case SL_GX_TARGET_RG8:
    case SL_GX_TARGET_RGB565:
    case SL_GX_TARGET_INDEX16: return 2;
    case SL_GX_TARGET_BC1: return 0;
    }
    return 0;
}

uint8_t expand3(uint32_t v) { return static_cast<uint8_t>((v << 5) | (v << 2) | (v >> 1)); }
uint8_t expand4(uint32_t v) { return static_cast<uint8_t>(v * 17); }
uint8_t expand5(uint32_t v) { return static_cast<uint8_t>((v << 3) | (v >> 2)); }
uint8_t expand6(uint32_t v) { return static_cast<uint8_t>((v << 2) | (v >> 4)); }

void put(uint8_t* out, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = a;
}

void put_rgb565(uint8_t* out, uint32_t v) {
    put(out, expand5(v >> 11), expand6((v >> 5) & 0x3F), expand5(v & 0x1F), 255);
}

void put_rgb5a3(uint8_t* out, uint32_t v) {
    if (v & 0x8000) {
        put(out, expand5((v >> 10) & 0x1F), expand5((v >> 5) & 0x1F), expand5(v & 0x1F), 255);
    } else {
        put(out, expand4((v >> 8) & 0xF), expand4((v >> 4) & 0xF), expand4(v & 0xF), expand3((v >> 12) & 0x7));
    }
}

// A palette entry: IA8's high byte is the alpha.
void put_tlut(uint8_t* out, sl_gx_tlut_format format, uint32_t v) {
    switch (format) {
    case SL_GX_TL_IA8: {
        const auto i = static_cast<uint8_t>(v);
        put(out, i, i, i, static_cast<uint8_t>(v >> 8));
        return;
    }
    case SL_GX_TL_RGB565: put_rgb565(out, v); return;
    case SL_GX_TL_RGB5A3: put_rgb5a3(out, v); return;
    }
}

void put_le16(uint8_t* out, uint32_t v) {
    out[0] = static_cast<uint8_t>(v);
    out[1] = static_cast<uint8_t>(v >> 8);
}

// Texel i of a tile in format F, in reading order, as stored: a nibble, a byte, a 16-bit value, or RGBA8's ARGB.
template <sl_gx_texture_format F>
uint32_t raw_texel(const uint8_t* tile, uint32_t i) {
    if constexpr (F == SL_GX_TF_I4 || F == SL_GX_TF_CI4)
        return (i & 1) ? tile[i / 2] & 0xFu : uint32_t{tile[i / 2]} >> 4;
    else if constexpr (F == SL_GX_TF_I8 || F == SL_GX_TF_IA4 || F == SL_GX_TF_CI8)
        return tile[i];
    else if constexpr (F == SL_GX_TF_RGBA8)
        return uint32_t{tile[2 * i]} << 24 | uint32_t{tile[2 * i + 1]} << 16 | uint32_t{tile[32 + 2 * i]} << 8 |
               tile[32 + 2 * i + 1];
    else
        return sl_load_be16(tile + 2 * i);
}

// One texel of format F to target T, a pair decodes_to allows (CMPR's blocks are cmpr_block's).
template <sl_gx_texture_format F, sl_gx_target T>
void convert([[maybe_unused]] const sl_gx_texture& t, uint32_t v, uint8_t* out) {
    if constexpr (T == SL_GX_TARGET_RGBA8) {
        if constexpr (F == SL_GX_TF_I4) {
            const uint8_t i = expand4(v);
            put(out, i, i, i, i);
        } else if constexpr (F == SL_GX_TF_I8) {
            const auto i = static_cast<uint8_t>(v);
            put(out, i, i, i, i);
        } else if constexpr (F == SL_GX_TF_IA4) {
            const uint8_t i = expand4(v & 0xF);
            put(out, i, i, i, expand4(v >> 4));
        } else if constexpr (F == SL_GX_TF_IA8) {
            const auto i = static_cast<uint8_t>(v);
            put(out, i, i, i, static_cast<uint8_t>(v >> 8));
        } else if constexpr (F == SL_GX_TF_RGB565) {
            put_rgb565(out, v);
        } else if constexpr (F == SL_GX_TF_RGB5A3) {
            put_rgb5a3(out, v);
        } else if constexpr (F == SL_GX_TF_RGBA8) {
            put(out, static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v),
                static_cast<uint8_t>(v >> 24));
        } else { // CI4, CI8 and CI14X2
            const uint32_t index = v & 0x3FFF;
            if (index >= t.tlut_count)
                put(out, 0, 0, 0, 0);
            else
                put_tlut(out, t.tlut_format, sl_load_be16(static_cast<const uint8_t*>(t.tlut) + 2 * index));
        }
    } else if constexpr (T == SL_GX_TARGET_R8) {
        out[0] = F == SL_GX_TF_I4 ? expand4(v) : static_cast<uint8_t>(v);
    } else if constexpr (T == SL_GX_TARGET_RG8) {
        if constexpr (F == SL_GX_TF_IA4) {
            out[0] = expand4(v & 0xF);
            out[1] = expand4(v >> 4);
        } else {
            out[0] = static_cast<uint8_t>(v);
            out[1] = static_cast<uint8_t>(v >> 8);
        }
    } else if constexpr (T == SL_GX_TARGET_RGB565) {
        put_le16(out, v);
    } else if constexpr (T == SL_GX_TARGET_INDEX8) {
        out[0] = static_cast<uint8_t>(v);
    } else {
        static_assert(T == SL_GX_TARGET_INDEX16);
        put_le16(out, v & 0x3FFF);
    }
}

// CMPR's 4 colors for one block, as the GameCube decodes them: thirds weighted 5:3 in 4-color blocks, and in
// 3-color blocks the average twice, the second transparent.
void cmpr_palette(uint32_t c0, uint32_t c1, uint8_t colors[4][4]) {
    put_rgb565(colors[0], c0);
    put_rgb565(colors[1], c1);
    for (int c = 0; c < 3; ++c) {
        const uint32_t a = colors[0][c], b = colors[1][c];
        if (c0 > c1) {
            colors[2][c] = static_cast<uint8_t>((5 * a + 3 * b) >> 3);
            colors[3][c] = static_cast<uint8_t>((3 * a + 5 * b) >> 3);
        } else {
            colors[2][c] = colors[3][c] = static_cast<uint8_t>((a + b) / 2);
        }
    }
    colors[2][3] = 255;
    colors[3][3] = c0 > c1 ? 255 : 0;
}

// One 4 x 4 CMPR block at texel (x0, y0): to RGBA8, or to a BC1 block at its place in the block rows.
void cmpr_block(const sl_gx_texture& t, sl_gx_target target, const uint8_t* block, uint32_t x0, uint32_t y0,
                uint8_t* out) {
    if (x0 >= t.width || y0 >= t.height)
        return;
    if (target == SL_GX_TARGET_BC1) {
        uint8_t* dst = out + (size_t{y0 / 4} * ((t.width + 3) / 4) + x0 / 4) * 8;
        dst[0] = block[1];
        dst[1] = block[0];
        dst[2] = block[3];
        dst[3] = block[2];
        for (int row = 0; row < 4; ++row) {
            // GX keeps the leftmost texel in the top bits, BC1 in the bottom ones.
            const uint32_t b = block[4 + row];
            dst[4 + row] = static_cast<uint8_t>((b >> 6) | ((b >> 2) & 0xC) | ((b << 2) & 0x30) | (b << 6));
        }
        return;
    }
    uint8_t raw_colors[4][4];
    cmpr_palette(sl_load_be16(block), sl_load_be16(block + 2), raw_colors);
    uint32_t colors[4];
    std::memcpy(colors, raw_colors, sizeof colors);
    if (x0 + 4 <= t.width && y0 + 4 <= t.height) {
        uint8_t* dst = out + (size_t{y0} * t.width + x0) * 4;
        const size_t stride = size_t{t.width} * 4;
        for (uint32_t y = 0; y < 4; ++y, dst += stride) {
            const uint32_t row = block[4 + y];
            std::memcpy(dst + 0, &colors[(row >> 6) & 3], 4);
            std::memcpy(dst + 4, &colors[(row >> 4) & 3], 4);
            std::memcpy(dst + 8, &colors[(row >> 2) & 3], 4);
            std::memcpy(dst + 12, &colors[row & 3], 4);
        }
        return;
    }
    for (uint32_t y = 0; y < 4 && y0 + y < t.height; ++y) {
        const uint32_t row = block[4 + y];
        for (uint32_t x = 0; x < 4 && x0 + x < t.width; ++x) {
            const uint32_t index = (row >> (6 - 2 * x)) & 3;
            std::memcpy(out + (size_t{y0 + y} * t.width + x0 + x) * 4, &colors[index], 4);
        }
    }
}

// Pre-decodes up to N entries of a GX palette into packed RGBA8 words (zero for indices >= tlut_count).
template <uint32_t N>
void build_tlut_rgba8(const sl_gx_texture& t, uint32_t (&lut)[N]) {
    std::memset(lut, 0, sizeof lut);
    const uint32_t count = t.tlut_count < N ? t.tlut_count : N;
    const auto* tlut = static_cast<const uint8_t*>(t.tlut);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t rgba[4] = {};
        put_tlut(rgba, t.tlut_format, sl_load_be16(tlut + 2 * i));
        std::memcpy(&lut[i], rgba, 4);
    }
}

void decode_ci4_rgba8(const sl_gx_texture& t, uint8_t* dst) {
    uint32_t lut[16];
    build_tlut_rgba8(t, lut);
    const auto* src = static_cast<const uint8_t*>(t.data);
    const size_t row_stride = size_t{t.width} * 4;
    for (uint32_t ty = 0; ty < t.height; ty += 8) {
        const uint32_t rows = t.height - ty < 8 ? t.height - ty : 8;
        for (uint32_t tx = 0; tx < t.width; tx += 8, src += 32) {
            const uint32_t columns = t.width - tx < 8 ? t.width - tx : 8;
            uint8_t* row = dst + (size_t{ty} * t.width + tx) * 4;
            if (columns == 8) {
                for (uint32_t y = 0; y < rows; ++y, row += row_stride) {
                    const uint8_t* srow = src + y * 4;
                    const uint8_t b0 = srow[0], b1 = srow[1], b2 = srow[2], b3 = srow[3];
                    std::memcpy(row + 0, &lut[b0 >> 4], 4);
                    std::memcpy(row + 4, &lut[b0 & 0xFu], 4);
                    std::memcpy(row + 8, &lut[b1 >> 4], 4);
                    std::memcpy(row + 12, &lut[b1 & 0xFu], 4);
                    std::memcpy(row + 16, &lut[b2 >> 4], 4);
                    std::memcpy(row + 20, &lut[b2 & 0xFu], 4);
                    std::memcpy(row + 24, &lut[b3 >> 4], 4);
                    std::memcpy(row + 28, &lut[b3 & 0xFu], 4);
                }
            } else {
                for (uint32_t y = 0; y < rows; ++y, row += row_stride) {
                    const uint8_t* srow = src + y * 4;
                    for (uint32_t x = 0; x < columns; ++x) {
                        const uint32_t idx = (x & 1u) ? (srow[x >> 1] & 0xFu) : (uint32_t{srow[x >> 1]} >> 4);
                        std::memcpy(row + x * 4, &lut[idx], 4);
                    }
                }
            }
        }
    }
}

void decode_ci8_rgba8(const sl_gx_texture& t, uint8_t* dst) {
    uint32_t lut[256];
    build_tlut_rgba8(t, lut);
    const auto* src = static_cast<const uint8_t*>(t.data);
    const size_t row_stride = size_t{t.width} * 4;
    for (uint32_t ty = 0; ty < t.height; ty += 4) {
        const uint32_t rows = t.height - ty < 4 ? t.height - ty : 4;
        for (uint32_t tx = 0; tx < t.width; tx += 8, src += 32) {
            const uint32_t columns = t.width - tx < 8 ? t.width - tx : 8;
            uint8_t* row = dst + (size_t{ty} * t.width + tx) * 4;
            for (uint32_t y = 0; y < rows; ++y, row += row_stride) {
                const uint8_t* srow = src + y * 8;
                for (uint32_t x = 0; x < columns; ++x)
                    std::memcpy(row + x * 4, &lut[srow[x]], 4);
            }
        }
    }
}

// A level in format F to target T, tile by tile: each texel inside the image, the tiles' padding skipped. The format
// and target are template arguments so that each pair's loop holds no switch.
template <sl_gx_texture_format F, sl_gx_target T>
void decode_tiles(const sl_gx_texture& t, uint8_t* dst) {
    constexpr Layout l = layout_of(F);
    const auto* src = static_cast<const uint8_t*>(t.data);
    for (uint32_t ty = 0; ty < t.height; ty += l.tile_height) {
        for (uint32_t tx = 0; tx < t.width; tx += l.tile_width, src += l.tile_bytes) {
            if constexpr (F == SL_GX_TF_CMPR) {
                for (uint32_t b = 0; b < 4; ++b)
                    cmpr_block(t, T, src + 8 * b, tx + 4 * (b & 1), ty + 4 * (b >> 1), dst);
            } else {
                constexpr uint32_t pixel = texel_bytes(T);
                const uint32_t rows = t.height - ty < l.tile_height ? t.height - ty : l.tile_height;
                const uint32_t columns = t.width - tx < l.tile_width ? t.width - tx : l.tile_width;
                uint8_t* row = dst + (size_t{ty} * t.width + tx) * pixel;
                for (uint32_t y = 0; y < rows; ++y, row += size_t{t.width} * pixel)
                    for (uint32_t x = 0; x < columns; ++x)
                        convert<F, T>(t, raw_texel<F>(src, y * l.tile_width + x), row + x * pixel);
            }
        }
    }
}

using Decoder = void (*)(const sl_gx_texture&, uint8_t*);

// Format F's loop to RGBA8 or to Native, its native target.
template <sl_gx_texture_format F, sl_gx_target Native>
Decoder decoder_of(sl_gx_target target) {
    if (target == SL_GX_TARGET_RGBA8)
        return decode_tiles<F, SL_GX_TARGET_RGBA8>;
    return decode_tiles<F, Native>;
}

// The loop of a format and a target decodes_to allows.
Decoder decoder(sl_gx_texture_format format, sl_gx_target target) {
    switch (format) {
    case SL_GX_TF_I4: return decoder_of<SL_GX_TF_I4, SL_GX_TARGET_R8>(target);
    case SL_GX_TF_I8: return decoder_of<SL_GX_TF_I8, SL_GX_TARGET_R8>(target);
    case SL_GX_TF_IA4: return decoder_of<SL_GX_TF_IA4, SL_GX_TARGET_RG8>(target);
    case SL_GX_TF_IA8: return decoder_of<SL_GX_TF_IA8, SL_GX_TARGET_RG8>(target);
    case SL_GX_TF_RGB565: return decoder_of<SL_GX_TF_RGB565, SL_GX_TARGET_RGB565>(target);
    case SL_GX_TF_RGB5A3: return decode_tiles<SL_GX_TF_RGB5A3, SL_GX_TARGET_RGBA8>;
    case SL_GX_TF_RGBA8: return decode_tiles<SL_GX_TF_RGBA8, SL_GX_TARGET_RGBA8>;
    case SL_GX_TF_CI4:
        return target == SL_GX_TARGET_RGBA8 ? decode_ci4_rgba8 : decode_tiles<SL_GX_TF_CI4, SL_GX_TARGET_INDEX8>;
    case SL_GX_TF_CI8:
        return target == SL_GX_TARGET_RGBA8 ? decode_ci8_rgba8 : decode_tiles<SL_GX_TF_CI8, SL_GX_TARGET_INDEX8>;
    case SL_GX_TF_CI14X2: return decoder_of<SL_GX_TF_CI14X2, SL_GX_TARGET_INDEX16>(target);
    case SL_GX_TF_CMPR: return decoder_of<SL_GX_TF_CMPR, SL_GX_TARGET_BC1>(target);
    }
    return nullptr;
}

} // namespace

size_t sl_gx_texture_size(sl_gx_texture_format format, uint32_t width, uint32_t height) {
    Layout l{};
    if (!layout(format, l) || !size_valid(width, height))
        return 0;
    const size_t tiles_x = (width + l.tile_width - 1) / l.tile_width;
    const size_t tiles_y = (height + l.tile_height - 1) / l.tile_height;
    return tiles_x * tiles_y * l.tile_bytes;
}

sl_gx_target sl_gx_native_target(sl_gx_texture_format format) {
    switch (format) {
    case SL_GX_TF_I4:
    case SL_GX_TF_I8: return SL_GX_TARGET_R8;
    case SL_GX_TF_IA4:
    case SL_GX_TF_IA8: return SL_GX_TARGET_RG8;
    case SL_GX_TF_RGB565: return SL_GX_TARGET_RGB565;
    case SL_GX_TF_CMPR: return SL_GX_TARGET_BC1;
    case SL_GX_TF_CI4:
    case SL_GX_TF_CI8: return SL_GX_TARGET_INDEX8;
    case SL_GX_TF_CI14X2: return SL_GX_TARGET_INDEX16;
    default: return SL_GX_TARGET_RGBA8;
    }
}

size_t sl_gx_texture_decoded_size(const sl_gx_texture* texture, sl_gx_target target) {
    if (!texture || !texture->data)
        return 0;
    const size_t encoded = sl_gx_texture_size(texture->format, texture->width, texture->height);
    if (encoded == 0 || texture->size < encoded || !decodes_to(texture->format, target))
        return 0;
    if (is_palette(texture->format) && target == SL_GX_TARGET_RGBA8 &&
        (!texture->tlut || texture->tlut_count == 0 || texture->tlut_count > SL_GX_TLUT_MAX_ENTRIES ||
         !tlut_format_valid(texture->tlut_format))) {
        return 0;
    }
    if (target == SL_GX_TARGET_BC1)
        return size_t{(texture->width + 3) / 4} * ((texture->height + 3) / 4) * 8;
    return size_t{texture->width} * texture->height * texel_bytes(target);
}

size_t sl_gx_texture_decode(const sl_gx_texture* texture, sl_gx_target target, void* out, size_t out_size) {
    const size_t bytes = sl_gx_texture_decoded_size(texture, target);
    if (bytes == 0 || !out || out_size < bytes)
        return 0;
    decoder(texture->format, target)(*texture, static_cast<uint8_t*>(out));
    return bytes;
}

size_t sl_gx_tlut_decode(sl_gx_tlut_format format, const void* tlut, uint32_t count, void* out, size_t out_size) {
    if (!tlut_format_valid(format) || count == 0 || count > SL_GX_TLUT_MAX_ENTRIES || !tlut || !out ||
        out_size < size_t{count} * 4) {
        return 0;
    }
    const auto* src = static_cast<const uint8_t*>(tlut);
    auto* dst = static_cast<uint8_t*>(out);
    for (uint32_t i = 0; i < count; ++i)
        put_tlut(dst + size_t{i} * 4, format, sl_load_be16(src + 2 * i));
    return size_t{count} * 4;
}

// The texture registers' layouts are those of Dolphin's Source/Core/VideoCommon/BPMemory.h, and the levels sampled
// are as its TextureCacheBase.cpp counts them (GPL-2.0-or-later). Maps 0 to 3 have registers from 0x80, 4 to 7 from
// 0xA0, each kind four apart.
static_assert(sizeof(sl_gx_texmap) == 48, "sl_gx_texmap has padding");

int sl_gx_texmap_decode(const sl_gx_register_state* state, uint32_t index, sl_gx_texmap* out) {
    if (!out)
        return 0;
    std::memset(out, 0, sizeof(*out));
    if (!state || index > 7)
        return 0;
    const uint32_t first = (index < 4 ? 0x80u : 0xA0u) + (index & 3);
    const auto reg = [&](uint32_t kind) { return state->bp[first + kind * 4]; };
    const uint32_t mode0 = reg(0), mode1 = reg(1), image0 = reg(2), image1 = reg(3), image2 = reg(4), image3 = reg(5),
                   tlut = reg(6);

    out->wrap_s = static_cast<uint8_t>(mode0 & 3);
    out->wrap_t = static_cast<uint8_t>(mode0 >> 2 & 3);
    out->mag_filter = static_cast<uint8_t>(mode0 >> 4 & 1);
    // Bits 5 and 6 pick the MIP filter (0 none, 1 nearest, 2 linear, 3 nearest again); bit 7 the minifying filter.
    const uint32_t mip = mode0 >> 5 & 3, linear = mode0 >> 7 & 1;
    out->min_filter = static_cast<uint8_t>(mip == 0 ? linear : (mip == 2 ? 4 : 2) + linear);
    out->diagonal_lod = static_cast<uint8_t>(mode0 >> 8 & 1);
    out->lod_bias = static_cast<float>(static_cast<int8_t>(mode0 >> 9 & 0xFF)) / 32.0f;
    out->max_aniso = static_cast<uint8_t>(mode0 >> 19 & 3);
    out->lod_clamp = static_cast<uint8_t>(mode0 >> 21 & 1);
    out->min_lod = static_cast<float>(mode1 & 0xFF) / 16.0f;
    out->max_lod = static_cast<float>(mode1 >> 8 & 0xFF) / 16.0f;

    out->width = (image0 & 0x3FF) + 1;
    out->height = (image0 >> 10 & 0x3FF) + 1;
    out->format = static_cast<uint8_t>(image0 >> 20 & 0xF);
    out->tmem_even = (image1 & 0x7FFF) << 5;
    out->preloaded = static_cast<uint8_t>(image1 >> 21 & 1);
    out->tmem_odd = (image2 & 0x7FFF) << 5;
    out->address = (image3 & 0xFFFFFF) << 5;
    out->tlut_address = (tlut & 0x3FF) << 9;
    out->tlut_format = static_cast<uint8_t>(tlut >> 10 & 3);

    uint32_t levels = 1;
    if (mip != 0) {
        uint32_t size_levels = 1;
        for (uint32_t size = out->width > out->height ? out->width : out->height; size > 1; size >>= 1)
            ++size_levels;
        levels = ((mode1 >> 8 & 0xFF) + 0xF) / 0x10 + 1;
        levels = levels < size_levels ? levels : size_levels;
    }
    out->levels = static_cast<uint8_t>(levels);
    return 1;
}

uint32_t sl_gx_texture_buffer_size(uint16_t width, uint16_t height, uint32_t format, uint8_t mipmap, uint8_t max_lod) {
    // __GXGetTexTileShift's shifts: log2 of a tile's width and height in texels, 0 for a format it does not know.
    uint32_t shift_x = 0, shift_y = 0;
    switch (format) {
    case 0x00: // I4
    case 0x08: // CI4
    case 0x0E: // CMPR
    case 0x20: // R4 copy
    case 0x30: // Z4 copy
        shift_x = 3;
        shift_y = 3;
        break;
    case 0x01: // I8
    case 0x02: // IA4
    case 0x09: // CI8
    case 0x11: // Z8
    case 0x22: // RA4 copy
    case 0x27: // A8
    case 0x28: // R8 copy
    case 0x29: // G8 copy
    case 0x2A: // B8 copy
    case 0x39: // Z8M copy
    case 0x3A: // Z8L copy
        shift_x = 3;
        shift_y = 2;
        break;
    case 0x03: // IA8
    case 0x04: // RGB565
    case 0x05: // RGB5A3
    case 0x06: // RGBA8
    case 0x0A: // CI14X2
    case 0x13: // Z16
    case 0x16: // Z24X8
    case 0x23: // RA8 copy
    case 0x2B: // RG8 copy
    case 0x2C: // GB8 copy
    case 0x3C: // Z16L copy
        shift_x = 2;
        shift_y = 2;
        break;
    default: break;
    }
    const uint32_t tile_bytes = format == 0x06 || format == 0x16 ? 64u : 32u;
    const auto tiles = [&](uint32_t w, uint32_t h) {
        const uint32_t nx = (w + (1u << shift_x) - 1) >> shift_x;
        const uint32_t ny = (h + (1u << shift_y) - 1) >> shift_y;
        return nx * ny;
    };
    if (mipmap != 1)
        return tiles(width, height) * tile_bytes;
    uint32_t size = 0;
    for (uint32_t level = 0; level < max_lod; ++level) {
        size += tile_bytes * tiles(width, height);
        if (width == 1 && height == 1)
            break;
        width = width > 1 ? static_cast<uint16_t>(width >> 1) : uint16_t{1};
        height = height > 1 ? static_cast<uint16_t>(height >> 1) : uint16_t{1};
    }
    return size;
}
