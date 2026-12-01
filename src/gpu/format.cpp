// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/types.hpp"

#include <cstddef>
#include <cstdint>

namespace sonar::gpu {

namespace {

constexpr FormatInfo format_table[] = {
    {0, 0, false, false},  // invalid
    {1, 1, false, false},  // r8_unorm
    {2, 1, false, false},  // rg8_unorm
    {4, 1, false, false},  // rgba8_unorm
    {4, 1, false, false},  // rgba8_srgb
    {4, 1, false, false},  // bgra8_unorm
    {4, 1, false, false},  // bgra8_srgb
    {2, 1, false, false},  // b5g6r5_unorm
    {4, 1, false, false},  // rgb10a2_unorm
    {2, 1, false, false},  // r16_unorm
    {2, 1, false, false},  // r16_float
    {4, 1, false, false},  // r32_float
    {4, 1, false, false},  // rg16_float
    {8, 1, false, false},  // rgba16_float
    {16, 1, false, false}, // rgba32_float
    {4, 1, false, false},  // r32_uint
    {8, 4, false, false},  // bc1_unorm
    {16, 4, false, false}, // bc2_unorm
    {16, 4, false, false}, // bc3_unorm
    {2, 1, true, false},   // d16_unorm
    {4, 1, true, false},   // d24_unorm
    {4, 1, true, false},   // d32_float
    {4, 1, true, true},    // d24_unorm_s8_uint
    {8, 1, true, true},    // d32_float_s8_uint
    {16, 4, false, false}, // bc7_unorm
    {8, 1, false, false},  // rg32_float
};
static_assert(sizeof(format_table) / sizeof(format_table[0]) == static_cast<size_t>(Format::count));

} // namespace

FormatInfo format_info(Format format) {
    auto index = static_cast<size_t>(format);
    return index < static_cast<size_t>(Format::count) ? format_table[index] : format_table[0];
}

uint32_t format_bytes(Format format, uint32_t width, uint32_t height) {
    FormatInfo info = format_info(format);
    if (info.block_bytes == 0)
        return 0;
    uint64_t blocks_x = (uint64_t{width} + info.block_size - 1) / info.block_size;
    uint64_t blocks_y = (uint64_t{height} + info.block_size - 1) / info.block_size;
    uint64_t bytes = blocks_x * blocks_y * info.block_bytes;
    return bytes > UINT32_MAX ? 0 : static_cast<uint32_t>(bytes);
}

} // namespace sonar::gpu
