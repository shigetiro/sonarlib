// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The console's C library where its results differ from the host's, on GCC and Clang, for a port's game units.
   sonar::legacy includes this header after sonar/legacy/libm.h before each of a port's game units.

   - rand and srand take names of their own, sl_legacy_rand and sl_legacy_srand, as libm.h's math functions do: the
     game's calls and the definitions in the decompilation's MSL that the port compiles (rand.c) both take them, so the
     game draws MSL's sequence, 0 to 32767, never the host's, whose range is the host's RAND_MAX. RAND_MAX is MSL's.
   - memcpy is memmove. The console's memcpy, CodeWarrior's runtime's, copies backwards when the destination lies
     above the source, so a copy between overlapping bytes moves them as memmove does; the host's memcpy may not. The
     host's memmove gives the console's bytes, and the compiler still expands a small one in place. A port compiles
     neither the runtime's memcpy nor MSL's memmove: the host's stands in.
   - strcpy, strncpy, strcat and strncat take names of their own, sl_legacy_strcpy and the rest, which sonar::legacy's
     runtime defines. MSL's copy forward, a byte or a word at a time, so a copy whose source lies after its
     destination in the same bytes (a string trimmed of its leading spaces in place) moves them as memmove would; the
     host's are undefined there and may copy otherwise. Each copies the bytes MSL's copies wherever MSL's ends.

   The host's `<stdlib.h>` and `<string.h>`, and `<cstdlib>` and `<cstring>` in C++, come first, so the host's
   declarations keep the host's names. In C++ std::rand and std::srand are MSL's as well. Valid C11 and C++20. */
#ifndef SONAR_LEGACY_LIBC_H
#define SONAR_LEGACY_LIBC_H

#if !defined(__GNUC__) && !defined(__clang__)
#error "sonar/legacy/libc.h supports GCC and Clang only"
#endif

#include <stdlib.h>
#include <string.h>
#ifdef __cplusplus
#include <cstdlib>
#include <cstring>
#endif

/* Newlib/BSD <sys/types.h> defines `#define quad quad_t`, colliding with game variables named `quad`. Include it once
   here so its include guard prevents a later header from re-defining the macro. */
#if defined(__has_include)
#if __has_include(<sys/types.h>)
#include <sys/types.h>
#endif
#endif
#ifdef quad
#undef quad
#endif

/** @name C library renames */
/** @{ */
/** rand and srand become sl_legacy_rand and sl_legacy_srand, which the port's MSL defines. */
#define rand sl_legacy_rand
#define srand sl_legacy_srand
/** memcpy is memmove, which moves overlapping bytes as the console's memcpy did. */
#undef memcpy
#define memcpy memmove
/** The string copies become sl_legacy_strcpy and the rest, which copy forward as MSL's did. */
#undef strcpy
#define strcpy sl_legacy_strcpy
#undef strncpy
#define strncpy sl_legacy_strncpy
#undef strcat
#define strcat sl_legacy_strcat
#undef strncat
#define strncat sl_legacy_strncat
/** @} */

/** MSL's: rand returns 0 to 32767. */
#undef RAND_MAX
#define RAND_MAX 32767

#ifdef __cplusplus
extern "C" {
#endif

/** MSL's rand, the ANSI C sample generator's: the next of 0 to RAND_MAX. */
int sl_legacy_rand(void);
/** MSL's srand: seeds sl_legacy_rand. */
void sl_legacy_srand(unsigned int seed);
/** MSL's strcpy: src's bytes up to and with its terminator to dst, first to last; dst. */
char* sl_legacy_strcpy(char* dst, const char* src);
/** MSL's strncpy: n bytes to dst, first to last, src's up to its terminator and zeros after it; dst. */
char* sl_legacy_strncpy(char* dst, const char* src, size_t n);
/** MSL's strcat: src's bytes, first to last, with its terminator from dst's terminator on; dst. */
char* sl_legacy_strcat(char* dst, const char* src);
/** MSL's strncat: up to n of src's bytes, first to last, from dst's terminator on, and a terminator; dst. */
char* sl_legacy_strncat(char* dst, const char* src, size_t n);

#ifdef __cplusplus
}

/* std::rand is MSL's too, as a host header included later spells it, such as the C++ library's random_shuffle: the
   macro makes it std::sl_legacy_rand. So are std::strcpy and the rest. */
namespace std {
using ::sl_legacy_rand;
using ::sl_legacy_srand;
using ::sl_legacy_strcat;
using ::sl_legacy_strcpy;
using ::sl_legacy_strncat;
using ::sl_legacy_strncpy;
} // namespace std
#endif

#endif
