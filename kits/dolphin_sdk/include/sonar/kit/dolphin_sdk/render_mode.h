// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The SDK's render modes: the six GXRenderModeObj its GX library defines (GXNtsc480IntDf and the rest), field for
   field, and GXAdjustForOverscan's arithmetic on one, for a seam that picks and adjusts a game's mode with no GX. A
   port copies a mode into the game's own GXRenderModeObj, whose layout it checks against
   sl_dolphin_sdk_gx_render_mode_obj. The functions are pure and thread-safe. */
#ifndef SONAR_KIT_DOLPHIN_SDK_RENDER_MODE_H
#define SONAR_KIT_DOLPHIN_SDK_RENDER_MODE_H

#include <sonar/kit/dolphin_sdk/layouts.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** The SDK's render modes, each named by its GXRenderModeObj. */
typedef enum sl_dolphin_sdk_render_mode_id {
    SL_DOLPHIN_SDK_RENDER_MODE_NTSC_480_INT_DF = 0,    /**< GXNtsc480IntDf: NTSC, interlaced, double strike */
    SL_DOLPHIN_SDK_RENDER_MODE_NTSC_480_INT = 1,       /**< GXNtsc480Int: NTSC, interlaced, no deflicker */
    SL_DOLPHIN_SDK_RENDER_MODE_NTSC_480_PROG = 2,      /**< GXNtsc480Prog: NTSC, progressive */
    SL_DOLPHIN_SDK_RENDER_MODE_MPAL_480_INT_DF = 3,    /**< GXMpal480IntDf: MPAL, interlaced */
    SL_DOLPHIN_SDK_RENDER_MODE_PAL_528_INT_DF = 4,     /**< GXPal528IntDf: PAL's 528 lines, interlaced */
    SL_DOLPHIN_SDK_RENDER_MODE_EURGB60_480_INT_DF = 5, /**< GXEurgb60Hz480IntDf: PAL at 60 Hz, interlaced */
    SL_DOLPHIN_SDK_RENDER_MODE_COUNT = 6               /**< the number of modes */
} sl_dolphin_sdk_render_mode_id;

/** The SDK's render mode `id` (sl_dolphin_sdk_render_mode_id), the values its GX library defines, or NULL for an id
    past the last. The mode is the kit's, never changed. */
const sl_dolphin_sdk_gx_render_mode_obj* sl_dolphin_sdk_render_mode(uint32_t id);

/** Writes to *out the mode GXAdjustForOverscan makes of *in for `hor` pixels of overscan on each side and `ver` lines
    above and below: in's fields with the frame buffer, the embedded one's height in proportion, the external one's
    height (by ver for a single-field frame buffer on a mode that is not progressive, else by twice ver) and the
    picture on screen made smaller and its origin moved, each field wrapping as the SDK's u16 does. in and out may be
    the same mode. An external frame buffer height of 0, which the console divides by, takes the embedded one's as it
    is. Nothing is written when in or out is NULL. */
void sl_dolphin_sdk_adjust_for_overscan(const sl_dolphin_sdk_gx_render_mode_obj* in,
                                        sl_dolphin_sdk_gx_render_mode_obj* out, uint16_t hor, uint16_t ver);

SL_EXTERN_C_END

#endif
