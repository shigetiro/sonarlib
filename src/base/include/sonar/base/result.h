// SPDX-License-Identifier: GPL-3.0-or-later
/* Results of every fallible call, in base so that the layers below core return them too (sonar.h has
   sl_result_string). */
#ifndef SONAR_BASE_RESULT_H
#define SONAR_BASE_RESULT_H

#include <sonar/base/config.h>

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

SL_EXTERN_C_END

#endif
