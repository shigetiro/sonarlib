/* Arenas (platform.md, Memory): the large blocks the game's own heap code runs inside, standing in for the
   console's main memory, ARAM and the Wii's MEM1 and MEM2, with the heaps carved from them, their guards and
   use, and a directory a state dump reads to find them. Independent of sl_init; any thread. */
#ifndef SONAR_MEM_H
#define SONAR_MEM_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

typedef struct sl_mem_arena {
    uint32_t id;
} sl_mem_arena;
typedef struct sl_mem_heap {
    uint32_t id;
} sl_mem_heap;

typedef enum sl_mem_arena_kind {
    SL_MEM_ARENA_OTHER = 0,
    SL_MEM_ARENA_MAIN = 1, /* GameCube main memory */
    SL_MEM_ARENA_ARAM = 2, /* GameCube audio memory; kits keep ARAM addresses as offsets into it */
    SL_MEM_ARENA_MEM1 = 3, /* Wii */
    SL_MEM_ARENA_MEM2 = 4  /* Wii */
} sl_mem_arena_kind;

typedef struct sl_mem_arena_desc {
    size_t size; /* required: the bytes the game's heaps are carved from, already scaled */
    sl_mem_arena_kind kind;
    /* Guard bytes before and after the usable range, filled with a pattern that sl_mem_arena_check verifies; 0
       means none. Rounded up to 64. */
    size_t guard_size;
    /* Nonzero fills the arena with a pattern at creation and freed blocks reported through
       sl_mem_arena_note_free, so reads of memory nobody wrote show up. A debug option. */
    int32_t fill;
    const char* name; /* copied */
} sl_mem_arena_desc;

typedef struct sl_mem_arena_info {
    void* base; /* first usable byte, 64-byte aligned */
    size_t size;
    sl_mem_arena_kind kind;
    size_t guard_size;
    uint32_t heap_count;
    const char* name;
} sl_mem_arena_info;

/* The one large block the game's own heap code runs inside (platform.md, Memory). Arenas are listed in
   sl_mem_arena_directory, so a state dump finds them. Any thread. */
SL_API sl_mem_arena sl_mem_arena_create(const sl_mem_arena_desc* desc);
/* Frees the arena; its heaps go with it. Any thread. */
SL_API void sl_mem_arena_destroy(sl_mem_arena arena);
SL_API sl_result sl_mem_arena_get_info(sl_mem_arena arena, sl_mem_arena_info* info);
/* The arena containing `ptr`, or the zero handle. Any thread. */
SL_API sl_mem_arena sl_mem_arena_find(const void* ptr);

/* Fills [ptr, ptr + size) with the freed-memory pattern when the arena was created with fill. A heap manager's
   free calls it. Any thread. */
SL_API void sl_mem_arena_note_free(sl_mem_arena arena, void* ptr, size_t size);

/* Verifies the arena's guards and its heaps' guards. Returns SL_OK, or SL_ERROR_IO when a guard was overwritten,
   logging the first damaged byte and what owns it. Any thread. */
SL_API sl_result sl_mem_arena_check(sl_mem_arena arena);

typedef struct sl_mem_heap_desc {
    void* base;           /* required: inside the arena */
    size_t size;          /* required: as scaled */
    size_t original_size; /* the size the console game asked for; 0 means size */
    /* Guard bytes sonarlib owns right after the heap, inside the arena; 0 means none. */
    size_t guard_size;
    const char* name; /* copied */
} sl_mem_heap_desc;

typedef struct sl_mem_heap_stats {
    void* base;
    size_t size;
    size_t original_size;
    size_t used;       /* as last reported */
    size_t high_water; /* the most ever reported */
    const char* name;
} sl_mem_heap_stats;

/* Records a heap the game carved from an arena, so its use, high-water mark and guards can be reported. Fails
   (zero handle) when the heap and its guard do not fit in the arena. Any thread. */
SL_API sl_mem_heap sl_mem_heap_register(sl_mem_arena arena, const sl_mem_heap_desc* desc);
SL_API void sl_mem_heap_unregister(sl_mem_heap heap);
/* Reports the bytes the heap has in use; the high-water mark follows. Called by a kit's heap hooks. Any thread. */
SL_API void sl_mem_heap_note_used(sl_mem_heap heap, size_t used);
SL_API sl_result sl_mem_heap_get_stats(sl_mem_heap heap, sl_mem_heap_stats* stats);
/* Writes the out-of-memory message naming the heap, its size and high-water mark, and the request, for the heap
   manager's own error handler. Returns the length snprintf would. Any thread. */
SL_API int sl_mem_heap_describe_failure(sl_mem_heap heap, size_t request, char* out, size_t out_size);

/* A heap's size scaled by num/den, rounded up to 32 bytes: the Portability edit that grows a heap for 64-bit
   pointers. Saturates at SIZE_MAX. den 0 means 1. Any thread. */
SL_API size_t sl_mem_scale_size(size_t size, uint32_t num, uint32_t den);

typedef struct sl_mem_range {
    const void* begin;
    const void* end;
} sl_mem_range;
/* The read-only and initialized data of the image holding sonarlib: the executable, which a statically linked
   game shares, or the shared library sonarlib is linked into. Neither its code nor its zero-initialized data.
   Writes the first max ranges, in address order, to out (out may be NULL when max is 0) and returns how many
   the image has; 0 where the host gives no way to read them (only ELF hosts do so far). Any thread. */
SL_API uint32_t sl_mem_image_data(sl_mem_range* out, uint32_t max);
/* The zero-initialized data of the image holding sonarlib, as sl_mem_image_data gives its initialized data:
   in address order, the first max ranges written to out and the count returned; 0 where the host gives no
   way to read them. On ELF, each non-executable loaded segment's part past its file size. Any thread. */
SL_API uint32_t sl_mem_image_zero_data(sl_mem_range* out, uint32_t max);

/* Where state dumps (decisions.md D31) find the game's arenas: a tool looks this symbol up in the build's symbol
   table and reads the table it points to. Changed only under the arenas' lock. */
#define SL_MEM_DIRECTORY_MAGIC 0x534c4152u /* "SLAR" */
#define SL_MEM_DIRECTORY_MAX 8

typedef struct sl_mem_directory_entry {
    void* base;
    uint64_t size;
    uint32_t kind; /* sl_mem_arena_kind */
    uint32_t id;   /* the sl_mem_arena handle, 0 for an empty entry */
    char name[32];
} sl_mem_directory_entry;

typedef struct sl_mem_directory {
    uint32_t magic;
    uint32_t version; /* 1 */
    uint32_t count;   /* entries in use, at the front */
    uint32_t reserved;
    sl_mem_directory_entry entries[SL_MEM_DIRECTORY_MAX];
} sl_mem_directory;

SL_API extern sl_mem_directory sl_mem_arena_directory;

SL_EXTERN_C_END

#endif
