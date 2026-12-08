// SPDX-License-Identifier: GPL-3.0-or-later
/* sonarlib's own compiler and platform detection, and its assertions. Internal: not installed. Valid C11 and
   C++20. */
#ifndef SONAR_BASE_CONFIG_H
#define SONAR_BASE_CONFIG_H

#include <sonar/config.h>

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
#elif defined(_arch_dreamcast) || defined(__DREAMCAST__)
#define SL_PLATFORM_DREAMCAST 1
#define SL_PLATFORM_CONSOLE 1
#elif defined(__PSP__)
#define SL_PLATFORM_PSP 1
#define SL_PLATFORM_CONSOLE 1
#elif defined(__vita__)
#define SL_PLATFORM_VITA 1
#define SL_PLATFORM_CONSOLE 1
#elif defined(__3DS__) || defined(_3DS)
#define SL_PLATFORM_3DS 1
#define SL_PLATFORM_CONSOLE 1
#elif defined(__wii__) || defined(HW_RVL)
#define SL_PLATFORM_WII 1
#define SL_PLATFORM_CONSOLE 1
#elif defined(__gamecube__) || defined(HW_DOL) || defined(GEKKO)
#define SL_PLATFORM_GAMECUBE 1
#define SL_PLATFORM_CONSOLE 1
#elif defined(_EE)
#define SL_PLATFORM_PS2 1
#define SL_PLATFORM_CONSOLE 1
#elif defined(__linux__)
#define SL_PLATFORM_LINUX 1
#endif

#ifdef NDEBUG
#define SL_DEBUG_BUILD 0
#else
#define SL_DEBUG_BUILD 1
#endif

SL_EXTERN_C_BEGIN

/* Logs a failed assertion and aborts. SL_ASSERT checks programming errors in debug builds; release builds log them
   where they are detected instead. */
void sl_assert_failed(const char* expression, const char* file, int line);

SL_EXTERN_C_END

/* SL_ASSERT_FAIL(message) fails unconditionally, for a state the caller must never reach. */
#if SL_DEBUG_BUILD
#define SL_ASSERT(expr) ((expr) ? (void)0 : sl_assert_failed(#expr, __FILE__, __LINE__))
#define SL_ASSERT_FAIL(message) sl_assert_failed(message, __FILE__, __LINE__)
#else
#define SL_ASSERT(expr) ((void)0)
#define SL_ASSERT_FAIL(message) ((void)0)
#endif

#endif
