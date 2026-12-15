# SPDX-License-Identifier: GPL-3.0-or-later
# The Dolphin SDK's OS objects on core os. Depends on core only.
sonar_add_kit(dolphin_os
    SOURCES src/os.cpp
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_dolphin_os TIER unit
                SOURCES tests/os_test.cpp tests/os_thread_test.cpp tests/os_system_test.cpp tests/os_c.c
                LIBRARIES sonar::kit_dolphin_os sonar_core_internal)
endif()
