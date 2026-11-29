// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX copies of the EFB: turning the copy registers a display list or a FIFO stream writes into the render module's
   copy.

   GX copies its framebuffer, the EFB, when BP 0x52 is written: to a texture in main memory, or to the XFB a frame
   presents. sl_gx_copy_decode() reads a register state that holds that write (material.h's) and gives what a texture
   copy means in the render module's terms: the copy's source, format, filter, gamma and clears as an sl_copy_desc,
   with the address, size and format of the texture GX writes, so that a front end or a kit can keep a target of its
   own for that memory and bind it where the game's textures read it.

   The rules are Dolphin's BPStructs':
   - the source from BP 0x49 and 0x4A, its far edges clipped to the EFB;
   - the address from BP 0x4B and the stride's check from 0x4D;
   - from BP 0x52 itself: the format (bits 3 to 6, its bit 3 the format's bit 3), the clamps (bits 0 and 1), the gamma
     (bits 7 and 8), the halving (bit 9), the clear (bit 11), the XFB (bit 14) and the intensity (bits 15 and 16);
   - depth for the Z24 pixel format (BP 0x43), and alpha 255 for every format without alpha;
   - the filter's seven coefficients, BP 0x53 and 0x54, summed by row;
   - with the clear bit, the color clear when BP 0x41 updates color or alpha and the depth clear when BP 0x40
     updates depth, to BP 0x4F to 0x51's values at the pixel format's precision.

   Every function is pure and thread-safe, and never allocates. */
#ifndef SONAR_FMT_GX_COPY_H
#define SONAR_FMT_GX_COPY_H

#include <sonar/config.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/render.h>

SL_EXTERN_C_BEGIN

/** What sl_gx_copy_decode finds BP 0x52's last write to be. */
typedef enum sl_gx_copy_kind {
    SL_GX_COPY_NONE = 0,    /**< nothing to copy: a source past the EFB's sides, a stride of 0, a format GX does not
                                 define, a half copy smaller than 2 x 2, a NULL argument, or an out of a size
                                 the format does not know */
    SL_GX_COPY_TEXTURE = 1, /**< a copy to a texture: the decode's out holds it */
    SL_GX_COPY_DISPLAY = 2  /**< a copy to the XFB, which a frame presents: out untouched */
} sl_gx_copy_kind;

/** A copy to a texture. */
typedef struct sl_gx_copy {
    uint32_t struct_size SL_SIZE_INIT(sl_gx_copy); /**< in C: SL_SIZE(sl_gx_copy) */
    uint32_t address;                              /**< the texture's GameCube address: BP 0x4B's 24 bits times 32 */
    /** The texture's width in texels: the source's, halved with SL_COPY_FLAG_HALF, rounding down. */
    uint32_t width, height; /**< the texture's height, the same way */
    uint32_t read_format;   /**< the sl_gx_texture_format (texture.h) a texture map reads the copy back as, whose
                                 texels decode to what the copy writes: R4 to I4, the single channels to I8, RA4 to IA4,
                                 the two channels to IA8, and RGB565, RGB5A3 and RGBA8 to themselves */
    uint32_t bytes;         /**< the texture's size in that format, as GX lays it out in memory (sl_gx_texture_size) */
    sl_copy_desc desc;      /**< its view and texture zero, for the caller to set; its struct_size the library's */
} sl_gx_copy;

/** The copy BP 0x52's last write in state runs, against an EFB of efb_width x efb_height pixels: SL_GX_COPY_TEXTURE
    with *out written, SL_GX_COPY_DISPLAY for a copy to the XFB, or SL_GX_COPY_NONE, for the reasons it lists, when
    there is nothing to copy. *out is written only for SL_GX_COPY_TEXTURE. Any thread. */
SL_API sl_gx_copy_kind sl_gx_copy_decode(const sl_gx_register_state* state, uint32_t efb_width, uint32_t efb_height,
                                         sl_gx_copy* out);

/** The color and depth the EFB holds after a clear to color (red, green, blue and alpha) and z (24 bits; the bits
    above are ignored), at pixel_format's precision as Dolphin's ClearScreen keeps them: 6 bits a channel for
    RGBA6_Z24, and RGB565's bits and 16 bits of depth for RGB565_Z16, each read back with its top bits repeated below.
    A format without alpha keeps an alpha of 255, which Dolphin's EFB holds for it and never writes. Depth runs from 0
    (near) to 1 (far). Either output may be NULL; a NULL color leaves out_color as it is. Any thread. */
SL_API void sl_gx_efb_values(sl_gx_pixel_format pixel_format, const uint8_t color[4], uint32_t z, sl_vec4* out_color,
                             float* out_depth);

/** The color and depth a clear writes, BP 0x4F to 0x51, at the precision of the pixel format (BP 0x43):
    sl_gx_efb_values for the registers' values. A copy's clear and a frame's use them. Either output may be NULL; a
    NULL state writes neither. Any thread. */
SL_API void sl_gx_clear_values(const sl_gx_register_state* state, sl_vec4* color, float* depth);

SL_EXTERN_C_END

#endif
