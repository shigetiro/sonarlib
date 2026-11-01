/* The console's floating-point operations that host instructions do not reproduce, for game code built as a port
   (porting-model.md, Floating-point determinism). A port's intrinsics header maps the original compiler's
   intrinsics to these, so the matching build keeps the intrinsics and the port gets the console's bits. Valid C11
   and C++20. */
#ifndef SONAR_LEGACY_FP_H
#define SONAR_LEGACY_FP_H

#include <sonar/base/config.h>

#include <string.h>

SL_EXTERN_C_BEGIN

/* The estimate of 1 / sqrt(x) that the frsqrte instruction returns, from the hardware's table: about 12 bits.
   Zero gives an infinity of its sign, +infinity gives +0, a negative number or -infinity gives the default NaN, and
   a NaN is returned quiet. Denormals are estimated, not flushed. Any thread. */
SL_API double sl_fp_frsqrte(double x);

/* The estimate of 1 / x that the fres instruction returns, from the hardware's table: a single-precision value of
   about 12 bits. Zero gives an infinity of its sign, an infinity gives a zero of its sign, a NaN is returned
   quiet, a magnitude below 2^-128 gives the largest single of its sign, and one of 2^126 or more gives a zero of
   its sign. Any thread. */
SL_API double sl_fp_fres(double x);

/* |x| as the fabs instruction computes it: the sign bit cleared, NaNs included. Any thread. */
static inline double sl_fp_fabs(double x) {
    unsigned long long bits;
    memcpy(&bits, &x, sizeof bits);
    bits &= ~(1ull << 63);
    memcpy(&x, &bits, sizeof x);
    return x;
}

SL_EXTERN_C_END

#endif
