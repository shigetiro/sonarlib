// SPDX-License-Identifier: GPL-3.0-or-later
/* State hashes: one 64-bit hash of the game's state at each tick boundary, of the structures a port registers, so
   two runs that diverge are found at the first tick that differs. A state dump of that tick (dump.h) then names the
   variable.

   A port registers each structure once, as its bytes or through a function of its own that adds what it chooses:
   one that leaves out pointers and padding, or one that walks a list. At each tick boundary, once anything has
   been added, the thread running the boundary hashes the entries in the order added, right after a requested
   dump is written and before the boundary's other work (runtime.h), then calls the listener. No game thread runs
   meanwhile: the tick thread runs the boundary holding its token, or the runtime's own thread holding the CPU
   (runtime.h, The tick thread). So the hash at tick n is of the state the game left at the end of tick n-1, the
   state a dump requested for tick n holds.

   The hash is XXH3 (sonar/hash.h), the same on every host: sl_hash_reset with seed 0, sl_hash_update with
   each entry's bytes, then sl_hash_digest. Names and sizes are not hashed, only the bytes. With nothing added, a
   boundary reads one count. */
#ifndef SONAR_DEV_STATE_H
#define SONAR_DEV_STATE_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* The hash an entry's function adds to. */
typedef struct sl_state_hasher sl_state_hasher;

/* Adds what it chooses of an entry's state with sl_state_hash_bytes. Called at each boundary. */
typedef void (*sl_state_hash_fn)(void* user, sl_state_hasher* hasher);

typedef struct sl_state_desc {
    /* required: names the entry, such as "common_data". Unique; copied. */
    const char* name;
    /* Either `size` bytes at `data`, hashed as they lie, padding and all; `size` is nonzero. */
    const void* data;
    size_t size;
    /* Or a function, called with a hasher and `user`; `data` is then NULL and `size` unused. */
    sl_state_hash_fn hash;
    void* user;
} sl_state_desc;

/* Registers an entry, hashed after those added before it from the first boundary that begins after the call
   returns. Entries cannot be removed; sl_shutdown forgets them. SL_ERROR_INVALID_ARGUMENT for a NULL desc or
   name, a name already added, both `data` and `hash`, or neither; SL_ERROR_OUT_OF_MEMORY; SL_ERROR_NOT_INITIALIZED
   before sl_init. Any thread. */
SL_DEV_API sl_result sl_state_add(const sl_state_desc* desc);

/* Adds `size` bytes to the hash. data may be NULL when size is 0. Inside an entry's function, with the hasher it
   was given. */
SL_DEV_API void sl_state_hash_bytes(sl_state_hasher* hasher, const void* data, size_t size);

/* Called at each boundary, once anything has been added, with the tick that begins and its hash, on the thread
   running the boundary. No game thread runs meanwhile, so it must not wait for one. It may change the game's
   state, which the tick then sees, and may call sl_state_add and sl_state_listen. */
typedef void (*sl_state_listen_fn)(void* user, uint64_t tick, uint64_t hash);

/* Sets the listener; NULL clears it. Boundaries that begin after the call returns call the new one; a boundary
   under way meanwhile may still call the one before. sl_shutdown clears it. SL_ERROR_NOT_INITIALIZED before
   sl_init. Any thread. */
SL_DEV_API sl_result sl_state_listen(sl_state_listen_fn fn, void* user);

/* The latest boundary's hash, set before the listener is called, so the listener reads its own. 0 before the
   first boundary and while nothing has been added; sl_shutdown sets it to 0. Any thread. */
SL_DEV_API uint64_t sl_state_get_hash(void);

SL_EXTERN_C_END

#endif
