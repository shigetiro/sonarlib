// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Non-cryptographic hashing: XXH3, 64-bit, and XXH64 for names other tools compute. Results are the same on every
   host and build, so they can key caches on disk, content-hash textures and display lists, and feed the state
   hashes that replays compare across hosts and builds. */
#ifndef SONAR_HASH_H
#define SONAR_HASH_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** XXH3 64-bit of `size` bytes with `seed`; seed 0 gives XXH3's unseeded hash. data may be NULL when size is 0. Any
    thread. */
SL_API uint64_t sl_hash_xxh3(const void* data, size_t size, uint64_t seed);

/** XXH64 of `size` bytes, the older xxHash that Dolphin names textures by. data may be NULL when size is 0. Any
    thread. */
SL_API uint64_t sl_hash_xxh64(const void* data, size_t size, uint64_t seed);

/** @name Streaming state layout */
/** @{ */
/** Bytes and alignment of the streaming state; the implementation checks they hold XXH3's state. */
#define SL_HASH_STATE_SIZE 576
#define SL_HASH_STATE_ALIGN 64
/** @} */

/** Streaming state for hashing data that arrives in pieces. It is plain storage the caller owns, on the stack or
    inside another object, so streaming never allocates. Reset it before the first update. A copy taken between
    updates continues independently. */
typedef struct sl_hash_state {
    SL_ALIGNAS(SL_HASH_STATE_ALIGN) unsigned char opaque[SL_HASH_STATE_SIZE]; /**< XXH3's state, not for callers */
} sl_hash_state;

/** Starts a new hash with `seed`. The state may hold anything before, even uninitialized storage. The digest of
    updates totalling some bytes equals sl_hash_xxh3 of those bytes with the same seed. Any thread; one thread at a
    time per state. */
SL_API void sl_hash_reset(sl_hash_state* state, uint64_t seed);
/** Adds `size` bytes. data may be NULL when size is 0. Any thread; one thread at a time per state. */
SL_API void sl_hash_update(sl_hash_state* state, const void* data, size_t size);
/** The hash of everything added since the last reset. The state is unchanged, so updates may continue. Any
    thread; one thread at a time per state. */
SL_API uint64_t sl_hash_digest(const sl_hash_state* state);

SL_EXTERN_C_END

#endif
