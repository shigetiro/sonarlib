// SPDX-License-Identifier: GPL-3.0-or-later
// The file system's tick boundary, which the runtime's tick clock calls. Internal; C, so the C tests reach it.
#pragma once

#include <sonar/config.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/* The tick boundary: delivers due completions in submission order, calling callbacks on this thread, and
   returns how many it delivered. Called by the runtime's tick clock. Game thread. */
SL_API uint32_t sl_fs_dispatch(void);

SL_EXTERN_C_END
