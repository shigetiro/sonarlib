/* The console's floating-point operations that host instructions do not reproduce, for game code built as a port
   (porting-model.md, Floating-point determinism). A port's intrinsics header maps the original compiler's
   intrinsics to these, so the matching build keeps the intrinsics and the port gets the console's bits. Valid C11
   and C++20. */
#ifndef SONAR_LEGACY_FP_H
#define SONAR_LEGACY_FP_H

#include <sonar/base/config.h>

#include <stdint.h>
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

/* The single-precision arithmetic of the fadds, fsubs, fmuls, fdivs, fmadds, fmsubs, fnmadds and fnmsubs
   instructions, which the paired-single instructions apply to each lane. Operands are register values: doubles,
   which may carry more than a single's precision, such as an estimate from sl_fp_frsqrte. The arguments are in the
   assembly's order, so the fused forms compute a * c + b. As the hardware does, a multiply first rounds c to a
   25-bit significand, and each result is rounded once to single precision: for single operands, a fused result is
   fmaf's. A NaN result is the first NaN operand quieted, in the order a, b, c, or else the default NaN; the negated
   forms leave a NaN's sign. Round to nearest, with FPSCR's non-IEEE bit clear. Any thread. */
SL_API float sl_fp_adds(double a, double b);
SL_API float sl_fp_subs(double a, double b);
SL_API float sl_fp_muls(double a, double c);
SL_API float sl_fp_divs(double a, double b);
SL_API float sl_fp_madds(double a, double c, double b);  /* a * c + b */
SL_API float sl_fp_msubs(double a, double c, double b);  /* a * c - b */
SL_API float sl_fp_nmadds(double a, double c, double b); /* -(a * c + b) */
SL_API float sl_fp_nmsubs(double a, double c, double b); /* -(a * c - b) */

/* A single in memory as lfs and psq_l load it into a register: exactly, signaling NaNs kept. Any thread. */
static inline double sl_fp_load_single(uint32_t bits) {
    const uint64_t x = bits;
    const uint64_t exponent = (x >> 23) & 0xff;
    uint64_t fraction = x & 0x007fffff;
    uint64_t result;
    if (exponent == 0 && fraction != 0) {
        /* A denormal single is a normal double. */
        uint64_t e = 1023 - 126;
        do {
            fraction <<= 1;
            e -= 1;
        } while ((fraction & 0x00800000) == 0);
        result = ((x & 0x80000000u) << 32) | (e << 52) | ((fraction & 0x007fffff) << 29);
    } else {
        /* A normal number extends its exponent from the top bit; zero, an infinity or a NaN keeps it. */
        const uint64_t y = (exponent > 0 && exponent < 255) ? !(exponent >> 7) : exponent >> 7;
        result = ((x & 0xc0000000u) << 32) | (y << 61) | (y << 60) | (y << 59) | ((x & 0x3fffffff) << 29);
    }
    double d;
    memcpy(&d, &result, sizeof d);
    return d;
}

/* A register as psq_st stores it as a single: the bits truncated, not rounded, and a value below the singles'
   normal range stored as a zero of its sign. Any thread. */
static inline uint32_t sl_fp_store_single_ftz(double x) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    const uint32_t exponent = (uint32_t)((bits >> 52) & 0x7ff);
    if (exponent > 896 || (bits & ~(1ull << 63)) == 0)
        return (uint32_t)(((bits >> 32) & 0xc0000000u) | ((bits >> 29) & 0x3fffffffu));
    return (uint32_t)((bits >> 32) & 0x80000000u);
}

/* A register as stfs stores it: the bits truncated, not rounded, and a value in the singles' denormal range stored
   as a denormal. Any thread. */
static inline uint32_t sl_fp_store_single(double x) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    const uint32_t exponent = (uint32_t)((bits >> 52) & 0x7ff);
    if (exponent <= 896 && exponent >= 874 && (bits & ~(1ull << 63)) != 0) {
        uint32_t t = (uint32_t)(0x80000000u | ((bits & 0x000fffffffffffffull) >> 21));
        t >>= 905 - exponent;
        return t | (uint32_t)((bits >> 32) & 0x80000000u);
    }
    /* Below the denormals the hardware's result is undefined; this is what it was measured to store. */
    return (uint32_t)(((bits >> 32) & 0xc0000000u) | ((bits >> 29) & 0x3fffffffu));
}

SL_EXTERN_C_END

#endif
