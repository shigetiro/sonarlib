/* Allocators. Every library allocation goes through the allocator installed at sl_init, and is counted, so the
   performance budgets can check "zero heap allocations per presented frame" (validation.md). */
#ifndef SONAR_BASE_ALLOC_H
#define SONAR_BASE_ALLOC_H

#include <sonar/base/config.h>

SL_EXTERN_C_BEGIN

/* A game-supplied allocator. alloc returns memory aligned to `align` (a power of two), or NULL. free receives the
   size and alignment the block was allocated with. */
typedef struct sl_allocator {
    void* (*alloc)(void* user, size_t size, size_t align);
    void (*free)(void* user, void* ptr, size_t size, size_t align);
    void* user;
} sl_allocator;

/* Counters since process start or the last reset. Thread-local counters see only the calling thread. */
typedef struct sl_alloc_stats {
    uint64_t allocations;
    uint64_t frees;
    uint64_t bytes_live;
    uint64_t bytes_peak;
} sl_alloc_stats;

/* The host allocator (aligned malloc). Any thread. */
SL_API const sl_allocator* sl_allocator_system(void);

/* Installs the allocator every later sl_mem_alloc uses; NULL restores the system allocator. Call before any
   library object exists (sl_init does). Main thread. */
SL_API void sl_mem_set_allocator(const sl_allocator* allocator);

/* Allocates through the installed allocator. align 0 means the platform's max_align_t. Any thread. */
SL_API void* sl_mem_alloc(size_t size, size_t align);
/* Frees a block from sl_mem_alloc with the same size and align. NULL is ignored. Any thread. */
SL_API void sl_mem_free(void* ptr, size_t size, size_t align);

/* Process-wide counters. Any thread. */
SL_API sl_alloc_stats sl_mem_stats(void);
/* The calling thread's allocation count since its last sl_mem_thread_reset. Any thread. */
SL_API uint64_t sl_mem_thread_allocations(void);
SL_API void sl_mem_thread_reset(void);

/* Host scopes (porting-model.md, Statically linked modules). A port may replace the global operator new with its
   game's, which then serves every C++ library in the process too, such as a GPU driver's shader compiler. sonarlib
   opens a scope on the calling thread around calls that may reach such platform code, every call into the render
   module among them, and a port's operator new sends what a thread asks for inside one to the host's allocator. A
   port's glue may open one around platform code it calls itself. Scopes nest; an end without a begin does nothing.
   Thread-local; any thread. */
SL_API void sl_mem_host_scope_begin(void);
SL_API void sl_mem_host_scope_end(void);
/* Nonzero while the calling thread is inside a host scope. Any thread. */
SL_API int sl_mem_host_scope(void);

SL_EXTERN_C_END

#endif
