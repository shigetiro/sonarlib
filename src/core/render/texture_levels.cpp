// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/texture_levels.hpp"

#include "render/sink.hpp"
#include "render/texture_convert.hpp"

#if defined(SONAR_WITH_BASISU)
#include "basisu_transcoder.h"
#include "basisu_transcoder_internal.h"
#endif

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <mutex>

namespace sonar::render {
namespace {

#if defined(SONAR_WITH_BASISU)
std::once_flag g_basisu_once;

// basis_universal's tables, which its encoder's solid blocks read (uastc_init's), filled once by the call it asks for
// before any other; it fills bc7f's too.
void init_basisu() {
    std::call_once(g_basisu_once, [] { basist::basisu_transcoder_init(); });
}
#endif

// Bytes of every level of a chain down to 1 x 1, from `first` on.
uint64_t chain_bytes(sl_texture_format format, uint32_t width, uint32_t height, uint32_t first, uint32_t count) {
    uint64_t bytes = 0;
    for (uint32_t level = first; level < count; ++level)
        bytes += texture_level_bytes(format, texture_level_side(width, level), texture_level_side(height, level));
    return bytes;
}

} // namespace

void halve_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
    const uint32_t out_width = texture_level_side(width, 1), out_height = texture_level_side(height, 1);
    for (uint32_t y = 0; y < out_height; ++y) {
        const uint8_t* row0 = in + size_t{std::min(y * 2, height - 1)} * width * 4;
        const uint8_t* row1 = in + size_t{std::min(y * 2 + 1, height - 1)} * width * 4;
        uint8_t* to = out + size_t{y} * out_width * 4;
        for (uint32_t x = 0; x < out_width; ++x) {
            const size_t x0 = size_t{std::min(x * 2, width - 1)} * 4, x1 = size_t{std::min(x * 2 + 1, width - 1)} * 4;
            for (size_t c = 0; c < 4; ++c)
                to[x * 4 + c] =
                    static_cast<uint8_t>((uint32_t{row0[x0 + c]} + row0[x1 + c] + row1[x0 + c] + row1[x1 + c] + 2) / 4);
        }
    }
}

void bc7_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
#if defined(SONAR_WITH_BASISU)
    const uint32_t blocks_x = (width + 3) / 4, blocks_y = (height + 3) / 4;
    basist::color_rgba texels[16];
    for (uint32_t by = 0; by < blocks_y; ++by)
        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            if (!basist::bc7u::unpack_bc7(in + (size_t{by} * blocks_x + bx) * 16, texels))
                for (basist::color_rgba& texel : texels) // a reserved mode, which decodes to transparent black
                    texel.r = texel.g = texel.b = texel.a = 0;
            for (uint32_t y = 0; y < 4 && by * 4 + y < height; ++y)
                for (uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x)
                    std::memcpy(out + ((size_t{by} * 4 + y) * width + bx * 4 + x) * 4, &texels[y * 4 + x], 4);
        }
#else
    (void)in;
    std::memset(out, 0, size_t{width} * height * 4);
#endif
}

void rgba8_to_bc7(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out) {
#if defined(SONAR_WITH_BASISU)
    init_basisu();
    const uint32_t blocks_x = (width + 3) / 4, blocks_y = (height + 3) / 4;
    basist::color_rgba texels[16];
    for (uint32_t by = 0; by < blocks_y; ++by)
        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            for (uint32_t y = 0; y < 4; ++y) {
                const uint8_t* row = in + size_t{std::min(by * 4 + y, height - 1)} * width * 4;
                for (uint32_t x = 0; x < 4; ++x)
                    std::memcpy(&texels[y * 4 + x], row + size_t{std::min(bx * 4 + x, width - 1)} * 4, 4);
            }
            (void)basist::bc7f::fast_pack_bc7_auto_rgba(out + (size_t{by} * blocks_x + bx) * 16, texels,
                                                        basist::bc7f::cPackBC7FlagDefault);
        }
#else
    (void)in;
    const uint32_t blocks_x = (width + 3) / 4, blocks_y = (height + 3) / 4;
    std::memset(out, 0, size_t{blocks_x} * blocks_y * 16);
#endif
}

bool make_levels(sl_texture_format* format, uint32_t width, uint32_t height, Vector<uint8_t>* bytes, uint32_t* levels) {
    const sl_texture_format from = *format;
    if (from != SL_TEXTURE_RGBA8 && from != SL_TEXTURE_BC1 && from != SL_TEXTURE_BC2 && from != SL_TEXTURE_BC3 &&
        from != SL_TEXTURE_BC7)
        return false;
    if ((width <= 1 && height <= 1) || bytes->size() < texture_level_bytes(from, width, height))
        return false;
    const uint32_t count = texture_max_levels(width, height);
    const auto rgba_chain = static_cast<size_t>(chain_bytes(SL_TEXTURE_RGBA8, width, height, 0, count));

    // RGBA8 makes its levels in place, after its first.
    if (from == SL_TEXTURE_RGBA8) {
        if (!bytes->resize(rgba_chain))
            return false;
        uint8_t* level = bytes->data();
        for (uint32_t l = 1; l < count; ++l) {
            const uint32_t w = texture_level_side(width, l - 1), h = texture_level_side(height, l - 1);
            uint8_t* next = level + size_t{w} * h * 4;
            halve_rgba8(level, w, h, next);
            level = next;
        }
        *levels = count;
        return true;
    }

    // The block formats: every level's texels in RGBA8, the first decoded, then each encoded as BC7.
#if !defined(SONAR_WITH_BASISU)
    return false;
#else
    Vector<uint8_t> rgba, out;
    if (!rgba.resize(rgba_chain) ||
        !out.resize(static_cast<size_t>(chain_bytes(SL_TEXTURE_BC7, width, height, 0, count))))
        return false;
    switch (from) {
    case SL_TEXTURE_BC1: bc1_to_rgba8(bytes->data(), width, height, rgba.data()); break;
    case SL_TEXTURE_BC2: bc2_to_rgba8(bytes->data(), width, height, rgba.data()); break;
    case SL_TEXTURE_BC3: bc3_to_rgba8(bytes->data(), width, height, rgba.data()); break;
    default: bc7_to_rgba8(bytes->data(), width, height, rgba.data()); break;
    }
    uint8_t* level = rgba.data();
    uint8_t* to = out.data();
    for (uint32_t l = 0; l < count; ++l) {
        const uint32_t w = texture_level_side(width, l), h = texture_level_side(height, l);
        const size_t texels = size_t{w} * h * 4;
        if (l + 1 < count)
            halve_rgba8(level, w, h, level + texels);
        const auto block_bytes = static_cast<size_t>(texture_level_bytes(SL_TEXTURE_BC7, w, h));
        if (l == 0 && from == SL_TEXTURE_BC7)
            std::memcpy(to, bytes->data(), block_bytes);
        else
            rgba8_to_bc7(level, w, h, to);
        level += texels;
        to += block_bytes;
    }
    bytes->swap(out);
    *format = SL_TEXTURE_BC7;
    *levels = count;
    return true;
#endif
}

} // namespace sonar::render
