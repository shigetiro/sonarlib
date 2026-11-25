// SPDX-License-Identifier: GPL-3.0-or-later
/* The exact multiply-divide under the rates and the clocks. Internal: not installed. */
#ifndef SONAR_BASE_RATE_H
#define SONAR_BASE_RATE_H

#include <sonar/rate.h>

SL_EXTERN_C_BEGIN

/* floor(a * b / c), exact through a 128-bit intermediate. Returns UINT64_MAX when the quotient does not fit in 64
   bits, and when c is zero. Any thread. */
SL_API uint64_t sl_muldiv_u64(uint64_t a, uint64_t b, uint64_t c);

SL_EXTERN_C_END

#endif
