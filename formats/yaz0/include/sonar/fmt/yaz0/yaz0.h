// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Nintendo Yaz0 ("Yaz0") LZ77 compression used by JSystem archives (.arc/.szs) and Twilight Princess assets.

   Every function is pure, thread-safe, and allocates nothing. Decoding checks every back-reference against the
   output buffer's start and stops cleanly at the declared decoded size. */
#ifndef SONAR_FMT_YAZ0_YAZ0_H
#define SONAR_FMT_YAZ0_YAZ0_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Size of a Yaz0 header in bytes ("Yaz0" magic, big-endian u32 decoded size, 8 reserved bytes). */
#define SL_YAZ0_HEADER_SIZE 16u

/** Returns nonzero when src has at least 16 bytes and begins with the "Yaz0" magic. Pure; any thread. */
SL_API int sl_yaz0_is_compressed(const void* src, size_t src_size);

/** Reads the declared decoded size from a Yaz0 header into *out_size.
    Returns SL_OK, SL_ERROR_INVALID_ARGUMENT for NULL pointers or non-Yaz0 data. Pure; any thread. */
SL_API sl_result sl_yaz0_decoded_size(const void* src, size_t src_size, size_t* out_size);

/** Decompresses a Yaz0 stream into dst (up to dst_capacity bytes). Writes the number of decoded bytes into
    *out_written when non-NULL. Returns SL_OK, SL_ERROR_INVALID_ARGUMENT for malformed/truncated input or invalid
    back-references, or SL_ERROR_OUT_OF_MEMORY if dst_capacity is smaller than the declared decoded size.
    Pure; any thread. */
SL_API sl_result sl_yaz0_decode(const void* src, size_t src_size, void* dst, size_t dst_capacity, size_t* out_written);

/** Compresses src into a valid Yaz0 stream in dst. Writes encoded byte count to *out_written when non-NULL.
    Worst-case output size is SL_YAZ0_HEADER_SIZE + src_size + (src_size + 7) / 8.
    Returns SL_OK, SL_ERROR_INVALID_ARGUMENT, or SL_ERROR_OUT_OF_MEMORY. Pure; any thread. */
SL_API sl_result sl_yaz0_encode(const void* src, size_t src_size, void* dst, size_t dst_capacity, size_t* out_written);

SL_EXTERN_C_END

#endif
