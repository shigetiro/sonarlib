# SPDX-License-Identifier: GPL-3.0-or-later
# The Dolphin SDK's pad library on input. Depends on core only.
sonar_add_kit(pad
    SOURCES src/pad.cpp
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_pad TIER unit SOURCES tests/pad_test.cpp tests/pad_c.c LIBRARIES sonar::kit_pad)
endif()
