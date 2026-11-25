// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's conversion of N64 texels (texture.hpp): texconv_tile, tmem_swap and rgba5551_to_rgb5a3 in
// src/static/libforest/emu64/emu64.c and include/libforest/emu64/emu64.hpp of the Animal Crossing decompilation
// (ac-decomp), into buffers kept by their content rather than by the address emu64's texture caches key them by.
#include "texture.hpp"

#include <sonar/base/endian.h>
#include <sonar/base/hash.h>
#include <sonar/base/memory.hpp>

#include <cstdint>
#include <cstring>

namespace {

namespace emu64 = sonar::emu64;

constexpr uint32_t G_IM_FMT_RGBA = 0, G_IM_FMT_IA = 3;
constexpr uint32_t G_IM_SIZ_4b = 0, G_IM_SIZ_8b = 1, G_IM_SIZ_16b = 2;

constexpr uint64_t frames_kept = 30;

// get_blk_wd_ht's blocks: GX's tile for each N64 size.
constexpr uint8_t blk_tbl[4][2] = {{8, 8}, {8, 4}, {4, 4}, {4, 4}};

// tmem_swap: within a TMEM line whose block number has bit 3 set, the two 4-byte halves of each 8 bytes swap. A line
// size of 0 swaps nothing: emu64 divides by 0 there, which gives 0 on the console.
uint32_t tmem_swap(uint32_t ofs, uint32_t blk_siz) {
    const auto block = static_cast<uint16_t>(blk_siz ? ofs / blk_siz : 0);
    return ofs ^ ((block >> 1) & 4u);
}

// texconv_tile from (0, 0), in the console's byte order. Writes nothing for G_IM_SIZ_32b, nor for a 16-bit format
// other than RGBA and IA, whose output it still steps over.
void texconv_tile(const uint8_t* addr, uint8_t* out, uint32_t wd, uint32_t fmt, uint32_t siz, uint32_t end_wd,
                  uint32_t end_ht, uint32_t line_siz) {
    const uint32_t blk_wd = blk_tbl[siz][0], blk_ht = blk_tbl[siz][1];
    for (uint32_t blk_y = 0; blk_y < end_ht; blk_y += blk_ht) {
        for (uint32_t blk_x = 0; blk_x < end_wd; blk_x += blk_wd) {
            for (uint32_t y = 0; y < blk_ht; ++y) {
                const uint32_t y_ofs = blk_y + y;
                if (siz == G_IM_SIZ_16b) {
                    const uint32_t x_ofs = (blk_x + y_ofs * wd) * 2;
                    for (uint32_t half = 0; half < 2; ++half) {
                        const uint8_t* src = addr + tmem_swap(x_ofs + 4 * half, line_siz);
                        uint8_t* dst = out + 4 * half;
                        if (fmt == G_IM_FMT_RGBA) {
                            sl_store_be16(dst, emu64::rgba5551_to_rgb5a3(sl_load_be16(src)));
                            sl_store_be16(dst + 2, emu64::rgba5551_to_rgb5a3(sl_load_be16(src + 2)));
                        } else if (fmt == G_IM_FMT_IA) {
                            dst[0] = src[1];
                            dst[1] = src[0];
                            dst[2] = src[3];
                            dst[3] = src[2];
                        }
                    }
                    out += 8;
                } else if (siz == G_IM_SIZ_8b) {
                    const uint32_t x_ofs = blk_x + y_ofs * wd;
                    for (uint32_t half = 0; half < 2; ++half) {
                        const uint8_t* src = addr + tmem_swap(x_ofs + 4 * half, line_siz);
                        uint8_t* dst = out + 4 * half;
                        for (int i = 0; i < 4; ++i)
                            dst[i] = fmt == G_IM_FMT_IA ? static_cast<uint8_t>(src[i] << 4 | src[i] >> 4) : src[i];
                    }
                    out += 8;
                } else if (siz == G_IM_SIZ_4b) {
                    std::memcpy(out, addr + tmem_swap((blk_x + y_ofs * wd) / 2, line_siz), 4);
                    out += 4;
                }
            }
        }
    }
}

} // namespace

uint16_t sonar::emu64::rgba5551_to_rgb5a3(uint16_t v) {
    if (v & 1)
        return static_cast<uint16_t>(0x8000 | v >> 1);
    return static_cast<uint16_t>((v >> 4 & ~0xFFu) | (v >> 3 & 0xF0) | (v >> 2 & 0x0F));
}

const uint8_t* sonar::emu64::convert_texels(sl_emu64_textures& textures, uintptr_t source, uint32_t wd, uint32_t fmt,
                                            uint32_t siz, uint32_t end_wd, uint32_t end_ht, uint32_t line_siz,
                                            size_t size, uint32_t format, uint32_t width, uint32_t height,
                                            uint64_t& hash_out) {
    // What texconv_tile leaves unwritten reads 0.
    if (!textures.scratch.resize(size))
        return nullptr;
    uint8_t* converted = textures.scratch.data();
    std::memset(converted, 0, size);
    texconv_tile(reinterpret_cast<const uint8_t*>(source), converted, wd, fmt, siz, end_wd, end_ht, line_siz);

    const uint64_t hash = sl_hash64(converted, size, 0);
    hash_out = hash;
    for (const Buffer& b : textures.buffers)
        if (b.hash == hash && b.format == format && b.width == width && b.height == height && b.size == size &&
            std::memcmp(b.bytes, converted, size) == 0)
            return b.bytes;
    uint8_t* bytes = mem_alloc_array<uint8_t>(size);
    if (!bytes)
        return nullptr;
    if (!textures.buffers.push_back(Buffer{hash, format, width, height, size, bytes, textures.frame})) {
        mem_free_array(bytes, size);
        return nullptr;
    }
    std::memcpy(bytes, converted, size);
    return bytes;
}

void sonar::emu64::buffers_frame(sl_emu64_textures& textures) {
    for (size_t i = textures.buffers.size(); i-- > 0;) {
        Buffer& b = textures.buffers.data()[i];
        for (const Tile& t : textures.tiles)
            if (t.desc.texels == b.bytes)
                b.held = textures.frame;
        if (textures.frame - b.held > frames_kept) {
            mem_free_array(b.bytes, b.size);
            textures.buffers.swap_remove(i);
        }
    }
}

void sonar::emu64::buffers_release(sl_emu64_textures& textures) {
    for (const Buffer& b : textures.buffers)
        mem_free_array(b.bytes, b.size);
    textures.buffers.clear();
}
