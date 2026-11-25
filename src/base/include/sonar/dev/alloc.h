// SPDX-License-Identifier: GPL-3.0-or-later
/* The allocation counters, for the budgets' "zero heap allocations per presented frame" and the tests, outside the
   stable API. Not installed. */
#ifndef SONAR_DEV_ALLOC_H
#define SONAR_DEV_ALLOC_H

#include <sonar/alloc.h>

SL_EXTERN_C_BEGIN

/* Counters since process start or the last reset. Thread-local counters see only the calling thread. */
typedef struct sl_alloc_stats {
    uint64_t allocations;
    uint64_t frees;
    uint64_t bytes_live;
    uint64_t bytes_peak;
} sl_alloc_stats;

/* Process-wide counters. Any thread. */
SL_DEV_API sl_alloc_stats sl_mem_stats(void);
/* The calling thread's allocation count since its last sl_mem_thread_reset. Any thread. */
SL_DEV_API uint64_t sl_mem_thread_allocations(void);
SL_DEV_API void sl_mem_thread_reset(void);

SL_EXTERN_C_END

#endif
