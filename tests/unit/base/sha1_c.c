// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: sha1.h must be valid C. */
#include <sonar/base/sha1.h>

#include <string.h>

int sl_test_sha1_c(void);

int sl_test_sha1_c(void) {
    unsigned char digest[SL_SHA1_SIZE];
    unsigned char streamed[SL_SHA1_SIZE];
    char text[2 * SL_SHA1_SIZE + 1];
    sl_sha1_state state;
    sl_sha1("abc", 3, digest);
    sl_sha1_hex(digest, text);
    if (strcmp(text, "a9993e364706816aba3e25717850c26c9cd0d89d") != 0)
        return 1;
    sl_sha1_reset(&state);
    sl_sha1_update(&state, "a", 1);
    sl_sha1_update(&state, "bc", 2);
    sl_sha1_digest(&state, streamed);
    return memcmp(digest, streamed, SL_SHA1_SIZE) == 0 ? 0 : 2;
}
