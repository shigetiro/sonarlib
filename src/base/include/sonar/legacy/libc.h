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

/** @name C library renames */
/** @{ */
/** rand and srand become sl_legacy_rand and sl_legacy_srand, which the port's MSL defines. */
#define rand sl_legacy_rand
#define srand sl_legacy_srand
/** memcpy is memmove, which moves overlapping bytes as the console's memcpy did. */
#define memcpy memmove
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

#ifdef __cplusplus
}

/* std::rand is MSL's too, as a host header included later spells it, such as the C++ library's random_shuffle: the
   macro makes it std::sl_legacy_rand. */
namespace std {
using ::sl_legacy_rand;
using ::sl_legacy_srand;
} // namespace std
#endif

#endif
