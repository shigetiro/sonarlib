// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   PRS: Sega's LZ77 compression, in which Phantasy Star Online keeps most of its files, as other Sega games do. A
   stream is a run of commands, each led by control bits:

   - 1: a literal, the next byte;
   - 0 0 a b: a short copy of 2 + (a << 1 | b) bytes, 2 to 5, from 256 less the next byte back, 1 to 256;
   - 0 1: a long copy, from the next two bytes, low first. Their value's top 13 bits are 8192 less the distance back,
     1 to 8192, and its low 3 bits the size less 2, 3 to 9; when those 3 bits are 0, a third byte is the size less 1,
     1 to 256. Two bytes of 0 end the stream.

   Control bits come from control bytes in the stream, the least significant bit first. A control byte is read where
   the decoder next needs a bit and has none left, so control bytes and the commands' bytes interleave. A copy may
   overlap the bytes it writes, which repeats them.

   Decoding allocates nothing. sl_prs_encode allocates its match finder's tables through sl_mem for each call given 3
   bytes or more, 832 KiB on a 64-bit host and half that on a 32-bit one. Every function is thread-safe. */
#ifndef SONAR_FMT_PRS_PRS_H
#define SONAR_FMT_PRS_PRS_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** The result of a PRS call: SL_PRS_OK, or the error each function's comment names. sl_prs_result_string describes
    each. */
typedef enum sl_prs_result {
    /** Success. */
    SL_PRS_OK = 0,
    SL_PRS_TRUNCATED = 1,        /**< the stream ends before its end marker */
    SL_PRS_BAD_COPY = 2,         /**< a copy reaches back before the output's first byte */
    SL_PRS_BUFFER_TOO_SMALL = 3, /**< the output does not fit in the buffer */
    SL_PRS_OUT_OF_MEMORY = 4,    /**< an allocation through sl_mem failed */
    SL_PRS_INVALID_ARGUMENT = 5  /**< a NULL buffer with a size, or a NULL out-parameter that is not optional */
} sl_prs_result;

/** Walks the stream in the `size` bytes at `stream` without writing its output: *decoded_size gets the bytes it
    decodes to, and *stream_size, when stream_size is not NULL, the bytes it takes, its end marker included, which
    is fewer than `size` when the stream is followed by padding or other data. Nothing after the end marker is read,
    as the console's decoder reads nothing after it. SL_PRS_TRUNCATED when the stream ends before its end marker;
    SL_PRS_BAD_COPY for a copy from before the output's start; SL_PRS_INVALID_ARGUMENT for a NULL stream with a
    size, or a NULL decoded_size. The out-parameters are written only on success. */
SL_API sl_prs_result sl_prs_decoded_size(const void* stream, size_t size, size_t* decoded_size, size_t* stream_size);

/** Decodes the stream in the `size` bytes at `stream` into the `capacity` bytes at `out`, and puts the bytes it
    wrote in *decoded_size when decoded_size is not NULL. SL_PRS_BUFFER_TOO_SMALL when the stream decodes to more than
    `capacity` bytes, which sl_prs_decoded_size gives; SL_PRS_INVALID_ARGUMENT for a NULL stream or out with a size;
    otherwise as sl_prs_decoded_size. On failure, out holds the output of the commands before the one that failed,
    and the rest of it is unchanged; *decoded_size is written only on success. */
SL_API sl_prs_result sl_prs_decode(const void* stream, size_t size, void* out, size_t capacity, size_t* decoded_size);

/** The most bytes sl_prs_encode writes for `size` bytes, those of a stream of literals only: size + 2 for the
    literals and the end marker, and a control byte for each 8 of their size + 2 control bits. SIZE_MAX when that
    does not fit in a size_t. */
SL_API size_t sl_prs_encode_bound(size_t size);

/** Encodes the `size` bytes at `data` into the `capacity` bytes at `out`, and puts the stream's size in
    *encoded_size. The stream is one the console's decoder reads; it need not be the bytes Sega's encoder wrote for
    the same data, only decode to the same bytes. The same data always gives the same stream. Copies are chosen
    greedily, with a look one byte ahead, among up to 256 earlier positions in the window whose first three bytes
    hash alike and the nearest one with the same first two bytes. SL_PRS_BUFFER_TOO_SMALL when the stream does not fit
   in `capacity` bytes, which sl_prs_encode_bound(size) always does; SL_PRS_OUT_OF_MEMORY when the match finder's tables
   cannot be allocated; SL_PRS_INVALID_ARGUMENT for a NULL data or out with a size, or a NULL encoded_size. On failure,
   out's bytes are unspecified and *encoded_size is unchanged. */
SL_API sl_prs_result sl_prs_encode(const void* data, size_t size, void* out, size_t capacity, size_t* encoded_size);

/** A short English description of a result, "unknown result" for a value not listed; a static string. Any
    thread. */
SL_API const char* sl_prs_result_string(sl_prs_result result);

SL_EXTERN_C_END

#endif
