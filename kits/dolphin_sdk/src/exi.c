// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library EXI, the expansion interface, under its own names. No device is on any channel: EXILock and EXISelect
   fail, so a driver never begins a transfer, and the transfers fail if it tries; EXIGetType finds no device and leaves
   its type as it was. A game reads that as a console without a modem or a broadband adapter. The memory card slots' EXI
   traffic is kits/card's, behind the CARD library. EXISetExiCallback keeps each channel's callback, which no device
   ever raises. */
#include "internal.h"

#include <stddef.h>
#include <stdint.h>

#define EXI_MAX_CHAN 3

typedef void (*EXICallback)(int32_t chan, void* context);

/* BOOL EXILock(s32 chan, u32 dev, EXICallback unlockedCallback) */
int EXILock(int32_t chan, uint32_t dev, EXICallback unlocked_callback);
/* BOOL EXIUnlock(s32 chan) */
int EXIUnlock(int32_t chan);
/* BOOL EXISelect(s32 chan, u32 dev, u32 freq) */
int EXISelect(int32_t chan, uint32_t dev, uint32_t freq);
/* BOOL EXIDeselect(s32 chan) */
int EXIDeselect(int32_t chan);
/* BOOL EXIImm(s32 chan, void* buf, s32 len, u32 type, EXICallback callback) */
int EXIImm(int32_t chan, void* buf, int32_t len, uint32_t type, EXICallback callback);
/* BOOL EXIImmEx(s32 chan, void* buf, s32 len, u32 mode) */
int EXIImmEx(int32_t chan, void* buf, int32_t len, uint32_t mode);
/* BOOL EXIDma(s32 chan, void* buf, s32 len, u32 type, EXICallback callback) */
int EXIDma(int32_t chan, void* buf, int32_t len, uint32_t type, EXICallback callback);
/* BOOL EXISync(s32 chan) */
int EXISync(int32_t chan);
/* EXICallback EXISetExiCallback(s32 chan, EXICallback exiCallback) */
EXICallback EXISetExiCallback(int32_t chan, EXICallback exi_callback);
/* s32 EXIGetType(s32 chan, u32 dev, u32* type) */
int32_t EXIGetType(int32_t chan, uint32_t dev, uint32_t* type);

static EXICallback exi_callbacks[EXI_MAX_CHAN];

int EXILock(int32_t chan, uint32_t dev, EXICallback unlocked_callback) {
    (void)chan;
    (void)dev;
    (void)unlocked_callback;
    return 0;
}

int EXIUnlock(int32_t chan) {
    (void)chan;
    return 0;
}

int EXISelect(int32_t chan, uint32_t dev, uint32_t freq) {
    (void)chan;
    (void)dev;
    (void)freq;
    return 0;
}

int EXIDeselect(int32_t chan) {
    (void)chan;
    return 0;
}

int EXIImm(int32_t chan, void* buf, int32_t len, uint32_t type, EXICallback callback) {
    (void)chan;
    (void)buf;
    (void)len;
    (void)type;
    (void)callback;
    return 0;
}

int EXIImmEx(int32_t chan, void* buf, int32_t len, uint32_t mode) {
    (void)chan;
    (void)buf;
    (void)len;
    (void)mode;
    return 0;
}

int EXIDma(int32_t chan, void* buf, int32_t len, uint32_t type, EXICallback callback) {
    (void)chan;
    (void)buf;
    (void)len;
    (void)type;
    (void)callback;
    return 0;
}

int EXISync(int32_t chan) {
    (void)chan;
    return 0;
}

EXICallback EXISetExiCallback(int32_t chan, EXICallback exi_callback) {
    EXICallback previous;
    int disabled;
    if (chan < 0 || chan >= EXI_MAX_CHAN)
        return NULL;
    disabled = sl_os_irq_disable();
    previous = exi_callbacks[chan];
    exi_callbacks[chan] = exi_callback;
    sl_os_irq_restore(disabled);
    return previous;
}

int32_t EXIGetType(int32_t chan, uint32_t dev, uint32_t* type) {
    (void)chan;
    (void)dev;
    (void)type;
    return 0;
}

void sl_dsdk_exi_shutdown(void) {
    int i;
    for (i = 0; i < EXI_MAX_CHAN; ++i)
        exi_callbacks[i] = NULL;
}
