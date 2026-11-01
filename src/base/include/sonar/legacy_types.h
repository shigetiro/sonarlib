/* The console's integer and float typedefs at fixed width, for game code built as a port (porting-model.md, Types and
   compiler rules).

   The decompilations define s32 and u32 as long, which is 64 bits on Linux and macOS, and Animal Crossing defines
   size_t as unsigned long, which is 32 bits on 64-bit Windows. A port build includes this header in place of the
   game's own typedefs, through a guard in each header that defines them, and takes size_t and uintptr_t from the
   host. The matching build keeps the game's definitions, because the original compiler's name mangling encodes
   long.

   Each type keeps the original's width and signedness on every host. The 64-bit types stay long long, as the console
   spelled them, so the game's "%lld" formats still fit. Valid C11 and C++20. */
#ifndef SONAR_LEGACY_TYPES_H
#define SONAR_LEGACY_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef signed char s8;
typedef signed short s16;
typedef signed int s32;
typedef signed long long s64;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

typedef volatile s8 vs8;
typedef volatile s16 vs16;
typedef volatile s32 vs32;
typedef volatile s64 vs64;
typedef volatile u8 vu8;
typedef volatile u16 vu16;
typedef volatile u32 vu32;
typedef volatile u64 vu64;

typedef float f32;
typedef double f64;
typedef volatile f32 vf32;
typedef volatile f64 vf64;

#ifdef __cplusplus
#define SL_LEGACY_STATIC_ASSERT(condition, message) static_assert(condition, message)
#else
#define SL_LEGACY_STATIC_ASSERT(condition, message) _Static_assert(condition, message)
#endif

SL_LEGACY_STATIC_ASSERT(sizeof(s16) == 2 && sizeof(s32) == 4 && sizeof(s64) == 8, "the console's integer widths");
SL_LEGACY_STATIC_ASSERT(sizeof(f32) == 4 && sizeof(f64) == 8, "the console's float widths");

#undef SL_LEGACY_STATIC_ASSERT

#endif
