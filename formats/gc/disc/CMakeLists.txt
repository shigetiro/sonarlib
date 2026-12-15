# SPDX-License-Identifier: GPL-3.0-or-later
# Disc images: GameCube disc headers, system areas and file systems, read through a callback. Depends on base only.
add_library(sonar_fmt_disc STATIC src/disc.cpp)
add_library(sonar::fmt_disc ALIAS sonar_fmt_disc)
target_include_directories(sonar_fmt_disc PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_disc PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_disc)

if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_disc TIER unit SOURCES tests/disc_test.cpp tests/disc_c.c LIBRARIES sonar::fmt_disc)
endif()
