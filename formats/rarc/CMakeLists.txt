# SPDX-License-Identifier: GPL-3.0-or-later
add_library(sonar_fmt_rarc STATIC src/rarc.cpp)
add_library(sonar::fmt_rarc ALIAS sonar_fmt_rarc)
target_include_directories(sonar_fmt_rarc PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                 "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_rarc PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_rarc)
if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_rarc TIER unit SOURCES tests/rarc_test.cpp tests/rarc_c.c LIBRARIES sonar::fmt_rarc)
endif()
