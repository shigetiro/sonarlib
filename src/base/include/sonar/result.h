// SPDX-License-Identifier: GPL-3.0-or-later
/* Results of every fallible call, in base so that the layers below core return them too (sonar.h has
   sl_result_string). */
#ifndef SONAR_RESULT_H
#define SONAR_RESULT_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

typedef enum sl_result {
    SL_OK = 0,
    SL_ERROR_INVALID_ARGUMENT = -1,
    SL_ERROR_OUT_OF_MEMORY = -2,
    SL_ERROR_UNSUPPORTED = -3,
    SL_ERROR_NOT_FOUND = -4,
    SL_ERROR_IO = -5,
    SL_ERROR_BUSY = -6,
    SL_ERROR_ALREADY_INITIALIZED = -7,
    SL_ERROR_NOT_INITIALIZED = -8,
    SL_ERROR_VERSION_MISMATCH = -9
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
