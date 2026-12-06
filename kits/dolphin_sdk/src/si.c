// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library SI, the serial interface, under its own names. A channel where kits/pad reads a connected controller
   probes as the SDK's standard controller, and every other channel as no device, which is the SDK's no-response error.
   No device answers a transfer or a command: a transfer completes at once with the no-response error, its callback in
   interrupt context after SITransfer returns, and SIGetResponse has nothing to give. The polling mask is kept with the
   SDK's arithmetic, and polling handlers are kept and never called, as no device polls. */
#include "internal.h"

#include <sonar/base/sized.h>
#include <sonar/kit/pad/pad.h>
#include <sonar/os.h>
#include <sonar/runtime.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SI_MAX_CHAN 4
#define SI_MAX_POLLING_HANDLERS 4
#define SI_ERROR_NO_RESPONSE 0x08u
#define SI_GC_CONTROLLER 0x09000000u
#define SI_GC_KEYBOARD_BASE 0x08200000u
#define SI_INTERRUPT_PI_SI 20

typedef void (*SITypeCallback)(int32_t chan, uint32_t type);
/* SICallback: void (*)(s32 chan, u32 status, OSContext* context) */
typedef void (*SITransferCallback)(int32_t chan, uint32_t status, void* context);
/* __OSInterruptHandler: void (*)(__OSInterrupt interrupt, OSContext* context), the interrupt an s16 */
typedef void (*SIPollingHandler)(int16_t interrupt, void* context);

/* u32 SIProbe(s32 chan) */
uint32_t SIProbe(int32_t chan);
/* u32 SIGetTypeAsync(s32 chan, SITypeCallback callback) */
uint32_t SIGetTypeAsync(int32_t chan, SITypeCallback callback);
/* BOOL SIGetResponse(s32 chan, void* data) */
int SIGetResponse(int32_t chan, void* data);
/* u32 SIGetStatus(s32 chan) */
uint32_t SIGetStatus(int32_t chan);
/* void SISetCommand(s32 chan, u32 command) */
void SISetCommand(int32_t chan, uint32_t command);
/* BOOL SITransfer(s32 chan, void* output, u32 outputBytes, void* input, u32 inputBytes, SICallback callback,
                   OSTime time) */
int SITransfer(int32_t chan, void* output, uint32_t output_bytes, void* input, uint32_t input_bytes,
               SITransferCallback callback, int64_t time);
/* BOOL SIIsChanBusy(s32 chan) */
int SIIsChanBusy(int32_t chan);
/* u32 SIEnablePolling(u32 poll) */
uint32_t SIEnablePolling(uint32_t poll);
/* u32 SIDisablePolling(u32 poll) */
uint32_t SIDisablePolling(uint32_t poll);
/* void SIRefreshSamplingRate(void) */
void SIRefreshSamplingRate(void);
/* BOOL SIRegisterPollingHandler(__OSInterruptHandler handler) */
int SIRegisterPollingHandler(SIPollingHandler handler);
/* BOOL SIUnregisterPollingHandler(__OSInterruptHandler handler) */
int SIUnregisterPollingHandler(SIPollingHandler handler);

static uint32_t commands[SI_MAX_CHAN];
static uint32_t poll_mask;
static SIPollingHandler polling_handlers[SI_MAX_POLLING_HANDLERS];
/* Each channel's transfer whose callback has yet to run, and its completion status. */
static SITransferCallback pending[SI_MAX_CHAN];
static uint32_t pending_status[SI_MAX_CHAN];
static sl_os_irq transfer_irq;
/* Optional GameCube ASCII keyboard attached per channel (sl_dolphin_sdk_set_keyboard). */
static sl_dolphin_sdk_keyboard keyboards[SI_MAX_CHAN];
static int keyboard_attached[SI_MAX_CHAN];
static uint8_t keyboard_counter[SI_MAX_CHAN];
static int retrace_registered;

static int valid_chan(int32_t chan) { return chan >= 0 && chan < SI_MAX_CHAN; }

static int connected(int32_t chan) {
    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    return valid_chan(chan) && (sl_pad_read(status) & (SL_PAD_CHAN0_BIT >> chan)) != 0;
}

static uint8_t keyboard_layout(int32_t chan) {
    return keyboards[chan].layout ? (uint8_t)(keyboards[chan].layout & 0xFu) : 1u;
}

static int keyboard_active(int32_t chan) {
    return valid_chan(chan) && keyboard_attached[chan] && keyboards[chan].read_keys != NULL && !connected(chan);
}

static void si_retrace_poll(void* user, uint64_t retrace) {
    int i;
    int chan;
    int any_keyboard = 0;
    (void)user;
    (void)retrace;
    if (poll_mask == 0)
        return;
    for (chan = 0; chan < SI_MAX_CHAN; ++chan) {
        if ((poll_mask & (0x80u >> chan)) != 0 && keyboard_active(chan)) {
            any_keyboard = 1;
            break;
        }
    }
    if (!any_keyboard)
        return;
    for (i = 0; i < SI_MAX_POLLING_HANDLERS; ++i) {
        SIPollingHandler handler = polling_handlers[i];
        if (handler != NULL)
            handler(SI_INTERRUPT_PI_SI, NULL);
    }
}

static void ensure_retrace_poll(void) {
    if (!retrace_registered && sl_runtime_is_running() && !sl_os_is_irq_active()) {
        if (sl_retrace_add_callback(si_retrace_poll, NULL) == SL_OK)
            retrace_registered = 1;
    }
}

sl_result sl_dolphin_sdk_set_keyboard(int32_t chan, const sl_dolphin_sdk_keyboard* keyboard) {
    sl_dolphin_sdk_keyboard scratch;
    if (!valid_chan(chan))
        return SL_ERROR_INVALID_ARGUMENT;
    if (keyboard != NULL) {
        if (!(keyboard = SL_SIZED_READ(sl_dolphin_sdk_keyboard, keyboard, &scratch)) || keyboard->read_keys == NULL)
            return SL_ERROR_INVALID_ARGUMENT;
        keyboards[chan] = *keyboard;
        keyboard_counter[chan] = 0;
        keyboard_attached[chan] = 1;
    } else {
        keyboard_attached[chan] = 0;
        memset(&keyboards[chan], 0, sizeof keyboards[chan]);
        keyboard_counter[chan] = 0;
    }
    return SL_OK;
}

uint32_t SIProbe(int32_t chan) {
    if (connected(chan))
        return SI_GC_CONTROLLER;
    if (keyboard_active(chan))
        return SI_GC_KEYBOARD_BASE | ((uint32_t)keyboard_layout(chan) << 16);
    return SI_ERROR_NO_RESPONSE;
}

uint32_t SIGetTypeAsync(int32_t chan, SITypeCallback callback) {
    const uint32_t type = SIProbe(chan);
    if (callback != NULL) {
        const int disabled = sl_os_irq_disable();
        callback(chan, type);
        sl_os_irq_restore(disabled);
    }
    return type;
}

int SIGetResponse(int32_t chan, void* data) {
    uint8_t keys[3] = {0, 0, 0};
    uint32_t* resp;
    uint32_t w0;
    uint8_t csum;
    if (data == NULL || !keyboard_active(chan))
        return 0;
    if (!keyboards[chan].read_keys(keyboards[chan].user, keys))
        return 0;
    resp = (uint32_t*)data;
    w0 = ((uint32_t)(keyboard_counter[chan]++ & 0xFu)) << 16;
    csum = (uint8_t)((w0 >> 24) ^ (w0 >> 16) ^ (w0 >> 8) ^ w0 ^ keys[0] ^ keys[1] ^ keys[2]);
    resp[0] = w0;
    resp[1] = ((uint32_t)keys[0] << 24) | ((uint32_t)keys[1] << 16) | ((uint32_t)keys[2] << 8) | csum;
    return 1;
}

uint32_t SIGetStatus(int32_t chan) { return (connected(chan) || keyboard_active(chan)) ? 0u : SI_ERROR_NO_RESPONSE; }

void SISetCommand(int32_t chan, uint32_t command) {
    if (valid_chan(chan))
        commands[chan] = command;
}

/* The transfers' interrupt: each channel's callback, in channel order. */
static void transfers_done(void* user) {
    int32_t chan;
    (void)user;
    for (chan = 0; chan < SI_MAX_CHAN; ++chan) {
        SITransferCallback callback;
        uint32_t status;
        const int disabled = sl_os_irq_disable();
        callback = pending[chan];
        status = pending_status[chan];
        pending[chan] = NULL;
        pending_status[chan] = SI_ERROR_NO_RESPONSE;
        sl_os_irq_restore(disabled);
        if (callback != NULL)
            callback(chan, status, NULL);
    }
}

static void raise_transfers_done(void) {
    if (!sl_os_is_started()) {
        transfers_done(NULL);
        return;
    }
    if (transfer_irq.id == 0 || sl_os_irq_raise(transfer_irq) != SL_OK) {
        sl_os_irq_desc desc = {SL_SIZE(sl_os_irq_desc)};
        desc.fn = transfers_done;
        desc.user = NULL;
        desc.name = "SI";
        transfer_irq = sl_os_irq_create(&desc);
        if (sl_os_irq_raise(transfer_irq) != SL_OK) {
            transfers_done(NULL);
            return;
        }
    }
    /* Deterministic mode delivers where the transfer was asked for, as normal mode does at that handoff. */
    if (sl_os_is_deterministic() && !sl_os_is_irq_active() && sl_os_thread_current().id != 0)
        (void)sl_os_irq_dispatch();
}

int SITransfer(int32_t chan, void* output, uint32_t output_bytes, void* input, uint32_t input_bytes,
               SITransferCallback callback, int64_t time) {
    int disabled;
    uint32_t status = SI_ERROR_NO_RESPONSE;
    (void)time;
    if (!valid_chan(chan))
        return 0;
    disabled = sl_os_irq_disable();
    if (pending[chan] != NULL) {
        sl_os_irq_restore(disabled);
        return 0;
    }
    if (keyboard_active(chan)) {
        const uint8_t cmd = (output != NULL && output_bytes >= 1) ? ((const uint8_t*)output)[0] : 0u;
        if (input != NULL && input_bytes > 0)
            memset(input, 0, input_bytes);
        if ((cmd == 0xFFu || cmd == 0x00u) && input != NULL && input_bytes >= 3) {
            uint8_t* in = (uint8_t*)input;
            in[0] = 0x08u;
            in[1] = (uint8_t)(0x20u | keyboard_layout(chan));
            in[2] = 0x00u;
        }
        status = 0u;
    }
    pending[chan] = callback;
    pending_status[chan] = status;
    sl_os_irq_restore(disabled);
    if (callback != NULL)
        raise_transfers_done();
    return 1;
}

int SIIsChanBusy(int32_t chan) { return valid_chan(chan) && pending[chan] != NULL; }

uint32_t SIEnablePolling(uint32_t poll) {
    uint32_t enable;
    int disabled;
    if (poll == 0)
        return poll_mask;
    disabled = sl_os_irq_disable();
    poll >>= 24;
    enable = poll & 0xF0u;
    poll &= (enable >> 4) | 0x03FFFFF0u;
    poll &= 0xFC0000FFu;
    poll_mask &= ~(enable >> 4);
    poll_mask |= poll;
    poll = poll_mask;
    sl_os_irq_restore(disabled);
    ensure_retrace_poll();
    return poll;
}

uint32_t SIDisablePolling(uint32_t poll) {
    int disabled;
    if (poll == 0)
        return poll_mask;
    disabled = sl_os_irq_disable();
    poll = (poll >> 24) & 0xF0u;
    poll_mask &= ~poll;
    poll = poll_mask;
    sl_os_irq_restore(disabled);
    ensure_retrace_poll();
    return poll;
}

void SIRefreshSamplingRate(void) {}

int SIRegisterPollingHandler(SIPollingHandler handler) {
    int i;
    int result = 0;
    const int disabled = sl_os_irq_disable();
    for (i = 0; i < SI_MAX_POLLING_HANDLERS; ++i) {
        if (polling_handlers[i] == handler) {
            result = 1;
            break;
        }
    }
    for (i = 0; !result && i < SI_MAX_POLLING_HANDLERS; ++i) {
        if (polling_handlers[i] == NULL) {
            polling_handlers[i] = handler;
            result = 1;
        }
    }
    sl_os_irq_restore(disabled);
    if (result)
        ensure_retrace_poll();
    return result;
}

int SIUnregisterPollingHandler(SIPollingHandler handler) {
    int i;
    int result = 0;
    const int disabled = sl_os_irq_disable();
    for (i = 0; i < SI_MAX_POLLING_HANDLERS; ++i) {
        if (polling_handlers[i] == handler) {
            polling_handlers[i] = NULL;
            result = 1;
            break;
        }
    }
    sl_os_irq_restore(disabled);
    if (result)
        ensure_retrace_poll();
    return result;
}

void sl_dsdk_si_shutdown(void) {
    int i;
    if (retrace_registered) {
        (void)sl_retrace_remove_callback(si_retrace_poll, NULL);
        retrace_registered = 0;
    }
    if (transfer_irq.id != 0 && sl_os_is_started())
        sl_os_irq_destroy(transfer_irq);
    transfer_irq.id = 0;
    for (i = 0; i < SI_MAX_CHAN; ++i) {
        commands[i] = 0;
        pending[i] = NULL;
        pending_status[i] = SI_ERROR_NO_RESPONSE;
        keyboard_attached[i] = 0;
        memset(&keyboards[i], 0, sizeof keyboards[i]);
        keyboard_counter[i] = 0;
    }
    for (i = 0; i < SI_MAX_POLLING_HANDLERS; ++i)
        polling_handlers[i] = NULL;
    poll_mask = 0;
}
