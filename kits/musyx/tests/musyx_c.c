// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the kit's headers must be valid C. */
#include <sonar/kit/musyx/layouts.h>
#include <sonar/kit/musyx/musyx.h>

int sl_test_musyx_c(void);

int sl_test_musyx_c(void) {
    /* A base off the ARAM's 32-byte alignment. */
    sl_musyx_desc desc = {SL_SIZE(sl_musyx_desc), .aram_size = 1u << 20, .aram_base = 0x4010};
    sl_musyx_stats stats = {SL_SIZE(sl_musyx_stats)};
    sl_musyx_sample_header header = {0};
    if (sl_musyx_init(&desc) != SL_ERROR_INVALID_ARGUMENT)
        return 1;
    if (sl_musyx_get_stats(&stats) != SL_OK || stats.frames != 0)
        return 2;
    if (sl_musyx_get_stats(NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 3;
    header.length = (2u << 24) | 16u;
    return header.length >> 24 == 2 ? 0 : 4;
}
