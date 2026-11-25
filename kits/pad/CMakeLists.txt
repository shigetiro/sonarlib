# SPDX-License-Identifier: GPL-3.0-or-later
# The Dolphin SDK's pad library on input. Depends on core only.
add_library(sonar_kit_pad STATIC src/pad.cpp)
add_library(sonar::kit_pad ALIAS sonar_kit_pad)
target_include_directories(sonar_kit_pad PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_pad PUBLIC sonar::core)
sl_target_defaults(sonar_kit_pad)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_pad TIER unit SOURCES tests/pad_test.cpp tests/pad_c.c LIBRARIES sonar::kit_pad)
endif()
