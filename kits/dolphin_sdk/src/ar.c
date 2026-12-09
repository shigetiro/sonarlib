// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK libraries AR and ARQ, the auxiliary memory and its DMA queue, under their own names.

   On desktop/large-RAM hosts, ARAM is a flat zeroed host buffer of desc->aram_size bytes.
   On stock 16 MB Dreamcast (SL_PLATFORM_DREAMCAST), ARAM presents the full GameCube virtual address space (up to
   16 MiB) using zero VRAM and minimal Main RAM via a clean 3-tier hierarchy:
     1. Read-only VFS file windows (sl_dolphin_sdk_aram_map_file) backed by a 64 KiB LRU read cache — zero Main RAM
        for static disc archives such as PlyMotionData.rlc, Ask_n.dic, and overflow MusyX sample banks.
     2. Dedicated Dreamcast AICA Sound RAM (snd_mem_malloc, up to ~1.5 MiB) for the low ARAM region (hot MusyX SFX
        samples) — zero Main RAM and zero PowerVR2 VRAM.
     3. Lazy 16 KiB demand-paged Main-RAM pages for any unmapped writable ARAM ranges (e.g. TSetManager floor pools),
        consuming 0 bytes until written. */
#include "internal.h"

#include <sonar/base/config.h>
#include <sonar/fs.h>
#include <sonar/os.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(SL_PLATFORM_DREAMCAST)
#include <dc/sound/sound.h>
#include <dc/spu.h>
#include <kos/mutex.h>
#endif

#define AR_USER_BASE 0x4000u
#define AR_MAX_SIZE (16u * 1024u * 1024u)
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
static int aram_ready;
static int ar_initialized;
static uint32_t stack_pointer;
static uint32_t* block_length;
static uint32_t free_blocks;
static int out_of_aram_logged;
static int outside_logged;
static int no_memory_logged;

#if defined(SL_PLATFORM_DREAMCAST)

#define DC_ARAM_PAGE_SHIFT 14u /* 16 KiB lazy demand pages */
#define DC_ARAM_PAGE_SIZE (1u << DC_ARAM_PAGE_SHIFT)
#define DC_ARAM_MAX_PAGES (AR_MAX_SIZE >> DC_ARAM_PAGE_SHIFT) /* 1024 pages = 16 MiB */
#define DC_ARAM_MAX_OPEN_FILES 8u
#define DC_ARAM_MAX_WINDOWS 512u
#define DC_ARAM_CACHE_SLOTS 8u
#define DC_ARAM_CACHE_BLOCK 8192u /* 8 x 8 KiB = 64 KiB shared LRU VFS read cache */

typedef struct dc_aram_open_file {
    sl_file file;
    uint32_t refs;
    char path[96];
} dc_aram_open_file;

typedef struct dc_aram_file_window {
    uint32_t ar_addr;
    uint32_t size;
    uint32_t file_offset;
    uint8_t file_idx;
    uint8_t active;
} dc_aram_file_window;

typedef struct dc_aram_cache_slot {
    sl_file file;
    uint64_t block_offset;
    uint32_t valid_len;
    uint32_t stamp;
    uint8_t* data;
} dc_aram_cache_slot;

static uint32_t spu_aram_base;
static uint32_t spu_aram_size;
static uint8_t* lazy_pages[DC_ARAM_MAX_PAGES];
static dc_aram_open_file open_files[DC_ARAM_MAX_OPEN_FILES];
static dc_aram_file_window file_windows[DC_ARAM_MAX_WINDOWS];
static uint32_t file_window_high;
static dc_aram_cache_slot vfs_cache[DC_ARAM_CACHE_SLOTS];
static uint32_t vfs_cache_clock;
static mutex_t aram_mutex = MUTEX_INITIALIZER;

static void spu_read_bytes(uint32_t off, void* dst, uint32_t len) {
    uint8_t* out = (uint8_t*)dst;
    while (len > 0) {
        const uint32_t aligned_off = off & ~3u;
        const uint32_t lead = off & 3u;
        if (lead == 0 && len >= 4u && (((uintptr_t)out) & 3u) == 0) {
            const uint32_t bulk = len & ~3u;
            spu_memread(out, spu_aram_base + aligned_off, bulk);
            out += bulk;
            off += bulk;
            len -= bulk;
        } else {
            uint32_t tmp[16];
            const uint32_t max_chunk = (uint32_t)sizeof(tmp) - lead;
            const uint32_t take = len < max_chunk ? len : max_chunk;
            const uint32_t read_len = (lead + take + 3u) & ~3u;
            spu_memread(tmp, spu_aram_base + aligned_off, read_len);
            memcpy(out, (const uint8_t*)tmp + lead, take);
            out += take;
            off += take;
            len -= take;
        }
    }
}

static void spu_write_bytes(uint32_t off, const void* src, uint32_t len) {
    const uint8_t* in = (const uint8_t*)src;
    while (len > 0) {
        const uint32_t aligned_off = off & ~3u;
        const uint32_t lead = off & 3u;
        if (lead == 0 && len >= 4u && (((uintptr_t)in) & 3u) == 0) {
            const uint32_t bulk = len & ~3u;
            spu_memload(spu_aram_base + aligned_off, (void*)(uintptr_t)in, bulk);
            in += bulk;
            off += bulk;
            len -= bulk;
        } else {
            uint32_t tmp[16];
            const uint32_t max_chunk = (uint32_t)sizeof(tmp) - lead;
            const uint32_t take = len < max_chunk ? len : max_chunk;
            const uint32_t rw_len = (lead + take + 3u) & ~3u;
            if (lead != 0 || ((lead + take) & 3u) != 0)
                spu_memread(tmp, spu_aram_base + aligned_off, rw_len);
            memcpy((uint8_t*)tmp + lead, in, take);
            spu_memload(spu_aram_base + aligned_off, tmp, rw_len);
            in += take;
            off += take;
            len -= take;
        }
    }
}

static void spu_zero_bytes(uint32_t off, uint32_t len) {
    static const uint32_t zeros[16] = {0};
    while (len > 0) {
        if ((off & 3u) == 0 && len >= 4u) {
            const uint32_t bulk = len & ~3u;
            spu_memset(spu_aram_base + off, 0u, bulk);
            off += bulk;
            len -= bulk;
        } else {
            const uint32_t take = len < 64u ? len : 64u;
            spu_write_bytes(off, zeros, take);
            off += take;
            len -= take;
        }
    }
}

static dc_aram_file_window* find_file_window(uint32_t ar_addr) {
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (!file_windows[i].active)
            continue;
        if (ar_addr >= file_windows[i].ar_addr && ar_addr - file_windows[i].ar_addr < file_windows[i].size)
            return &file_windows[i];
    }
    return NULL;
}

static int acquire_open_file(const char* vfs_path) {
    int free_slot = -1;
    for (uint32_t i = 0; i < DC_ARAM_MAX_OPEN_FILES; ++i) {
        if (open_files[i].refs > 0 && strcmp(open_files[i].path, vfs_path) == 0) {
            open_files[i].refs++;
            return (int)i;
        }
        if (open_files[i].refs == 0 && free_slot < 0)
            free_slot = (int)i;
    }
    if (free_slot < 0 || strlen(vfs_path) >= sizeof(open_files[0].path))
        return -1;
    sl_file f = {0};
    if (sl_fs_open(vfs_path, 0, &f) != SL_OK)
        return -1;
    open_files[free_slot].file = f;
    open_files[free_slot].refs = 1;
    strcpy(open_files[free_slot].path, vfs_path);
    return free_slot;
}

static void release_open_file(uint8_t idx) {
    if (idx >= DC_ARAM_MAX_OPEN_FILES || open_files[idx].refs == 0)
        return;
    if (--open_files[idx].refs == 0) {
        for (uint32_t i = 0; i < DC_ARAM_CACHE_SLOTS; ++i) {
            if (vfs_cache[i].file.id == open_files[idx].file.id) {
                vfs_cache[i].file.id = 0;
                vfs_cache[i].stamp = 0;
            }
        }
        (void)sl_fs_close(open_files[idx].file);
        open_files[idx].file.id = 0;
        open_files[idx].path[0] = '\0';
    }
}

static void vfs_cache_read(sl_file file, uint64_t offset, void* dst, uint32_t len) {
    uint8_t* out = (uint8_t*)dst;
    while (len > 0) {
        const uint64_t block_off = offset & ~(uint64_t)(DC_ARAM_CACHE_BLOCK - 1u);
        const uint32_t in_block = (uint32_t)(offset - block_off);
        const uint32_t max_take = DC_ARAM_CACHE_BLOCK - in_block;
        const uint32_t take = len < max_take ? len : max_take;

        int hit = -1;
        int victim = 0;
        uint32_t oldest = UINT32_MAX;
        for (uint32_t i = 0; i < DC_ARAM_CACHE_SLOTS; ++i) {
            if (vfs_cache[i].file.id == file.id && vfs_cache[i].block_offset == block_off &&
                vfs_cache[i].data != NULL) {
                hit = (int)i;
                break;
            }
            if (vfs_cache[i].stamp < oldest) {
                oldest = vfs_cache[i].stamp;
                victim = (int)i;
            }
        }
        if (hit < 0) {
            hit = victim;
            if (vfs_cache[hit].data == NULL) {
                vfs_cache[hit].data = (uint8_t*)malloc(DC_ARAM_CACHE_BLOCK);
                if (vfs_cache[hit].data == NULL) {
                    size_t got = 0;
                    if (sl_fs_read(file, offset, out, take, &got) != SL_OK || got < take)
                        memset(out + got, 0, take - got);
                    out += take;
                    offset += take;
                    len -= take;
                    continue;
                }
            }
            size_t got = 0;
            if (sl_fs_read(file, block_off, vfs_cache[hit].data, DC_ARAM_CACHE_BLOCK, &got) != SL_OK)
                got = 0;
            if (got < DC_ARAM_CACHE_BLOCK)
                memset(vfs_cache[hit].data + got, 0, DC_ARAM_CACHE_BLOCK - got);
            vfs_cache[hit].file = file;
            vfs_cache[hit].block_offset = block_off;
            vfs_cache[hit].valid_len = (uint32_t)got;
        }
        vfs_cache[hit].stamp = ++vfs_cache_clock;
        memcpy(out, vfs_cache[hit].data + in_block, take);
        out += take;
        offset += take;
        len -= take;
    }
}

static void unmap_range_locked(uint32_t ar_addr, uint32_t size) {
    if (size == 0)
        return;
    const uint32_t end = ar_addr > aram_size - size ? aram_size : ar_addr + size;
    const uint32_t scan = file_window_high;
    for (uint32_t i = 0; i < scan; ++i) {
        if (!file_windows[i].active)
            continue;
        const uint32_t w_start = file_windows[i].ar_addr;
        const uint32_t w_end = w_start + file_windows[i].size;
        if (w_start >= end || w_end <= ar_addr)
            continue;
        if (ar_addr <= w_start && end >= w_end) {
            /* Fully covered: drop the window. */
            release_open_file(file_windows[i].file_idx);
            file_windows[i].active = 0;
        } else if (ar_addr > w_start && end >= w_end) {
            /* Right tail unmapped: keep [w_start, ar_addr). */
            file_windows[i].size = ar_addr - w_start;
        } else if (ar_addr <= w_start && end < w_end) {
            /* Left head unmapped: keep [end, w_end). */
            const uint32_t cut = end - w_start;
            file_windows[i].ar_addr = end;
            file_windows[i].file_offset += cut;
            file_windows[i].size = w_end - end;
        } else {
            /* Middle punch-out: keep [w_start, ar_addr) here and split [end, w_end) into a new slot. */
            const uint32_t right_size = w_end - end;
            const uint32_t right_off = file_windows[i].file_offset + (end - w_start);
            const uint8_t fidx = file_windows[i].file_idx;
            file_windows[i].size = ar_addr - w_start;
            for (uint32_t s = 0; s < DC_ARAM_MAX_WINDOWS; ++s) {
                if (!file_windows[s].active) {
                    open_files[fidx].refs++;
                    file_windows[s].ar_addr = end;
                    file_windows[s].size = right_size;
                    file_windows[s].file_offset = right_off;
                    file_windows[s].file_idx = fidx;
                    file_windows[s].active = 1;
                    if (s + 1u > file_window_high)
                        file_window_high = s + 1u;
                    break;
                }
            }
        }
    }
    uint32_t new_high = 0;
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (file_windows[i].active)
            new_high = i + 1u;
    }
    file_window_high = new_high;
    /* Free any fully covered demand-paged Main-RAM pages so unloaded banks return Main RAM immediately. */
    const uint32_t first_page = (ar_addr + DC_ARAM_PAGE_SIZE - 1u) >> DC_ARAM_PAGE_SHIFT;
    const uint32_t last_page = end >> DC_ARAM_PAGE_SHIFT;
    for (uint32_t p = first_page; p < last_page && p < DC_ARAM_MAX_PAGES; ++p) {
        if (lazy_pages[p] != NULL) {
            free(lazy_pages[p]);
            lazy_pages[p] = NULL;
        }
    }
}

#endif /* SL_PLATFORM_DREAMCAST */

/* ARAM's backing storage, allocated the first time it is needed. */
static void make_aram(const char* caller) {
    if (aram_ready)
        return;
    aram_size = sl_dsdk_desc()->aram_size;
    if (aram_size == 0)
        aram_size = AR_MAX_SIZE;
#if defined(SL_PLATFORM_DREAMCAST)
    mutex_lock(&aram_mutex);
    if (aram_ready) {
        mutex_unlock(&aram_mutex);
        return;
    }
    aram = NULL;
    /* Reserve up to 1,536 KiB of dedicated AICA Sound RAM (leaving ~450 KiB free for KOS AICA + streaming) for low
       ARAM (hot MusyX SFX samples) — zero Main RAM and zero PowerVR2 VRAM. */
    const uint32_t avail = snd_mem_available();
    const uint32_t reserve = 384u * 1024u;
    uint32_t want = avail > reserve ? ((avail - reserve) & ~4095u) : 0u;
    if (want > 1536u * 1024u)
        want = 1536u * 1024u;
    if (want > aram_size)
        want = aram_size & ~4095u;
    if (want >= 65536u) {
        spu_aram_base = snd_mem_malloc(want);
        if (spu_aram_base != 0) {
            spu_aram_size = want;
            spu_memset(spu_aram_base, 0u, spu_aram_size);
        }
    }
    SL_INFO(log_module, "Dreamcast tiered ARAM: %u KiB virtual (%u KiB AICA SPU RAM, VFS windows + 16 KiB lazy pages)",
            (unsigned)(aram_size >> 10), (unsigned)(spu_aram_size >> 10));
    aram_ready = 1;
    mutex_unlock(&aram_mutex);
    (void)caller;
#else
    aram = (uint8_t*)calloc(aram_size, 1);
    if (aram == NULL) {
        aram_size = 0;
        if (!no_memory_logged) {
            no_memory_logged = 1;
            SL_ERROR(log_module, "%s: no host memory for ARAM", caller);
        }
        return;
    }
    aram_ready = 1;
#endif
}

sl_result sl_dolphin_sdk_get_aram(void** data, uint32_t* size) {
    if (data == NULL || size == NULL)
        return SL_ERROR_INVALID_ARGUMENT;
    make_aram("sl_dolphin_sdk_get_aram");
    *data = aram;
    *size = aram_size;
#if defined(SL_PLATFORM_DREAMCAST)
    return aram_ready ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
#else
    return aram != NULL ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
#endif
}

void sl_dolphin_sdk_aram_read(uint32_t ar_addr, void* dst, uint32_t size) {
    if (dst == NULL || size == 0)
        return;
    make_aram("sl_dolphin_sdk_aram_read");
    if (ar_addr > aram_size || size > aram_size - ar_addr) {
        memset(dst, 0, size);
        return;
    }
#if defined(SL_PLATFORM_DREAMCAST)
    mutex_lock(&aram_mutex);
    uint8_t* out = (uint8_t*)dst;
    uint32_t cur = ar_addr;
    uint32_t rem = size;
    while (rem > 0) {
        dc_aram_file_window* w = find_file_window(cur);
        if (w != NULL) {
            const uint32_t rel = cur - w->ar_addr;
            const uint32_t avail = w->size - rel;
            const uint32_t take = rem < avail ? rem : avail;
            vfs_cache_read(open_files[w->file_idx].file, (uint64_t)w->file_offset + rel, out, take);
            out += take;
            cur += take;
            rem -= take;
            continue;
        }
        if (cur < spu_aram_size) {
            const uint32_t avail = spu_aram_size - cur;
            const uint32_t take = rem < avail ? rem : avail;
            spu_read_bytes(cur, out, take);
            out += take;
            cur += take;
            rem -= take;
            continue;
        }
        const uint32_t page = cur >> DC_ARAM_PAGE_SHIFT;
        const uint32_t in_page = cur & (DC_ARAM_PAGE_SIZE - 1u);
        const uint32_t avail = DC_ARAM_PAGE_SIZE - in_page;
        const uint32_t take = rem < avail ? rem : avail;
        if (page < DC_ARAM_MAX_PAGES && lazy_pages[page] != NULL)
            memcpy(out, lazy_pages[page] + in_page, take);
        else
            memset(out, 0, take);
        out += take;
        cur += take;
        rem -= take;
    }
    mutex_unlock(&aram_mutex);
#else
    if (aram != NULL)
        memcpy(dst, aram + ar_addr, size);
    else
        memset(dst, 0, size);
#endif
}

void sl_dolphin_sdk_aram_write(uint32_t ar_addr, const void* src, uint32_t size) {
    if (src == NULL || size == 0)
        return;
    make_aram("sl_dolphin_sdk_aram_write");
    if (ar_addr > aram_size || size > aram_size - ar_addr)
        return;
#if defined(SL_PLATFORM_DREAMCAST)
    mutex_lock(&aram_mutex);
    const uint8_t* in = (const uint8_t*)src;
    uint32_t cur = ar_addr;
    uint32_t rem = size;
    while (rem > 0) {
        dc_aram_file_window* w = find_file_window(cur);
        if (w != NULL) {
            /* Read-only VFS window already holds this exact disc data; skip redundant copy. */
            const uint32_t rel = cur - w->ar_addr;
            const uint32_t avail = w->size - rel;
            const uint32_t take = rem < avail ? rem : avail;
            in += take;
            cur += take;
            rem -= take;
            continue;
        }
        if (cur < spu_aram_size) {
            const uint32_t avail = spu_aram_size - cur;
            const uint32_t take = rem < avail ? rem : avail;
            spu_write_bytes(cur, in, take);
            in += take;
            cur += take;
            rem -= take;
            continue;
        }
        const uint32_t page = cur >> DC_ARAM_PAGE_SHIFT;
        const uint32_t in_page = cur & (DC_ARAM_PAGE_SIZE - 1u);
        const uint32_t avail = DC_ARAM_PAGE_SIZE - in_page;
        const uint32_t take = rem < avail ? rem : avail;
        if (page < DC_ARAM_MAX_PAGES) {
            if (lazy_pages[page] == NULL) {
                lazy_pages[page] = (uint8_t*)calloc(DC_ARAM_PAGE_SIZE, 1);
                if (lazy_pages[page] == NULL && !no_memory_logged) {
                    no_memory_logged = 1;
                    SL_ERROR(log_module, "ARAM lazy page alloc failed at 0x%x", (unsigned)cur);
                }
            }
            if (lazy_pages[page] != NULL)
                memcpy(lazy_pages[page] + in_page, in, take);
        }
        in += take;
        cur += take;
        rem -= take;
    }
    mutex_unlock(&aram_mutex);
#else
    if (aram != NULL)
        memcpy(aram + ar_addr, src, size);
#endif
}

void sl_dolphin_sdk_aram_zero(uint32_t ar_addr, uint32_t size) {
    if (size == 0)
        return;
    make_aram("sl_dolphin_sdk_aram_zero");
    if (ar_addr > aram_size || size > aram_size - ar_addr)
        return;
#if defined(SL_PLATFORM_DREAMCAST)
    mutex_lock(&aram_mutex);
    uint32_t cur = ar_addr;
    uint32_t rem = size;
    while (rem > 0) {
        dc_aram_file_window* w = find_file_window(cur);
        if (w != NULL) {
            const uint32_t rel = cur - w->ar_addr;
            const uint32_t avail = w->size - rel;
            const uint32_t take = rem < avail ? rem : avail;
            cur += take;
            rem -= take;
            continue;
        }
        if (cur < spu_aram_size) {
            const uint32_t avail = spu_aram_size - cur;
            const uint32_t take = rem < avail ? rem : avail;
            spu_zero_bytes(cur, take);
            cur += take;
            rem -= take;
            continue;
        }
        const uint32_t page = cur >> DC_ARAM_PAGE_SHIFT;
        const uint32_t in_page = cur & (DC_ARAM_PAGE_SIZE - 1u);
        const uint32_t avail = DC_ARAM_PAGE_SIZE - in_page;
        const uint32_t take = rem < avail ? rem : avail;
        if (page < DC_ARAM_MAX_PAGES && lazy_pages[page] != NULL)
            memset(lazy_pages[page] + in_page, 0, take);
        cur += take;
        rem -= take;
    }
    mutex_unlock(&aram_mutex);
#else
    if (aram != NULL)
        memset(aram + ar_addr, 0, size);
#endif
}

sl_result sl_dolphin_sdk_aram_map_file(uint32_t ar_addr, uint32_t size, const char* vfs_path, uint64_t file_offset) {
    if (vfs_path == NULL || size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    make_aram("sl_dolphin_sdk_aram_map_file");
    if (ar_addr > aram_size || size > aram_size - ar_addr)
        return SL_ERROR_INVALID_ARGUMENT;
#if defined(SL_PLATFORM_DREAMCAST)
    mutex_lock(&aram_mutex);
    unmap_range_locked(ar_addr, size);
    const int fidx = acquire_open_file(vfs_path);
    if (fidx < 0) {
        mutex_unlock(&aram_mutex);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    /* Merge with an immediately preceding contiguous window on the same file (keeps MusyX banks to 1 entry). */
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (!file_windows[i].active || file_windows[i].file_idx != (uint8_t)fidx)
            continue;
        if (file_windows[i].ar_addr + file_windows[i].size == ar_addr &&
            (uint64_t)file_windows[i].file_offset + file_windows[i].size == file_offset) {
            file_windows[i].size += size;
            release_open_file((uint8_t)fidx);
            mutex_unlock(&aram_mutex);
            return SL_OK;
        }
    }
    int slot = -1;
    for (uint32_t i = 0; i < DC_ARAM_MAX_WINDOWS; ++i) {
        if (!file_windows[i].active) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        release_open_file((uint8_t)fidx);
        mutex_unlock(&aram_mutex);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    file_windows[slot].ar_addr = ar_addr;
    file_windows[slot].size = size;
    file_windows[slot].file_offset = (uint32_t)file_offset;
    file_windows[slot].file_idx = (uint8_t)fidx;
    file_windows[slot].active = 1;
    if ((uint32_t)(slot + 1) > file_window_high)
        file_window_high = (uint32_t)(slot + 1);
    mutex_unlock(&aram_mutex);
    return SL_OK;
#else
    if (aram == NULL)
        return SL_ERROR_OUT_OF_MEMORY;
    sl_file file = {0};
    const sl_result res = sl_fs_open(vfs_path, 0, &file);
    if (res != SL_OK)
        return res;
    size_t got = 0;
    const sl_result rres = sl_fs_read(file, file_offset, aram + ar_addr, size, &got);
    (void)sl_fs_close(file);
    if (rres != SL_OK)
        return rres;
    if (got < size)
        memset(aram + ar_addr + got, 0, size - got);
    return SL_OK;
#endif
}

void sl_dolphin_sdk_aram_unmap_range(uint32_t ar_addr, uint32_t size) {
    if (size == 0)
        return;
#if defined(SL_PLATFORM_DREAMCAST)
    mutex_lock(&aram_mutex);
    unmap_range_locked(ar_addr, size);
    mutex_unlock(&aram_mutex);
#else
    (void)ar_addr;
    (void)size;
#endif
}

uint32_t sl_dolphin_sdk_aram_spu_size(void) {
#if defined(SL_PLATFORM_DREAMCAST)
    make_aram("sl_dolphin_sdk_aram_spu_size");
    return spu_aram_size;
#else
    return 0u;
#endif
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

uint32_t ARGetSize(void) { return aram_ready ? aram_size : sl_dsdk_desc()->aram_size; }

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
    if (!aram_ready || aram_address > aram_size || request->length > aram_size - aram_address) {
        if (!outside_logged) {
            outside_logged = 1;
            SL_ERROR(log_module, "ARQPostRequest: 0x%x bytes at ARAM 0x%lx are outside it", (unsigned)request->length,
                     (unsigned long)aram_address);
        }
        return;
    }
    if (to_aram)
        sl_dolphin_sdk_aram_write((uint32_t)aram_address, (const void*)request->source, request->length);
    else
        sl_dolphin_sdk_aram_read((uint32_t)aram_address, (void*)request->dest, request->length);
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
#if defined(SL_PLATFORM_DREAMCAST)
    mutex_lock(&aram_mutex);
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (file_windows[i].active) {
            release_open_file(file_windows[i].file_idx);
            file_windows[i].active = 0;
        }
    }
    file_window_high = 0;
    for (uint32_t i = 0; i < DC_ARAM_MAX_OPEN_FILES; ++i) {
        if (open_files[i].refs > 0) {
            (void)sl_fs_close(open_files[i].file);
            open_files[i].file.id = 0;
            open_files[i].refs = 0;
            open_files[i].path[0] = '\0';
        }
    }
    for (uint32_t i = 0; i < DC_ARAM_CACHE_SLOTS; ++i) {
        free(vfs_cache[i].data);
        vfs_cache[i].data = NULL;
        vfs_cache[i].file.id = 0;
        vfs_cache[i].stamp = 0;
    }
    vfs_cache_clock = 0;
    for (uint32_t p = 0; p < DC_ARAM_MAX_PAGES; ++p) {
        free(lazy_pages[p]);
        lazy_pages[p] = NULL;
    }
    if (spu_aram_base != 0) {
        snd_mem_free(spu_aram_base);
        spu_aram_base = 0;
    }
    spu_aram_size = 0;
    mutex_unlock(&aram_mutex);
#endif
    free(aram);
    aram = NULL;
    aram_size = 0;
    aram_ready = 0;
    ar_initialized = 0;
    stack_pointer = 0;
    block_length = NULL;
    free_blocks = 0;
    out_of_aram_logged = 0;
    outside_logged = 0;
    no_memory_logged = 0;
}
