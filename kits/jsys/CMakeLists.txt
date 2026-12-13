# SPDX-License-Identifier: GPL-3.0-or-later
# JSystem's J2D, JUTResFont and JFWDisplay's clear on the kit (jsys/j2d.h, jsys/font.h, jsys/display.h): J2D's port,
# orthographic projection, quads and lines, the font's glyphs and the frame's clear, as core's views and frame
# meshes, for any JSystem game. Depends on core and on formats/gx, for the font's pages and the clear's precision.
add_library(sonar_kit_jsys STATIC src/display.cpp src/font.cpp src/j2d.cpp src/j2d_ex.cpp)
add_library(sonar::kit_jsys ALIAS sonar_kit_jsys)
target_include_directories(sonar_kit_jsys PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                 "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_jsys PUBLIC sonar::core sonar::fmt_gx sonar::fmt_rarc)
sl_target_defaults(sonar_kit_jsys)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_jsys TIER unit SOURCES tests/display_test.cpp tests/font_test.cpp tests/j2d_test.cpp
                tests/j2d_ex_test.cpp tests/j2d_c.c LIBRARIES sonar::kit_jsys)
endif()
