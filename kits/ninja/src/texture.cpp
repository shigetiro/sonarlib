// SPDX-License-Identifier: GPL-3.0-or-later
// GVR, GVM and GVPL, as Ninja's and Ginja's loaders read them (find_gvrt_texture_chunk, read_gvrt_file_header,
// load_gvm_texture_archive, load_gvpl_palette, init_ginja_texture_header), and the sampler GXInitTexObj leaves.
#include "read.hpp"

#include <cstring>

using sonar::ninja::be16;
using sonar::ninja::be32;
using sonar::ninja::le32;

namespace {

bool tag_is(const uint8_t* p, const char* tag) { return std::memcmp(p, tag, 4) == 0; }

// The texture a GVRT chunk's 16-byte header describes, its texels from p + 16 for texels_size bytes; false for a
// mipmapped texture that is not square, which init_ginja_texture_header refuses.
bool read_gvrt(const uint8_t* p, size_t texels_size, uint32_t global_index, sl_ninja_gvr* out) {
    const uint32_t word = be32(p + 8);
    out->format_word = word;
    out->global_index = global_index;
    out->info.format = word & 0xFFu;
    out->info.width = be16(p + 0xC);
    out->info.height = be16(p + 0xE);
    out->info.flags = (word & 0x100u ? SL_NINJA_TEXTURE_MIPMAPS : 0u) |
                      (word & 0x200u ? SL_NINJA_TEXTURE_PALETTE : 0u) | (word & 0x800u ? SL_NINJA_TEXTURE_ALPHA : 0u);
    out->texels = p + 16;
    out->texels_size = texels_size;
    return !(word & 0x100u) || out->info.width == out->info.height;
}

uint32_t log2_floor(uint32_t v) {
    uint32_t r = 0;
    while (v > 1) {
        v >>= 1;
        ++r;
    }
    return r;
}

} // namespace

sl_result sl_ninja_gvr_parse(const void* data, size_t size, sl_ninja_gvr* out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = {};
    if (!data)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto* base = static_cast<const uint8_t*>(data);
    uint32_t global_index = 0xFFFFFFFFu;
    size_t at = 0;
    for (;;) {
        if (size - at < 8)
            return SL_ERROR_INVALID_ARGUMENT;
        const uint8_t* p = base + at;
        if (tag_is(p, "GVRT")) {
            if (size - at < 16 || !read_gvrt(p, size - at - 16, global_index, out)) {
                *out = {};
                return SL_ERROR_INVALID_ARGUMENT;
            }
            return SL_OK;
        }
        if (!tag_is(p, "GBIX") || size - at < 12)
            return SL_ERROR_INVALID_ARGUMENT;
        // The index is the chunk's first word, raw; the scan then skips the length's whole words.
        global_index = be32(p + 8);
        const size_t skip = static_cast<size_t>(le32(p + 4) >> 2) * 4;
        if (skip > size - at - 8)
            return SL_ERROR_INVALID_ARGUMENT;
        at += 8 + skip;
    }
}

sl_result sl_ninja_gvm_parse(const void* data, size_t size, sl_ninja_gvm* out, sl_ninja_gvm_entry* entries,
                             sl_ninja_gvr* textures, uint32_t capacity) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = {};
    if (!data || size < 12)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto* base = static_cast<const uint8_t*>(data);
    if (!tag_is(base, "GVMH"))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t header = le32(base + 4);
    const uint32_t flags = be16(base + 8);
    const uint32_t count = be16(base + 10);
    // calc_gvm_entry_stride: the number, then each part the flags name.
    const size_t stride = 2u + (flags & SL_NINJA_GVM_NAMES ? 0x1Cu : 0u) + (flags & SL_NINJA_GVM_FORMATS ? 2u : 0u) +
                          (flags & SL_NINJA_GVM_SIZES ? 2u : 0u) + (flags & SL_NINJA_GVM_GLOBAL_INDEX ? 4u : 0u);
    if (stride * count > size - 12 || header > size - 8)
        return SL_ERROR_INVALID_ARGUMENT;

    // The textures: past the header, any chunks until the first GVRT (seek_gvrt_chunk), then one GVRT each. Checked
    // whole before anything is written.
    size_t first = static_cast<size_t>(header) + 8;
    for (;;) {
        if (size - first < 8)
            return SL_ERROR_INVALID_ARGUMENT;
        if (tag_is(base + first, "GVRT"))
            break;
        const uint32_t skip = le32(base + first + 4);
        if (skip > size - first - 8)
            return SL_ERROR_INVALID_ARGUMENT;
        first += 8 + skip;
    }
    size_t at = first;
    for (uint32_t i = 0; i < count; ++i) {
        if (size - at < 16 || !tag_is(base + at, "GVRT"))
            return SL_ERROR_INVALID_ARGUMENT;
        const uint32_t chunk = le32(base + at + 4);
        sl_ninja_gvr check{};
        if (chunk < 8 || chunk > size - at - 8 || !read_gvrt(base + at, chunk - 8, 0xFFFFFFFFu, &check))
            return SL_ERROR_INVALID_ARGUMENT;
        at += 8 + chunk;
    }
    at = first;
    for (uint32_t i = 0; textures && i < count && i < capacity; ++i) {
        const uint32_t chunk = le32(base + at + 4);
        read_gvrt(base + at, chunk - 8, 0xFFFFFFFFu, &textures[i]);
        at += 8 + chunk;
    }

    out->flags = flags;
    out->count = count;
    const uint8_t* record = base + 12;
    for (uint32_t i = 0; entries && i < count && i < capacity; ++i, record += stride) {
        sl_ninja_gvm_entry& e = entries[i];
        e = {};
        e.number = be16(record);
        e.global_index = 0xFFFFFFFFu;
        const uint8_t* field = record + 2;
        if (flags & SL_NINJA_GVM_NAMES) {
            // The loader copies the name up to its first NUL, within its 28 bytes.
            size_t length = 0;
            while (length < 0x1C && field[length] != 0)
                ++length;
            std::memcpy(e.name, field, length);
            field += 0x1C;
        }
        if (flags & SL_NINJA_GVM_FORMATS)
            field += 2;
        if (flags & SL_NINJA_GVM_SIZES)
            field += 2;
        if (flags & SL_NINJA_GVM_GLOBAL_INDEX)
            e.global_index = be32(field);
    }
    return SL_OK;
}

sl_result sl_ninja_gvpl_parse(const void* data, size_t size, sl_ninja_gvpl* out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = {};
    if (!data || size < 16)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto* p = static_cast<const uint8_t*>(data);
    const uint32_t chunk = le32(p + 4);
    if (!tag_is(p, "GVPL") || chunk < 8 || chunk > size - 8)
        return SL_ERROR_INVALID_ARGUMENT;
    out->format = be16(p + 8);
    out->count = be16(p + 0xE);
    out->entries = p + 16;
    out->size = chunk - 8;
    return SL_OK;
}

uint32_t sl_ninja_texture_levels(const sl_ninja_texture_info* info) {
    if (!info || info->width == 0 || info->height == 0)
        return 0;
    if (!(info->flags & SL_NINJA_TEXTURE_MIPMAPS))
        return 1;
    const uint32_t levels = log2_floor(info->width > info->height ? info->width : info->height) + 1;
    return levels < SL_GX_MAX_LEVELS ? levels : SL_GX_MAX_LEVELS;
}

uint32_t sl_ninja_gvr_levels(const sl_ninja_gvr* gvr, const sl_ninja_gvpl* palette, sl_gx_texture* out,
                             uint32_t capacity) {
    if (!gvr || !out)
        return 0;
    const auto format = static_cast<sl_gx_texture_format>(gvr->info.format);
    const uint32_t levels = sl_ninja_texture_levels(&gvr->info);
    const bool indexed = format == SL_GX_TF_CI4 || format == SL_GX_TF_CI8 || format == SL_GX_TF_CI14X2;
    const auto* texels = static_cast<const uint8_t*>(gvr->texels);
    size_t used = 0;
    uint32_t written = 0;
    for (uint32_t i = 0; i < levels && i < capacity; ++i) {
        const uint32_t w = gvr->info.width >> i ? gvr->info.width >> i : 1;
        const uint32_t h = gvr->info.height >> i ? gvr->info.height >> i : 1;
        const size_t bytes = sl_gx_texture_size(format, w, h);
        if (bytes == 0 || !texels || bytes > gvr->texels_size - used)
            break;
        sl_gx_texture& level = out[written++];
        level = {};
        level.format = format;
        level.width = w;
        level.height = h;
        level.data = texels + used;
        level.size = bytes;
        if (indexed && palette && palette->entries) {
            const size_t entries = palette->size / 2;
            uint32_t count = palette->count < entries ? palette->count : static_cast<uint32_t>(entries);
            if (count > SL_GX_TLUT_MAX_ENTRIES)
                count = SL_GX_TLUT_MAX_ENTRIES;
            level.tlut = palette->entries;
            level.tlut_format = static_cast<sl_gx_tlut_format>(palette->format);
            level.tlut_count = count;
        }
        used += bytes;
    }
    return written;
}

void sl_ninja_sampler(const sl_ninja_texture_info* info, uint32_t wrap_s, uint32_t wrap_t, sl_sampler_desc* out) {
    if (!out)
        return;
    sl_gx_texmap map{};
    map.mag_filter = SL_GX_LINEAR;
    map.min_filter = SL_GX_LINEAR;
    map.levels = 1;
    if (info) {
        // GXInitTexObj: the wraps, linear magnification, and with mipmaps a mip filter over log2 of the larger side.
        map.format = static_cast<uint8_t>(info->format);
        map.width = info->width;
        map.height = info->height;
        map.wrap_s = static_cast<uint8_t>(wrap_s);
        map.wrap_t = static_cast<uint8_t>(wrap_t);
        if (info->flags & SL_NINJA_TEXTURE_MIPMAPS) {
            const bool indexed =
                info->format == SL_GX_TF_CI4 || info->format == SL_GX_TF_CI8 || info->format == SL_GX_TF_CI14X2;
            map.min_filter = static_cast<uint8_t>(indexed ? SL_GX_LIN_MIP_NEAR : SL_GX_LIN_MIP_LIN);
            const uint32_t larger = info->width > info->height ? info->width : info->height;
            map.max_lod = static_cast<float>(log2_floor(larger));
            map.levels = static_cast<uint8_t>(sl_ninja_texture_levels(info));
        }
    }
    sl_gx_sampler(&map, out);
}
