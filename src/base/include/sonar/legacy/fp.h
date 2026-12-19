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

/** @name Inline forms */
/** @{ */
/** The single-precision and double fused arithmetic above, inline where the compiler is GCC or Clang and does a
    double's arithmetic in double without fast-math (`__FLT_EVAL_METHOD__` 0, so not x87): the common case in a few
    instructions and the rare ones through the library's functions, so every result is theirs, bit for bit. The rare
    ones are a NaN result, a denormal multiplier and a fused result that lands on a single's rounding tie. The names
    are macros there: a name in parentheses, `(sl_fp_madds)(a, c, b)` or `&sl_fp_madds`, reaches the library's
    function, and defining `SONAR_LEGACY_FP_NO_INLINE` before the header turns the inline forms off. A fused form is
    one `fma`, a single instruction on a host built with fused multiply-add (x86-64-v3, ARM64) and a call into the C
    library's `fma` on others, which costs fewer cycles there than testing for an exact product and adding. */
#if (defined(_arch_dreamcast) || defined(__DREAMCAST__) || defined(__PSP__) || defined(_EE)) &&                        \
    !defined(SONAR_LEGACY_FP_EXACT) && !defined(SONAR_LEGACY_FP_NO_INLINE)
/* Single-precision-FPU consoles (Dreamcast SH-4 -m4-single, PSP Allegrex, PS2 EE): avoid 64-bit double mode switches
   and libm fma() tie checks on single-precision arithmetic; hardware single-precision MAC/add/mul runs ~50x faster. */
#define SONAR_LEGACY_FP_FAST_SINGLE 1
#endif

#if defined(SONAR_LEGACY_FP_FAST_SINGLE)
static inline double sl_fp_detail_fast_rsqrt(double x) {
    float fx = (float)x;
#if defined(__SH4__)
    if (fx > 0.0f) {
        __asm__("fsrra %0" : "+f"(fx));
        return (double)fx;
    }
#endif
    return (double)(1.0f / __builtin_sqrtf(fx));
}
#define sl_fp_frsqrte(x) sl_fp_detail_fast_rsqrt((x))
#define sl_fp_fres(x) ((double)(1.0f / (float)(x)))
#define sl_fp_adds(a, b) ((float)(a) + (float)(b))
#define sl_fp_subs(a, b) ((float)(a) - (float)(b))
#define sl_fp_muls(a, c) ((float)(a) * (float)(c))
#define sl_fp_divs(a, b) ((float)(a) / (float)(b))
#define sl_fp_madds(a, c, b) ((float)(a) * (float)(c) + (float)(b))
#define sl_fp_msubs(a, c, b) ((float)(a) * (float)(c) - (float)(b))
#define sl_fp_nmadds(a, c, b) (-((float)(a) * (float)(c) + (float)(b)))
#define sl_fp_nmsubs(a, c, b) (-((float)(a) * (float)(c) - (float)(b)))
#define sl_fp_madd(a, c, b) ((double)(a) * (double)(c) + (double)(b))
#define sl_fp_msub(a, c, b) ((double)(a) * (double)(c) - (double)(b))
#define sl_fp_nmadd(a, c, b) (-((double)(a) * (double)(c) + (double)(b)))
#define sl_fp_nmsub(a, c, b) (-((double)(a) * (double)(c) - (double)(b)))
#elif (defined(__GNUC__) || defined(__clang__)) && !defined(__FAST_MATH__) && defined(__FLT_EVAL_METHOD__) &&          \
    __FLT_EVAL_METHOD__ == 0 && !defined(SONAR_LEGACY_FP_NO_INLINE)
#define SONAR_LEGACY_FP_INLINE 1

static inline uint64_t sl_fp_detail_bits(double x) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    return bits;
}

static inline double sl_fp_detail_double(uint64_t bits) {
    double x;
    memcpy(&x, &bits, sizeof x);
    return x;
}

/* c rounded to a 25-bit significand, half up, into *out; 0 for a denormal c, which the library's functions round. */
static inline int sl_fp_detail_round_25(double c, double* out) {
    const uint64_t bits = sl_fp_detail_bits(c);
    if ((bits & 0x7fffffffffffffffull) - 1u < 0x000fffffffffffffull)
        return 0;
    *out = sl_fp_detail_double((bits & 0xfffffffff8000000ull) + (bits & 0x0000000008000000ull));
    return 1;
}

/* a * c + b in one double fma, with c rounded to 25 bits, into *r; 0 when the library's function decides: a denormal
   c, a NaN result, or a result whose bits below a single's significand are a tie. When hardware FMA is not enabled,
   a * c_round is exact in double whenever a has at most 28 significand bits (every single has 24) and the product
   cannot overflow or underflow, avoiding a slow libm fma() + feclearexcept() call with bit-identical results. */
static inline int sl_fp_detail_fused_single(double a, double c, double b, double* r) {
    double c_round = 0.0;
    if (!sl_fp_detail_round_25(c, &c_round))
        return 0;
#if defined(__FMA__) || defined(__aarch64__)
    *r = __builtin_fma(a, c_round, b);
#else
    const uint64_t ba = sl_fp_detail_bits(a);
    const uint64_t bc = sl_fp_detail_bits(c_round);
    const uint64_t ea = (ba >> 52) & 0x7ffu;
    const uint64_t ec = (bc >> 52) & 0x7ffu;
    if (__builtin_expect(((ba & 0x01ffffffull) == 0 && (ea - 512u < 1023u) && (ec - 512u < 1023u)) ||
                             (((ba << 1) == 0) && ec < 2047u) || (((bc << 1) == 0) && ea < 2047u),
                         1)) {
        *r = (a * c_round) + b;
    } else {
        *r = __builtin_fma(a, c_round, b);
    }
#endif
    return (sl_fp_detail_bits(*r) & 0x1fffffffull) != 0x10000000ull && *r == *r;
}

/* a * c + b in double for float operands, into *r; 0 for a NaN result or a single's rounding tie. Every float has at
   most 24 significand bits and an exponent in [-149, 127], so 25-bit rounding of c is a no-op and (double)a * (double)c
   is always exact in double (at most 48 significand bits, exponent in [-298, 255]). */
static inline int sl_fp_detail_fused_single_f(float a, float c, float b, double* r) {
    const double da = (double)a;
    const double dc = (double)c;
    const double db = (double)b;
#if defined(__FMA__) || defined(__aarch64__)
    *r = __builtin_fma(da, dc, db);
#else
    *r = (da * dc) + db;
#endif
    return (sl_fp_detail_bits(*r) & 0x1fffffffull) != 0x10000000ull && *r == *r;
}

static inline double sl_fp_detail_fma_double(double a, double c, double b) {
#if defined(__FMA__) || defined(__aarch64__)
    return __builtin_fma(a, c, b);
#else
    const uint64_t ba = sl_fp_detail_bits(a);
    const uint64_t bc = sl_fp_detail_bits(c);
    const uint64_t ea = (ba >> 52) & 0x7ffu;
    const uint64_t ec = (bc >> 52) & 0x7ffu;
    if (__builtin_expect(
            (((ba & 0x03ffffffull) == 0 && (bc & 0x07ffffffull) == 0) && (ea - 512u < 1023u) && (ec - 512u < 1023u)) ||
                (((ba << 1) == 0) && ec < 2047u) || (((bc << 1) == 0) && ea < 2047u),
            1)) {
        return (a * c) + b;
    }
    return __builtin_fma(a, c, b);
#endif
}

static inline float sl_fp_detail_adds(double a, double b) {
    const double r = a + b;
    return __builtin_expect(r == r, 1) ? (float)r : (sl_fp_adds)(a, b);
}

static inline float sl_fp_detail_subs(double a, double b) {
    const double r = a - b;
    return __builtin_expect(r == r, 1) ? (float)r : (sl_fp_subs)(a, b);
}

static inline float sl_fp_detail_muls(double a, double c) {
    double c_round = 0.0;
    if (__builtin_expect(sl_fp_detail_round_25(c, &c_round), 1)) {
        const double r = a * c_round;
        if (__builtin_expect(r == r, 1))
            return (float)r;
    }
    return (sl_fp_muls)(a, c);
}

static inline float sl_fp_detail_divs(double a, double b) {
    const double r = a / b;
    return __builtin_expect(r == r, 1) ? (float)r : (sl_fp_divs)(a, b);
}

static inline float sl_fp_detail_madds(double a, double c, double b) {
    double r;
    return __builtin_expect(sl_fp_detail_fused_single(a, c, b, &r), 1) ? (float)r : (sl_fp_madds)(a, c, b);
}

static inline float sl_fp_detail_msubs(double a, double c, double b) {
    double r;
    return __builtin_expect(sl_fp_detail_fused_single(a, c, -b, &r), 1) ? (float)r : (sl_fp_msubs)(a, c, b);
}

static inline float sl_fp_detail_nmadds(double a, double c, double b) {
    double r;
    return __builtin_expect(sl_fp_detail_fused_single(a, c, b, &r), 1) ? -(float)r : (sl_fp_nmadds)(a, c, b);
}

static inline float sl_fp_detail_nmsubs(double a, double c, double b) {
    double r;
    return __builtin_expect(sl_fp_detail_fused_single(a, c, -b, &r), 1) ? -(float)r : (sl_fp_nmsubs)(a, c, b);
}

static inline double sl_fp_detail_madd(double a, double c, double b) {
    const double r = sl_fp_detail_fma_double(a, c, b);
    return __builtin_expect(r == r, 1) ? r : (sl_fp_madd)(a, c, b);
}

static inline double sl_fp_detail_msub(double a, double c, double b) {
    const double r = sl_fp_detail_fma_double(a, c, -b);
    return __builtin_expect(r == r, 1) ? r : (sl_fp_msub)(a, c, b);
}

static inline double sl_fp_detail_nmadd(double a, double c, double b) {
    const double r = sl_fp_detail_fma_double(a, c, b);
    return __builtin_expect(r == r, 1) ? -r : (sl_fp_nmadd)(a, c, b);
}

static inline double sl_fp_detail_nmsub(double a, double c, double b) {
    const double r = sl_fp_detail_fma_double(a, c, -b);
    return __builtin_expect(r == r, 1) ? -r : (sl_fp_nmsub)(a, c, b);
}

#define sl_fp_adds(a, b) sl_fp_detail_adds(a, b)
#define sl_fp_subs(a, b) sl_fp_detail_subs(a, b)
#define sl_fp_muls(a, c) sl_fp_detail_muls(a, c)
#define sl_fp_divs(a, b) sl_fp_detail_divs(a, b)
#define sl_fp_madds(a, c, b) sl_fp_detail_madds(a, c, b)
#define sl_fp_msubs(a, c, b) sl_fp_detail_msubs(a, c, b)
#define sl_fp_nmadds(a, c, b) sl_fp_detail_nmadds(a, c, b)
#define sl_fp_nmsubs(a, c, b) sl_fp_detail_nmsubs(a, c, b)
#define sl_fp_madd(a, c, b) sl_fp_detail_madd(a, c, b)
#define sl_fp_msub(a, c, b) sl_fp_detail_msub(a, c, b)
#define sl_fp_nmadd(a, c, b) sl_fp_detail_nmadd(a, c, b)
#define sl_fp_nmsub(a, c, b) sl_fp_detail_nmsub(a, c, b)
#endif
/** @} */

/** @name Single-precision arithmetic on float operands */
/** @{ */
/** Single-precision operations on float operands, bit-for-bit identical to sl_fp_adds..sl_fp_nmsubs on those floats:
    a float has at most 24 significand bits and an exponent in [-149, 127], so 25-bit rounding of c is a no-op and
    (double)a * (double)c is exact in double without overflow or underflow, avoiding the general double-operand checks.
    NaN results and single-precision rounding ties delegate to the library functions. Any thread. */
static inline float sl_fp_adds_f(float a, float b) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return a + b;
#elif defined(SONAR_LEGACY_FP_INLINE)
    const float r = a + b;
    return __builtin_expect(r == r, 1) ? r : (sl_fp_adds)(a, b);
#else
    return (sl_fp_adds)(a, b);
#endif
}

static inline float sl_fp_subs_f(float a, float b) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return a - b;
#elif defined(SONAR_LEGACY_FP_INLINE)
    const float r = a - b;
    return __builtin_expect(r == r, 1) ? r : (sl_fp_subs)(a, b);
#else
    return (sl_fp_subs)(a, b);
#endif
}

static inline float sl_fp_muls_f(float a, float c) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return a * c;
#elif defined(SONAR_LEGACY_FP_INLINE)
    const float r = a * c;
    return __builtin_expect(r == r, 1) ? r : (sl_fp_muls)(a, c);
#else
    return (sl_fp_muls)(a, c);
#endif
}

static inline float sl_fp_divs_f(float a, float b) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return a / b;
#elif defined(SONAR_LEGACY_FP_INLINE)
    const float r = a / b;
    return __builtin_expect(r == r, 1) ? r : (sl_fp_divs)(a, b);
#else
    return (sl_fp_divs)(a, b);
#endif
}

static inline float sl_fp_madds_f(float a, float c, float b) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return a * c + b;
#elif defined(SONAR_LEGACY_FP_INLINE)
    double r;
    return __builtin_expect(sl_fp_detail_fused_single_f(a, c, b, &r), 1) ? (float)r : (sl_fp_madds)(a, c, b);
#else
    return (sl_fp_madds)(a, c, b);
#endif
}

static inline float sl_fp_msubs_f(float a, float c, float b) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return a * c - b;
#elif defined(SONAR_LEGACY_FP_INLINE)
    double r;
    return __builtin_expect(sl_fp_detail_fused_single_f(a, c, -b, &r), 1) ? (float)r : (sl_fp_msubs)(a, c, b);
#else
    return (sl_fp_msubs)(a, c, b);
#endif
}

static inline float sl_fp_nmadds_f(float a, float c, float b) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return -(a * c + b);
#elif defined(SONAR_LEGACY_FP_INLINE)
    double r;
    return __builtin_expect(sl_fp_detail_fused_single_f(a, c, b, &r), 1) ? -(float)r : (sl_fp_nmadds)(a, c, b);
#else
    return (sl_fp_nmadds)(a, c, b);
#endif
}

static inline float sl_fp_nmsubs_f(float a, float c, float b) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return -(a * c - b);
#elif defined(SONAR_LEGACY_FP_INLINE)
    double r;
    return __builtin_expect(sl_fp_detail_fused_single_f(a, c, -b, &r), 1) ? -(float)r : (sl_fp_nmsubs)(a, c, b);
#else
    return (sl_fp_nmsubs)(a, c, b);
#endif
}
/** @} */

/** A single in memory as lfs and psq_l load it into a register: exactly, signaling NaNs kept. Any thread. */
static inline double sl_fp_load_single(uint32_t bits) {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__FAST_MATH__)
    if (__builtin_expect((bits & 0x7f800000u) != 0x7f800000u, 1)) {
        float f;
        memcpy(&f, &bits, sizeof f);
        return (double)f;
    }
#endif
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
        /* In range [-2^31, 2^31 - 1], so the conversion truncates exactly into int32_t and x - i is exact. */
        int32_t i = (int32_t)x;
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

#ifdef SONAR_LEGACY_FP_FAST_SINGLE
static inline int32_t sl_fp_detail_fctiw_i32_f(float fx) {
    if (fx != fx || fx <= -2147483648.0f)
        return INT32_MIN;
    if (fx >= 2147483648.0f)
        return INT32_MAX;
    int32_t i = (int32_t)fx;
    const float rest = fx - (float)i;
    if (rest > 0.5f || (rest == 0.5f && (i & 1) != 0))
        i += 1;
    else if (rest < -0.5f || (rest == -0.5f && (i & 1) != 0))
        i -= 1;
    return i;
}

static inline int32_t sl_fp_detail_fctiwz_i32_f(float fx) {
    if (fx != fx || fx <= -2147483648.0f)
        return INT32_MIN;
    if (fx >= 2147483648.0f)
        return INT32_MAX;
    return (int32_t)fx;
}
#endif

/** The integer fctiw gives for x: x rounded to nearest even, saturating to [INT32_MIN, INT32_MAX] with a NaN giving
    INT32_MIN, independent of the host's rounding mode. Any thread. */
static inline int32_t sl_fp_fctiw_i32(double x) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return sl_fp_detail_fctiw_i32_f((float)x);
#else
    if (x != x || x < -2147483648.0)
        return INT32_MIN;
    if (x > 2147483647.0)
        return INT32_MAX;
    int32_t i = (int32_t)x;
    const double rest = x - (double)i;
    if (rest > 0.5 || (rest == 0.5 && (i & 1) != 0))
        i += 1;
    else if (rest < -0.5 || (rest == -0.5 && (i & 1) != 0))
        i -= 1;
    return i;
#endif
}

/** The integer fctiwz gives for x: x rounded toward zero, a NaN or a value below INT32_MIN INT32_MIN, a value above
    INT32_MAX INT32_MAX. CodeWarrior converted a float to a signed integer of 32 bits or fewer, or to an unsigned one
    of 8 or 16 bits, by fctiwz and kept the integer's low bits, so `(type)sl_fp_fctiwz_i32(x)` gives the console's
    value for every x, where the host's conversion is undefined out of the type's range. Any thread. */
static inline int32_t sl_fp_fctiwz_i32(double x) {
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    return sl_fp_detail_fctiwz_i32_f((float)x);
#else
    if (x != x || x <= -2147483648.0)
        return INT32_MIN;
    if (x >= 2147483647.0)
        return INT32_MAX;
    return (int32_t)x;
#endif
}

#ifdef SONAR_LEGACY_FP_FAST_SINGLE
/* Keep float arguments in single precision so single-FPU consoles skip double promotion and FPU mode switches. */
#define sl_fp_fctiw_i32(x) sl_fp_detail_fctiw_i32_f((float)(x))
#define sl_fp_fctiwz_i32(x) sl_fp_detail_fctiwz_i32_f((float)(x))
#endif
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
