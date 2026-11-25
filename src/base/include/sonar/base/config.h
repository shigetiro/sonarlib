// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiler and platform detection, and the macros every sonarlib header uses. Valid C11 and C++20. */
#ifndef SONAR_BASE_CONFIG_H
#define SONAR_BASE_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#if defined(_MSC_VER) && !defined(__clang__)
#define SL_COMPILER_MSVC 1
#elif defined(__clang__)
#define SL_COMPILER_CLANG 1
#elif defined(__GNUC__)
#define SL_COMPILER_GCC 1
#endif

#if defined(_WIN32)
#define SL_PLATFORM_WINDOWS 1
#elif defined(__APPLE__)
#define SL_PLATFORM_MACOS 1
#elif defined(__linux__)
#define SL_PLATFORM_LINUX 1
#endif

#ifdef __cplusplus
#define SL_EXTERN_C_BEGIN extern "C" {
#define SL_EXTERN_C_END }
#else
#define SL_EXTERN_C_BEGIN
#define SL_EXTERN_C_END
#endif

/* sonarlib builds as a static library; a shared build defines SONAR_SHARED, and SONAR_BUILDING when compiling the
   library. GCC and Clang get the attribute spelling, which a port's game units keep: sonar/legacy_compiler.h
   redefines __declspec in them. */
#if defined(SONAR_SHARED) && defined(SL_PLATFORM_WINDOWS)
#if defined(SL_COMPILER_MSVC) && defined(SONAR_BUILDING)
#define SL_API __declspec(dllexport)
#elif defined(SL_COMPILER_MSVC)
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
#if defined(SL_COMPILER_MSVC)
#define SL_DEPRECATED(message) __declspec(deprecated(message))
#elif defined(__GNUC__) || defined(__clang__)
#define SL_DEPRECATED(message) __attribute__((deprecated(message)))
#else
#define SL_DEPRECATED(message)
#endif

#if defined(SL_COMPILER_MSVC)
#define SL_FORCE_INLINE __forceinline
#define SL_NOINLINE __declspec(noinline)
#define SL_UNREACHABLE() __assume(0)
#define SL_PRINTF_LIKE(fmt, args)
#else
#define SL_FORCE_INLINE inline __attribute__((always_inline))
#define SL_NOINLINE __attribute__((noinline))
#define SL_UNREACHABLE() __builtin_unreachable()
#define SL_PRINTF_LIKE(fmt, args) __attribute__((format(printf, fmt, args)))
#endif

/* Alignment of a struct member, in both languages. */
#ifdef __cplusplus
#define SL_ALIGNAS(n) alignas(n)
#else
#define SL_ALIGNAS(n) _Alignas(n)
#endif

#ifdef NDEBUG
#define SL_DEBUG 0
#else
#define SL_DEBUG 1
#endif

SL_EXTERN_C_BEGIN

/* Logs a failed assertion and aborts. SL_ASSERT checks programming errors in debug builds; release builds log them
   where they are detected instead. */
SL_API void sl_assert_failed(const char* expression, const char* file, int line);

SL_EXTERN_C_END

/* SL_ASSERT_FAIL(message) fails unconditionally, for a state the caller must never reach. */
#if SL_DEBUG
#define SL_ASSERT(expr) ((expr) ? (void)0 : sl_assert_failed(#expr, __FILE__, __LINE__))
#define SL_ASSERT_FAIL(message) sl_assert_failed(message, __FILE__, __LINE__)
#else
#define SL_ASSERT(expr) ((void)0)
#define SL_ASSERT_FAIL(message) ((void)0)
#endif

#endif
