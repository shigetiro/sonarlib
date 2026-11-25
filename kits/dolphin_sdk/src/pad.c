// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library PAD, under its own names, on kits/pad, whose sl_pad_status is PADStatus. PADInit enables the kit's
   four channels the first time it is called, reading the view the sdk desc names (pad_tick_view); PADRead reads them as
   the kit does, at its partition's deadline. Reset and recalibration have nothing to do on a host's controllers and
   succeed, as the SDK's report a request accepted. */
#include "internal.h"

#include <sonar/kit/pad/pad.h>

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
/* void PADControlMotor(s32 chan, u32 command) */
void PADControlMotor(int32_t chan, uint32_t command);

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

void PADControlMotor(int32_t chan, uint32_t command) { (void)sl_pad_control_motor(chan, command); }

void sl_dsdk_pad_shutdown(void) {
    if (started)
        sl_pad_shutdown();
    started = 0;
}
