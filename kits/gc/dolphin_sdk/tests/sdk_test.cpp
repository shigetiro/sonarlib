// SPDX-License-Identifier: GPL-3.0-or-later
// The kit's set-up: the desc's defaults and limits, init once until shutdown, and the DSP's microcode.
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>

#include "sl_test.hpp"

extern "C" int sl_test_dolphin_sdk_c(void);

TEST_CASE("dolphin_sdk.h and layouts.h compile as C") { CHECK_EQ(sl_test_dolphin_sdk_c(), 0); }

TEST_CASE("init takes the console's sizes and refuses others, once until shutdown") {
    sl_dolphin_sdk_desc desc{};
    desc.main_memory_size = 48u << 20;
    desc.aram_size = 16u << 20;
    CHECK_EQ(sl_dolphin_sdk_init(&desc), SL_OK);
    CHECK_EQ(sl_dolphin_sdk_init(&desc), SL_ERROR_ALREADY_INITIALIZED);
    sl_dolphin_sdk_shutdown();
    desc.aram_size = 32u << 20;
    CHECK_EQ(sl_dolphin_sdk_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.aram_size = 0;
    desc.tv_format = 6;
    CHECK_EQ(sl_dolphin_sdk_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.tv_format = 5;
    CHECK_EQ(sl_dolphin_sdk_init(&desc), SL_OK);
    sl_dolphin_sdk_shutdown();
}
