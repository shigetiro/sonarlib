// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The host's monotonic clock, and sleeps that wait on it. Core code reads time through its time source
   (sl_os_desc.time_fn in sonar/os.h), which deterministic mode replaces with virtual time; only that source, the
   presenter and performance counters read the host clock. */
#ifndef SONAR_TIME_H
#define SONAR_TIME_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** Nanoseconds on the host's monotonic clock (CLOCK_MONOTONIC on Linux), from an unspecified start. Never goes
    backward. Any thread. */
SL_API uint64_t sl_time_now_ns(void);

/** Blocks until sl_time_now_ns() >= deadline_ns: the frame limiter's wait. On Linux it sleeps to the deadline
    itself, with clock_nanosleep on CLOCK_MONOTONIC, and does not spin: at its thread's first wait it sets the
    thread's timer slack to 1 ns, which the thread keeps, so an idle host wakes it a few microseconds after the
    deadline. Elsewhere, and on a Linux thread whose slack cannot be set, it sleeps most of the way with the OS's
    high-resolution sleep (nanosleep on POSIX, a high-resolution waitable timer on Windows, else Sleep), then spins
    the last stretch, a fraction of a millisecond with a high-resolution sleep. It never returns early. Returns at
    once for a deadline already past. Any thread. */
SL_API void sl_time_sleep_until_ns(uint64_t deadline_ns);

/** Sleeps about ns with the OS's high-resolution sleep, with no spin, so it may return early or late: for a thread
    that polls. On Windows without a high-resolution timer (before Windows 10 1803) it sleeps whole milliseconds, a
    shorter sleep only yielding. Returns at once for 0. Any thread. */
SL_API void sl_time_sleep_ns(uint64_t ns);

SL_EXTERN_C_END

#endif
