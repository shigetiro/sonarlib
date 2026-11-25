// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Allocators. Every library allocation goes through the allocator installed at sl_init, and is counted, so the
   performance budgets can check "zero heap allocations per presented frame". */
#ifndef SONAR_ALLOC_H
#define SONAR_ALLOC_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** A game-supplied allocator. alloc returns memory aligned to `align` (a power of two), or NULL. free receives the
    size and alignment the block was allocated with. The library calls both from any thread, from several at once. */
typedef struct sl_allocator {
    /** Returns `size` bytes aligned to `align`, a power of two at least alignof(max_align_t), or NULL. */
    void* (*alloc)(void* user, size_t size, size_t align);
    /** Frees a block alloc returned, given the size and alignment alloc was. */
    void (*free)(void* user, void* ptr, size_t size, size_t align);
    void* user; /**< passed to alloc and free as their first argument */
} sl_allocator;

/** The host allocator (aligned malloc), which the library uses when sl_init_desc.allocator is NULL. It never calls
    the global operator new, which a port may replace. Never NULL, and valid for the life of the process. Any
    thread. */
SL_API const sl_allocator* sl_allocator_system(void);

/** Allocates through the installed allocator. `align` is 0 or a power of two; one below the platform's
    alignof(max_align_t), 0 included, is raised to it. Returns NULL when the allocator does. Any thread. */
SL_API void* sl_mem_alloc(size_t size, size_t align);
/** Frees a block from sl_mem_alloc with the same size and align. NULL is ignored. Any thread. */
SL_API void sl_mem_free(void* ptr, size_t size, size_t align);

/** @name Host scopes */
/** @{ */
/** Opens (begin) or closes (end) a host scope on the calling thread. A port may replace the global operator new
    with its game's, which then serves every C++ library in the process too, such as a GPU driver's shader compiler.
    sonarlib opens a scope on the calling thread around calls that may reach such platform code, every call into the
    render module among them, and a port's operator new sends what a thread asks for inside one to the host's
    allocator. A port's glue may open one around platform code it calls itself. Scopes nest; an end without a begin
    does nothing. Thread-local; any thread. */
SL_API void sl_mem_host_scope_begin(void);
SL_API void sl_mem_host_scope_end(void);
/** @} */
/** Nonzero while the calling thread is inside a host scope. Any thread. */
SL_API int sl_mem_is_in_host_scope(void);

SL_EXTERN_C_END

#endif
