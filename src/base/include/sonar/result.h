// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Results of every fallible call, in base so that the layers below core return them too (sonar.h has
   sl_result_string). */
#ifndef SONAR_RESULT_H
#define SONAR_RESULT_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** The result of a call that can fail: SL_OK, which is 0, or a negative error. Each function's comment names the
    errors it returns; sl_result_string gives each a short English name. */
typedef enum sl_result {
    SL_OK = 0,                         /**< Success. */
    SL_ERROR_INVALID_ARGUMENT = -1,    /**< An argument is out of range, NULL where it may not be, or malformed. */
    SL_ERROR_OUT_OF_MEMORY = -2,       /**< An allocation failed. */
    SL_ERROR_UNSUPPORTED = -3,         /**< The platform, backend or build lacks what the call needs. */
    SL_ERROR_NOT_FOUND = -4,           /**< What the call names, such as a file, setting or object, does not exist. */
    SL_ERROR_IO = -5,                  /**< Reading or writing failed, or the data read is damaged. */
    SL_ERROR_BUSY = -6,                /**< The resource is in use or full, or the call cannot run in this state. */
    SL_ERROR_ALREADY_INITIALIZED = -7, /**< The module or object is already started. */
    SL_ERROR_NOT_INITIALIZED = -8,     /**< The module or object the call needs is not started. */
    SL_ERROR_VERSION_MISMATCH = -9     /**< Headers or data from a version the library cannot use. */
} sl_result;

/* The API's enums are int-sized, so a struct field of enum type has one layout. A build that packs enums smaller,
   as -fshort-enums does, has another ABI and stops here. */
#ifdef __cplusplus
static_assert(sizeof(sl_result) == sizeof(int), "sonarlib needs int-sized enums: build without -fshort-enums");
#else
_Static_assert(sizeof(sl_result) == sizeof(int), "sonarlib needs int-sized enums: build without -fshort-enums");
#endif

SL_EXTERN_C_END

#endif
