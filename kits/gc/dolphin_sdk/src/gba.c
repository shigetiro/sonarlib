// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library GBA, the Game Boy Advance link, under its own names. No Game Boy Advance is on any channel, as SI's
   probes say: GBAGetProcessStatus finds nothing in progress, and GBAJoyBootAsync checks its arguments as the SDK's
   does, then finds no GBA to boot and never calls its callback. */
#include "internal.h"

#include <stddef.h>
#include <stdint.h>

#define GBA_READY 0
#define GBA_NOT_READY 1
#define GBA_JOYBOOT_ERR_INVALID 4
#define GBA_JOYBOOT_PROGRAM_SIZE_MAX 0x40000

typedef void (*GBACallback)(int32_t chan, int32_t ret);

/* void GBAInit(void) */
void GBAInit(void);
/* s32 GBAGetProcessStatus(s32 chan, u8* percentp) */
int32_t GBAGetProcessStatus(int32_t chan, uint8_t* percentp);
/* s32 GBAJoyBootAsync(s32 chan, s32 paletteColor, s32 paletteSpeed, u8* programp, s32 length, u8* status,
                       GBACallback callback) */
int32_t GBAJoyBootAsync(int32_t chan, int32_t palette_color, int32_t palette_speed, uint8_t* programp, int32_t length,
                        uint8_t* status, GBACallback callback);

void GBAInit(void) {}

int32_t GBAGetProcessStatus(int32_t chan, uint8_t* percentp) {
    (void)chan;
    (void)percentp;
    return GBA_READY;
}

int32_t GBAJoyBootAsync(int32_t chan, int32_t palette_color, int32_t palette_speed, uint8_t* programp, int32_t length,
                        uint8_t* status, GBACallback callback) {
    (void)status;
    (void)callback;
    if (chan & ~3)
        return GBA_JOYBOOT_ERR_INVALID;
    if (length == 0 || length > GBA_JOYBOOT_PROGRAM_SIZE_MAX)
        return GBA_JOYBOOT_ERR_INVALID;
    if (palette_speed < -4 || palette_speed > 4)
        return GBA_JOYBOOT_ERR_INVALID;
    if (palette_color < 0 || palette_color > 6)
        return GBA_JOYBOOT_ERR_INVALID;
    if (programp == NULL || length < 0xB0 || (programp[0xAC] * programp[0xAD] * programp[0xAE] * programp[0xAF]) == 0)
        return GBA_JOYBOOT_ERR_INVALID;
    return GBA_NOT_READY;
}

void sl_dsdk_gba_shutdown(void) {}
