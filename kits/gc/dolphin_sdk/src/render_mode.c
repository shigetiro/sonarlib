// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK's render modes (render_mode.h): GXFrameBuf.c's six GXRenderModeObj as its data has them, and
   GXAdjustForOverscan's statements on a copy of the mode it reads, which is what the SDK's do in place, since each of
   them reads a field before it writes that field and the proportion reads both heights before either is written. */
#include <sonar/kit/dolphin_sdk/render_mode.h>

#include <stddef.h>

// Every mode's anti-aliasing samples: all at the pixel's center, (6, 6) in twelfths.
#define SL_DSDK_SAMPLES {{6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}}
// The vertical filters: the deflicker of the double-strike modes, and the plain one of the others.
#define SL_DSDK_DEFLICKER {8, 8, 10, 12, 10, 8, 8}
#define SL_DSDK_PLAIN {0, 0, 21, 22, 21, 0, 0}

static const sl_dolphin_sdk_gx_render_mode_obj modes[SL_DOLPHIN_SDK_RENDER_MODE_COUNT] = {
    {0, 640, 480, 480, 40, 0, 640, 480, 1, 0, 0, SL_DSDK_SAMPLES, SL_DSDK_DEFLICKER},  /* GXNtsc480IntDf */
    {0, 640, 480, 480, 40, 0, 640, 480, 1, 0, 0, SL_DSDK_SAMPLES, SL_DSDK_PLAIN},      /* GXNtsc480Int */
    {2, 640, 480, 480, 40, 0, 640, 480, 0, 0, 0, SL_DSDK_SAMPLES, SL_DSDK_PLAIN},      /* GXNtsc480Prog */
    {8, 640, 480, 480, 40, 0, 640, 480, 1, 0, 0, SL_DSDK_SAMPLES, SL_DSDK_DEFLICKER},  /* GXMpal480IntDf */
    {4, 640, 528, 528, 40, 23, 640, 528, 1, 0, 0, SL_DSDK_SAMPLES, SL_DSDK_DEFLICKER}, /* GXPal528IntDf */
    {20, 640, 480, 480, 40, 0, 640, 480, 1, 0, 0, SL_DSDK_SAMPLES, SL_DSDK_DEFLICKER}, /* GXEurgb60Hz480IntDf */
};

const sl_dolphin_sdk_gx_render_mode_obj* sl_dolphin_sdk_render_mode(uint32_t id) {
    return id < SL_DOLPHIN_SDK_RENDER_MODE_COUNT ? &modes[id] : NULL;
}

void sl_dolphin_sdk_adjust_for_overscan(const sl_dolphin_sdk_gx_render_mode_obj* in,
                                        sl_dolphin_sdk_gx_render_mode_obj* out, uint16_t hor, uint16_t ver) {
    if (in == NULL || out == NULL)
        return;
    const sl_dolphin_sdk_gx_render_mode_obj src = *in;
    const uint16_t hor2 = (uint16_t)(hor * 2u);
    const uint16_t ver2 = (uint16_t)(ver * 2u);
    // The product as the console's mullw makes it and the quotient as its divwu, unsigned.
    const uint32_t verf = src.xfb_height != 0 ? (uint32_t)ver2 * src.efb_height / src.xfb_height : 0;
    *out = src;
    out->fb_width = (uint16_t)(src.fb_width - hor2);
    out->efb_height = (uint16_t)(src.efb_height - verf);
    // VI_XFBMODE_SF on a mode that is not progressive (VI_PROGRESSIVE's bit 1) takes ver once, else twice.
    if (src.xfb_mode == 0 && (src.vi_tv_mode & 2u) != 2u)
        out->xfb_height = (uint16_t)(src.xfb_height - ver);
    else
        out->xfb_height = (uint16_t)(src.xfb_height - ver2);
    out->vi_width = (uint16_t)(src.vi_width - hor2);
    out->vi_height = (uint16_t)(src.vi_height - ver2);
    out->vi_x_origin = (uint16_t)(src.vi_x_origin + hor);
    out->vi_y_origin = (uint16_t)(src.vi_y_origin + ver);
}
