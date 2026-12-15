# SPDX-License-Identifier: GPL-3.0-or-later
# The Dolphin SDK's video library on the runtime's retrace clock. Depends on core only.
sonar_add_kit(vi
    SOURCES src/vi.cpp
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_vi TIER unit SOURCES tests/vi_test.cpp tests/vi_c.c LIBRARIES sonar::kit_vi)
endif()
