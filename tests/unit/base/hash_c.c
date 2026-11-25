// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: hash.h must be valid C, including the aligned streaming state. */
#include <sonar/hash.h>

#include <stdalign.h>

int sl_test_hash_c(void);

int sl_test_hash_c(void) {
    static const char text[] = "sonarlib";
    sl_hash_state state;
    if (alignof(sl_hash_state) != SL_HASH_STATE_ALIGN || sizeof state.opaque != SL_HASH_STATE_SIZE)
        return 1;
    if (sl_hash_xxh3(NULL, 0, 0) != 0x2D06800538D394C2ull)
        return 2;
    sl_hash_reset(&state, 7);
    sl_hash_update(&state, text, 3);
    sl_hash_update(&state, text + 3, sizeof text - 4);
    return sl_hash_digest(&state) == sl_hash_xxh3(text, sizeof text - 1, 7) ? 0 : 3;
}
