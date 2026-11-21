/* The SDK library SI, the serial interface, under its own names (decisions.md D53). A channel where kits/pad reads
   a connected controller probes as the SDK's standard controller, and every other channel as no device, which is
   the SDK's no-response error. No device answers a transfer or a command: a transfer completes at once with the
   no-response error, its callback in interrupt context after SITransfer returns, and SIGetResponse has nothing to
   give. The polling mask is kept with the SDK's arithmetic, and polling handlers are kept and never called, as
   no device polls. */
#include "internal.h"

#include <sonar/os.h>
#include <sonar/pad/pad.h>

#include <stddef.h>
#include <stdint.h>

#define SI_MAX_CHAN 4
#define SI_MAX_POLLING_HANDLERS 4
#define SI_ERROR_NO_RESPONSE 0x08u
#define SI_GC_CONTROLLER 0x09000000u

typedef void (*SITypeCallback)(int32_t chan, uint32_t type);
/* The transfer callback as OSSerial.h declares it: the chan and status as long. */
typedef void (*SITransferCallback)(long chan, unsigned long status, void* context);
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
/* void SISetCommand(long chan, unsigned long command) */
void SISetCommand(int32_t chan, uint32_t command);
/* int SITransfer(long chan, void* output, unsigned long outputBytes, void* input, unsigned long inputBytes,
                  void (*callback)(long, unsigned long, struct OSContext*), long long time) */
int SITransfer(int32_t chan, void* output, uint32_t output_bytes, void* input, uint32_t input_bytes,
               SITransferCallback callback, int64_t time);
/* BOOL SIIsChanBusy(s32 chan) */
int SIIsChanBusy(int32_t chan);
/* unsigned long SIEnablePolling(unsigned long poll) */
uint32_t SIEnablePolling(uint32_t poll);
/* unsigned long SIDisablePolling(unsigned long poll) */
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
/* Each channel's transfer whose callback has yet to run. */
static SITransferCallback pending[SI_MAX_CHAN];
static sl_os_irq transfer_irq;

static int valid_chan(int32_t chan) { return chan >= 0 && chan < SI_MAX_CHAN; }

static int connected(int32_t chan) {
    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    return valid_chan(chan) && (sl_pad_read(status) & (SL_PAD_CHAN0_BIT >> chan)) != 0;
}

uint32_t SIProbe(int32_t chan) { return connected(chan) ? SI_GC_CONTROLLER : SI_ERROR_NO_RESPONSE; }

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
    (void)chan;
    (void)data;
    return 0;
}

uint32_t SIGetStatus(int32_t chan) { return connected(chan) ? 0u : SI_ERROR_NO_RESPONSE; }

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
        const int disabled = sl_os_irq_disable();
        callback = pending[chan];
        pending[chan] = NULL;
        sl_os_irq_restore(disabled);
        if (callback != NULL)
            callback((long)chan, (unsigned long)SI_ERROR_NO_RESPONSE, NULL);
    }
}

static void raise_transfers_done(void) {
    if (!sl_os_is_started()) {
        transfers_done(NULL);
        return;
    }
    if (transfer_irq.id == 0 || sl_os_irq_raise(transfer_irq) != SL_OK) {
        sl_os_irq_desc desc;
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
    if (sl_os_is_deterministic() && !sl_os_irq_active() && sl_os_thread_current().id != 0)
        (void)sl_os_irq_dispatch();
}

int SITransfer(int32_t chan, void* output, uint32_t output_bytes, void* input, uint32_t input_bytes,
               SITransferCallback callback, int64_t time) {
    int disabled;
    (void)output;
    (void)output_bytes;
    (void)input;
    (void)input_bytes;
    (void)time;
    if (!valid_chan(chan))
        return 0;
    disabled = sl_os_irq_disable();
    if (pending[chan] != NULL) {
        sl_os_irq_restore(disabled);
        return 0;
    }
    pending[chan] = callback;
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
    return result;
}

void sl_dsdk_si_shutdown(void) {
    int i;
    if (transfer_irq.id != 0 && sl_os_is_started())
        sl_os_irq_destroy(transfer_irq);
    transfer_irq.id = 0;
    for (i = 0; i < SI_MAX_CHAN; ++i) {
        commands[i] = 0;
        pending[i] = NULL;
    }
    for (i = 0; i < SI_MAX_POLLING_HANDLERS; ++i)
        polling_handlers[i] = NULL;
    poll_mask = 0;
}
