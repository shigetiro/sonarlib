// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef EXAMPLE_EXT_KIT_H
#define EXAMPLE_EXT_KIT_H

#include <sonar/config.h>
#include <sonar/result.h>

SL_EXTERN_C_BEGIN

sl_result example_ext_kit_init(void);
void example_ext_kit_shutdown(void);

SL_EXTERN_C_END

#endif
