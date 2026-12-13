// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library PAD, under its own names, on kits/pad, whose sl_pad_status is PADStatus. PADInit enables the kit's
   four channels the first time it is called, reading the view the sdk desc names (pad_tick_view); PADRead reads them as
   the kit does, at its partition's deadline. Reset and recalibration have nothing to do on a host's controllers and
   succeed, as the SDK's report a request accepted. */
#include "internal.h"

#include <sonar/kit/pad/pad.h>

#include <math.h>
#include <stdint.h>

/* BOOL PADInit(void) */
int PADInit(void);
/* u32 PADRead(PADStatus* status) */
uint32_t PADRead(sl_pad_status* status);
/* BOOL PADReset(u32 mask) */
int PADReset(uint32_t mask);
/* BOOL PADRecalibrate(u32 mask) */
int PADRecalibrate(uint32_t mask);
/* void PADSetSpec(u32 spec) */
void PADSetSpec(uint32_t spec);
/* void PADSetAnalogMode(u32 mode) */
void PADSetAnalogMode(uint32_t mode);
/* void PADControlMotor(s32 chan, u32 command) */
void PADControlMotor(int32_t chan, uint32_t command);
/* void PADClamp(PADStatus* status) */
void PADClamp(sl_pad_status* status);
/* void PADClampCircle(PADStatus* status) */
void PADClampCircle(sl_pad_status* status);

/* Nonzero once PADInit started the kit, which shutdown then stops. */
static int started;

int PADInit(void) {
    if (!started) {
        sl_pad_desc desc = {SL_SIZE(sl_pad_desc)};
        desc.tick_view = sl_dsdk_desc()->pad_tick_view;
        (void)sl_pad_init(&desc);
        started = 1;
    }
    return 1;
}

uint32_t PADRead(sl_pad_status* status) { return sl_pad_read(status); }

int PADReset(uint32_t mask) {
    (void)mask;
    return 1;
}

int PADRecalibrate(uint32_t mask) {
    (void)mask;
    return 1;
}

void PADSetSpec(uint32_t spec) { sl_pad_set_spec(spec); }

void PADSetAnalogMode(uint32_t mode) { (void)mode; }

void PADControlMotor(int32_t chan, uint32_t command) { (void)sl_pad_control_motor(chan, command); }

static void clamp_stick(int8_t* px, int8_t* py, int8_t max, int8_t xy, int8_t min) {
    int x = *px;
    int y = *py;
    int sign_x = x >= 0 ? 1 : -1;
    int sign_y = y >= 0 ? 1 : -1;
    if (x < 0)
        x = -x;
    if (y < 0)
        y = -y;
    x = x <= min ? 0 : x - min;
    y = y <= min ? 0 : y - min;
    if (x == 0 && y == 0) {
        *px = *py = 0;
        return;
    }
    if (xy * y <= xy * x) {
        int d = xy * x + (max - xy) * y;
        if (xy * max < d) {
            x = (int8_t)(xy * max * x / d);
            y = (int8_t)(xy * max * y / d);
        }
    } else {
        int d = xy * y + (max - xy) * x;
        if (xy * max < d) {
            x = (int8_t)(xy * max * x / d);
            y = (int8_t)(xy * max * y / d);
        }
    }
    *px = (int8_t)(sign_x * x);
    *py = (int8_t)(sign_y * y);
}

static void clamp_circle(int8_t* px, int8_t* py, int8_t radius, int8_t min) {
    int x = *px;
    int y = *py;
    if (-min < x && x < min)
        x = 0;
    else if (x > 0)
        x -= min;
    else
        x += min;
    if (-min < y && y < min)
        y = 0;
    else if (y > 0)
        y -= min;
    else
        y += min;
    int sq = x * x + y * y;
    if (radius * radius < sq) {
        int len = (int)sqrtf((float)sq);
        if (len > 0) {
            x = (x * radius) / len;
            y = (y * radius) / len;
        }
    }
    *px = (int8_t)x;
    *py = (int8_t)y;
}

static void clamp_trigger(uint8_t* trigger, uint8_t min, uint8_t max) {
    if (*trigger <= min) {
        *trigger = 0;
    } else {
        if (*trigger > max)
            *trigger = max;
        *trigger = (uint8_t)(*trigger - min);
    }
}

void PADClamp(sl_pad_status* status) {
    for (int i = 0; i < 4; i++, status++) {
        if (status->err == 0) {
            clamp_stick(&status->stick_x, &status->stick_y, 72, 40, 15);
            clamp_stick(&status->substick_x, &status->substick_y, 59, 31, 15);
            clamp_trigger(&status->trigger_l, 30, 180);
            clamp_trigger(&status->trigger_r, 30, 180);
        }
    }
}

void PADClampCircle(sl_pad_status* status) {
    for (int i = 0; i < 4; i++, status++) {
        if (status->err == 0) {
            clamp_circle(&status->stick_x, &status->stick_y, 56, 15);
            clamp_circle(&status->substick_x, &status->substick_y, 44, 15);
            clamp_trigger(&status->trigger_l, 30, 180);
            clamp_trigger(&status->trigger_r, 30, 180);
        }
    }
}

void sl_dsdk_pad_shutdown(void) {
    if (started)
        sl_pad_shutdown();
    started = 0;
}
