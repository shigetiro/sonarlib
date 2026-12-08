// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/dds.hpp"

#include "render/sink.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace sonar::render {
namespace {

constexpr uint32_t dds_magic = 0x20534444; // "DDS "
constexpr size_t header_bytes = 124, dx10_bytes = 20;

// DDS_HEADER.dwFlags
constexpr uint32_t flags_texture = 0x1007; // caps, height, width and pixel format
constexpr uint32_t flags_pitch = 0x8;
constexpr uint32_t flags_mipmap = 0x20000;
constexpr uint32_t flags_linear_size = 0x80000;
constexpr uint32_t flags_volume = 0x800000;
// DDS_PIXELFORMAT.dwFlags
constexpr uint32_t pf_fourcc = 0x4, pf_rgb = 0x40, pf_rgba = 0x41;
// DDS_HEADER.dwCaps2
constexpr uint32_t caps2_cubemap = 0x200;

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
}

uint32_t read32(const uint8_t* p) {
    return uint32_t{p[0]} | uint32_t{p[1]} << 8 | uint32_t{p[2]} << 16 | uint32_t{p[3]} << 24;
}

// The uncompressed layouts Dolphin takes, each by its exact pixel format, and how each becomes RGBA8.
enum class Layout { block, a8r8g8b8, x8r8g8b8, x8b8g8r8, r8g8b8, a8b8g8r8 };

struct PixelFormat {
    uint32_t size, flags, fourcc, bits, r, g, b, a;
    bool operator==(const PixelFormat&) const = default;
};

constexpr struct {
    PixelFormat format;
    Layout layout;
} layouts[] = {
    {{32, pf_rgba, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000}, Layout::a8r8g8b8},
    {{32, pf_rgb, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0x00000000}, Layout::x8r8g8b8},
    {{32, pf_rgb, 0, 32, 0x000000ff, 0x0000ff00, 0x00ff0000, 0x00000000}, Layout::x8b8g8r8},
    {{32, pf_rgb, 0, 24, 0x00ff0000, 0x0000ff00, 0x000000ff, 0x00000000}, Layout::r8g8b8},
    {{32, pf_rgba, 0, 32, 0x000000ff, 0x0000ff00, 0x00ff0000, 0xff000000}, Layout::a8b8g8r8},
};

// One row of `texels` in the file's layout into RGBA8.
void to_rgba8(Layout layout, const uint8_t* in, uint32_t texels, uint8_t* out) {
    const uint32_t step = layout == Layout::r8g8b8 ? 3 : 4;
    for (uint32_t x = 0; x < texels; ++x, in += step, out += 4) {
        switch (layout) {
        case Layout::a8r8g8b8: out[0] = in[2], out[1] = in[1], out[2] = in[0], out[3] = in[3]; break;
        case Layout::x8r8g8b8:
        case Layout::r8g8b8: out[0] = in[2], out[1] = in[1], out[2] = in[0], out[3] = 0xff; break;
        case Layout::x8b8g8r8: out[0] = in[0], out[1] = in[1], out[2] = in[2], out[3] = 0xff; break;
        case Layout::a8b8g8r8:
        case Layout::block: std::memcpy(out, in, 4); break;
        }
    }
}

} // namespace

bool read_dds(const uint8_t* data, size_t size, bool first_only, DdsLevels* out, const char** why) {
    const char* unused = nullptr;
    if (!why)
        why = &unused;
    *out = {};
    if (!data || size < 4 + header_bytes || read32(data) != dds_magic) {
        *why = "not a DDS file";
        return false;
    }
    const uint8_t* head = data + 4;
    const uint32_t flags = read32(head + 4);
    if (read32(head) < header_bytes || (flags & flags_texture) != flags_texture) {
        *why = "its header is incomplete";
        return false;
    }
    if (flags & flags_volume) {
        *why = "it is a 3D texture";
        return false;
    }
    const uint32_t height = read32(head + 8), width = read32(head + 12), pitch = read32(head + 16);
    if (width == 0 || height == 0) {
        *why = "it has no width or height";
        return false;
    }
    uint32_t mip_count = 1;
    if (flags & flags_mipmap)
        mip_count = read32(head + 24) ? read32(head + 24) : texture_max_levels(width, height);
    const PixelFormat pf{read32(head + 72), read32(head + 76), read32(head + 80), read32(head + 84),
                         read32(head + 88), read32(head + 92), read32(head + 96), read32(head + 100)};
    const uint32_t caps2 = read32(head + 108);
    size_t offset = 4 + header_bytes;

    Layout layout = Layout::block;
    sl_texture_format format = SL_TEXTURE_RGBA8;
    uint32_t block = 1, block_bytes = 4; // texels a block's side, bytes a block
    if (pf.flags & pf_fourcc) {
        uint32_t dxgi = 0, array_size = 1;
        if (pf.fourcc == fourcc('D', 'X', '1', '0')) {
            if (size < offset + dx10_bytes) {
                *why = "its DX10 header is incomplete";
                return false;
            }
            dxgi = read32(data + offset);
            array_size = read32(data + offset + 12);
            offset += dx10_bytes;
        } else if (caps2 & caps2_cubemap) {
            array_size = 6;
        }
        if (array_size != 1) {
            *why = "it is not one 2D texture";
            return false;
        }
        block = 4;
        block_bytes = 16;
        if (pf.fourcc == fourcc('D', 'X', 'T', '1') || dxgi == 71) {
            format = SL_TEXTURE_BC1;
            block_bytes = 8;
        } else if (pf.fourcc == fourcc('D', 'X', 'T', '3') || dxgi == 74) {
            format = SL_TEXTURE_BC2;
        } else if (pf.fourcc == fourcc('D', 'X', 'T', '5') || dxgi == 77) {
            format = SL_TEXTURE_BC3;
        } else if (dxgi == 98) {
            format = SL_TEXTURE_BC7;
        } else {
            *why = "its format is not BC1, BC2, BC3 or BC7";
            return false;
        }
    } else {
        const auto* found =
            std::find_if(std::begin(layouts), std::end(layouts), [&](const auto& l) { return l.format == pf; });
        if (found == std::end(layouts)) {
            *why = "its format is not BC1, BC2, BC3, BC7 or 8-bit RGB";
            return false;
        }
        if (caps2 & caps2_cubemap) {
            *why = "it is not one 2D texture";
            return false;
        }
        layout = found->layout;
        block_bytes = pf.bits / 8;
    }
    if (offset >= size) {
        *why = "it holds no texels";
        return false;
    }
    if (block > 1 && !first_only && (width % block != 0 || height % block != 0)) {
        *why = "its first level's sides are not whole blocks";
        return false;
    }

    // The first level, whose rows may have a pitch.
    const uint32_t blocks_wide = std::max<uint32_t>((width + block - 1) / block, 1u);
    const uint32_t blocks_high = std::max<uint32_t>((height + block - 1) / block, 1u);
    uint64_t row_bytes = uint64_t{blocks_wide} * block_bytes;
    if ((flags & flags_pitch) && (flags & flags_linear_size)) {
        if (pitch < block_bytes || uint64_t{std::max<uint32_t>(pitch / block_bytes, 1u)} * block_bytes < row_bytes) {
            *why = "its pitch is shorter than a row";
            return false;
        }
        row_bytes = uint64_t{std::max<uint32_t>(pitch / block_bytes, 1u)} * block_bytes;
    }

    // The levels kept and the bytes they take.
    const uint32_t max_levels = texture_max_levels(width, height);
    const auto level_out = [&](uint32_t level) {
        return texture_level_bytes(format, texture_level_side(width, level), texture_level_side(height, level));
    };
    const auto level_in = [&](uint32_t level) {
        if (level == 0)
            return row_bytes * blocks_high;
        const uint32_t w = texture_level_side(width, level), h = texture_level_side(height, level);
        return uint64_t{std::max<uint32_t>((w + block - 1) / block, 1u)} *
               std::max<uint32_t>((h + block - 1) / block, 1u) * block_bytes;
    };
    if (first_only)
        mip_count = 1;
    uint64_t total = 0, at = offset;
    uint32_t count = 0;
    for (; count < mip_count && count < max_levels; ++count) {
        if (at + level_in(count) > size)
            break;
        at += level_in(count);
        total += level_out(count);
    }
    if (count == 0) {
        *why = "it is shorter than its first level";
        return false;
    }
    out->read = count;
    if (count == max_levels && mip_count > max_levels) {
        // Dolphin reads on, each further level 1 x 1, while the file holds them.
        const uint64_t extra = (size - at) / block_bytes;
        out->read = static_cast<uint32_t>(std::min<uint64_t>(uint64_t{max_levels} + extra, mip_count));
    }
    if (total > SIZE_MAX || !out->bytes.resize(static_cast<size_t>(total))) {
        *why = "memory ran out";
        out->read = 0;
        return false;
    }

    uint8_t* to = out->bytes.data();
    const uint8_t* from = data + offset;
    for (uint32_t level = 0; level < count; ++level) {
        const uint32_t w = texture_level_side(width, level), h = texture_level_side(height, level);
        const uint32_t rows = std::max<uint32_t>((h + block - 1) / block, 1u);
        const uint64_t in_row = level == 0 ? row_bytes : level_in(level) / rows;
        const auto out_row = static_cast<size_t>(level_out(level) / rows);
        for (uint32_t y = 0; y < rows; ++y) {
            if (layout == Layout::block)
                std::memcpy(to, from + y * in_row, out_row);
            else
                to_rgba8(layout, from + y * in_row, w, to);
            to += out_row;
        }
        from += level_in(level);
    }
    out->format = format;
    out->width = width;
    out->height = height;
    out->count = count;
    return true;
}

} // namespace sonar::render
