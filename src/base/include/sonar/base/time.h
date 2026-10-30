/* The host's monotonic clock. Core code reads time through its time source (core os), which deterministic mode
   replaces with virtual time (decisions.md D29); only that source and the presenter read the host clock. */
#ifndef SONAR_BASE_TIME_H
#define SONAR_BASE_TIME_H

#include <sonar/base/config.h>

SL_EXTERN_C_BEGIN

/* Nanoseconds on the host's monotonic clock, from an unspecified start. Never goes backward. Any thread. */
SL_API uint64_t sl_time_now_ns(void);

SL_EXTERN_C_END

#endif
