# SPDX-License-Identifier: GPL-3.0-or-later
# JSystem's J2D, JUTResFont and JFWDisplay's clear on the kit (jsys/j2d.h, jsys/font.h, jsys/display.h): J2D's port,
# orthographic projection, quads and lines, the font's glyphs and the frame's clear, as core's views and frame
# meshes, for any JSystem game. Depends on core and on formats/gc/gx, for the font's pages and the clear's precision.
sonar_add_kit(jsys
    SOURCES src/display.cpp src/font.cpp src/j2d.cpp src/j2d_ex.cpp
    LINKS sonar::fmt_gx sonar::fmt_rarc
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_jsys TIER unit SOURCES tests/display_test.cpp tests/font_test.cpp tests/j2d_test.cpp
                tests/j2d_ex_test.cpp tests/j2d_c.c LIBRARIES sonar::kit_jsys)
endif()
