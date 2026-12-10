// SPDX-License-Identifier: GPL-3.0-or-later
/* Installing the allocator, which sl_init does from sl_init_desc.allocator, and the tests do to count or fail
   allocations. Internal: not installed. */
#ifndef SONAR_BASE_ALLOC_H
#define SONAR_BASE_ALLOC_H

#include <sonar/alloc.h>

SL_EXTERN_C_BEGIN

/* Installs the allocator every later sl_mem_alloc uses; NULL restores the system allocator. Call before any
   library object exists (sl_init does). Main thread. */
void sl_mem_set_allocator(const sl_allocator* allocator);

/* Approximate free heap bytes on memory-constrained platforms (e.g. Dreamcast KOS), or 0 when unbounded or unknown.
   Any thread. */
size_t sl_mem_platform_free_bytes(void);

SL_EXTERN_C_END

#endif
