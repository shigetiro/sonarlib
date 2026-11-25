// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/hash.h>
#include <sonar/base/config.h>

#include <new>

// xxHash is compiled into this file alone, with internal linkage, so none of its symbols leave the library and a
// port that vendors its own xxHash does not clash with this one.
#define XXH_INLINE_ALL
#include "xxhash.h"

static_assert(sizeof(XXH3_state_t) <= SL_HASH_STATE_SIZE, "sl_hash_state is too small for XXH3_state_t");
static_assert(alignof(XXH3_state_t) <= SL_HASH_STATE_ALIGN, "sl_hash_state is under-aligned for XXH3_state_t");

namespace {

XXH3_state_t* xxh_state(sl_hash_state* state) { return std::launder(reinterpret_cast<XXH3_state_t*>(state->opaque)); }

const XXH3_state_t* xxh_state(const sl_hash_state* state) {
    return std::launder(reinterpret_cast<const XXH3_state_t*>(state->opaque));
}

} // namespace

extern "C" {

uint64_t sl_hash_xxh3(const void* data, size_t size, uint64_t seed) {
    SL_ASSERT(data || size == 0);
    return XXH3_64bits_withSeed(data, size, seed);
}

uint64_t sl_hash_xxh64(const void* data, size_t size, uint64_t seed) {
    SL_ASSERT(data || size == 0);
    return XXH64(data, size, seed);
}

void sl_hash_reset(sl_hash_state* state, uint64_t seed) {
    SL_ASSERT(state);
    // Value-initialized: XXH3's reset reads the previous seed to decide whether to rebuild its secret, which
    // must not be garbage the first time a state is reset (the job of XXH3_INITSTATE).
    XXH3_state_t* xxh = new (state->opaque) XXH3_state_t{};
    XXH3_64bits_reset_withSeed(xxh, seed);
}

void sl_hash_update(sl_hash_state* state, const void* data, size_t size) {
    SL_ASSERT(state && (data || size == 0));
    XXH3_64bits_update(xxh_state(state), data, size);
}

uint64_t sl_hash_digest(const sl_hash_state* state) {
    SL_ASSERT(state);
    return XXH3_64bits_digest(xxh_state(state));
}

} // extern "C"
