// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11 with sonar/legacy/libc.h forced in by sonar::legacy, as a port's game units are. */
#include <stdlib.h>
#include <string.h>

#define SL_TEST_STRING(x) #x
#define SL_TEST_NAME(x) SL_TEST_STRING(x)

int sl_test_legacy_libc_c(void);

int sl_test_legacy_libc_c(void) {
    if (strcmp(SL_TEST_NAME(rand), "sl_legacy_rand") != 0 || strcmp(SL_TEST_NAME(memcpy), "memmove") != 0)
        return 1;
    if (RAND_MAX != 32767)
        return 2;
    /* MSL's sequence from the seed 7. */
    srand(7);
    if (rand() != 19564 || rand() != 9806)
        return 3;
    char bytes[] = "abcdefgh";
    memcpy(bytes + 2, bytes, 5);
    if (strcmp(bytes, "ababcdeh") != 0)
        return 4;
    return 0;
}
