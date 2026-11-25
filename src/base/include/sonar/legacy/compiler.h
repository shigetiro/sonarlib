// SPDX-License-Identifier: GPL-3.0-or-later
/* CodeWarrior's extensions and intrinsics on GCC and Clang, for game code built as a port. sonar::legacy includes
   this header before each of a port's game units, so the game's code keeps the console compiler's spellings and the
   matching build keeps its own meaning for them.

   - __declspec(section "...") is dropped, since the host places the data; __declspec(weak) is the host's weak; any
     other __declspec is a compile error that names it.
   - __fabs, __frsqrte and __fres give the console's bits through sonar/legacy/fp.h.
   - The integer intrinsics give the console's results: __abs(INT_MIN) is INT_MIN and __cntlzw(0) is 32.
   - __lhbrx keeps what the code that uses it means, a swap of a value's bytes. Code that uses it to read data in the
     console's byte order needs a portability edit to the game's code instead.
   - __dcbt, a cache hint, does nothing; __sync is a full fence.

   __MWERKS__ is not defined, so code that tests it takes its other branch. Valid C11 and C++20. */
#ifndef SONAR_LEGACY_COMPILER_H
#define SONAR_LEGACY_COMPILER_H

#if !defined(__GNUC__) && !defined(__clang__)
#error "sonar/legacy/compiler.h supports GCC and Clang only"
#endif

#include <sonar/legacy/fp.h>

#include <string.h>

/* |x| in two's complement: INT_MIN gives INT_MIN. */
static inline int sl_cw_abs(int x) {
    const unsigned int u = (unsigned int)x;
    return (int)(x < 0 ? 0u - u : u);
}

/* The number of leading zero bits of x, 0 to 32. */
static inline int sl_cw_cntlzw(unsigned int x) { return x == 0 ? 32 : __builtin_clz(x); }

/* The 16 bits at (const char *)base + offset, any alignment, their bytes reversed from the host's order,
   zero-extended. */
static inline int sl_cw_lhbrx(const void* base, int offset) {
    unsigned short value;
    memcpy(&value, (const char*)base + offset, sizeof value);
    return __builtin_bswap16(value);
}

#define __declspec(spec) SL_CW_DECLSPEC_##spec)
#define SL_CW_DECLSPEC_section SL_CW_IGNORE(
#define SL_CW_DECLSPEC_weak __attribute__((weak)) SL_CW_IGNORE(
#define SL_CW_IGNORE(...)

#define __abs(x) sl_cw_abs(x)
#define __fabs(x) sl_fp_fabs(x)
#define __fabsf(x) __builtin_fabsf(x)
#define __frsqrte(x) sl_fp_frsqrte(x)
#define __fres(x) ((float)sl_fp_fres(x))
#define __cntlzw(x) sl_cw_cntlzw(x)
#define __lhbrx(base, offset) sl_cw_lhbrx((base), (offset))
#define __memcpy(d, s, n) __builtin_memcpy((d), (s), (n))
#define __dcbt(base, offset) ((void)(base), (void)(offset))
#define __sync() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define __alloca(n) __builtin_alloca(n)

#endif
