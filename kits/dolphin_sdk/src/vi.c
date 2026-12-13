// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library VI, under its own names, on kits/vi. VIInit starts the kit with the desc's TV format when the port
   has not started it, and the rest forward to it: the retrace count and callbacks are the runtime's retrace, and a
   frame buffer or black set takes effect at the retrace after the next VIFlush. VIConfigure gives the kit the render
   mode's frame buffer as its pan, as the SDK's does, and keeps whether the mode is interlaced: on an interlaced mode
   the next field alternates with the retrace count, from the field above on an even count, and on any other it is
   always the field below. */
#include "internal.h"

#include <sonar/kit/vi/vi.h>

#include <stdint.h>

#define VI_FIELD_BELOW 0u
#define VI_INTERLACE 0u

typedef void (*VIRetraceCallback)(uint32_t retrace_count);

/* void VIInit(void) */
void VIInit(void);
/* void VIConfigure(const GXRenderModeObj* rm) */
void VIConfigure(const sl_dolphin_sdk_gx_render_mode_obj* rm);
/* void VIFlush(void) */
void VIFlush(void);
/* void VIWaitForRetrace(void) */
void VIWaitForRetrace(void);
/* void VISetNextFrameBuffer(void* fb) */
void VISetNextFrameBuffer(void* fb);
/* void* VIGetCurrentFrameBuffer(void) */
void* VIGetCurrentFrameBuffer(void);
/* void* VIGetNextFrameBuffer(void) */
void* VIGetNextFrameBuffer(void);
/* void VISetBlack(BOOL black) */
void VISetBlack(int black);
/* u32 VIGetRetraceCount(void) */
uint32_t VIGetRetraceCount(void);
/* u32 VIGetNextField(void) */
uint32_t VIGetNextField(void);
/* u32 VIGetTvFormat(void) */
uint32_t VIGetTvFormat(void);
/* u32 VIGetDTVStatus(void) */
uint32_t VIGetDTVStatus(void);
/* VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback callback) */
VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback callback);
/* VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback callback) */
VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback callback);

static const char* const log_module = "vi";

/* Nonzero when VIInit started the kit, which shutdown then stops. */
static int started;
static int interlaced;
static int init_failed_logged;

void VIInit(void) {
    sl_vi_desc desc = {SL_SIZE(sl_vi_desc)};
    sl_result result;
    desc.tv_format = sl_dsdk_desc()->tv_format;
    result = sl_vi_init(&desc);
    if (result == SL_OK)
        started = 1;
    else if (result != SL_ERROR_ALREADY_INITIALIZED && !init_failed_logged) {
        init_failed_logged = 1;
        SL_ERROR(log_module, "VIInit: the video kit did not start (%s)", sl_result_string(result));
    }
    interlaced = 1;
}

void VIConfigure(const sl_dolphin_sdk_gx_render_mode_obj* rm) {
    if (rm == NULL)
        return;
    interlaced = (rm->vi_tv_mode & 3u) == VI_INTERLACE;
    sl_vi_configure_pan(0, 0, rm->fb_width, rm->xfb_height);
}

void VIFlush(void) { sl_vi_flush(); }

void VIWaitForRetrace(void) { (void)sl_vi_wait_for_retrace(); }

void VISetNextFrameBuffer(void* fb) { sl_vi_set_next_frame_buffer(fb); }

void* VIGetCurrentFrameBuffer(void) { return sl_vi_current_frame_buffer(); }

void* VIGetNextFrameBuffer(void) { return sl_vi_next_frame_buffer(); }

void VISetBlack(int black) { sl_vi_set_black(black); }

uint32_t VIGetRetraceCount(void) { return sl_vi_retrace_count(); }

uint32_t VIGetNextField(void) {
    if (!interlaced)
        return VI_FIELD_BELOW;
    return (sl_vi_retrace_count() & 1u) == 0 ? 1u : VI_FIELD_BELOW;
}

uint32_t VIGetTvFormat(void) { return sl_vi_tv_format(); }

uint32_t VIGetDTVStatus(void) { return sl_vi_dtv_status(); }

VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback callback) {
    return sl_vi_set_pre_retrace_callback(callback);
}

VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback callback) {
    return sl_vi_set_post_retrace_callback(callback);
}

void sl_dsdk_vi_shutdown(void) {
    if (started)
        sl_vi_shutdown();
    started = 0;
    interlaced = 0;
    init_failed_logged = 0;
}
