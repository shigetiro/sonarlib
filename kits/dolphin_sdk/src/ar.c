// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK libraries AR and ARQ, the auxiliary memory and its DMA queue, under their own names. ARAM is host memory of
   the desc's aram_size, allocated at the first ARInit or sl_dolphin_sdk_get_aram, and ARAlloc hands it out from the bottom of the user area up, as
   the SDK's stack allocator did; addresses in it stay the console's offsets, and main memory's are the host's. An ARQ
   request copies at once, inside ARQPostRequest, and its callback runs in interrupt context after ARQPostRequest
   returns, the high-priority requests' before the low ones', as the console's DMA interrupt delivered them. Without
   core os there is no interrupt context, and the callback runs before ARQPostRequest returns. ARQRemoveRequest takes
   back a request whose callback has not run. */
#include "internal.h"

#include <sonar/os.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define AR_USER_BASE 0x4000u
#define ARQ_TYPE_MRAM_TO_ARAM 0u
#define ARQ_PRIORITY_LOW 0u
#define ARQ_PRIORITY_HIGH 1u

typedef void (*ARQCallback)(uintptr_t request);

/* u32 ARInit(u32* stack_index_addr, u32 num_entries) */
uint32_t ARInit(uint32_t* stack_index_addr, uint32_t num_entries);
/* u32 ARAlloc(u32 length) */
uint32_t ARAlloc(uint32_t length);
/* u32 ARGetBaseAddress(void) */
uint32_t ARGetBaseAddress(void);
/* u32 ARGetSize(void) */
uint32_t ARGetSize(void);
/* void ARQInit(void) */
void ARQInit(void);
/* void ARQPostRequest(ARQRequest* task, u32 owner, u32 type, u32 priority, u32 source, u32 dest, u32 length,
                       ARQCallback callback), the addresses in main memory uaddr */
void ARQPostRequest(sl_dolphin_sdk_arq_request* task, uintptr_t owner, uint32_t type, uint32_t priority,
                    uintptr_t source, uintptr_t dest, uint32_t length, ARQCallback callback);
/* void ARQRemoveRequest(ARQRequest* request) */
void ARQRemoveRequest(sl_dolphin_sdk_arq_request* request);

static const char* const log_module = "ar";

static uint8_t* aram;
static uint32_t aram_size;
static int ar_initialized;
static uint32_t stack_pointer;
static uint32_t* block_length;
static uint32_t free_blocks;
static int out_of_aram_logged;
static int outside_logged;
static int no_memory_logged;

/* ARAM's host memory, of the desc's size, allocated the first time it is needed. */
static void make_aram(const char* caller) {
    if (aram != NULL)
        return;
    aram_size = sl_dsdk_desc()->aram_size;
    aram = (uint8_t*)calloc(aram_size, 1);
    if (aram == NULL) {
        aram_size = 0;
        if (!no_memory_logged) {
            no_memory_logged = 1;
            SL_ERROR(log_module, "%s: no host memory for ARAM", caller);
        }
    }
}

sl_result sl_dolphin_sdk_get_aram(void** data, uint32_t* size) {
    if (data == NULL || size == NULL)
        return SL_ERROR_INVALID_ARGUMENT;
    make_aram("sl_dolphin_sdk_get_aram");
    *data = aram;
    *size = aram_size;
    return aram != NULL ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
}

uint32_t ARInit(uint32_t* stack_index_addr, uint32_t num_entries) {
    int disabled;
    if (ar_initialized)
        return AR_USER_BASE;
    make_aram("ARInit");
    disabled = sl_os_irq_disable();
    stack_pointer = AR_USER_BASE;
    block_length = stack_index_addr;
    free_blocks = num_entries;
    ar_initialized = 1;
    sl_os_irq_restore(disabled);
    return AR_USER_BASE;
}

uint32_t ARAlloc(uint32_t length) {
    const int disabled = sl_os_irq_disable();
    const uint32_t address = stack_pointer;
    if ((length > aram_size || stack_pointer > aram_size - length || free_blocks == 0) && !out_of_aram_logged) {
        out_of_aram_logged = 1;
        SL_ERROR(log_module, "ARAlloc: 0x%x bytes at 0x%x are past ARAM's 0x%x or its blocks", (unsigned)length,
                 (unsigned)address, (unsigned)aram_size);
    }
    stack_pointer += length;
    if (free_blocks != 0 && block_length != NULL) {
        *block_length++ = length;
        free_blocks--;
    }
    sl_os_irq_restore(disabled);
    return address;
}

uint32_t ARGetBaseAddress(void) { return AR_USER_BASE; }

uint32_t ARGetSize(void) { return aram != NULL ? aram_size : sl_dsdk_desc()->aram_size; }

/* ---- The DMA queue ---- */

static sl_os_irq dma_irq;
/* Requests whose callbacks are waiting, by priority. */
static sl_dolphin_sdk_arq_request* queue_head[2];
static sl_dolphin_sdk_arq_request* queue_tail[2];

static sl_dolphin_sdk_arq_request* pop_request(void) {
    sl_dolphin_sdk_arq_request* request = NULL;
    const int disabled = sl_os_irq_disable();
    int priority;
    for (priority = (int)ARQ_PRIORITY_HIGH; priority >= (int)ARQ_PRIORITY_LOW && request == NULL; --priority) {
        request = queue_head[priority];
        if (request != NULL) {
            queue_head[priority] = request->next;
            if (queue_head[priority] == NULL)
                queue_tail[priority] = NULL;
        }
    }
    sl_os_irq_restore(disabled);
    return request;
}

/* The DMA's interrupt: every waiting request's callback, in order. */
static void dma_done(void* user) {
    sl_dolphin_sdk_arq_request* request;
    (void)user;
    while ((request = pop_request()) != NULL) {
        if (request->callback != NULL)
            request->callback((uintptr_t)request);
    }
}

static void raise_dma_done(void) {
    if (!sl_os_is_started()) {
        dma_done(NULL);
        return;
    }
    if (dma_irq.id == 0 || sl_os_irq_raise(dma_irq) != SL_OK) {
        sl_os_irq_desc desc = {SL_SIZE(sl_os_irq_desc)};
        desc.fn = dma_done;
        desc.user = NULL;
        desc.name = "ARAM DMA";
        dma_irq = sl_os_irq_create(&desc);
        if (sl_os_irq_raise(dma_irq) != SL_OK) {
            dma_done(NULL);
            return;
        }
    }
    /* Deterministic mode delivers where the request was posted, as normal mode does at that handoff, so a game
       spinning until its callbacks have run sees them run. */
    if (sl_os_is_deterministic() && !sl_os_is_irq_active() && sl_os_thread_current().id != 0)
        (void)sl_os_irq_dispatch();
}

static void transfer(const sl_dolphin_sdk_arq_request* request) {
    const int to_aram = request->type == ARQ_TYPE_MRAM_TO_ARAM;
    const uintptr_t aram_address = to_aram ? request->dest : request->source;
    if (aram == NULL || aram_address > aram_size || request->length > aram_size - aram_address) {
        if (!outside_logged) {
            outside_logged = 1;
            SL_ERROR(log_module, "ARQPostRequest: 0x%x bytes at ARAM 0x%lx are outside it", (unsigned)request->length,
                     (unsigned long)aram_address);
        }
        return;
    }
    if (to_aram)
        memcpy(aram + aram_address, (const void*)request->source, request->length);
    else
        memcpy((void*)request->dest, aram + aram_address, request->length);
}

/* The interrupt source is made at the first request, once core os runs. */
void ARQInit(void) {}

void ARQPostRequest(sl_dolphin_sdk_arq_request* task, uintptr_t owner, uint32_t type, uint32_t priority,
                    uintptr_t source, uintptr_t dest, uint32_t length, ARQCallback callback) {
    int disabled;
    const uint32_t queue = priority == ARQ_PRIORITY_LOW ? ARQ_PRIORITY_LOW : ARQ_PRIORITY_HIGH;
    if (task == NULL)
        return;
    task->next = NULL;
    task->owner = owner;
    task->type = type;
    task->source = source;
    task->dest = dest;
    task->length = length;
    task->callback = callback;
    transfer(task);
    disabled = sl_os_irq_disable();
    if (queue_tail[queue] != NULL)
        queue_tail[queue]->next = task;
    else
        queue_head[queue] = task;
    queue_tail[queue] = task;
    sl_os_irq_restore(disabled);
    raise_dma_done();
}

void ARQRemoveRequest(sl_dolphin_sdk_arq_request* request) {
    const int disabled = sl_os_irq_disable();
    int priority;
    for (priority = (int)ARQ_PRIORITY_LOW; priority <= (int)ARQ_PRIORITY_HIGH; ++priority) {
        sl_dolphin_sdk_arq_request* previous = NULL;
        sl_dolphin_sdk_arq_request* r = queue_head[priority];
        while (r != NULL && r != request) {
            previous = r;
            r = r->next;
        }
        if (r == NULL)
            continue;
        if (previous != NULL)
            previous->next = r->next;
        else
            queue_head[priority] = r->next;
        if (queue_tail[priority] == r)
            queue_tail[priority] = previous;
        break;
    }
    sl_os_irq_restore(disabled);
}

void sl_dsdk_ar_shutdown(void) {
    if (dma_irq.id != 0 && sl_os_is_started())
        sl_os_irq_destroy(dma_irq);
    dma_irq.id = 0;
    queue_head[0] = queue_head[1] = NULL;
    queue_tail[0] = queue_tail[1] = NULL;
    free(aram);
    aram = NULL;
    aram_size = 0;
    ar_initialized = 0;
    stack_pointer = 0;
    block_length = NULL;
    free_blocks = 0;
    out_of_aram_logged = 0;
    outside_logged = 0;
    no_memory_logged = 0;
}
