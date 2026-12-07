// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fmt/sfd/sfd.h>

int sl_test_sfd_c(void);

int sl_test_sfd_c(void) {
    if (sl_sfd_next_frame(NULL, NULL, 0, 0, NULL, NULL, NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 1;
    if (sl_sfd_queue(NULL, "game:files/none.sfd") != SL_ERROR_INVALID_ARGUMENT)
        return 1;
    sl_sfd_close(NULL);
    return 0;
}
