// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   CRI Sofdec (SFD) movie decoder over sonarlib's virtual file system. Decodes MPEG-1 video frames from imported
   package entries (sl_fs_open / sl_fs_read) directly to RGBA8888 without reading loose host files, and supports
   seamless multi-file playlists. */
#ifndef SONAR_FMT_SFD_SFD_H
#define SONAR_FMT_SFD_SFD_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** An open Sofdec movie stream or seamless playlist reading from the virtual file system. */
typedef struct sl_sfd_player sl_sfd_player;

/** Opens a Sofdec movie at virtual path `vfs_path` (for example `game:files/psogc_j.sfd`), or creates an empty
    playlist when `vfs_path` is NULL. Returns NULL on failure or when video decoding is unavailable. Any thread. */
SL_DEV_API sl_sfd_player* sl_sfd_open(const char* vfs_path);

/** Appends a virtual path to `player`'s seamless playback queue. SL_ERROR_INVALID_ARGUMENT for NULL arguments or empty
    path, SL_ERROR_OUT_OF_MEMORY. Same thread that owns `player`. */
SL_DEV_API sl_result sl_sfd_queue(sl_sfd_player* player, const char* vfs_path);

/** Decodes the next video frame into `rgba_out` (`out_width` * `out_height` * 4 bytes, tightly packed RGBA8888).
    When `out_width` or `out_height` is 0, writes at the stream's native dimensions if `rgba_out` is non-NULL; when
    `rgba_out` is NULL, advances the decoder and reports dimensions/end state only. Sets `*width_out`, `*height_out`
    and `*ended_out` (1 when all queued streams finished, else 0) when non-NULL. Same thread that owns `player`. */
SL_DEV_API sl_result sl_sfd_next_frame(sl_sfd_player* player, uint8_t* rgba_out, uint32_t out_width,
                                       uint32_t out_height, uint32_t* width_out, uint32_t* height_out,
                                       int32_t* ended_out);

/** Decodes the next video frame directly into `rgb565_out` (`out_width` * `out_height` uint16_t pixels, little-endian
    RGB565: R in top 5 bits, G in middle 6, B in low 5). Same semantics as sl_sfd_next_frame, avoiding an intermediate
    32-bit RGBA8 buffer on 16-bit texture targets. Same thread that owns `player`. */
SL_DEV_API sl_result sl_sfd_next_frame_rgb565(sl_sfd_player* player, uint16_t* rgb565_out, uint32_t out_width,
                                              uint32_t out_height, uint32_t* width_out, uint32_t* height_out,
                                              int32_t* ended_out);

/** Reports the current stream's native width, height and frame rate (0 when none is open yet). Any non-NULL output is
    written. Same thread that owns `player`. */
SL_DEV_API void sl_sfd_info(const sl_sfd_player* player, uint32_t* width_out, uint32_t* height_out, float* fps_out);

/** Closes `player` and releases all decoder and VFS resources. Ignores NULL. Same thread that owns `player`. */
SL_DEV_API void sl_sfd_close(sl_sfd_player* player);

SL_EXTERN_C_END

#endif
