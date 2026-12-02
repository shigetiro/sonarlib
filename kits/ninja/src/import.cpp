// SPDX-License-Identifier: GPL-3.0-or-later
// What an importer needs of Ninja's resources: a chunk list's size and its words in the host's order, and a POF0
// table as relocation slots and back.
#include <sonar/kit/ninja/ninja.h>

#include "read.hpp"

#include <cstdint>
#include <cstring>

namespace {

using sonar::ninja::be16;
using sonar::ninja::be32;
using sonar::ninja::le32;

// A list's word at p: big-endian, or in the host's order for a list in the host's memory.
uint16_t r16(const uint8_t* p, bool host) {
    if (!host)
        return be16(p);
    uint16_t v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
uint32_t r32(const uint8_t* p, bool host) {
    if (!host)
        return be32(p);
    uint32_t v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

// A vertex chunk type's record, as Ninja's chunk format lays it out (NJD_VERTOFF + 0 to 18): its 32-bit words, and
// whether its last word is two 16-bit fields. Types 0x23, 0x29, 0x2A and 0x2C are those PSO's
// dispatch_chunk_vertex_list reads (render/ChunkModelDraw.cpp:666); 0x2C's last word is WeightedChunkVertex's s16
// weight and u16 index (include/pso/render/ChunkModelDraw.h:47), read as halves by both its paired-single path and
// its native fallback. The other types' layouts are Ninja's, which no code of the kit or the game reads.
struct VertexLayout {
    uint32_t words; // 0 for a type Ninja does not define
    bool halves;
};

VertexLayout vertex_layout(uint32_t type) {
    switch (type) {
    case 0x20: return {4, false}; // SH: x, y, z, 1
    case 0x21: return {8, false}; // VN_SH: x, y, z, 1, nx, ny, nz, 0
    case 0x22: return {3, false}; // CV: x, y, z
    case 0x23:                    // D8: x, y, z, ARGB
    case 0x24: return {4, false}; // UF: x, y, z, user flags
    case 0x25:                    // NF: x, y, z, Ninja flags (weight, index)
    case 0x26:                    // S5: x, y, z, two 565 colours
    case 0x27:                    // S4: x, y, z, a 4444 and a 565 colour
    case 0x28: return {4, true};  // IN: x, y, z, two intensities
    case 0x29: return {6, false}; // VN: x, y, z, nx, ny, nz
    case 0x2A:                    // VN_D8
    case 0x2B: return {7, false}; // VN_UF
    case 0x2C:                    // VN_NF
    case 0x2D:                    // VN_S5
    case 0x2E:                    // VN_S4
    case 0x2F: return {7, true};  // VN_IN
    case 0x30: return {4, false}; // VNX: x, y, z, a packed normal
    case 0x31:                    // VNX_D8
    case 0x32: return {5, false}; // VNX_UF
    default: return {0, false};
    }
}

// A polygon chunk's bytes from its header at p, with room bytes from p on; 0 for a type Ninja does not define, -1 for
// a chunk the bytes do not hold, -2 for a negative size, its words in the host's order with host. The ranges are
// dispatch_chunk_polygon_list's (render/ChunkModelDraw.cpp:574); within them, the types Ninja defines.
long polygon_chunk(const uint8_t* p, size_t room, bool host) {
    const uint16_t header = r16(p, host);
    const uint32_t type = header & 0xFFu;
    if (header == 0x00FFu)
        return 2;
    if (type < 8)
        return type <= 5 ? 2 : 0; // null, blend alpha, mipmap adjust, specular exponent, cache, draw
    if (type < 16) {
        if (type > 9) // texture and its second form
            return 0;
        return room < 4 ? -1 : 4;
    }
    long size = 0;
    if (type < 64) {
        if (!(type <= 31 || (type >= 56 && type <= 58))) // materials, volumes
            return 0;
        if (room < 4)
            return -1;
        const int16_t n = static_cast<int16_t>(r16(p + 2, host));
        if (n < 0)
            return -2;
        size = 4 + 2L * n;
    } else {
        if (type > 75) // strips, 0x40 to 0x4B; 0xFF with flags is no end
            return 0;
        if (room < 4)
            return -1;
        size = 4 + 2L * r16(p + 2, host); // as the draw steps: past the size word, then strip_size - 1 after the info
    }
    return static_cast<size_t>(size) > room ? -1 : size;
}

// Walks the list: SL_OK with its bytes in *out, or the failure with the failing chunk's offset in *out. With fix, a
// vertex list's chunks are also put in the host's order as they are passed, which the caller does only after a
// first walk without it succeeded. With host, the list's words are in the host's order already, and fix is false.
sl_result walk(uint8_t* list, size_t size, sl_ninja_list kind, size_t* out, bool fix, bool host = false) {
    size_t at = 0;
    if (kind == SL_NINJA_LIST_VERTEX) {
        for (;;) {
            *out = at;
            if (size - at < 4)
                return SL_ERROR_INVALID_ARGUMENT;
            const uint32_t header = r32(list + at, host);
            if ((header & 0xFFu) == 0xFFu) {
                if (fix)
                    std::memcpy(list + at, &header, 4);
                *out = at + 4;
                return SL_OK;
            }
            const VertexLayout layout = vertex_layout(header & 0xFFu);
            if (layout.words == 0)
                return SL_ERROR_UNSUPPORTED;
            const size_t length = header >> 16;
            const size_t bytes = 4 * (1 + length);
            if (bytes > size - at)
                return SL_ERROR_INVALID_ARGUMENT;
            if (length < 1)
                return SL_ERROR_INVALID_ARGUMENT;
            const uint32_t count = r32(list + at + 4, host) >> 16;
            if (1 + static_cast<size_t>(count) * layout.words > length)
                return SL_ERROR_INVALID_ARGUMENT;
            if (fix) {
                for (size_t w = 0; w <= length; ++w) {
                    uint8_t* p = list + at + 4 * w;
                    // The record word w - 2 is in, from the first record after the header and info words.
                    if (layout.halves && w >= 2 && (w - 2) % layout.words == layout.words - 1 &&
                        (w - 2) / layout.words < count) {
                        const uint16_t h[2] = {be16(p), be16(p + 2)};
                        std::memcpy(p, h, 4);
                    } else {
                        const uint32_t v = be32(p);
                        std::memcpy(p, &v, 4);
                    }
                }
            }
            at += bytes;
        }
    }
    for (;;) {
        *out = at;
        if (size - at < 2)
            return SL_ERROR_INVALID_ARGUMENT;
        const long bytes = polygon_chunk(list + at, size - at, host);
        if (bytes == 0)
            return SL_ERROR_UNSUPPORTED;
        if (bytes < 0)
            return SL_ERROR_INVALID_ARGUMENT;
        const bool end = r16(list + at, host) == 0x00FFu;
        at += static_cast<size_t>(bytes);
        if (end) {
            *out = at;
            return SL_OK;
        }
    }
}

sl_result check(const void* list, size_t size, sl_ninja_list kind) {
    if ((!list && size) || (kind != SL_NINJA_LIST_VERTEX && kind != SL_NINJA_LIST_POLYGON))
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_OK;
}

// A POF0 entry for a step of words: 1, 2 or 4 bytes, the top two bits of the first giving the length.
size_t pof0_entry(uint32_t step, uint8_t* out) {
    if (step <= 0x3Fu) {
        out[0] = static_cast<uint8_t>(0x40u | step);
        return 1;
    }
    if (step <= 0x3FFFu) {
        out[0] = static_cast<uint8_t>(0x80u | step >> 8);
        out[1] = static_cast<uint8_t>(step);
        return 2;
    }
    out[0] = static_cast<uint8_t>(0xC0u | step >> 24);
    out[1] = static_cast<uint8_t>(step >> 16);
    out[2] = static_cast<uint8_t>(step >> 8);
    out[3] = static_cast<uint8_t>(step);
    return 4;
}

} // namespace

namespace sonar::ninja {

sl_result host_list_size(const void* list, size_t size, sl_ninja_list kind, size_t* out) {
    *out = 0;
    // The walk only reads when fix is false.
    return walk(static_cast<uint8_t*>(const_cast<void*>(list)), size, kind, out, false, true);
}

} // namespace sonar::ninja

extern "C" {

sl_result sl_ninja_chunk_list_size(const void* list, size_t size, sl_ninja_list kind, size_t* out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = 0;
    const sl_result r = check(list, size, kind);
    if (r != SL_OK)
        return r;
    // The walk only reads when fix is false.
    return walk(static_cast<uint8_t*>(const_cast<void*>(list)), size, kind, out, false);
}

sl_result sl_ninja_chunk_list_to_host(void* list, size_t size, sl_ninja_list kind, size_t* out) {
    size_t bytes = 0;
    sl_result r = check(list, size, kind);
    if (r == SL_OK)
        r = walk(static_cast<uint8_t*>(list), size, kind, &bytes, false);
    if (out)
        *out = bytes;
    if (r != SL_OK)
        return r;
    auto* p = static_cast<uint8_t*>(list);
    if (kind == SL_NINJA_LIST_VERTEX)
        return walk(p, size, kind, &bytes, true);
    for (size_t at = 0; at < bytes; at += 2) {
        const uint16_t v = be16(p + at);
        std::memcpy(p + at, &v, 2);
    }
    return SL_OK;
}

// read_ninja_chunk (render/ScreenSpriteDraw.cpp:326) and load_nj_chunk_model_resource (render/TextureLoad.cpp:478):
// the tag as 4 characters, the size little-endian, then size bytes of entries, each relocating the word step * 4
// bytes past the last, from the data's start.
sl_result sl_ninja_pof0_read(const void* data, size_t size, uint32_t* slots, uint32_t capacity, uint32_t* count) {
    if (!count)
        return SL_ERROR_INVALID_ARGUMENT;
    *count = 0;
    if (!data || size < 8 || std::memcmp(data, "POF0", 4) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto* p = static_cast<const uint8_t*>(data);
    const uint32_t table = le32(p + 4);
    if (table > size - 8)
        return SL_ERROR_INVALID_ARGUMENT;
    p += 8;
    uint64_t pos = 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < table;) {
        const uint8_t b0 = p[i];
        const uint32_t length = b0 >> 6 == 3 ? 4 : b0 >> 6;
        if (length == 0) { // the loaders skip a byte whose top bits are 0: padding
            ++i;
            continue;
        }
        if (length > table - i) // the loaders' count of bytes left would wrap
            return SL_ERROR_INVALID_ARGUMENT;
        uint32_t step = b0 & 0x3Fu;
        for (uint32_t k = 1; k < length; ++k)
            step = step << 8 | p[i + k];
        i += length;
        if (n > 0 && step == 0) // the word relocated twice
            return SL_ERROR_INVALID_ARGUMENT;
        pos += 4ull * step;
        if (pos > 0xFFFFFFFCull)
            return SL_ERROR_INVALID_ARGUMENT;
        if (slots && n < capacity)
            slots[n] = static_cast<uint32_t>(pos);
        ++n;
    }
    *count = n;
    if (slots && n > capacity)
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_OK;
}

sl_result sl_ninja_pof0_write(const uint32_t* slots, uint32_t count, void* out, size_t capacity, size_t* size) {
    if (!size)
        return SL_ERROR_INVALID_ARGUMENT;
    *size = 0;
    if (!slots && count)
        return SL_ERROR_INVALID_ARGUMENT;
    size_t table = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (slots[i] % 4 != 0 || (i > 0 && slots[i] <= slots[i - 1]))
            return SL_ERROR_INVALID_ARGUMENT;
        const uint32_t step = (slots[i] - (i ? slots[i - 1] : 0)) / 4;
        table += step <= 0x3Fu ? 1 : step <= 0x3FFFu ? 2 : 4;
    }
    table = (table + 3) & ~size_t{3}; // padded with zeros to a multiple of 4
    *size = 8 + table;
    if (!out)
        return SL_OK;
    if (capacity < 8 + table)
        return SL_ERROR_INVALID_ARGUMENT;
    auto* p = static_cast<uint8_t*>(out);
    std::memcpy(p, "POF0", 4);
    for (int k = 0; k < 4; ++k)
        p[4 + k] = static_cast<uint8_t>(table >> (8 * k));
    size_t at = 8;
    for (uint32_t i = 0; i < count; ++i)
        at += pof0_entry((slots[i] - (i ? slots[i - 1] : 0)) / 4, p + at);
    std::memset(p + at, 0, 8 + table - at);
    return SL_OK;
}

} // extern "C"
