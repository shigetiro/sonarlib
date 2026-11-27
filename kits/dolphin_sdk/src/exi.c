// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library EXI, the expansion interface, under its own names. No device answers on any channel: EXILock and
   EXISelect fail, so a driver never begins a transfer, and the transfers fail if it tries. EXIGetType finds no device
   and leaves its type as it was, unless the port set a type for that device with sl_dolphin_sdk_set_exi_type, as for a
   broadband adapter that kits/avetcp stands in for; a game reads no type as a console without a modem or a broadband
   adapter. The memory card slots' EXI traffic is kits/card's, behind the CARD library. EXISetExiCallback keeps each
   channel's callback, which no device ever raises. */
#include "internal.h"

#include <stddef.h>
#include <stdint.h>

#define EXI_MAX_CHAN 3
#define EXI_MAX_DEV 3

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
static uint32_t exi_types[EXI_MAX_CHAN][EXI_MAX_DEV]; /* the types the port set */
static uint8_t exi_typed[EXI_MAX_CHAN][EXI_MAX_DEV];  /* nonzero where it set one */

sl_result sl_dolphin_sdk_set_exi_type(int32_t chan, uint32_t dev, const uint32_t* type) {
    int disabled;
    if (chan < 0 || chan >= EXI_MAX_CHAN || dev >= EXI_MAX_DEV)
        return SL_ERROR_INVALID_ARGUMENT;
    disabled = sl_os_irq_disable();
    exi_types[chan][dev] = type ? *type : 0;
    exi_typed[chan][dev] = type ? 1 : 0;
    sl_os_irq_restore(disabled);
    return SL_OK;
}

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
    int32_t found = 0;
    int disabled;
    if (chan < 0 || chan >= EXI_MAX_CHAN || dev >= EXI_MAX_DEV)
        return 0;
    disabled = sl_os_irq_disable();
    if (exi_typed[chan][dev]) {
        if (type)
            *type = exi_types[chan][dev];
        found = 1;
    }
    sl_os_irq_restore(disabled);
    return found;
}

void sl_dsdk_exi_shutdown(void) {
    int i;
    int dev;
    for (i = 0; i < EXI_MAX_CHAN; ++i) {
        exi_callbacks[i] = NULL;
        for (dev = 0; dev < EXI_MAX_DEV; ++dev) {
            exi_types[i][dev] = 0;
            exi_typed[i][dev] = 0;
        }
    }
}
