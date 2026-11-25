// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: pad/pad.h must be valid C, and sl_pad_status must have PADStatus's layout. Runs with the kit not
   started. */
#include <sonar/kit/pad/pad.h>

#include <assert.h>
#include <stddef.h>

static_assert(sizeof(sl_pad_status) == 12, "sl_pad_status is PADStatus");
static_assert(offsetof(sl_pad_status, button) == 0x00, "PADStatus.button");
static_assert(offsetof(sl_pad_status, stick_x) == 0x02, "PADStatus.stickX");
static_assert(offsetof(sl_pad_status, stick_y) == 0x03, "PADStatus.stickY");
static_assert(offsetof(sl_pad_status, substick_x) == 0x04, "PADStatus.substickX");
static_assert(offsetof(sl_pad_status, substick_y) == 0x05, "PADStatus.substickY");
static_assert(offsetof(sl_pad_status, trigger_l) == 0x06, "PADStatus.triggerLeft");
static_assert(offsetof(sl_pad_status, trigger_r) == 0x07, "PADStatus.triggerRight");
static_assert(offsetof(sl_pad_status, analog_a) == 0x08, "PADStatus.analogA");
static_assert(offsetof(sl_pad_status, analog_b) == 0x09, "PADStatus.analogB");
static_assert(offsetof(sl_pad_status, err) == 0x0A, "PADStatus.err");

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
