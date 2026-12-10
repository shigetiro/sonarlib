// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Arenas: the large blocks the game's own heap code runs inside, standing in for the console's main memory, ARAM and
   the Wii's MEM1 and MEM2, with the heaps carved from them, their guards and use, and a directory a state dump reads
   to find them. They need no sl_init. An arena's block comes from the allocator installed when it is made (sl_init's,
   or the system allocator outside it) and goes back to the one installed when it is destroyed, so an arena lives
   within one of them; a placed arena's comes from the host's address space instead. Any thread. */
#ifndef SONAR_MEM_H
#define SONAR_MEM_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** An arena, made by sl_mem_arena_create and freed by sl_mem_arena_destroy. A zero id is no arena. */
typedef struct sl_mem_arena {
    uint32_t id; /**< the arena's id; 0 is none */
} sl_mem_arena;
/** A heap recorded in an arena, made by sl_mem_heap_register and freed by sl_mem_heap_unregister or with its
    arena. A zero id is no heap. */
typedef struct sl_mem_heap {
    uint32_t id; /**< the heap's id; 0 is none */
} sl_mem_heap;

/** Which console memory an arena stands in for. */
typedef enum sl_mem_arena_kind {
    SL_MEM_ARENA_OTHER = 0, /**< none of the console's memories, the default */
    SL_MEM_ARENA_MAIN = 1,  /**< GameCube main memory */
    SL_MEM_ARENA_ARAM = 2,  /**< GameCube audio memory, for a port's own ARAM; the Dolphin SDK kit keeps its own */
    SL_MEM_ARENA_MEM1 = 3,  /**< Wii */
    SL_MEM_ARENA_MEM2 = 4   /**< Wii */
} sl_mem_arena_kind;

/** Describes an arena for sl_mem_arena_create. */
typedef struct sl_mem_arena_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_mem_arena_desc); /**< in C: SL_SIZE(sl_mem_arena_desc) */
    size_t size;            /**< required: the bytes the game's heaps are carved from, already scaled */
    sl_mem_arena_kind kind; /**< the console memory it stands in for; 0 means SL_MEM_ARENA_OTHER */
    /** Guard bytes before and after the usable range, filled with a pattern that sl_mem_arena_check verifies; 0
        means none. Rounded up to 64. */
    size_t guard_size;
    /** Nonzero fills the arena with a pattern at creation and freed blocks reported through
        sl_mem_arena_note_free, so reads of memory nobody wrote show up. A debug option. */
    int32_t fill;
    const char* name; /**< copied, up to 31 bytes; NULL is an empty name */
    /** Nonzero places the first usable byte at a host address that is `place_offset` past a multiple of
        `place_align`, a power of two of at least 64, so the address's low bits are the same on every run and host:
        an alignment of 2^32 makes a pointer into the arena, cast to 32 bits, a console's address. The arena is then
        reserved from the host's address space, its size and guards plus `place_align` bytes, and only its own pages
        are committed, so it uses no more memory; it does not come from the allocator. Where the host cannot reserve
        that much address space, as a 32-bit host cannot for 2^32, the arena comes from the allocator as with 0,
        with a warning when a 64-bit host refused the reservation. 0, the default, is the allocator's block. */
    uint64_t place_align;
    /** Where the first usable byte lies past a multiple of `place_align`: a multiple of 64 below it. */
    uint64_t place_offset;
} sl_mem_arena_desc;

/** An arena's layout and use, filled by sl_mem_arena_get_info. */
typedef struct sl_mem_arena_info {
    uint32_t struct_size SL_SIZE_INIT(sl_mem_arena_info); /**< in C: SL_SIZE(sl_mem_arena_info) */
    void* base;                                           /**< first usable byte, 64-byte aligned */
    size_t size;                                          /**< usable bytes, as the descriptor gave them */
    sl_mem_arena_kind kind;                               /**< the console memory it stands in for */
    size_t guard_size;   /**< guard bytes before and after the usable range, rounded up to 64; 0 means none */
    uint32_t heap_count; /**< heaps registered in it */
    const char* name;    /**< the arena's name, owned by the arena and valid until it is destroyed */
} sl_mem_arena_info;

/** The one large block the game's own heap code runs inside, allocated through sl_mem_alloc unless it is placed.
    Arenas are listed in sl_mem_arena_directory (sonar/dev/mem.h), so a state dump finds them. Returns the zero handle
    when desc is NULL or its size is 0, when the size with its guards does not fit in a size_t, when a nonzero
    place_align is not a power of two of at least 64 or place_offset is not a multiple of 64 below it, when eight
    arenas, the directory's room, already exist, or when the allocation fails. Any thread. */
SL_API sl_mem_arena sl_mem_arena_create(const sl_mem_arena_desc* desc);
/** Frees the arena; its heaps go with it. A zero or stale handle does nothing. Any thread. */
SL_API void sl_mem_arena_destroy(sl_mem_arena arena);
/** Fills info with the arena's layout and use. Returns SL_OK, SL_ERROR_INVALID_ARGUMENT when info is NULL, or
    SL_ERROR_NOT_FOUND when the handle is zero or stale. Any thread. */
SL_API sl_result sl_mem_arena_get_info(sl_mem_arena arena, sl_mem_arena_info* info);
/** The arena whose usable range contains `ptr`, or the zero handle. Any thread. */
SL_API sl_mem_arena sl_mem_arena_find(const void* ptr);

/** Fills [ptr, ptr + size) with the freed-memory pattern when the arena was created with fill. A heap manager's
    free calls it. Does nothing when the arena was made without fill, when the handle is zero or stale, or when the
    range is not inside the arena's usable range. Any thread. */
SL_API void sl_mem_arena_note_free(sl_mem_arena arena, void* ptr, size_t size);

/** Verifies the arena's guards and its heaps' guards. Returns SL_OK, SL_ERROR_IO when a guard was overwritten,
    logging the first damaged byte and what owns it, or SL_ERROR_NOT_FOUND when the handle is zero or stale. Any
    thread. */
SL_API sl_result sl_mem_arena_check(sl_mem_arena arena);

/** Describes a heap for sl_mem_heap_register. */
typedef struct sl_mem_heap_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_mem_heap_desc); /**< in C: SL_SIZE(sl_mem_heap_desc) */
    void* base;                                          /**< required: inside the arena */
    size_t size;                                         /**< required: as scaled */
    size_t original_size;                                /**< the size the console game asked for; 0 means size */
    /** Guard bytes sonarlib owns right after the heap, inside the arena; 0 means none. */
    size_t guard_size;
    const char* name; /**< copied, up to 31 bytes; NULL is an empty name */
} sl_mem_heap_desc;

/** A heap's layout and use, filled by sl_mem_heap_get_stats. */
typedef struct sl_mem_heap_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_mem_heap_stats); /**< in C: SL_SIZE(sl_mem_heap_stats) */
    void* base;                                           /**< first byte of the heap */
    size_t size;                                          /**< the heap's bytes, as scaled */
    size_t original_size;                                 /**< the size the console game asked for */
    size_t used;                                          /**< as last reported */
    size_t high_water;                                    /**< the most ever reported */
    const char* name; /**< the heap's name, owned by the heap and valid until it is unregistered */
} sl_mem_heap_stats;

/** Records a heap the game carved from an arena, so its use, high-water mark and guards can be reported, and fills
    its guard with the guard pattern. Fails (zero handle) when desc is NULL or its base or size is zero, when the
    arena handle is zero or stale, or when the heap and its guard do not fit in the arena. Any thread. */
SL_API sl_mem_heap sl_mem_heap_register(sl_mem_arena arena, const sl_mem_heap_desc* desc);
/** Forgets a heap; its memory stays in the arena, untouched. A zero or stale handle does nothing. Any thread. */
SL_API void sl_mem_heap_unregister(sl_mem_heap heap);
/** Reports the bytes the heap has in use; the high-water mark follows. For the game's heap code, at the seam that
    allocates from the heap. A zero or stale handle does nothing. Any thread. */
SL_API void sl_mem_heap_note_used(sl_mem_heap heap, size_t used);
/** Fills stats with the heap's layout, use and high-water mark. Returns SL_OK, SL_ERROR_INVALID_ARGUMENT when stats
    is NULL, or SL_ERROR_NOT_FOUND when the handle is zero or stale. Any thread. */
SL_API sl_result sl_mem_heap_get_stats(sl_mem_heap heap, sl_mem_heap_stats* stats);
/** Writes the out-of-memory message naming the heap, its size and high-water mark, and the request, for the heap
    manager's own error handler. A zero or stale handle gets a message for an unknown heap. Writes at most out_size
    bytes, ending in a NUL, as snprintf does (out may be NULL when out_size is 0), and returns the length snprintf
    would. Any thread. */
SL_API int sl_mem_heap_describe_failure(sl_mem_heap heap, size_t request, char* out, size_t out_size);

/** A heap's size scaled by num/den, rounded up to 32 bytes: the portability edit that grows a heap for 64-bit
    pointers. Saturates at SIZE_MAX. den 0 means 1. Any thread. */
SL_API size_t sl_mem_scale_size(size_t size, uint32_t num, uint32_t den);

/** A range of addresses, [begin, end). */
typedef struct sl_mem_range {
    const void* begin; /**< the first byte */
    const void* end;   /**< one past the last byte */
} sl_mem_range;
/** The read-only and initialized data of the program's executable, which holds the game's, whether sonarlib is
    linked into it or is the shared libsonar. Neither its code nor its zero-initialized data. A game built into a
    shared library of its own is not read. Writes the first max ranges, in address order, to out (out may be NULL
    when max is 0) and returns how many the executable has. Only ELF executables are read: on other hosts it returns
    0. Any thread. */
SL_API uint32_t sl_mem_image_data(sl_mem_range* out, uint32_t max);
/** The zero-initialized data of the program's executable, as sl_mem_image_data gives its initialized data:
    in address order, the first max ranges written to out and the count returned; 0 where the host gives no
    way to read them. On ELF, each non-executable loaded segment's part past its file size. Any thread. */
SL_API uint32_t sl_mem_image_zero_data(sl_mem_range* out, uint32_t max);

/** The console's size of the record the next allocation from one of the game's pools is of: the port's layout pass
    says it before each such allocation of a record the host sizes otherwise (docs/porting.md, The layout pass's
    pools), and the pool's allocator, which counts the console's bytes, reads it by sl_mem_console_size so the pool
    fills where the console's filled. host_size is the size the allocation asks for, the record's sizeof here, and
    console_size the console's. It stays said until sl_mem_console_size_done, the next one said, or an allocation of
    another size read. Per thread. */
SL_API void sl_mem_console_size_next(size_t host_size, size_t console_size);
/** The console's size of an allocation of host_size bytes from a pool: the one said for it by
    sl_mem_console_size_next, else host_size, the console's size of bytes the host sizes alike (an array of chars,
    a file's bytes). One said for another size is forgotten. Reading leaves it said, so a pool that falls back to
    another when the block does not fit reads it again. scale is the host's bytes the pool holds for each byte it
    counts, its memory that many times the console's, 0 meaning 1: a host of 64 bits lays a record whose scalars are
    aligned to their size out in at most twice its console size, so a scale of sizeof(void *) / 4 holds each. A host
    of 32 bits whose doubles are aligned to 8 can lay a class out larger than the console did where it moves the
    vtable pointer first. A record the slot does not hold is counted at the fewest bytes whose slot holds it,
    host_size / scale rounded up, never past its slot nor refused, logged as an error and counted by
    sl_mem_console_size_overruns. Per thread. */
SL_API size_t sl_mem_console_size(size_t host_size, uint32_t scale);
/** Forgets the size said: the pool calls it once it gives the block, before the record's constructor runs and
    makes allocations of its own. Per thread. */
SL_API void sl_mem_console_size_done(void);
/** How many records sl_mem_console_size found larger on the host than the console's size said times the pool's scale,
    since the process started: 0 where every pool holds its records in the console's count. Any thread. */
SL_API uint64_t sl_mem_console_size_overruns(void);

/** A region of dedicated hardware auxiliary RAM (such as Dreamcast AICA sound RAM), made by sl_mem_aux_alloc and
    freed by sl_mem_aux_free. A zero id is no region. */
typedef struct sl_mem_aux {
    uint32_t id; /**< the region's id; 0 is none */
} sl_mem_aux;

/** Allocates up to `max_bytes` of dedicated hardware auxiliary RAM (leaving at least `reserve_bytes` free for the
    platform's own audio streaming) and zeroes it. Writes the allocated size in bytes to *out_size when non-NULL and
    returns a nonzero handle, or returns a zero handle (and sets *out_size to 0) on hosts without dedicated auxiliary
    RAM or when less than 64 KiB is available. Any thread. */
SL_API sl_mem_aux sl_mem_aux_alloc(uint32_t max_bytes, uint32_t reserve_bytes, uint32_t* out_size);
/** Frees a region allocated by sl_mem_aux_alloc. A zero handle does nothing. Any thread. */
SL_API void sl_mem_aux_free(sl_mem_aux region);
/** Reads `size` bytes starting at byte offset `offset` of `region` into `dst`, handling unaligned offsets and sizes.
    A zero handle, NULL dst or size 0 does nothing. Any thread. */
SL_API void sl_mem_aux_read(sl_mem_aux region, uint32_t offset, void* dst, uint32_t size);
/** Writes `size` bytes from `src` to byte offset `offset` of `region`, handling unaligned offsets and sizes. A zero
    handle, NULL src or size 0 does nothing. Any thread. */
SL_API void sl_mem_aux_write(sl_mem_aux region, uint32_t offset, const void* src, uint32_t size);
/** Zeroes `size` bytes starting at byte offset `offset` of `region`. A zero handle or size 0 does nothing. Any
    thread. */
SL_API void sl_mem_aux_zero(sl_mem_aux region, uint32_t offset, uint32_t size);

SL_EXTERN_C_END

#endif
