// SPDX-License-Identifier: GPL-3.0-or-later
/* Exact rational rates for the tick and retrace clocks. A tick's time is computed from its index, never
   accumulated, so no error builds up however long a session runs. Times are in nanoseconds. */
#ifndef SONAR_BASE_RATE_H
#define SONAR_BASE_RATE_H

#include <sonar/base/config.h>

SL_EXTERN_C_BEGIN

/* num/den events per second: 60/1, 60000/1001 (NTSC 59.94 Hz), 30000/1001, 50/1. Valid when both are nonzero. */
typedef struct sl_rate {
    uint32_t num;
    uint32_t den;
} sl_rate;

#define SL_NS_PER_SECOND UINT64_C(1000000000)

/* floor(a * b / c), exact through a 128-bit intermediate. Returns UINT64_MAX when the quotient does not fit in 64
   bits, and when c is zero. Any thread. */
SL_API uint64_t sl_muldiv_u64(uint64_t a, uint64_t b, uint64_t c);

/* Nonzero when num and den are both nonzero. Any thread. */
SL_API int sl_rate_is_valid(sl_rate rate);

/* The rate in lowest terms: 120/2 becomes 60/1. {0, d} becomes {0, 1}, {n, 0} becomes {1, 0} and {0, 0} stays.
   Any thread. */
SL_API sl_rate sl_rate_reduce(sl_rate rate);

/* Nonzero when the rates are the same number (60/1 equals 120/2). Exact, by cross-multiplication. Any thread. */
SL_API int sl_rate_equal(sl_rate a, sl_rate b);

/* -1, 0 or 1 as a is slower than, equal to or faster than b. Meaningful for valid rates only. Any thread. */
SL_API int sl_rate_compare(sl_rate a, sl_rate b);

/* num/den in Hz, for display and logging; 0.0 when den is zero. Never use it to schedule ticks. Any thread. */
SL_API double sl_rate_to_double(sl_rate rate);

/* The rate divided by a whole number, reduced: 60000/1001 divided by 3 is 20000/1001, a tick of three NTSC
   retraces. Returns {0, 0} when rate is invalid, divisor is zero or the result does not fit in 32 bits.
   Any thread. */
SL_API sl_rate sl_rate_divide(sl_rate rate, uint32_t divisor);

/* The time of event `index`, counting from 0 at time 0: floor(index * den * 10^9 / num) ns. Computed from the index
   alone, so it never drifts. Saturates at UINT64_MAX (after some 584 years). rate must be valid; an invalid rate
   asserts in debug builds and returns UINT64_MAX. Any thread. */
SL_API uint64_t sl_rate_time_ns(sl_rate rate, uint64_t index);

/* The index of the latest event at or before time_ns, which is the number of whole periods elapsed: the largest n
   with sl_rate_time_ns(rate, n) <= time_ns, computed as floor((time_ns * num + num - 1) / (den * 10^9)). So
   sl_rate_count_at_ns(rate, sl_rate_time_ns(rate, n)) == n for any rate up to 10^9 Hz, and event n is due once the
   count reaches n. Saturates at UINT64_MAX. rate must be valid; an invalid rate asserts in debug builds and returns
   0. Any thread. */
SL_API uint64_t sl_rate_count_at_ns(sl_rate rate, uint64_t time_ns);

/* One period, floor(den * 10^9 / num) ns, for sleep estimates and statistics. Successive event times differ from
   it by up to 1 ns; schedule with sl_rate_time_ns. rate must be valid; an invalid rate asserts in debug builds and
   returns UINT64_MAX. Any thread. */
SL_API uint64_t sl_rate_period_ns(sl_rate rate);

/* Converts a count of events at one rate to the whole number of events at another over the same time:
   floor(count * to / from). Converting 3 ticks at 20000/1001 to 60000/1001 gives 9 retraces. Saturates at
   UINT64_MAX. Both rates must be valid; an invalid one asserts in debug builds and returns 0. Any thread. */
SL_API uint64_t sl_rate_convert(uint64_t count, sl_rate from, sl_rate to);

SL_EXTERN_C_END

#endif
