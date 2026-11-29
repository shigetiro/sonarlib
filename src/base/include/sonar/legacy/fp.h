// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The console's floating-point operations that host instructions do not reproduce, for game code built as a port.
   sonar/legacy/compiler.h maps the original compiler's intrinsics to these, so the matching build keeps the
   intrinsics and the port gets the console's bits, and a port's C fallbacks of assembly call them. Valid C11 and
   C++20. */
#ifndef SONAR_LEGACY_FP_H
#define SONAR_LEGACY_FP_H

#include <sonar/config.h>

#include <stdint.h>
#include <string.h>

SL_EXTERN_C_BEGIN

/** The estimate of 1 / sqrt(x) that the frsqrte instruction returns, from the hardware's table: about 12 bits.
    Zero gives an infinity of its sign, +infinity gives +0, a negative number or -infinity gives the default NaN, and
    a NaN is returned quiet. Denormals are estimated, not flushed. Any thread. */
SL_API double sl_fp_frsqrte(double x);

/** The estimate of 1 / x that the fres instruction returns, from the hardware's table: a single-precision value of
    about 12 bits. Zero gives an infinity of its sign, an infinity gives a zero of its sign, a NaN is returned
    quiet, a magnitude below 2^-128 gives the largest single of its sign, and one of 2^126 or more gives a zero of
    its sign. Any thread. */
SL_API double sl_fp_fres(double x);

/** |x| as the fabs instruction computes it: the sign bit cleared, NaNs included. Any thread. */
static inline double sl_fp_fabs(double x) {
    unsigned long long bits;
    memcpy(&bits, &x, sizeof bits);
    bits &= ~(1ull << 63);
    memcpy(&x, &bits, sizeof x);
    return x;
}

/** @name Single-precision arithmetic */
/** @{ */
/** The single-precision arithmetic of the fadds, fsubs, fmuls, fdivs, fmadds, fmsubs, fnmadds and fnmsubs
    instructions, which the paired-single instructions apply to each lane. Operands are register values: doubles,
    which may carry more than a single's precision, such as an estimate from sl_fp_frsqrte. The arguments are in the
    assembly's order: madds computes a * c + b, msubs a * c - b, nmadds -(a * c + b) and nmsubs -(a * c - b). As
    the hardware does, a multiply first rounds c to a 25-bit significand, and each result is rounded once to single
    precision: for single operands, a fused result is fmaf's. A NaN result is the first NaN operand quieted, in the
    order a, b, c, or else the default NaN; the negated forms leave a NaN's sign. A multiply takes c after its 25-bit
    rounding, as Dolphin does, a NaN too: its payload is rounded, and a NaN whose fraction bits 27 to 51 are all set
    becomes a zero. Round to nearest, with FPSCR's non-IEEE bit clear. Any thread. */
SL_API float sl_fp_adds(double a, double b);
SL_API float sl_fp_subs(double a, double b);
SL_API float sl_fp_muls(double a, double c);
SL_API float sl_fp_divs(double a, double b);
SL_API float sl_fp_madds(double a, double c, double b);
SL_API float sl_fp_msubs(double a, double c, double b);
SL_API float sl_fp_nmadds(double a, double c, double b);
SL_API float sl_fp_nmsubs(double a, double c, double b);
/** @} */

/** @name Double fused arithmetic */
/** @{ */
/** The double fused forms of the fmadd, fmsub, fnmadd and fnmsub instructions, in the assembly's order: a * c + b
    rounded once to double, as fma computes it, with c not rounded first; madd computes a * c + b, msub a * c - b,
    nmadd -(a * c + b) and nmsub -(a * c - b). A NaN result is chosen as the single forms choose it: the first NaN
    operand quieted, in the order a, b, c, or else the default NaN, and the negated forms leave a NaN's sign. Round
    to nearest. Any thread. */
SL_API double sl_fp_madd(double a, double c, double b);
SL_API double sl_fp_msub(double a, double c, double b);
SL_API double sl_fp_nmadd(double a, double c, double b);
SL_API double sl_fp_nmsub(double a, double c, double b);
/** @} */

/** A single in memory as lfs and psq_l load it into a register: exactly, signaling NaNs kept. Any thread. */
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

/** A register as psq_st stores it as a single: the bits truncated, not rounded, and a value below the singles'
    normal range stored as a zero of its sign. Any thread. */
static inline uint32_t sl_fp_store_single_ftz(double x) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    const uint32_t exponent = (uint32_t)((bits >> 52) & 0x7ff);
    if (exponent > 896 || (bits & ~(1ull << 63)) == 0)
        return (uint32_t)(((bits >> 32) & 0xc0000000u) | ((bits >> 29) & 0x3fffffffu));
    return (uint32_t)((bits >> 32) & 0x80000000u);
}

/** A register as stfs stores it: the bits truncated, not rounded, and a value in the singles' denormal range stored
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

/** The body of sl_fp_fctiw (`nearest` nonzero, rounding to nearest even) and sl_fp_fctiwz (`nearest` zero,
    rounding toward zero); not for callers. Any thread. */
static inline double sl_fp_detail_fcti(double x, int nearest) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    uint32_t value;
    if (x != x || x < -2147483648.0) {
        value = 0x80000000u;
    } else if (x > 2147483647.0) {
        value = 0x7fffffffu;
    } else {
        /* In range, so the conversion truncates exactly, and x less its integer part is exact. */
        int64_t i = (int64_t)x;
        if (nearest) {
            const double rest = x - (double)i;
            if (rest > 0.5 || (rest == 0.5 && (i & 1) != 0))
                i += 1;
            else if (rest < -0.5 || (rest == -0.5 && (i & 1) != 0))
                i -= 1;
        }
        value = (uint32_t)i;
    }
    uint64_t image = 0xfff8000000000000ull | value;
    if (value == 0 && (bits >> 63) != 0)
        image |= 0x0000000100000000ull;
    double d;
    memcpy(&d, &image, sizeof d);
    return d;
}

/** @name Conversion to integer */
/** @{ */
/** fctiw and fctiwz: x converted to a 32-bit integer, rounded to nearest even (the console's default FPSCR[RN]) or
    toward zero, and saturated as the hardware does: a NaN or a value below INT32_MIN gives 0x80000000, a value above
    INT32_MAX 0x7FFFFFFF. The result is the register the instruction writes, the integer in its low word and
    0xFFF80000 in its high word, as a double, so a fallback keeps it in the register it names. Where the integer is 0
    and x's sign is set, as for -0.0, the high word is 0xFFF80001, as Dolphin's hardware tests found. The host's
    rounding mode is not used. Any thread. */
static inline double sl_fp_fctiw(double x) { return sl_fp_detail_fcti(x, 1); }

static inline double sl_fp_fctiwz(double x) { return sl_fp_detail_fcti(x, 0); }

/** The integer fctiwz gives for x: x rounded toward zero, a NaN or a value below INT32_MIN INT32_MIN, a value above
    INT32_MAX INT32_MAX. CodeWarrior converted a float to a signed integer of 32 bits or fewer, or to an unsigned one
    of 8 or 16 bits, by fctiwz and kept the integer's low bits, so `(type)sl_fp_fctiwz_i32(x)` gives the console's
    value for every x, where the host's conversion is undefined out of the type's range. Any thread. */
static inline int32_t sl_fp_fctiwz_i32(double x) {
    if (x != x || x <= -2147483648.0)
        return INT32_MIN;
    if (x >= 2147483647.0)
        return INT32_MAX;
    return (int32_t)x;
}
/** @} */

/** stfiwx: the low word of a register's image stored at p, as a uint32_t in the host's byte order. After fctiw or
    fctiwz, the integer. Any thread. */
static inline void sl_fp_stfiwx(void* p, double image) {
    uint64_t bits;
    memcpy(&bits, &image, sizeof bits);
    const uint32_t low = (uint32_t)bits;
    memcpy(p, &low, sizeof low);
}

/** lfd of a doubleword that a fallback holds as two words, the high one first as the console's memory has it: the
    double whose bits are hi:lo. MusyX converts an integer to a double so, storing 0x43300000 and the integer with its
    sign bit flipped to the stack, loading them as one and subtracting 2^52 + 2^31, the same words with 0x80000000.
    Any thread. */
static inline double sl_fp_from_words(uint32_t hi, uint32_t lo) {
    const uint64_t bits = (uint64_t)hi << 32 | lo;
    double d;
    memcpy(&d, &bits, sizeof d);
    return d;
}

SL_EXTERN_C_END

#endif
