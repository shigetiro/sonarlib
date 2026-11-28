// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: disc.h must be valid C. */
#include <sonar/fmt/disc/disc.h>

#include <string.h>

int sl_test_disc_c(void);

static int read_zeros(void* user, uint64_t offset, void* buffer, size_t size) {
    (void)user;
    (void)offset;
    memset(buffer, 0, size);
    return 1;
}

int sl_test_disc_c(void) {
    sl_disc_source source = {SL_SIZE(sl_disc_source), .read = read_zeros, .user = NULL, .size = 0x10000};
    sl_disc_format format = SL_DISC_FORMAT_GCM;
    sl_disc* disc = NULL;
    if (sl_disc_identify(&source, &format) != SL_DISC_NOT_A_DISC || format != SL_DISC_FORMAT_UNKNOWN)
        return 1;
    if (sl_disc_open(&source, &disc) != SL_DISC_NOT_A_DISC || disc != NULL)
        return 2;
    sl_disc_system area = SL_DISC_BOOT;
    if (sl_disc_system_from_path("sys/main.dol", &area) != SL_DISC_OK || area != SL_DISC_DOL)
        return 3;
    return sl_disc_get_info(NULL) == NULL ? 0 : 4;
}
