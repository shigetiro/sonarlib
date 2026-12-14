// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   CodeWarrior's runtime helpers, which the compiler called by name and a decompilation calls by hand: array
   construction and destruction, the global destructor chain, a float conversion and a byte copy. The
   `sonar_legacy_runtime` static library defines them for the host, with C linkage, and sonar::legacy links it, so a
   port's game units reach them under the names they declare. They are the compiler's runtime, not sonarlib's API:
   they carry no SL_API, and a shared build keeps them in their static library.

   A game's units keep their own declarations of these names; this header is for a port's seams and its tests. Sizes
   and counts are 32-bit, as the game passes them, so a 64-bit host never reads a register's undefined upper half.

   Constructors are called as `ctor(object, 1)` and destructors as `dtor(object, -1)`, CodeWarrior's convention, -1
   saying not to free the object. A constructor compiled on the host that takes the object alone ignores the second
   argument on every ABI sonarlib supports.

   Valid C11 and C++20. */
#ifndef SONAR_LEGACY_RUNTIME_H
#define SONAR_LEGACY_RUNTIME_H

#include <sonar/config.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Constructs `n` objects of `size` bytes at `array`, first to last, with `ctor(object, 1)`. If a constructor throws,
    destroys those already constructed, last first, with `dtor(object, -1)` when `dtor` is not null, and lets the
    exception go on. Returns `array`, for the declarations that expect it. */
void* __construct_array(void* array, void* ctor, void* dtor, uint32_t size, uint32_t n);

/** A new-array's set-up: null for a null `block`. Otherwise writes `size` and `n` as 32-bit words at `block` and
    `block + 4`, in the 16-byte header the console's runtime kept, constructs `n` objects at `block + 16` as
    __construct_array does when `ctor` is not null, and returns `block + 16`. The caller allocates the header. */
void* __construct_new_array(void* block, void* ctor, void* dtor, uint32_t size, uint32_t n);

/** Destroys `n` objects of `size` bytes at `array`, last first, with `dtor(object, -1)`. A null `dtor` does nothing. */
void __destroy_arr(void* array, void* dtor, uint32_t size, uint32_t n);

/** Ends a new-array that __construct_new_array set up: nothing for a null `array`. Otherwise destroys its objects as
    __destroy_arr does, by the header's size and count, when `dtor` is not null, and frees the block from its header
    with the global `operator delete[]`, as CodeWarrior's runtime did. A game that replaces the global
    `operator delete` reaches its own. */
void __destroy_new_array(void* array, void* dtor);

/** Registers `dtor(object, -1)` to run when sl_legacy_run_global_destructors runs, and returns `object`. `link` is
    the 12 bytes the console's runtime threaded its chain through: the host's chain is its own, and `link` is never
    read or written. Any thread. */
void* __register_global_object(void* object, void* dtor, void* link);

/** The console's conversion of a double to an unsigned 32-bit integer: 0 below 0, 0xFFFFFFFF from 2^32 up and for a
    NaN, and the value rounded toward 0 between. It takes a double, as CodeWarrior's runtime did. A unit that declares
    it on a float worked on the console, whose floating-point registers hold a float as a double, but on the host passes
    a float where this reads a double. Any thread. */
unsigned int __cvt_fp2unsigned(double value);

/** Copies `size` bytes from `from` to `to`, first to last, one at a time, and returns `to`. A null `to` or a `size` of
    0 copies nothing. Any thread. */
void* __copy(void* to, const void* from, uint32_t size);

/** Runs the destructors that __register_global_object registered, the last registered first, each once, and empties
    the chain. The console ran them when `main` returned, which a GameCube game never does, so they run only when the
    port calls this. A destructor that registers another has it run in the same call. Any thread, never from inside
    one of the destructors. */
void sl_legacy_run_global_destructors(void);

SL_EXTERN_C_END

#endif
