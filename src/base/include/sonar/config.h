// SPDX-License-Identifier: GPL-3.0-or-later
/* The macros every sonarlib header uses: C linkage, exports, deprecation, printf checks and alignment. Valid
   C11 and C++20. */
#ifndef SONAR_CONFIG_H
#define SONAR_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define SL_EXTERN_C_BEGIN extern "C" {
#define SL_EXTERN_C_END }
#else
#define SL_EXTERN_C_BEGIN
#define SL_EXTERN_C_END
#endif

/* sonarlib builds as a static library; a shared build defines SONAR_SHARED, and SONAR_BUILDING when compiling the
   library. GCC and Clang get the attribute spelling, which a port's game units keep: sonar/legacy/compiler.h
   redefines __declspec in them. */
#if defined(SONAR_SHARED) && defined(_WIN32)
#if defined(_MSC_VER) && !defined(__clang__) && defined(SONAR_BUILDING)
#define SL_API __declspec(dllexport)
#elif defined(_MSC_VER) && !defined(__clang__)
#define SL_API __declspec(dllimport)
#elif defined(SONAR_BUILDING)
#define SL_API __attribute__((dllexport))
#else
#define SL_API __attribute__((dllimport))
#endif
#elif defined(SONAR_SHARED)
#define SL_API __attribute__((visibility("default")))
#else
#define SL_API
#endif

/* Marks a declaration deprecated, with the message compilers show where it is used. It goes after SL_API, before the
   return type. A name sonarlib replaces stays, deprecated, for at least one minor release before it is removed. */
#if defined(_MSC_VER) && !defined(__clang__)
#define SL_DEPRECATED(message) __declspec(deprecated(message))
#elif defined(__GNUC__) || defined(__clang__)
#define SL_DEPRECATED(message) __attribute__((deprecated(message)))
#else
#define SL_DEPRECATED(message)
#endif

/* Checks a printf-style format string against its arguments, where the compiler can. */
#if defined(_MSC_VER) && !defined(__clang__)
#define SL_PRINTF_LIKE(fmt, args)
#else
#define SL_PRINTF_LIKE(fmt, args) __attribute__((format(printf, fmt, args)))
#endif

/* Alignment of a struct member, in both languages. */
#ifdef __cplusplus
#define SL_ALIGNAS(n) alignas(n)
#else
#define SL_ALIGNAS(n) _Alignas(n)
#endif

#endif
