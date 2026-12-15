# SPDX-License-Identifier: GPL-3.0-or-later
# Memory card formats: GameCube card images, their directory entries and GCI files, in the caller's memory. Depends
# on base only.
add_library(sonar_fmt_card STATIC src/format.cpp)
add_library(sonar::fmt_card ALIAS sonar_fmt_card)
target_include_directories(sonar_fmt_card PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_card PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_card)

if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_card TIER unit SOURCES tests/format_test.cpp tests/format_c.c LIBRARIES sonar::fmt_card)
    if(TARGET fmt_card)
        # The format's tests read the opened image's fields through its own header.
        target_include_directories(fmt_card PRIVATE src)
    endif()
endif()
