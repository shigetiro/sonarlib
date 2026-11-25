// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The macros every sonarlib header uses: C linkage, exports, deprecation, printf checks, alignment and sized
   structs. Valid C11 and C++20. */
#ifndef SONAR_CONFIG_H
#define SONAR_CONFIG_H

#include <stddef.h>
#include <stdint.h>

/** @name C linkage */
/** @{ */
/** SL_EXTERN_C_BEGIN opens and SL_EXTERN_C_END closes a run of declarations with C linkage when compiled as C++;
    in C both expand to nothing. Every sonarlib header wraps its declarations in the pair. */
#ifdef __cplusplus
#define SL_EXTERN_C_BEGIN extern "C" {
#define SL_EXTERN_C_END }
#else
#define SL_EXTERN_C_BEGIN
#define SL_EXTERN_C_END
#endif
/** @} */

/** Marks a function or variable of the stable API, which the shared library, libsonar, exports. sonarlib builds as
    static libraries; a shared build (SONAR_BUILD_SHARED) compiles the library with SONAR_SHARED and SONAR_BUILDING
    defined, and a program that links libsonar defines SONAR_SHARED, which sonar::sonar and the pkg-config file do.
    GCC and Clang get the attribute spelling, which a port's game units keep: sonar/legacy/compiler.h redefines
    __declspec in them. Without SONAR_SHARED it expands to nothing. */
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

/** Marks a function of a sonar/dev/ header: the test, measurement and porting tools' API, which the static libraries
    hold but libsonar does not export, and which the version promise does not cover. */
#define SL_DEV_API

/** Marks a declaration deprecated, with the message compilers show where it is used. It goes after SL_API, before the
    return type. A name sonarlib replaces stays, deprecated, for at least one minor release before it is removed.
    Compilers other than MSVC, GCC and Clang get nothing. */
#if defined(_MSC_VER) && !defined(__clang__)
#define SL_DEPRECATED(message) __declspec(deprecated(message))
#elif defined(__GNUC__) || defined(__clang__)
#define SL_DEPRECATED(message) __attribute__((deprecated(message)))
#else
#define SL_DEPRECATED(message)
#endif

/** Checks a printf-style format string against its arguments, where the compiler can. `fmt` is the 1-based position
    of the format argument and `args` that of the first argument it formats. MSVC gets nothing. */
#if defined(_MSC_VER) && !defined(__clang__)
#define SL_PRINTF_LIKE(fmt, args)
#else
#define SL_PRINTF_LIKE(fmt, args) __attribute__((format(printf, fmt, args)))
#endif

/** Aligns a struct member to `n` bytes, in both languages: alignas in C++ and _Alignas in C. */
#ifdef __cplusplus
#define SL_ALIGNAS(n) alignas(n)
#else
#define SL_ALIGNAS(n) _Alignas(n)
#endif

/** Sets a sized struct's struct_size to the struct's size in a C designated initializer. A sized struct's first
    field is uint32_t struct_size, the caller's sizeof the struct, so the library can add fields at its end and still
    read, or fill, the struct of a caller built against older headers. A field is added only at the end, and only
    where it grows the struct's size on 32-bit and 64-bit targets alike, so that each size names one version. A
    function given a struct_size it does not know fails with SL_ERROR_INVALID_ARGUMENT, or the failure it documents,
    and logs the struct's name: 0, or a size from newer headers than the library's.

    A struct without struct_size is frozen: its layout stays until the next major version. Handles, vectors, array
    elements, mirrors of the console's registers and file formats, and small results such as sl_disc_entry are
    frozen. A struct the library owns and gives out by const pointer, such as sl_log_record and sl_disc_info, may
    gain fields at its end; callers read it where it is and do not copy it by value.

    In C, SL_SIZE sets it in the initializer:

        sl_window_desc desc = {SL_SIZE(sl_window_desc), .title = "Game"};

    In C++ the field starts at its struct's size, so sl_window_desc desc{} or {.title = "Game"} is complete. A
    positional {0} would set it to 0. */
#define SL_SIZE(T) .struct_size = (uint32_t)sizeof(T)
/** Gives a sized struct's struct_size field its default in C++, the struct's size, after which a value-initialized
    struct is complete. In C it expands to nothing, and the caller sets the field with SL_SIZE. */
#ifdef __cplusplus
#define SL_SIZE_INIT(T) = static_cast<uint32_t>(sizeof(T))
#else
#define SL_SIZE_INIT(T)
#endif

#endif
