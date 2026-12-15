// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library os_alloc, under its own names: the SDK's heaps on the arena range a game gives OSInitAlloc, as the
   retail SDK keeps them. OSInitAlloc puts the heap descriptors at the start of that range, 12 bytes each as on the
   console, and returns the first 32-byte boundary after them. A heap is one address range in it; its memory is cells,
   each a 32-byte header followed by its payload, every cell 32-byte aligned and a multiple of 32 bytes long.
   OSAllocFromHeap takes the first free cell large enough, first fit, and splits off the rest unless that would leave
   less than 64 bytes; OSFreeToHeap puts a cell back in the address-ordered free list and joins it with the free cells
   beside it; OSReferentSize gives a block's bytes, its cell's less the header. The descriptors hold their lists as
   offsets from the descriptor array, so their size does not depend on the host's pointers, and the cells' headers hold
   host pointers. Where the SDK only asserted (a bad handle, a pointer outside the arena), the glue logs once and does
   nothing, or returns NULL, -1 or 0. Not thread-safe, as on the console: a game calls these with interrupts disabled or
   from one thread.

   Under AddressSanitizer the bytes of a heap the game did not ask for are poisoned: each free cell, each cell's header,
   and each block's bytes past the size asked for. A read or write of them is reported where it is made, as when a game
   sizes a block in the console's bytes for structures the host lays out larger. The addresses and sizes are those of
   a build without the sanitizer: the headers are the red zones, and nothing is added. The functions that read or write
   the cells' headers are not instrumented. Without the sanitizer each mark is nothing, and the code is that of a
   source without them. */
#include "internal.h"

#include <sonar/base/config.h>
#include <sonar/log.h>

#include <stddef.h>
#include <stdint.h>
#if defined(SL_PLATFORM_CONSOLE)
#include <sonar/base/alloc.h>
#include <sonar/kit/card/card.h>
#include <stdlib.h>
#endif

#if defined(__SANITIZE_ADDRESS__)
#define OS_ALLOC_ASAN
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define OS_ALLOC_ASAN
#endif
#endif

#ifdef OS_ALLOC_ASAN
#include <sanitizer/asan_interface.h>
#if defined(_MSC_VER) && !defined(__clang__)
#define CELLS __declspec(no_sanitize_address)
#else
#define CELLS __attribute__((no_sanitize("address")))
#endif
#else
#define CELLS
#endif

/* void* OSInitAlloc(void* arenaStart, void* arenaEnd, int maxHeaps); */
void* OSInitAlloc(void* arena_start, void* arena_end, int max_heaps);
/* OSHeapHandle OSCreateHeap(void* start, void* end); */
int OSCreateHeap(void* start, void* end);
/* void OSDestroyHeap(OSHeapHandle heap); */
void OSDestroyHeap(int heap);
/* OSHeapHandle OSSetCurrentHeap(OSHeapHandle heap); */
int OSSetCurrentHeap(int heap);
/* void* OSAllocFromHeap(OSHeapHandle heap, u32 size); */
void* OSAllocFromHeap(int heap, uint32_t size);
/* void OSFreeToHeap(OSHeapHandle heap, void* ptr); */
void OSFreeToHeap(int heap, void* ptr);
/* u32 OSReferentSize(void* ptr); */
uint32_t OSReferentSize(void* ptr);

/* extern volatile OSHeapHandle __OSCurrHeap; the OSAlloc and OSFree macros read it. */
extern volatile int __OSCurrHeap;
volatile int __OSCurrHeap = -1;

#define CHANNEL "os_alloc"
#define ALIGNMENT 32u
#define HEADER_SIZE 32u
#define MIN_CELL_SIZE 64u
/* The largest request whose cell size still fits an s32, as the SDK's cells keep it. */
#define MAX_REQUEST (0x7FFFFFFFu - HEADER_SIZE - (ALIGNMENT - 1u))

typedef struct cell cell;
struct cell {
    cell* prev;
    cell* next;
    int32_t size;
};
_Static_assert(sizeof(cell) <= HEADER_SIZE, "a cell's header is 32 bytes");

/* The SDK's HeapDesc, its size and field order, the lists as offsets from heap_array, 0 for none. */
typedef struct heap_desc {
    int32_t size;
    uint32_t free;
    uint32_t allocated;
} heap_desc;
_Static_assert(sizeof(heap_desc) == 12, "the SDK's HeapDesc is 12 bytes");

static heap_desc* heap_array;
static int num_heaps;
static uintptr_t arena_lo;
static uintptr_t arena_hi;
#if defined(SL_PLATFORM_CONSOLE)
#define MAX_TRACKED_HEAPS 8
static uintptr_t heap_lo[MAX_TRACKED_HEAPS];
static uintptr_t heap_hi[MAX_TRACKED_HEAPS];
#define UNIFIED_MAGIC0 ((uintptr_t)0x534C4F53u)
#define UNIFIED_MAGIC1 ((uintptr_t)0x414C4C4Fu)
typedef struct unified_header {
    uintptr_t magic0;
    uintptr_t magic1;
    void* raw;
    uint32_t size;
} unified_header;
_Static_assert(sizeof(unified_header) <= HEADER_SIZE, "unified header fits in 32-byte cell header");
static int unified_heap;

static int unified_ptr_valid(const void* ptr) {
    const uintptr_t addr = (uintptr_t)ptr;
    if (ptr == NULL || (addr & (ALIGNMENT - 1u)) != 0)
        return 0;
#if defined(SL_PLATFORM_DREAMCAST)
    if (addr < (uintptr_t)0x8C000000u + HEADER_SIZE || addr >= (uintptr_t)0x8E000000u)
        return 0;
#endif
    const unified_header* h = (const unified_header*)(addr - HEADER_SIZE);
    const uintptr_t raw = (uintptr_t)h->raw;
    return h->magic0 == UNIFIED_MAGIC0 && h->magic1 == UNIFIED_MAGIC1 && h->size >= MIN_CELL_SIZE &&
           raw <= addr - HEADER_SIZE && (addr - HEADER_SIZE) - raw < ALIGNMENT;
}
#endif

enum {
    LOGGED_NOT_INITIALIZED = 1 << 0,
    LOGGED_BAD_ARENA = 1 << 1,
    LOGGED_BAD_RANGE = 1 << 2,
    LOGGED_NO_DESCRIPTOR = 1 << 3,
    LOGGED_BAD_HEAP = 1 << 4,
    LOGGED_BAD_SIZE = 1 << 5,
    LOGGED_OUT_OF_MEMORY = 1 << 6,
    LOGGED_BAD_POINTER = 1 << 7,
};
static unsigned logged;

static int first_time(unsigned kind) {
    if (logged & kind)
        return 0;
    logged |= kind;
    return 1;
}

static uintptr_t align_up(uintptr_t address) { return (address + (ALIGNMENT - 1u)) & ~(uintptr_t)(ALIGNMENT - 1u); }

static uintptr_t align_down(uintptr_t address) { return address & ~(uintptr_t)(ALIGNMENT - 1u); }

static cell* list_get(uint32_t offset) { return offset ? (cell*)((char*)heap_array + offset) : NULL; }

static uint32_t list_put(cell* c) { return c ? (uint32_t)((uintptr_t)c - (uintptr_t)heap_array) : 0u; }

CELLS static cell* add_front(cell* list, cell* c) {
    c->next = list;
    c->prev = NULL;
    if (list)
        list->prev = c;
    return c;
}

CELLS static cell* extract(cell* list, cell* c) {
    if (c->next)
        c->next->prev = c->prev;
    if (c->prev == NULL)
        return c->next;
    c->prev->next = c->next;
    return list;
}

/* Inserts c in address order and joins it with the cell after it and the cell before it where they touch. */
CELLS static cell* insert(cell* list, cell* c) {
    cell* prev = NULL;
    cell* next = list;
    while (next && (uintptr_t)next < (uintptr_t)c) {
        prev = next;
        next = next->next;
    }
    c->next = next;
    c->prev = prev;
    if (next) {
        next->prev = c;
        if ((uintptr_t)c + (uint32_t)c->size == (uintptr_t)next) {
            c->size += next->size;
            next = next->next;
            c->next = next;
            if (next)
                next->prev = c;
        }
    }
    if (prev) {
        prev->next = c;
        if ((uintptr_t)prev + (uint32_t)prev->size == (uintptr_t)c) {
            prev->size += c->size;
            prev->next = next;
            if (next)
                next->prev = prev;
        }
        return list;
    }
    return c;
}

/* A cell's size, read from its header, which is poisoned under the sanitizer. */
CELLS static uint32_t cell_size(const cell* c) { return (uint32_t)c->size; }

/* The marks: functions under the sanitizer, nothing without it, their arguments not evaluated. */
#ifdef OS_ALLOC_ASAN
/* A new heap is one free cell: all of its range is poisoned, the cell's header too. */
static void mark_heap(uintptr_t lo, uintptr_t hi) { ASAN_POISON_MEMORY_REGION((const void*)lo, hi - lo); }

/* A block given out: the bytes asked for are addressable, and the rest of its cell stays poisoned. */
static void mark_block(const cell* c, uint32_t size) {
    ASAN_UNPOISON_MEMORY_REGION((const char*)c + HEADER_SIZE, size);
}

/* A block freed: all of its cell after the header is poisoned again. */
static void mark_freed(const cell* c) {
    ASAN_POISON_MEMORY_REGION((const char*)c + HEADER_SIZE, cell_size(c) - HEADER_SIZE);
}

/* A heap destroyed: the game may use its range again as it likes. Its cells cover the range, so the lowest cell of
   its two lists is the range's start. */
CELLS static void mark_destroyed(const heap_desc* hd) {
    uintptr_t start = UINTPTR_MAX;
    for (const cell* c = list_get(hd->free); c; c = c->next)
        if ((uintptr_t)c < start)
            start = (uintptr_t)c;
    for (const cell* c = list_get(hd->allocated); c; c = c->next)
        if ((uintptr_t)c < start)
            start = (uintptr_t)c;
    if (start != UINTPTR_MAX)
        ASAN_UNPOISON_MEMORY_REGION((const void*)start, (uint32_t)hd->size);
}

/* The arena given again or forgotten: the poison comes off its heaps. */
static void mark_arena_forgotten(void) {
    if (arena_hi > arena_lo)
        ASAN_UNPOISON_MEMORY_REGION((const void*)arena_lo, arena_hi - arena_lo);
}
#else
#define mark_heap(lo, hi) ((void)0)
#define mark_block(c, size) ((void)0)
#define mark_freed(c) ((void)0)
#define mark_destroyed(hd) ((void)0)
#define mark_arena_forgotten() ((void)0)
#endif

static heap_desc* valid_heap(int heap, const char* function) {
    if (heap_array == NULL) {
        if (first_time(LOGGED_NOT_INITIALIZED))
            SL_ERROR(CHANNEL, "%s before OSInitAlloc", function);
        return NULL;
    }
    if (heap < 0 || heap >= num_heaps || heap_array[heap].size < 0) {
        if (first_time(LOGGED_BAD_HEAP))
            SL_ERROR(CHANNEL, "%s: invalid heap handle %d", function, heap);
        return NULL;
    }
    return &heap_array[heap];
}

void* OSInitAlloc(void* arena_start, void* arena_end, int max_heaps) {
    uintptr_t start = (uintptr_t)arena_start;
    uintptr_t end = (uintptr_t)arena_end;
    if (max_heaps <= 0 || start == 0 || start >= end || (start & 3u) != 0 || (uint64_t)(end - start) > UINT32_MAX ||
        (uintptr_t)max_heaps > (end - start) / 24u) {
        if (first_time(LOGGED_BAD_ARENA))
            SL_ERROR(CHANNEL, "OSInitAlloc: invalid arena %p to %p for %d heaps", arena_start, arena_end, max_heaps);
        return NULL;
    }
    uintptr_t lo = align_up(start + (uintptr_t)max_heaps * sizeof(heap_desc));
    uintptr_t hi = align_down(end);
    if (lo >= hi || hi - lo < MIN_CELL_SIZE) {
        if (first_time(LOGGED_BAD_ARENA))
            SL_ERROR(CHANNEL, "OSInitAlloc: arena %p to %p too small", arena_start, arena_end);
        return NULL;
    }
    mark_arena_forgotten();
    heap_array = (heap_desc*)arena_start;
    num_heaps = max_heaps;
    for (int i = 0; i < num_heaps; i++) {
        heap_array[i].size = -1;
        heap_array[i].free = 0;
        heap_array[i].allocated = 0;
    }
    __OSCurrHeap = -1;
    arena_lo = lo;
    arena_hi = hi;
#if defined(SL_PLATFORM_CONSOLE)
    /* When a memory-constrained console port provides a compact descriptor-only arena (<= 128 KiB), back
       OSAllocFromHeap directly on the unified C heap (32-byte aligned with the same 32-byte cell header) so zero RAM
       is ever stranded between a fixed game heap and the runtime/GPU C heap. */
    unified_heap = (hi - lo <= (128u << 10)) ? 1 : 0;
#endif
    return (void*)lo;
}

CELLS int OSCreateHeap(void* start, void* end) {
    if (heap_array == NULL) {
        if (first_time(LOGGED_NOT_INITIALIZED))
            SL_ERROR(CHANNEL, "OSCreateHeap before OSInitAlloc");
        return -1;
    }
    uintptr_t lo = align_up((uintptr_t)start);
    uintptr_t hi = align_down((uintptr_t)end);
    if ((uintptr_t)start >= (uintptr_t)end || lo >= hi || lo < arena_lo || hi > arena_hi || hi - lo < MIN_CELL_SIZE) {
        if (first_time(LOGGED_BAD_RANGE))
            SL_ERROR(CHANNEL, "OSCreateHeap: invalid range %p to %p", start, end);
        return -1;
    }
    for (int heap = 0; heap < num_heaps; heap++) {
        heap_desc* hd = &heap_array[heap];
        if (hd->size < 0) {
            cell* c = (cell*)lo;
            hd->size = (int32_t)(hi - lo);
            c->prev = NULL;
            c->next = NULL;
            c->size = hd->size;
            hd->free = list_put(c);
            hd->allocated = 0;
#if defined(SL_PLATFORM_CONSOLE)
            if (heap < MAX_TRACKED_HEAPS) {
                heap_lo[heap] = lo;
                heap_hi[heap] = hi;
            }
#endif
            mark_heap(lo, hi);
            return heap;
        }
    }
    if (first_time(LOGGED_NO_DESCRIPTOR))
        SL_WARN(CHANNEL, "OSCreateHeap: all %d heap descriptors in use", num_heaps);
    return -1;
}

void OSDestroyHeap(int heap) {
    heap_desc* hd = valid_heap(heap, "OSDestroyHeap");
    if (hd == NULL)
        return;
    mark_destroyed(hd);
    hd->size = -1;
    hd->free = 0;
    hd->allocated = 0;
#if defined(SL_PLATFORM_CONSOLE)
    if (heap >= 0 && heap < MAX_TRACKED_HEAPS) {
        heap_lo[heap] = 0;
        heap_hi[heap] = 0;
    }
#endif
}

int OSSetCurrentHeap(int heap) {
    if (valid_heap(heap, "OSSetCurrentHeap") == NULL)
        return __OSCurrHeap;
    int prev = __OSCurrHeap;
    __OSCurrHeap = heap;
    return prev;
}

#if defined(SL_PLATFORM_DREAMCAST)
#include <kos/mutex.h>
#include <malloc.h>
static mutex_t os_alloc_mtx = MUTEX_INITIALIZER;
#define OS_ALLOC_LOCK() mutex_lock(&os_alloc_mtx)
#define OS_ALLOC_UNLOCK() mutex_unlock(&os_alloc_mtx)
#else
#define OS_ALLOC_LOCK() ((void)0)
#define OS_ALLOC_UNLOCK() ((void)0)
#endif
#if defined(SL_PLATFORM_CONSOLE)
static uint32_t unified_live = 0;
static int unified_memcard_trimmed = 0;
static int (*oom_reclaim_fn)(void* user) = NULL;
static void* oom_reclaim_user = NULL;
#endif

void sl_dolphin_sdk_set_oom_reclaim(int (*fn)(void* user), void* user) {
#if defined(SL_PLATFORM_CONSOLE)
    oom_reclaim_fn = fn;
    oom_reclaim_user = user;
#else
    (void)fn;
    (void)user;
#endif
}

#if defined(SL_PLATFORM_CONSOLE)
static void* unified_alloc(int32_t need, int allow_log) {
    const size_t free_ram = sl_mem_platform_free_bytes();
    if (!unified_memcard_trimmed && (unified_live >= (2560u << 10) || (free_ram != 0 && free_ram < (1536u << 10)))) {
        unified_memcard_trimmed = 1;
        sl_memcard_trim_cache();
    }
    /* Plain malloc + manual 32-byte alignment avoids dlmalloc memalign() front/back fragment splitting. */
    void* raw = malloc((size_t)(uint32_t)need + (ALIGNMENT - 1u));
    if (raw == NULL) {
        sl_memcard_trim_cache();
        raw = malloc((size_t)(uint32_t)need + (ALIGNMENT - 1u));
    }
    if (raw == NULL && oom_reclaim_fn != NULL) {
        for (int pass = 0; pass < 12 && raw == NULL; ++pass) {
            if (!oom_reclaim_fn(oom_reclaim_user))
                break;
            raw = malloc((size_t)(uint32_t)need + (ALIGNMENT - 1u));
        }
    }
    if (raw == NULL) {
        if (allow_log && first_time(LOGGED_OUT_OF_MEMORY))
            SL_WARN(CHANNEL, "OSAllocFromHeap: unified heap out of memory for %d bytes", (int)need);
        return NULL;
    }
    const uintptr_t aligned = ((uintptr_t)raw + HEADER_SIZE + (ALIGNMENT - 1u)) & ~(uintptr_t)(ALIGNMENT - 1u);
    unified_header* h = (unified_header*)(aligned - HEADER_SIZE);
    h->magic0 = UNIFIED_MAGIC0;
    h->magic1 = UNIFIED_MAGIC1;
    h->raw = raw;
    h->size = (uint32_t)need;
    unified_live += (uint32_t)need;
    return (void*)aligned;
}

static void unified_free(void* ptr) {
    unified_header* h = (unified_header*)((uintptr_t)ptr - HEADER_SIZE);
    const uint32_t sz = h->size;
    unified_live = unified_live >= sz ? (unified_live - sz) : 0;
    if (unified_live < (2560u << 10))
        unified_memcard_trimmed = 0;
    void* raw = h->raw;
    h->magic0 = 0;
    h->magic1 = 0;
    h->raw = NULL;
    h->size = 0;
    free(raw);
}
#endif

CELLS void* OSAllocFromHeap(int heap, uint32_t size) {
    heap_desc* hd = valid_heap(heap, "OSAllocFromHeap");
    if (hd == NULL)
        return NULL;
    if (size > MAX_REQUEST) {
        if (first_time(LOGGED_BAD_SIZE))
            SL_ERROR(CHANNEL, "OSAllocFromHeap: invalid size %u", (unsigned)size);
        return NULL;
    }
    int32_t need = (int32_t)((size + HEADER_SIZE + (ALIGNMENT - 1u)) & ~(ALIGNMENT - 1u));
    OS_ALLOC_LOCK();
#if defined(SL_PLATFORM_CONSOLE)
    /* Keep the dedicated coalescing arena reserved for large (>= 64 KiB) stage/asset buffers so small game objects
       and C++ host allocations never fragment multi-hundred-KiB area loads across transitions. If the C heap is
       temporarily full, small allocations fall back to the high end of the arena so zero RAM is ever stranded. */
    int from_unified_fallback = 0;
    if (unified_heap || hd->size <= (64 << 10)) {
        void* p = unified_alloc(need, 1);
        OS_ALLOC_UNLOCK();
        return p;
    }
    if (need < (64 << 10)) {
        void* p = unified_alloc(need, 0);
        if (p != NULL) {
            OS_ALLOC_UNLOCK();
            return p;
        }
        from_unified_fallback = 1;
    }
#endif
    cell* free_list = list_get(hd->free);
    cell* c = free_list;
#if defined(SL_PLATFORM_CONSOLE)
    if (from_unified_fallback) {
        /* Take from the highest-address free cell so fallback small blocks stay at the top end of the arena. */
        cell* last_fit = NULL;
        for (cell* cur = free_list; cur; cur = cur->next) {
            if (cur->size >= need)
                last_fit = cur;
        }
        c = last_fit;
    } else
#endif
    {
        while (c && c->size < need)
            c = c->next;
    }
    if (c == NULL) {
#if defined(SL_PLATFORM_CONSOLE)
        if (!from_unified_fallback) {
            /* Dedicated coalescing arena is temporarily full: spill cleanly into the C heap instead of failing. */
            void* p = unified_alloc(need, 1);
            OS_ALLOC_UNLOCK();
            return p;
        }
        OS_ALLOC_UNLOCK();
        if (first_time(LOGGED_OUT_OF_MEMORY))
            SL_WARN(CHANNEL, "OSAllocFromHeap: heap %d and C heap out of memory for %d bytes", heap, (int)need);
        return NULL;
#else
        OS_ALLOC_UNLOCK();
        if (first_time(LOGGED_OUT_OF_MEMORY))
            SL_WARN(CHANNEL, "OSAllocFromHeap: heap %d has no free cell of %d bytes", heap, (int)need);
        return NULL;
#endif
    }
    int32_t leftover = c->size - need;
    if ((uint32_t)leftover < MIN_CELL_SIZE) {
        free_list = extract(free_list, c);
    }
#if defined(SL_PLATFORM_CONSOLE)
    else if (from_unified_fallback) {
        cell* tail = (cell*)((char*)c + leftover);
        c->size = leftover;
        tail->size = need;
        c = tail;
    }
#endif
    else {
        cell* rest = (cell*)((char*)c + need);
        c->size = need;
        rest->size = leftover;
        rest->prev = c->prev;
        rest->next = c->next;
        if (rest->next)
            rest->next->prev = rest;
        if (rest->prev)
            rest->prev->next = rest;
        else
            free_list = rest;
    }
    hd->free = list_put(free_list);
    hd->allocated = list_put(add_front(list_get(hd->allocated), c));
    mark_block(c, size);
    OS_ALLOC_UNLOCK();
    return (char*)c + HEADER_SIZE;
}

void OSFreeToHeap(int heap, void* ptr) {
    heap_desc* hd = valid_heap(heap, "OSFreeToHeap");
    if (hd == NULL)
        return;
    uintptr_t address = (uintptr_t)ptr;
    OS_ALLOC_LOCK();
#if defined(SL_PLATFORM_CONSOLE)
    if (unified_heap || address < arena_lo + HEADER_SIZE || address >= arena_hi) {
        if (!unified_ptr_valid(ptr)) {
            OS_ALLOC_UNLOCK();
            if (first_time(LOGGED_BAD_POINTER))
                SL_ERROR(CHANNEL, "OSFreeToHeap: invalid unified pointer %p", ptr);
            return;
        }
        unified_free(ptr);
        OS_ALLOC_UNLOCK();
        return;
    }
    /* Ensure the cell is always returned to the exact heap whose range owns it, never corrupting another heap's list.
     */
    if (heap >= MAX_TRACKED_HEAPS || address < heap_lo[heap] + HEADER_SIZE || address >= heap_hi[heap]) {
        int owner = -1;
        for (int h = 0; h < num_heaps && h < MAX_TRACKED_HEAPS; ++h) {
            if (heap_array[h].size >= 0 && address >= heap_lo[h] + HEADER_SIZE && address < heap_hi[h]) {
                owner = h;
                break;
            }
        }
        if (owner < 0) {
            OS_ALLOC_UNLOCK();
            if (first_time(LOGGED_BAD_POINTER))
                SL_ERROR(CHANNEL, "OSFreeToHeap: pointer %p outside active heaps", ptr);
            return;
        }
        hd = &heap_array[owner];
    }
#endif
    if (address < arena_lo + HEADER_SIZE || address >= arena_hi || (address & (ALIGNMENT - 1u)) != 0) {
        OS_ALLOC_UNLOCK();
        if (first_time(LOGGED_BAD_POINTER))
            SL_ERROR(CHANNEL, "OSFreeToHeap: invalid pointer %p", ptr);
        return;
    }
    cell* c = (cell*)(address - HEADER_SIZE);
    mark_freed(c);
    hd->allocated = list_put(extract(list_get(hd->allocated), c));
    hd->free = list_put(insert(list_get(hd->free), c));
    OS_ALLOC_UNLOCK();
}

/* The block's bytes: its cell's size less the header, a multiple of 32 bytes at least the size asked for. A pointer
   outside the arena or not on a cell's boundary logs once and gives 0, where the SDK asserted; a pointer that is not
   a block's, as one freed already, gives what its cell's header holds, as the SDK's did without its checks. */
CELLS uint32_t OSReferentSize(void* ptr) {
    uintptr_t address = (uintptr_t)ptr;
#if defined(SL_PLATFORM_CONSOLE)
    if (unified_heap || heap_array == NULL || address < arena_lo + HEADER_SIZE || address >= arena_hi) {
        if (!unified_ptr_valid(ptr)) {
            if (first_time(LOGGED_BAD_POINTER))
                SL_ERROR(CHANNEL, "OSReferentSize: invalid unified pointer %p", ptr);
            return 0;
        }
        return ((const unified_header*)((uintptr_t)ptr - HEADER_SIZE))->size - HEADER_SIZE;
    }
#endif
    if (heap_array == NULL || address < arena_lo + HEADER_SIZE || address >= arena_hi ||
        (address & (ALIGNMENT - 1u)) != 0) {
        if (first_time(LOGGED_BAD_POINTER))
            SL_ERROR(CHANNEL, "OSReferentSize: invalid pointer %p", ptr);
        return 0;
    }
    return cell_size((const cell*)(address - HEADER_SIZE)) - HEADER_SIZE;
}

int sl_dolphin_sdk_owns_alloc(const void* ptr) {
    const uintptr_t address = (uintptr_t)ptr;
    if (heap_array != NULL && address >= arena_lo + HEADER_SIZE && address < arena_hi &&
        (address & (ALIGNMENT - 1u)) == 0)
        return 1;
#if defined(SL_PLATFORM_CONSOLE)
    return unified_ptr_valid(ptr);
#else
    return 0;
#endif
}

void sl_dsdk_os_alloc_shutdown(void) {
    mark_arena_forgotten();
    heap_array = NULL;
    num_heaps = 0;
    arena_lo = 0;
    arena_hi = 0;
    __OSCurrHeap = -1;
    logged = 0;
#if defined(SL_PLATFORM_CONSOLE)
    for (int h = 0; h < MAX_TRACKED_HEAPS; ++h) {
        heap_lo[h] = 0;
        heap_hi[h] = 0;
    }
    oom_reclaim_fn = NULL;
    oom_reclaim_user = NULL;
    unified_heap = 0;
    unified_live = 0;
    unified_memcard_trimmed = 0;
#endif
}
