// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Nintendo JSystem BTI / ResTIMG texture header decoder.

   Decodes the standard 32-byte on-disc big-endian ResTIMG header (found in .bti files, BMD/BDL TEX1 blocks, BLO
   screens, and JPC particle textures) into plain host fields, and converts it directly into sl_gx_texture levels
   and sl_sampler_desc for sonar::fmt_gx's texture cache. */
#ifndef SONAR_FMT_RARC_BTI_H
#define SONAR_FMT_RARC_BTI_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Size of an on-disc big-endian ResTIMG (BTI) header in bytes. */
#define SL_BTI_HEADER_SIZE 32u

/** Host-endian fields decoded from a 32-byte on-disc ResTIMG header. */
typedef struct sl_bti_header {
    uint8_t format;          /**< GXTexFmt (sl_gx_texture_format) */
    uint8_t alpha_enabled;   /**< JSystem alpha transparency flag */
    uint16_t width;          /**< width in texels */
    uint16_t height;         /**< height in texels */
    uint8_t wrap_s;          /**< GXTexWrapMode (0 clamp, 1 repeat, 2 mirror) */
    uint8_t wrap_t;          /**< GXTexWrapMode */
    uint8_t index_texture;   /**< nonzero for paletted CI4/CI8/CI14X2 */
    uint8_t palette_format;  /**< GXTlutFmt (0 IA8, 1 RGB565, 2 RGB5A3) */
    uint16_t palette_count;  /**< number of 16-bit palette entries */
    uint32_t palette_offset; /**< byte offset from start of ResTIMG to palette data */
    uint8_t mipmap_enabled;  /**< nonzero if mipmaps are enabled */
    uint8_t edge_lod;        /**< GX edge LOD flag */
    uint8_t bias_clamp;      /**< GX bias clamp flag */
    uint8_t max_aniso;       /**< GXAnisotropy */
    uint8_t min_filter;      /**< GXTexFilter */
    uint8_t mag_filter;      /**< GXTexFilter */
    int8_t min_lod;          /**< fixed 4.4 (1/8 units in JSystem: min_lod * 0.125f) */
    int8_t max_lod;          /**< 1/8 units: max_lod * 0.125f */
    uint8_t mipmap_count;    /**< number of mip levels (0 or 1 means 1 level) */
    uint8_t unknown;         /**< reserved */
    int16_t lod_bias;        /**< 1/100 units in JSystem: lod_bias * 0.01f */
    uint32_t image_offset;   /**< byte offset from start of ResTIMG to image texels */
} sl_bti_header;

/** Decodes a 32-byte big-endian on-disc ResTIMG header into *out. Pure; any thread. */
SL_API sl_result sl_bti_read_be(const void* data, size_t size, sl_bti_header* out);

SL_EXTERN_C_END

#endif
