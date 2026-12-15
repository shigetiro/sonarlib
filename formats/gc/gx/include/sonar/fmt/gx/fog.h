// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX's fog as the SDK computes it: the registers GXSetFog writes from a fog's type and its start, end, near and far
   depths, the table GXInitFogAdjTable makes from a frame's width and a projection, and the registers
   GXSetFogRangeAdj writes from that table, for a seam that keeps a game's fog with no GX state. The values are the
   SDK's bit for bit, in its order of operations and its single-precision arithmetic as the console's
   (sonar/legacy/fp.h), and the fields are what the hardware reads of each register. This is the revision of the SDK
   that PSO's and Animal Crossing's discs carry: its GXSetFog writes the projection bit 0, so an orthographic type is
   read as the perspective one; a later revision's orthographic arithmetic is not covered. The functions are pure and
   thread-safe, and never allocate. */
#ifndef SONAR_FMT_GX_FOG_H
#define SONAR_FMT_GX_FOG_H

#include <sonar/config.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** The fog GXSetFog sets: the four registers it writes before its color's and their fields as the hardware reads
    them. */
typedef struct sl_gx_fog {
    uint32_t registers[4]; /**< BP registers 0xEE to 0xF1 as GXSetFog writes them, each one's id in its top byte */
    float a;               /**< A: the float's sign, exponent and top 11 mantissa bits, as the register keeps them */
    float c;               /**< C, kept as A is */
    uint32_t b_magnitude;  /**< B's mantissa, 24 bits */
    uint8_t b_shift;       /**< B's shift, the register's 5 bits */
    uint8_t type;          /**< The function in bits 0 to 2 and the projection in bit 3, which GXSetFog writes 0 */
} sl_gx_fog;

/** Writes to *out the fog GXSetFog sets for the fog `type` (GXFogType's value) between the depths `startz` and `endz`
    of a projection whose near and far planes are `nearz` and `farz`. Equal near and far, or equal start and end,
    give A 0, B 0.5 and C 0. Nothing is written for a NULL out. */
SL_API void sl_gx_fog_compute(uint32_t type, float startz, float endz, float nearz, float farz, sl_gx_fog* out);

/** Writes to out the ten entries GXInitFogAdjTable makes for a frame `width` pixels wide and the projection
    `projection` (GXSetProjection's matrix: perspective when m[3][3] is 0, which reads m[0][0], m[0][2], m[2][2] and
    m[2][3], else orthographic, which reads m[0][0], m[0][3], m[2][2] and m[2][3]): each entry is 256 times the
    distance's ratio to the depth at 32, 64 and on to 320 pixels from the frame's center, 12 bits. Nothing is written
    for a NULL projection or out. */
SL_API void sl_gx_fog_range_table(uint16_t width, const float projection[4][4], uint16_t out[10]);

/** The range adjustment GXSetFogRangeAdj sets: the six registers it writes and their fields as the hardware reads
    them. */
typedef struct sl_gx_fog_range {
    uint32_t registers[6]; /**< BP registers 0xE9 to 0xED, the table's, then 0xE8, as GXSetFogRangeAdj writes them */
    uint16_t k[10];        /**< The table's entries in its order, 12 bits each: entry 2i is register i's low half */
    int16_t center;        /**< The frame's center column the adjustment runs from, -342 to 681 */
    uint8_t enabled;       /**< 1 when the adjustment is on: bit 0 of the enable GXSetFogRangeAdj is given */
} sl_gx_fog_range;

/** Writes to *out the range adjustment GXSetFogRangeAdj sets from `enable`, the frame's `center` column and `table`
    (sl_gx_fog_range_table's). GXSetFogRangeAdj writes the table's registers only for a nonzero enable, so for a zero
    one, or a NULL table, registers[0] to [4] are left as *out has them, the registers the hardware keeps, and k is
    read from them. Nothing is written for a NULL out. */
SL_API void sl_gx_fog_range_adjust(uint8_t enable, uint16_t center, const uint16_t table[10], sl_gx_fog_range* out);

SL_EXTERN_C_END

#endif
