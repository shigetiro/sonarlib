// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The console's integer and float typedefs at fixed width, for game code built as a port.

   The decompilations define s32 and u32 as long, which is 64 bits on Linux and macOS, and one defines size_t as
   unsigned long, which is 32 bits on 64-bit Windows. A port build includes this header in place of the game's own
   typedefs, through a guard in each header that defines them, and takes size_t and uintptr_t from the host. The
   matching build keeps the game's definitions, because the original compiler's name mangling encodes long.

   Each type keeps the original's width and signedness on every host. The 64-bit types stay long long, as the console
   spelled them, so the game's "%lld" formats still fit. Valid C11 and C++20. */
#ifndef SONAR_LEGACY_TYPES_H
#define SONAR_LEGACY_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef signed char s8;         /**< a signed 8-bit integer */
typedef signed short s16;       /**< a signed 16-bit integer */
typedef signed int s32;         /**< a signed 32-bit integer */
typedef signed long long s64;   /**< a signed 64-bit integer */
typedef unsigned char u8;       /**< an unsigned 8-bit integer */
typedef unsigned short u16;     /**< an unsigned 16-bit integer */
typedef unsigned int u32;       /**< an unsigned 32-bit integer */
typedef unsigned long long u64; /**< an unsigned 64-bit integer */

typedef volatile s8 vs8;   /**< a volatile s8 */
typedef volatile s16 vs16; /**< a volatile s16 */
typedef volatile s32 vs32; /**< a volatile s32 */
typedef volatile s64 vs64; /**< a volatile s64 */
typedef volatile u8 vu8;   /**< a volatile u8 */
typedef volatile u16 vu16; /**< a volatile u16 */
typedef volatile u32 vu32; /**< a volatile u32 */
typedef volatile u64 vu64; /**< a volatile u64 */

typedef float f32;         /**< a single-precision float, 32 bits */
typedef double f64;        /**< a double-precision float, 64 bits */
typedef volatile f32 vf32; /**< a volatile f32 */
typedef volatile f64 vf64; /**< a volatile f64 */

/** A compile-time check in C and C++ alike, for this header's own checks; it is undefined again at the header's
    end. */
#ifdef __cplusplus
#define SL_LEGACY_STATIC_ASSERT(condition, message) static_assert(condition, message)
#else
#define SL_LEGACY_STATIC_ASSERT(condition, message) _Static_assert(condition, message)
#endif

/** Stops the build on a host where s16, s32 and s64 are not 2, 4 and 8 bytes. */
SL_LEGACY_STATIC_ASSERT(sizeof(s16) == 2 && sizeof(s32) == 4 && sizeof(s64) == 8, "the console's integer widths");
/** Stops the build on a host where f32 and f64 are not 4 and 8 bytes. */
SL_LEGACY_STATIC_ASSERT(sizeof(f32) == 4 && sizeof(f64) == 8, "the console's float widths");

#undef SL_LEGACY_STATIC_ASSERT

#endif
