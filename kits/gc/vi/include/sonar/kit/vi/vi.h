// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The Dolphin SDK's video library on the runtime's retrace clock: the retrace waits, the retrace count, and the pre-
   and post-retrace callbacks of the GameCube SDK's VI library, on which the Dolphin SDK kit (sonar/kit/dolphin_sdk)
   defines VIWaitForRetrace, VIGetRetraceCount and the rest.

   The retrace interrupt is the SDK's (vi.c's __VIRetraceHandler), run by one runtime retrace callback
   (runtime.h): the count goes up, the pre-retrace callback runs, a pending flush takes effect, then the
   post-retrace callback runs, and threads waiting for the retrace wake after it. With os it runs in interrupt
   context, so the game's callbacks may call only non-blocking functions, such as this kit's setters and getters
   and kits/dolphin_os's message sends.

   The frame buffer and black are latched as the console latched them: a set waits for VIFlush, and the flush
   takes effect at the next retrace. They present nothing, since frames go through render; the kit reports them,
   so a port's presenter can follow them. So does the pan, the rectangle of the frame buffer the VI shows.

   Every function but init and shutdown is lock-free and safe on any thread and in the callbacks. */
#ifndef SONAR_KIT_VI_VI_H
#define SONAR_KIT_VI_VI_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** @name TV formats: the SDK's VI_NTSC to VI_EURGB60, with its values */
/** @{ */
#define SL_VI_TV_NTSC 0      /**< NTSC, 60 Hz */
#define SL_VI_TV_PAL 1       /**< PAL, 50 Hz */
#define SL_VI_TV_MPAL 2      /**< PAL-M, Brazil's 60 Hz PAL */
#define SL_VI_TV_DEBUG 3     /**< the SDK's debug format; sl_vi_tv_format reads it as NTSC */
#define SL_VI_TV_DEBUG_PAL 4 /**< the SDK's debug PAL format; sl_vi_tv_format reads it as PAL */
#define SL_VI_TV_EURGB60 5   /**< a PAL console's 60 Hz mode */
/** @} */

/** VIRetraceCallback: a pre- or post-retrace callback, given the retrace count with this retrace in it, as
    sl_vi_retrace_count reads it. With os it runs in interrupt context. */
typedef void (*sl_vi_retrace_callback)(uint32_t count);

/** The rectangle of the frame buffer the VI shows, in its pixels from the top-left: VIConfigurePan's xOrg, yOrg,
    width and height. */
typedef struct sl_vi_pan {
    /** @name Rectangle */
    /** @{ */
    /** x and y: the rectangle's top-left corner in the frame buffer; width and height: its size. */
    uint16_t x, y;
    uint16_t width, height;
    /** @} */
} sl_vi_pan;

/** The VI kit's set-up for sl_vi_init: the TV format VIGetTvFormat reports. */
typedef struct sl_vi_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_vi_desc); /**< in C: SL_SIZE(sl_vi_desc) */
    uint32_t tv_format;                            /**< SL_VI_TV_*: the disc's region, as the port knows it */
} sl_vi_desc;

/** VIInit. NULL desc: NTSC. Black is in effect and both frame buffers are NULL, as VIInit leaves them; the retrace
    count is the runtime's, which init does not reset. SL_ERROR_NOT_INITIALIZED when the runtime is not running,
    SL_ERROR_ALREADY_INITIALIZED when started, SL_ERROR_INVALID_ARGUMENT for a format past SL_VI_TV_EURGB60,
    SL_ERROR_BUSY when the runtime already has 16 retrace callbacks or from a retrace callback. Any thread, one call
    at a time with sl_vi_shutdown. */
SL_API sl_result sl_vi_init(const sl_vi_desc* desc);
/** Removes the runtime callback and clears the kit's state; does nothing while stopped. Before sl_runtime_stop. Any
    thread but the retrace callbacks, one call at a time with sl_vi_init. */
SL_API void sl_vi_shutdown(void);

/** VIWaitForRetrace: sl_retrace_wait(NULL), with its errors, SL_ERROR_UNSUPPORTED from a callback or interrupt
    context among them. With os, a game thread other than the tick thread returns after the retrace's callbacks
    have run. Any thread but the callbacks. */
SL_API sl_result sl_vi_wait_for_retrace(void);
/** VIGetRetraceCount: the low 32 bits of sl_retrace_count. Inside the callbacks, the count they were given. Any
    thread. */
SL_API uint32_t sl_vi_retrace_count(void);
/** VISetPreRetraceCallback: sets the callback that runs on each retrace before a flush takes effect, and returns
    the previous one. NULL means none. Init and shutdown clear it. Any thread. */
SL_API sl_vi_retrace_callback sl_vi_set_pre_retrace_callback(sl_vi_retrace_callback callback);
/** VISetPostRetraceCallback: sets the callback that runs on each retrace after a flush takes effect, and returns
    the previous one. NULL means none. Init and shutdown clear it. Any thread. */
SL_API sl_vi_retrace_callback sl_vi_set_post_retrace_callback(sl_vi_retrace_callback callback);
/** VISetNextFrameBuffer: takes effect at the first retrace after the next sl_vi_flush. The kit keeps only the
    pointer and never reads through it. Any thread. */
SL_API void sl_vi_set_next_frame_buffer(void* frame_buffer);
/** VISetBlack: nonzero shows black instead of the frame buffer. Takes effect at the first retrace after the next
    sl_vi_flush. Any thread. */
SL_API void sl_vi_set_black(int black);
/** VIFlush: snapshots the next frame buffer and black for the next retrace, as VIFlush copies its registers to the
    shadow set; a set made after it waits for the next flush. Any thread. */
SL_API void sl_vi_flush(void);
/** VIGetNextFrameBuffer: the last frame buffer set, at once. Any thread. */
SL_API void* sl_vi_next_frame_buffer(void);
/** VIGetCurrentFrameBuffer: the frame buffer a retrace last took from a flush. Any thread. */
SL_API void* sl_vi_current_frame_buffer(void);
/** The black in effect: the one a retrace last took from a flush. Any thread. */
SL_API int sl_vi_black(void);
/** VIGetTvFormat: the desc's format, with DEBUG read as NTSC and DEBUG_PAL as PAL, as VIGetTvFormat folds them. Any
    thread. */
SL_API uint32_t sl_vi_tv_format(void);
/** VIConfigurePan: the rectangle of the frame buffer the VI shows, at once. A port's VIConfigure sets it to the whole
    frame buffer, as the SDK's does. Init and shutdown forget it. Any thread. */
SL_API void sl_vi_configure_pan(uint16_t x, uint16_t y, uint16_t width, uint16_t height);
/** The pan last configured, in out. SL_ERROR_NOT_FOUND before the first sl_vi_configure_pan since init or shutdown,
    SL_ERROR_INVALID_ARGUMENT for a NULL out. Any thread. */
SL_API sl_result sl_vi_get_pan(sl_vi_pan* out);
/** VIGetDTVStatus: 1 while sl_os_settings' component_cable is on, 0 otherwise. Any thread. */
SL_API uint32_t sl_vi_dtv_status(void);

SL_EXTERN_C_END

#endif
