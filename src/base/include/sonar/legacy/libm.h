// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The console's math library on GCC and Clang, for a port's game units. sonar::legacy includes this header after
   sonar/legacy/compiler.h before each of a port's game units.

   The game's calls to the C library's math functions, and the definitions in the decompilation's MSL that the port
   compiles, take names of their own: sin is sl_legacy_sin, and so on. So the game computes its math with MSL's code,
   as the console did, never with the host's math library, and the compiler, which knows sin as a builtin and would
   fold sin(1.0) with its own result, folds none of them. A macro renames them, not an assembler label, which would
   leave the builtin in place.

   - The host's `<math.h>`, and `<cmath>` in C++, come first, so the host's declarations keep the host's names. A host
     header that calls the math library by name, included after this one, takes the renames: game units include none.
   - Each renamed function of the C library has its standard prototype with C linkage, so a game's declaration that
     disagrees fails to compile. Those the console's headers define inline or declare otherwise have none: sqrt,
     which the SDK declares on float; sqrtf and fmodf, which the SDK defines inline; and __fpclassifyf and
     __fpclassifyd, which MSL defines inline.
   - The math library's own units define SONAR_LEGACY_LIBM_UNIT. In them the host's classification macros and
     constants are undefined, so MSL's take their place: MSL's NAN is the console's, 0x7FFFFFFF. The functions MSL
     defines inline, in its headers or in several of its units, are weak there, so each unit emits one definition
     and the link keeps one.

   Little-endian hosts only. Valid C11 and C++20. */
#ifndef SONAR_LEGACY_LIBM_H
#define SONAR_LEGACY_LIBM_H

#if !defined(__GNUC__) && !defined(__clang__)
#error "sonar/legacy/libm.h supports GCC and Clang only"
#endif
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "sonar/legacy/libm.h supports little-endian hosts only"
#endif

#pragma push_macro("__fabs")
#pragma push_macro("__fabsf")
#undef __fabs
#undef __fabsf
#if defined(SONAR_LEGACY_LIBM_UNIT) && !defined(__cplusplus)
/* macOS <math.h> defines `struct exception`, which collides with MSL's fdlibm.h. Rename the host's struct while
   pre-including <math.h> so MSL's own `struct exception` compiles cleanly. */
#define exception sl_legacy_host_math_exception
#include <math.h>
#undef exception
#else
#include <math.h>
#endif
#ifdef __cplusplus
#include <cmath>
#if defined(_LIBCPP_VERSION)
/* libc++ <compare> (pulled in by <algorithm>, <optional>, etc.) calls std::__math::frexp, <unordered_map>'s
   <__hash_table> (pulled in by <functional> and <map>) calls std::ceil / std::__math::ceil, and <format>'s
   <__format/formatter_floating_point.h> (pulled in by <chrono>, and by <ostream>/<thread>/<filesystem> on Apple
   libc++) calls std::isfinite / __math::isfinite; pre-include them before defining any math macros. */
#pragma push_macro("__abs")
#pragma push_macro("__memcpy")
#pragma push_macro("__alloca")
#pragma push_macro("__declspec")
#undef __abs
#undef __memcpy
#undef __alloca
#undef __declspec
#if defined(__has_include)
#if __has_include(<compare>) && __cplusplus >= 202002L
#include <compare>
#endif
#if __has_include(<format>) && __cplusplus >= 202002L
#include <format>
#endif
#endif
#include <unordered_map>
#pragma pop_macro("__declspec")
#pragma pop_macro("__alloca")
#pragma pop_macro("__memcpy")
#pragma pop_macro("__abs")
#endif
#endif
#pragma pop_macro("__fabsf")
#pragma pop_macro("__fabs")

/** @name C library math renames */
/** @{ */
/** C89's functions, their float forms, and C99's that MSL defines. Each name becomes sl_legacy_ and the name: acos is
    sl_legacy_acos. The game's calls and the port's MSL definitions both take the new name, so a call reaches MSL's
    code, never the host's math library, and no compiler builtin folds it. sqrt, sqrtf and fmodf are renamed too,
    though they have no prototype here. */
#define acos sl_legacy_acos
#define asin sl_legacy_asin
#define atan sl_legacy_atan
#define atan2 sl_legacy_atan2
#define ceil sl_legacy_ceil
#define cos sl_legacy_cos
#define cosh sl_legacy_cosh
#define exp sl_legacy_exp
#define fabs sl_legacy_fabs
#define floor sl_legacy_floor
#define fmod sl_legacy_fmod
#define frexp sl_legacy_frexp
#define ldexp sl_legacy_ldexp
#define log sl_legacy_log
#define log10 sl_legacy_log10
#define modf sl_legacy_modf
#define pow sl_legacy_pow
#define sin sl_legacy_sin
#define sinh sl_legacy_sinh
#define sqrt sl_legacy_sqrt
#define tan sl_legacy_tan
#define tanh sl_legacy_tanh
#define acosf sl_legacy_acosf
#define asinf sl_legacy_asinf
#define atanf sl_legacy_atanf
#define atan2f sl_legacy_atan2f
#define ceilf sl_legacy_ceilf
#define cosf sl_legacy_cosf
#define coshf sl_legacy_coshf
#define expf sl_legacy_expf
#define fabsf sl_legacy_fabsf
#define floorf sl_legacy_floorf
#define fmodf sl_legacy_fmodf
#define frexpf sl_legacy_frexpf
#define ldexpf sl_legacy_ldexpf
#define logf sl_legacy_logf
#define log10f sl_legacy_log10f
#define modff sl_legacy_modff
#define powf sl_legacy_powf
#define sinf sl_legacy_sinf
#define sinhf sl_legacy_sinhf
#define sqrtf sl_legacy_sqrtf
#define tanf sl_legacy_tanf
#define tanhf sl_legacy_tanhf
#define copysign sl_legacy_copysign
#define copysignf sl_legacy_copysignf
#define nextafter sl_legacy_nextafter
#define nextafterf sl_legacy_nextafterf
#define scalbn sl_legacy_scalbn
#define scalbnf sl_legacy_scalbnf
/** @} */

/** @name Classification renames */
/** @{ */
/** MSL's classification, which glibc also declares: __fpclassifyf is sl_legacy_fpclassifyf and __fpclassifyd
    sl_legacy_fpclassifyd, so neither the game's declarations nor MSL's definitions meet glibc's. They have no
    prototype here, since MSL defines them inline; in the math library's units they are weak, so the link keeps one
    definition. */
#define __fpclassifyf sl_legacy_fpclassifyf
#define __fpclassifyd sl_legacy_fpclassifyd
/** @} */

/** @name fdlibm internals */
/** @{ */
/** fdlibm's internals, which MSL's math is built on, renamed as the C library's functions are: __ieee754_pow is
    sl_legacy___ieee754_pow. They have no prototype here; MSL's own headers declare them. */
#define __ieee754_acos sl_legacy___ieee754_acos
#define __ieee754_acosh sl_legacy___ieee754_acosh
#define __ieee754_asin sl_legacy___ieee754_asin
#define __ieee754_atan2 sl_legacy___ieee754_atan2
#define __ieee754_atanh sl_legacy___ieee754_atanh
#define __ieee754_cosh sl_legacy___ieee754_cosh
#define __ieee754_exp sl_legacy___ieee754_exp
#define __ieee754_fmod sl_legacy___ieee754_fmod
#define __ieee754_gamma sl_legacy___ieee754_gamma
#define __ieee754_gamma_r sl_legacy___ieee754_gamma_r
#define __ieee754_hypot sl_legacy___ieee754_hypot
#define __ieee754_j0 sl_legacy___ieee754_j0
#define __ieee754_j1 sl_legacy___ieee754_j1
#define __ieee754_jn sl_legacy___ieee754_jn
#define __ieee754_lgamma sl_legacy___ieee754_lgamma
#define __ieee754_lgamma_r sl_legacy___ieee754_lgamma_r
#define __ieee754_log sl_legacy___ieee754_log
#define __ieee754_log10 sl_legacy___ieee754_log10
#define __ieee754_pow sl_legacy___ieee754_pow
#define __ieee754_rem_pio2 sl_legacy___ieee754_rem_pio2
#define __ieee754_remainder sl_legacy___ieee754_remainder
#define __ieee754_scalb sl_legacy___ieee754_scalb
#define __ieee754_sinh sl_legacy___ieee754_sinh
#define __ieee754_sqrt sl_legacy___ieee754_sqrt
#define __ieee754_y0 sl_legacy___ieee754_y0
#define __ieee754_y1 sl_legacy___ieee754_y1
#define __ieee754_yn sl_legacy___ieee754_yn
#define __kernel_cos sl_legacy___kernel_cos
#define __kernel_rem_pio2 sl_legacy___kernel_rem_pio2
#define __kernel_sin sl_legacy___kernel_sin
#define __kernel_standard sl_legacy___kernel_standard
#define __kernel_tan sl_legacy___kernel_tan
/** @} */

#ifdef __cplusplus
extern "C" {
#endif

/** @name C89 functions on double */
/** @{ */
/** C89's math functions on double, with their standard prototypes and C linkage, so a game's declaration that
    disagrees fails to compile. Each declares the renamed sl_legacy_ function, which the port's MSL defines, not
    sonarlib or the host's library: its results, rounding and special values are those of MSL's code, and a call to
    one the port's MSL does not define fails to link. sqrt has none here, since the SDK declares it on float; in the
    math library's units MSL's double sqrt is declared weak. MSL's fdlibm.h defines fabs inline with __fabs, which
    sonar/legacy/compiler.h makes sl_fp_fabs, the sign bit cleared, NaNs included; fabs is weak in the math
    library's units, so the link keeps one definition. Any thread that MSL's code allows; the rename adds no state. */
double acos(double x);
double asin(double x);
double atan(double x);
double atan2(double y, double x);
double ceil(double x);
double cos(double x);
double cosh(double x);
double exp(double x);
double fabs(double x);
double floor(double x);
double fmod(double x, double y);
double frexp(double x, int* exponent);
double ldexp(double x, int exponent);
double log(double x);
double log10(double x);
double modf(double x, double* integer);
double pow(double x, double y);
double sin(double x);
double sinh(double x);
double tan(double x);
double tanh(double x);
/** @} */
/** @name C89 functions on float */
/** @{ */
/** The float forms of C89's math functions, with their standard prototypes and C linkage, so a game's declaration
    that disagrees fails to compile. Each declares the renamed sl_legacy_ function, which the port's MSL defines:
    its results, rounding and special values are those of MSL's code, and a call to one the port's MSL does not
    define fails to link. sqrtf and fmodf have none here, since the SDK defines them inline. Any thread that MSL's
    code allows; the rename adds no state. */
float acosf(float x);
float asinf(float x);
float atanf(float x);
float atan2f(float y, float x);
float ceilf(float x);
float cosf(float x);
float coshf(float x);
float expf(float x);
float fabsf(float x);
float floorf(float x);
float frexpf(float x, int* exponent);
float ldexpf(float x, int exponent);
float logf(float x);
float log10f(float x);
float modff(float x, float* integer);
float powf(float x, float y);
float sinf(float x);
float sinhf(float x);
float tanf(float x);
float tanhf(float x);
/** @} */
/** @name C99 functions */
/** @{ */
/** C99's copysign, nextafter and scalbn, and their float forms, which MSL defines, with their standard prototypes
    and C linkage. Each declares the renamed sl_legacy_ function, which the port's MSL defines: its results and
    special values are those of MSL's code, and a call to one the port's MSL does not define fails to link. Any
    thread that MSL's code allows; the rename adds no state. */
double copysign(double x, double y);
float copysignf(float x, float y);
double nextafter(double x, double y);
float nextafterf(float x, float y);
double scalbn(double x, int n);
float scalbnf(float x, int n);
/** @} */

#ifdef SONAR_LEGACY_LIBM_UNIT
/** MSL defines these inline: fabs in fdlibm.h, sqrt in several units, the classification in float.h. Declared here
    without inline and weak, each unit that defines one emits a weak definition. Clang needs the pragma before the
    definition. */
#pragma weak sl_legacy_fabs
#pragma weak sl_legacy_sqrt
#pragma weak sl_legacy_fpclassifyf
#pragma weak sl_legacy_fpclassifyd
double sl_legacy_sqrt(double x);
int sl_legacy_fpclassifyf(float x);
int sl_legacy_fpclassifyd(double x);
#endif

#ifdef __cplusplus
}
#endif

#ifdef SONAR_LEGACY_LIBM_UNIT
/* Clang warns when one of those definitions calls a static function, as MSL's fabs calls __fabs. C's rule is for
   inline definitions, and these are external ones (C11 6.7.4). */
#if defined(__clang__) && !defined(__cplusplus)
#pragma clang diagnostic ignored "-Wstatic-in-inline"
#endif
/* fdlibm reads a double's words in the host's order when __LITTLE_ENDIAN is defined, which glibc's headers define
   with this value and other C libraries do not. */
#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN 1234
#endif
/** MSL's own definitions take their place. */
#undef __P
#undef NAN
#undef INFINITY
#undef HUGE_VALF
#undef MAXFLOAT
#undef FP_NAN
#undef FP_SNAN
#undef FP_QNAN
#undef FP_INFINITE
#undef FP_ZERO
#undef FP_NORMAL
#undef FP_SUBNORMAL
#undef fpclassify
#undef signbit
#undef isfinite
#undef isnan
#undef isinf
#undef matherr
#undef exception
#undef HUGE
#undef DOMAIN
#undef SING
#undef OVERFLOW
#undef UNDERFLOW
#undef TLOSS
#undef PLOSS
#endif

#endif
