// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: pad/pad.h must be valid C, its layout assertions included. Runs with the kit not started. */
#include <sonar/kit/pad/pad.h>

int sl_test_pad_c(void);

int sl_test_pad_c(void) {
    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    if (sl_pad_read(status) != 0)
        return 1;
    for (int n = 0; n < SL_PAD_MAX_CHANNELS; ++n)
        if (status[n].err != SL_PAD_ERR_NO_CONTROLLER || status[n].button != 0)
            return 2;
    if (sl_pad_read(NULL) != 0)
        return 3;
    if (sl_pad_control_motor(SL_PAD_MAX_CHANNELS, SL_PAD_MOTOR_STOP) != SL_ERROR_INVALID_ARGUMENT)
        return 4;
    return sl_pad_control_motor(0, SL_PAD_MOTOR_RUMBLE) == SL_ERROR_NOT_INITIALIZED ? 0 : 5;
}
