// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK libraries AR and ARQ, the auxiliary memory and its DMA queue, under their own names. ARAM is host memory of
   the desc's aram_size, allocated at the first ARInit or sl_dolphin_sdk_get_aram, and ARAlloc hands it out from the
   bottom of the user area up, as the SDK's stack allocator did; addresses in it stay the console's offsets, and main
   memory's are the host's. An ARQ request copies at once, inside ARQPostRequest, and its callback runs in interrupt
   context after ARQPostRequest returns, the high-priority requests' before the low ones', as the console's DMA
   interrupt delivered them. Without core os there is no interrupt context, and the callback runs before ARQPostRequest
   returns. ARQRemoveRequest takes back a request whose callback has not run. */
#include "internal.h"

#include <sonar/base/config.h>
#include <sonar/os.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(SL_PLATFORM_DREAMCAST) && (defined(_arch_dreamcast) || defined(__DREAMCAST__))
#define SL_AR_DC_SPU 1
#include <dc/pvr.h>
#include <dc/sound/sound.h>
#include <dc/spu.h>
extern void sl_dc_vram_aux_pool(void** base, uint32_t* size);
#endif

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
static uint32_t aram_direct_size;
static int aram_direct_in_vram;
static int ar_initialized;
static uint32_t stack_pointer;
static uint32_t* block_length;
static uint32_t free_blocks;
static int out_of_aram_logged;
static int outside_logged;
static int no_memory_logged;

#if defined(SL_PLATFORM_CONSOLE)
/* Console split/paged upper ARAM for DMA-only ARQ transfers above the direct-mapped MusyX base region.
   Unwritten 32 KiB pages consume 0 bytes; on Dreamcast, written pages are backed first by free AICA SPU RAM
   (hardware DMA-accessible via spu_memload/spu_memread) before falling back to sparse Main RAM pages. */
#define AR_PAGE_SHIFT 15u
#define AR_PAGE_SIZE (1u << AR_PAGE_SHIFT)
#define AR_PAGE_EMPTY 0u
#define AR_PAGE_SPU 1u
#define AR_PAGE_VRAM 2u
#define AR_PAGE_RAM 3u

typedef struct ar_page {
    uint8_t kind;
    uint32_t spu_offset;
    uint8_t* ram;
} ar_page;

static ar_page* aram_pages;
static uint32_t aram_page_count;
#if defined(SL_AR_DC_SPU)
static uint32_t spu_pool_base;
static uint32_t spu_pool_pages;
static uint32_t spu_pool_used;
static pvr_ptr_t vram_pool_base;
static uint32_t vram_pool_pages;
static uint32_t vram_pool_used;
static int vram_pool_owned;
#endif

static int buffer_is_zero(const uint8_t* p, uint32_t len) {
    uint32_t i;
    for (i = 0; i < len; ++i)
        if (p[i] != 0)
            return 0;
    return 1;
}

static void aram_pages_shutdown(void) {
    uint32_t i;
    if (aram_pages != NULL) {
        for (i = 0; i < aram_page_count; ++i) {
            if (aram_pages[i].kind == AR_PAGE_RAM)
                free(aram_pages[i].ram);
        }
        free(aram_pages);
        aram_pages = NULL;
    }
    aram_page_count = 0;
#if defined(SL_AR_DC_SPU)
    if (spu_pool_base != 0) {
        snd_mem_free(spu_pool_base);
        spu_pool_base = 0;
    }
    spu_pool_pages = 0;
    spu_pool_used = 0;
    if (vram_pool_base != NULL && vram_pool_owned) {
        pvr_mem_free(vram_pool_base);
    }
    vram_pool_base = NULL;
    vram_pool_pages = 0;
    vram_pool_used = 0;
    vram_pool_owned = 0;
#endif
}

#if defined(SL_AR_DC_SPU)
/* PowerVR2 VRAM (0xA4000000 64-bit aperture) requires 32-bit word accesses on real Dreamcast hardware. */
static void vram_zero_words(uintptr_t base, uint32_t len) {
    volatile uint32_t* dst = (volatile uint32_t*)base;
    const uint32_t words = len >> 2;
    uint32_t i;
    for (i = 0; i < words; ++i)
        dst[i] = 0u;
}

static void vram_write_bytes(uintptr_t vram_addr, const uint8_t* src, uint32_t len) {
    while (len > 0 && ((vram_addr & 3u) != 0 || len < 4u)) {
        const uintptr_t aligned = vram_addr & ~(uintptr_t)3u;
        const uint32_t off = (uint32_t)(vram_addr & 3u);
        const uint32_t take = (4u - off) < len ? (4u - off) : len;
        uint32_t word = *(volatile uint32_t*)aligned;
        memcpy(((uint8_t*)&word) + off, src, take);
        *(volatile uint32_t*)aligned = word;
        vram_addr += take;
        src += take;
        len -= take;
    }
    const uint32_t words = len >> 2;
    if (words > 0) {
        volatile uint32_t* dst = (volatile uint32_t*)vram_addr;
        uint32_t i;
        if (((uintptr_t)src & 3u) == 0) {
            const uint32_t* s32 = (const uint32_t*)src;
            for (i = 0; i < words; ++i)
                dst[i] = s32[i];
        } else {
            for (i = 0; i < words; ++i) {
                uint32_t w;
                memcpy(&w, src + i * 4u, 4);
                dst[i] = w;
            }
        }
        vram_addr += words * 4u;
        src += words * 4u;
        len -= words * 4u;
    }
    if (len > 0) {
        uint32_t word = *(volatile uint32_t*)vram_addr;
        memcpy(&word, src, len);
        *(volatile uint32_t*)vram_addr = word;
    }
}

static void vram_read_bytes(uint8_t* dst, uintptr_t vram_addr, uint32_t len) {
    while (len > 0 && ((vram_addr & 3u) != 0 || len < 4u)) {
        const uintptr_t aligned = vram_addr & ~(uintptr_t)3u;
        const uint32_t off = (uint32_t)(vram_addr & 3u);
        const uint32_t take = (4u - off) < len ? (4u - off) : len;
        const uint32_t word = *(volatile uint32_t*)aligned;
        memcpy(dst, ((const uint8_t*)&word) + off, take);
        vram_addr += take;
        dst += take;
        len -= take;
    }
    const uint32_t words = len >> 2;
    if (words > 0) {
        const volatile uint32_t* src = (const volatile uint32_t*)vram_addr;
        uint32_t i;
        if (((uintptr_t)dst & 3u) == 0) {
            uint32_t* d32 = (uint32_t*)dst;
            for (i = 0; i < words; ++i)
                d32[i] = src[i];
        } else {
            for (i = 0; i < words; ++i) {
                const uint32_t w = src[i];
                memcpy(dst + i * 4u, &w, 4);
            }
        }
        vram_addr += words * 4u;
        dst += words * 4u;
        len -= words * 4u;
    }
    if (len > 0) {
        const uint32_t word = *(volatile uint32_t*)vram_addr;
        memcpy(dst, &word, len);
    }
}
#endif

static int aram_page_alloc(ar_page* page) {
    if (page->kind != AR_PAGE_EMPTY)
        return 1;
#if defined(SL_AR_DC_SPU)
    if (spu_pool_base != 0 && spu_pool_used < spu_pool_pages) {
        page->spu_offset = spu_pool_base + spu_pool_used * AR_PAGE_SIZE;
        spu_pool_used++;
        spu_memset(page->spu_offset, 0, AR_PAGE_SIZE);
        page->kind = AR_PAGE_SPU;
        return 1;
    }
    if (vram_pool_base != NULL && vram_pool_used < vram_pool_pages) {
        const uintptr_t addr = (uintptr_t)vram_pool_base + (uintptr_t)vram_pool_used * AR_PAGE_SIZE;
        vram_pool_used++;
        vram_zero_words(addr, AR_PAGE_SIZE);
        page->ram = (uint8_t*)addr;
        page->kind = AR_PAGE_VRAM;
        return 1;
    }
#endif
    page->ram = (uint8_t*)calloc(AR_PAGE_SIZE, 1);
    if (page->ram == NULL)
        return 0;
    page->kind = AR_PAGE_RAM;
    return 1;
}

#if defined(SL_AR_DC_SPU)
static void spu_write_bytes(uint32_t spu_addr, const uint8_t* src, uint32_t len) {
    /* Align head and tail to 4-byte boundaries as required by spu_memload(). */
    while (len > 0 && ((spu_addr & 3u) != 0 || len < 4u)) {
        const uint32_t aligned = spu_addr & ~3u;
        const uint32_t off = spu_addr & 3u;
        const uint32_t take = (4u - off) < len ? (4u - off) : len;
        uint32_t word = 0;
        spu_memread(&word, aligned, 4);
        memcpy(((uint8_t*)&word) + off, src, take);
        spu_memload(aligned, &word, 4);
        spu_addr += take;
        src += take;
        len -= take;
    }
    const uint32_t bulk = len & ~3u;
    if (bulk > 0) {
        if (((uintptr_t)src & 3u) == 0) {
            spu_memload(spu_addr, (void*)src, bulk);
        } else {
            uint32_t chunk_buf[64];
            uint32_t rem = bulk;
            uint32_t dst_off = spu_addr;
            const uint8_t* s = src;
            while (rem > 0) {
                const uint32_t step = rem > sizeof(chunk_buf) ? (uint32_t)sizeof(chunk_buf) : rem;
                memcpy(chunk_buf, s, step);
                spu_memload(dst_off, chunk_buf, step);
                dst_off += step;
                s += step;
                rem -= step;
            }
        }
        spu_addr += bulk;
        src += bulk;
        len -= bulk;
    }
    if (len > 0) {
        uint32_t word = 0;
        spu_memread(&word, spu_addr, 4);
        memcpy(&word, src, len);
        spu_memload(spu_addr, &word, 4);
    }
}

static void spu_read_bytes(uint8_t* dst, uint32_t spu_addr, uint32_t len) {
    while (len > 0 && ((spu_addr & 3u) != 0 || len < 4u)) {
        const uint32_t aligned = spu_addr & ~3u;
        const uint32_t off = spu_addr & 3u;
        const uint32_t take = (4u - off) < len ? (4u - off) : len;
        uint32_t word = 0;
        spu_memread(&word, aligned, 4);
        memcpy(dst, ((const uint8_t*)&word) + off, take);
        spu_addr += take;
        dst += take;
        len -= take;
    }
    const uint32_t bulk = len & ~3u;
    if (bulk > 0) {
        if (((uintptr_t)dst & 3u) == 0) {
            spu_memread(dst, spu_addr, bulk);
        } else {
            uint32_t chunk_buf[64];
            uint32_t rem = bulk;
            uint32_t src_off = spu_addr;
            uint8_t* d = dst;
            while (rem > 0) {
                const uint32_t step = rem > sizeof(chunk_buf) ? (uint32_t)sizeof(chunk_buf) : rem;
                spu_memread(chunk_buf, src_off, step);
                memcpy(d, chunk_buf, step);
                src_off += step;
                d += step;
                rem -= step;
            }
        }
        spu_addr += bulk;
        dst += bulk;
        len -= bulk;
    }
    if (len > 0) {
        uint32_t word = 0;
        spu_memread(&word, spu_addr, 4);
        memcpy(dst, &word, len);
    }
}
#endif
#endif

/* ARAM's host memory, of the desc's size, allocated the first time it is needed. */
static void make_aram(const char* caller) {
    if (aram != NULL)
        return;
    aram_size = sl_dsdk_desc()->aram_size;
    aram_direct_size = aram_size;
    aram_direct_in_vram = 0;
#if defined(SL_PLATFORM_CONSOLE) && defined(SL_AR_DC_SPU)
    /* On Dreamcast, back both the direct MusyX sample ARAM and the paged DMA-only upper ARAM from PowerVR2 VRAM
       (pre-partitioned in Gl1Driver::init) + idle AICA SPU RAM so full GameCube ARAM (~5.75 MiB) consumes 0 bytes
       of Main RAM on a standard 16 MiB Dreamcast. */
    if (aram_size > (2u << 20)) {
        const uint32_t avail_spu = snd_mem_available();
        const uint32_t keep_audio = 128u << 10;
        const uint32_t spu_budget = avail_spu > keep_audio ? ((avail_spu - keep_audio) & ~(AR_PAGE_SIZE - 1u)) : 0u;
        const uint32_t upper_want = 3840u << 10; /* 3.75 MiB for DMA-only ARQ allocations */
        void* vram_aux = NULL;
        uint32_t vram_aux_size = 0;
        sl_dc_vram_aux_pool(&vram_aux, &vram_aux_size);
        if ((spu_budget >= (512u << 10) || vram_aux_size >= (1024u << 10)) && aram_size > upper_want + (512u << 10)) {
            const uint32_t direct = (aram_size - upper_want) & ~(AR_PAGE_SIZE - 1u);
            const uint32_t upper = aram_size - direct;
            const uint32_t npages = (upper + AR_PAGE_SIZE - 1u) >> AR_PAGE_SHIFT;
            uint8_t* direct_mem = NULL;
            int direct_is_vram = 0;
            uintptr_t vram_rem_addr = (uintptr_t)vram_aux;
            uint32_t vram_rem_size = vram_aux_size;
            if (vram_aux != NULL && vram_aux_size >= direct) {
                direct_mem = (uint8_t*)vram_aux;
                direct_is_vram = 1;
                vram_zero_words((uintptr_t)direct_mem, direct);
                vram_rem_addr += direct;
                vram_rem_size -= direct;
            } else {
                direct_mem = (uint8_t*)calloc(direct, 1);
            }
            if (direct_mem != NULL) {
                aram_pages = (ar_page*)calloc(npages, sizeof(ar_page));
                if (aram_pages != NULL) {
                    aram = direct_mem;
                    aram_direct_size = direct;
                    aram_direct_in_vram = direct_is_vram;
                    aram_page_count = npages;
                    if (spu_budget >= AR_PAGE_SIZE) {
                        spu_pool_base = snd_mem_malloc(spu_budget);
                        if (spu_pool_base != 0)
                            spu_pool_pages = spu_budget >> AR_PAGE_SHIFT;
                    }
                    const uint32_t rem_pages = npages > spu_pool_pages ? (npages - spu_pool_pages) : 0u;
                    const uint32_t vram_page_cap = vram_rem_size >> AR_PAGE_SHIFT;
                    if (vram_rem_addr != 0 && vram_page_cap > 0 && rem_pages > 0) {
                        vram_pool_base = (pvr_ptr_t)vram_rem_addr;
                        vram_pool_pages = vram_page_cap < rem_pages ? vram_page_cap : rem_pages;
                        vram_pool_owned = 0;
                    }
                    SL_INFO(log_module, "split ARAM: %u KiB direct (%s) + %u KiB paged (%u KiB SPU + %u KiB PVR2 VRAM)",
                            (unsigned)(aram_direct_size >> 10), direct_is_vram ? "PVR2 VRAM" : "Main RAM",
                            (unsigned)(upper >> 10), (unsigned)((spu_pool_pages * AR_PAGE_SIZE) >> 10),
                            (unsigned)((vram_pool_pages * AR_PAGE_SIZE) >> 10));
                    return;
                }
                if (!direct_is_vram)
                    free(direct_mem);
            }
        }
    }
#endif
    aram = (uint8_t*)calloc(aram_size, 1);
    if (aram == NULL) {
        aram_size = 0;
        aram_direct_size = 0;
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
    *size = aram_direct_size;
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
    if (aram_address + request->length <= aram_direct_size) {
#if defined(SL_AR_DC_SPU)
        if (aram_direct_in_vram) {
            if (to_aram)
                vram_write_bytes((uintptr_t)(aram + aram_address), (const uint8_t*)request->source, request->length);
            else
                vram_read_bytes((uint8_t*)request->dest, (uintptr_t)(aram + aram_address), request->length);
            return;
        }
#endif
        if (to_aram)
            memcpy(aram + aram_address, (const void*)request->source, request->length);
        else
            memcpy((void*)request->dest, aram + aram_address, request->length);
        return;
    }
#if defined(SL_PLATFORM_CONSOLE)
    uint32_t cur_aram = (uint32_t)aram_address;
    uint32_t rem = request->length;
    uint8_t* mram = (uint8_t*)(to_aram ? request->source : request->dest);
    if (cur_aram < aram_direct_size) {
        const uint32_t part = aram_direct_size - cur_aram;
        const uint32_t step = part < rem ? part : rem;
#if defined(SL_AR_DC_SPU)
        if (aram_direct_in_vram) {
            if (to_aram)
                vram_write_bytes((uintptr_t)(aram + cur_aram), mram, step);
            else
                vram_read_bytes(mram, (uintptr_t)(aram + cur_aram), step);
        } else
#endif
            if (to_aram)
            memcpy(aram + cur_aram, mram, step);
        else
            memcpy(mram, aram + cur_aram, step);
        cur_aram += step;
        mram += step;
        rem -= step;
    }
    while (rem > 0 && aram_pages != NULL) {
        const uint32_t rel = cur_aram - aram_direct_size;
        const uint32_t pidx = rel >> AR_PAGE_SHIFT;
        const uint32_t poff = rel & (AR_PAGE_SIZE - 1u);
        const uint32_t step = (AR_PAGE_SIZE - poff) < rem ? (AR_PAGE_SIZE - poff) : rem;
        if (pidx >= aram_page_count)
            break;
        ar_page* page = &aram_pages[pidx];
        if (to_aram) {
            if (page->kind == AR_PAGE_EMPTY && buffer_is_zero(mram, step)) {
                /* Keep unwritten zero pages unallocated. */
            } else if (aram_page_alloc(page)) {
#if defined(SL_AR_DC_SPU)
                if (page->kind == AR_PAGE_SPU)
                    spu_write_bytes(page->spu_offset + poff, mram, step);
                else if (page->kind == AR_PAGE_VRAM)
                    vram_write_bytes((uintptr_t)page->ram + poff, mram, step);
                else
#endif
                    memcpy(page->ram + poff, mram, step);
            } else if (!no_memory_logged) {
                no_memory_logged = 1;
                SL_ERROR(log_module, "ARQPostRequest: out of memory allocating ARAM page %u", (unsigned)pidx);
            }
        } else {
            if (page->kind == AR_PAGE_EMPTY) {
                memset(mram, 0, step);
#if defined(SL_AR_DC_SPU)
            } else if (page->kind == AR_PAGE_SPU) {
                spu_read_bytes(mram, page->spu_offset + poff, step);
            } else if (page->kind == AR_PAGE_VRAM) {
                vram_read_bytes(mram, (uintptr_t)page->ram + poff, step);
#endif
            } else {
                memcpy(mram, page->ram + poff, step);
            }
        }
        cur_aram += step;
        mram += step;
        rem -= step;
    }
#endif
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
    if (!aram_direct_in_vram)
        free(aram);
    aram = NULL;
    aram_size = 0;
    aram_direct_size = 0;
    aram_direct_in_vram = 0;
#if defined(SL_PLATFORM_CONSOLE)
    aram_pages_shutdown();
#endif
    ar_initialized = 0;
    stack_pointer = 0;
    block_length = NULL;
    free_blocks = 0;
    out_of_aram_logged = 0;
    outside_logged = 0;
    no_memory_logged = 0;
}
