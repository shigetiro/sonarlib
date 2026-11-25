// SPDX-License-Identifier: GPL-3.0-or-later
/* SHA-1 (FIPS 180-4), for checking a player's game data against the hashes a port declares. Decompilations pin
   their executables and modules by SHA-1, and disc-image catalogs list it, so ports verify with the same digests.
   It is not used for security. */
#ifndef SONAR_BASE_SHA1_H
#define SONAR_BASE_SHA1_H

#include <sonar/base/config.h>

SL_EXTERN_C_BEGIN

#define SL_SHA1_SIZE 20

/* Streaming state, plain storage the caller owns. Reset it before the first update. */
typedef struct sl_sha1_state {
    uint32_t h[5];
    uint64_t length; /* bytes added */
    unsigned char block[64];
} sl_sha1_state;

/* Starts a new digest. Any thread; one thread at a time per state. */
SL_API void sl_sha1_reset(sl_sha1_state* state);
/* Adds `size` bytes. data may be NULL when size is 0. Any thread; one thread at a time per state. */
SL_API void sl_sha1_update(sl_sha1_state* state, const void* data, size_t size);
/* The digest of everything added since the last reset. The state is unchanged, so updates may continue. Any
   thread; one thread at a time per state. */
SL_API void sl_sha1_digest(const sl_sha1_state* state, unsigned char digest[SL_SHA1_SIZE]);

/* The digest of `size` bytes. data may be NULL when size is 0. Any thread. */
SL_API void sl_sha1(const void* data, size_t size, unsigned char digest[SL_SHA1_SIZE]);

/* Writes a digest as 40 lowercase hexadecimal digits and a NUL. Any thread. */
SL_API void sl_sha1_hex(const unsigned char digest[SL_SHA1_SIZE], char text[2 * SL_SHA1_SIZE + 1]);
/* Reads 40 hexadecimal digits of either case, and nothing more; returns 0 when text is not that. Any thread. */
SL_API int sl_sha1_parse(const char* text, unsigned char digest[SL_SHA1_SIZE]);

SL_EXTERN_C_END

#endif
