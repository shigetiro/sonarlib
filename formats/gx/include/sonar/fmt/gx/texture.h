// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX textures: decoding the GameCube's and Wii's texture encodings into the formats the render module takes. The
   importer converts textures with these once; textures the game writes at runtime go through them too, cached by
   content hash.

   Encodings. GX stores a texture in tiles of 32 bytes (64 for RGBA8), row by row of tiles, each tile's texels row
   by row, multi-byte values big-endian. A texture's size rounds up to whole tiles: 8 x 8 texels for I4, CI4 and
   CMPR, 8 x 4 for I8, IA4 and CI8, and 4 x 4 for the rest. Each mip level is its own tiled image, the next
   starting where the last ends.

   Targets. Each format decodes to RGBA8, and to its native target:
     I4, I8           R8: the intensity, swizzled to every channel in the sampler
     IA4, IA8         RG8: the intensity in R, the alpha in G
     RGB565           RGB565, where the GPU has it
     CMPR             BC1, block by block: the encoded bits unchanged, so the GPU samples the original data. BC1
                      interpolates its 4-color blocks at thirds where the GameCube blends at 3/8 and 5/8, and its
                      3-color blocks' transparent texels are black where the GameCube's are the colors' average;
                      RGBA8 decodes as the GameCube does.
     CI4, CI8         INDEX8: the palette indices, for a palette that changes at runtime; RGBA8 through a static
     CI14X2           INDEX16                                         palette
   Decoded images are tightly packed rows, top row first; BC1 is rows of 4 x 4 blocks of 8 bytes.

   Texture maps. sl_gx_texmap_decode() reads which texture each of the eight texture maps holds, and how it is
   sampled, from the BP registers a display list or FIFO log writes (material.h's register state).

   Every function is pure and thread-safe, and never allocates. */
#ifndef SONAR_FMT_GX_TEXTURE_H
#define SONAR_FMT_GX_TEXTURE_H

#include <sonar/config.h>
#include <sonar/fmt/gx/material.h>

SL_EXTERN_C_BEGIN

/** Largest width and height GX can address. */
#define SL_GX_TEXTURE_MAX_SIZE 1024u
/** Most palette entries: CI14X2's 14-bit indices. */
#define SL_GX_TLUT_MAX_ENTRIES 16384u

/** Texture formats, numbered as GX's texture image register numbers them. */
typedef enum sl_gx_texture_format {
    SL_GX_TF_I4 = 0x0,     /**< 4-bit intensity */
    SL_GX_TF_I8 = 0x1,     /**< 8-bit intensity */
    SL_GX_TF_IA4 = 0x2,    /**< alpha in the high nibble */
    SL_GX_TF_IA8 = 0x3,    /**< alpha in the first byte */
    SL_GX_TF_RGB565 = 0x4, /**< 5 bits of red, 6 of green, 5 of blue */
    SL_GX_TF_RGB5A3 = 0x5, /**< RGB555 when the top bit is set, else 3 bits of alpha and RGB444 */
    SL_GX_TF_RGBA8 = 0x6,  /**< each tile holds the texels' AR pairs, then their GB pairs */
    SL_GX_TF_CI4 = 0x8,    /**< 4-bit palette indices */
    SL_GX_TF_CI8 = 0x9,    /**< 8-bit palette indices */
    SL_GX_TF_CI14X2 = 0xA, /**< 14-bit indices in 16 bits; the top 2 are ignored */
    SL_GX_TF_CMPR = 0xE    /**< each tile holds four DXT1-like blocks: top left, top right, bottom left, bottom right */
} sl_gx_texture_format;

/** Palette entry formats, as GX numbers them. Entries are 16-bit, big-endian. IA8 holds the alpha in its high byte
    and the intensity in its low one; RGB565 and RGB5A3 hold a color as the texture formats of those names do. */
typedef enum sl_gx_tlut_format { SL_GX_TL_IA8 = 0x0, SL_GX_TL_RGB565 = 0x1, SL_GX_TL_RGB5A3 = 0x2 } sl_gx_tlut_format;

/** What a texture decodes to: RGBA8, which every format decodes to, or a format's native target (the table
    above). */
typedef enum sl_gx_target {
    SL_GX_TARGET_RGBA8 = 0,  /**< 4 bytes a texel: red, green, blue, alpha */
    SL_GX_TARGET_R8 = 1,     /**< 1 byte a texel: the intensity */
    SL_GX_TARGET_RG8 = 2,    /**< 2 bytes a texel: the intensity, then the alpha */
    SL_GX_TARGET_RGB565 = 3, /**< 16 bits, little-endian, red in the top 5 */
    SL_GX_TARGET_BC1 = 4,    /**< 8 bytes a 4 x 4 block of texels */
    SL_GX_TARGET_INDEX8 = 5, /**< 1 byte a texel: the palette index */
    SL_GX_TARGET_INDEX16 = 6 /**< 16 bits, little-endian: the 14-bit palette index, the top 2 bits 0 */
} sl_gx_target;

/** One mip level of a texture. */
typedef struct sl_gx_texture {
    /** The level's encoding. */
    sl_gx_texture_format format;
    /** The width in texels, 1 to SL_GX_TEXTURE_MAX_SIZE. */
    uint32_t width, height; /**< the height in texels, 1 to SL_GX_TEXTURE_MAX_SIZE */
    const void* data;       /**< the encoded level */
    size_t size;            /**< bytes at data: at least sl_gx_texture_size() */
    /** The palette, for a CI format decoded to RGBA8: tlut_count entries at tlut. An index past the last entry
        reads as transparent black. */
    const void* tlut;
    /** The palette's entry format. */
    sl_gx_tlut_format tlut_format;
    uint32_t tlut_count; /**< at most SL_GX_TLUT_MAX_ENTRIES */
} sl_gx_texture;

/** Bytes one level of width x height takes in GX memory, rounded up to whole tiles. 0 for an unknown format or a
    size out of range. Any thread. */
SL_API size_t sl_gx_texture_size(sl_gx_texture_format format, uint32_t width, uint32_t height);

/** The format's native target, as the table above gives it; CI formats give their index target. RGB5A3, RGBA8
    and an unknown format give SL_GX_TARGET_RGBA8. Any thread. */
SL_API sl_gx_target sl_gx_native_target(sl_gx_texture_format format);

/** Bytes the texture decodes to in target. 0 when texture or its data is NULL, the descriptor is invalid (an
    unknown format, a size out of range, too little data, a CI format to RGBA8 without a palette, or with 0 entries,
    more than SL_GX_TLUT_MAX_ENTRIES or an unknown tlut_format) or the target is not one the format decodes to. Any
    thread. */
SL_API size_t sl_gx_texture_decoded_size(const sl_gx_texture* texture, sl_gx_target target);

/** Decodes the texture into out, which holds out_size bytes, and returns the bytes written:
    sl_gx_texture_decoded_size(), or 0, writing nothing, when that is 0 or more than out_size or out is NULL. Any
    thread. */
SL_API size_t sl_gx_texture_decode(const sl_gx_texture* texture, sl_gx_target target, void* out, size_t out_size);

/** Decodes count palette entries to RGBA8, 4 bytes each, for a palette texture that a shader looks indices up in.
    Returns the bytes written: 0, writing nothing, for an unknown format, a count of 0 or past
    SL_GX_TLUT_MAX_ENTRIES, a NULL tlut or out, or out_size below count * 4. Any thread. */
SL_API size_t sl_gx_tlut_decode(sl_gx_tlut_format format, const void* tlut, uint32_t count, void* out, size_t out_size);

/** Wrap modes, as GX numbers them: CLAMP holds coordinates past an edge at the edge's texels, REPEAT repeats the
    texture, and MIRROR repeats it mirrored every other time. */
typedef enum sl_gx_wrap { SL_GX_CLAMP = 0, SL_GX_REPEAT = 1, SL_GX_MIRROR = 2 } sl_gx_wrap;

/** Texture filters, as the GX API numbers them: LINEAR and NEAR magnify; the MIP ones also pick and blend levels
    when minifying. */
typedef enum sl_gx_tex_filter {
    SL_GX_NEAR = 0,          /**< the nearest texel */
    SL_GX_LINEAR = 1,        /**< the nearest 2 x 2 texels, blended */
    SL_GX_NEAR_MIP_NEAR = 2, /**< the nearest texel in the nearest level */
    SL_GX_LIN_MIP_NEAR = 3,  /**< the nearest 2 x 2 texels in the nearest level, blended */
    SL_GX_NEAR_MIP_LIN = 4,  /**< the nearest texel in each of the two nearest levels, blended */
    SL_GX_LIN_MIP_LIN = 5    /**< the nearest 2 x 2 texels in each of the two nearest levels, blended */
} sl_gx_tex_filter;

/** A texture map's texture and sampling, as its BP registers hold them (TX_SETMODE0 and 1, TX_SETIMAGE0 to 3 and
    TX_SETTLUT). */
typedef struct sl_gx_texmap {
    uint32_t address; /**< the first level's physical address in main memory */
    /** The first level's width in texels, 1 to SL_GX_TEXTURE_MAX_SIZE. */
    uint32_t width, height; /**< the first level's height in texels, 1 to SL_GX_TEXTURE_MAX_SIZE */
    uint32_t tmem_even;     /**< a preloaded texture's TMEM addresses, in bytes: its even levels' */
    uint32_t tmem_odd;      /**< and its odd levels' */
    uint32_t tlut_address;  /**< the palette's TMEM address, in bytes, for a CI format */
    float lod_bias;         /**< -4 to 3.96875, in 32nds */
    /** The smallest LOD sampled: 0 to 15.9375, in 16ths; GX sets 0 to 10. */
    float min_lod, max_lod; /**< the largest LOD sampled, the same way as min_lod */
    uint8_t format;         /**< sl_gx_texture_format; 7, 0xB to 0xD and 0xF are kept as written */
    uint8_t levels;         /**< the levels GX samples: 1 without a MIP filter, else up to max_lod's and the size's */
    /** The wrap across s, an sl_gx_wrap; 3 is kept as written. */
    uint8_t wrap_s, wrap_t; /**< the wrap across t, the same way as wrap_s */
    uint8_t min_filter;     /**< sl_gx_tex_filter */
    uint8_t mag_filter;     /**< SL_GX_NEAR or SL_GX_LINEAR */
    uint8_t diagonal_lod;   /**< 1: the LOD comes from the texture coordinates' diagonal, 0: from their edges */
    uint8_t lod_clamp;      /**< 1: the LOD bias is clamped */
    uint8_t max_aniso;      /**< 0, 1 or 2: 1, 2 or 4 samples; 3 is kept as written */
    uint8_t preloaded;      /**< 1: the texture is read from TMEM, where it was preloaded, not from main memory */
    uint8_t tlut_format;    /**< sl_gx_tlut_format; 3 is kept as written */
    uint8_t reserved;       /**< 0 */
} sl_gx_texmap;

/** Decodes texture map index, 0 to 7, from the registers into out, writing every byte, and returns 1. A NULL state
    or an index past 7 gives 0 with out zeroed; a NULL out gives 0, writing nothing. Any thread. */
SL_API int sl_gx_texmap_decode(const sl_gx_register_state* state, uint32_t index, sl_gx_texmap* out);

/** Bytes GXGetTexBufferSize gives for a texture of width x height in `format` (GXTexFmt's value, the copy and depth
    formats too), bit for bit: whole tiles of the format (8 x 8, 8 x 4 or 4 x 4 texels of 32 bytes, 64 for RGBA8 and
    Z24X8; an unknown format counts each texel as a tile of 32 bytes). For `mipmap` 1 it is the sum over `max_lod`
    levels, the first at the given size and each next one half as wide and high, at least 1, stopping after the 1 x 1
    level, so 0 for a max_lod of 0; for any other mipmap, one level. The sizes are the SDK's u16 and the sum wraps as
    its u32 does; the SDK asserts sizes up to 1024 and, for mipmap 1, powers of 2, which a port's game met, so this
    gives the arithmetic for any size and checks none. Any thread. */
SL_API uint32_t sl_gx_texture_buffer_size(uint16_t width, uint16_t height, uint32_t format, uint8_t mipmap,
                                          uint8_t max_lod);

SL_EXTERN_C_END

#endif
