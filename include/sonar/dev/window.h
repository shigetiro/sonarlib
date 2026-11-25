// SPDX-License-Identifier: GPL-3.0-or-later
/* The image a virtual window showed, read back for tests and goldens, outside the stable API. Not installed. */
#ifndef SONAR_DEV_WINDOW_H
#define SONAR_DEV_WINDOW_H

#include <sonar/window.h>

SL_EXTERN_C_BEGIN

/* Reads the image a virtual window showed at its latest present into out, capacity bytes: pixel_height rows of
   pixel_width RGBA8 pixels, top row first, row_bytes apart (0: pixel_width * 4), in (pixel_height - 1) * row_bytes +
   pixel_width * 4 bytes. Black before the first present, and for presents without a GPU device. Waits for the GPU:
   for tests and goldens. SL_ERROR_UNSUPPORTED for a window that is not virtual, SL_ERROR_INVALID_ARGUMENT for a stale
   window, a null out, row_bytes below pixel_width * 4 or a capacity below the pixels'. Main thread. */
SL_DEV_API sl_result sl_window_read_pixels(sl_window window, void* out, size_t capacity, uint32_t row_bytes);

SL_EXTERN_C_END

#endif
