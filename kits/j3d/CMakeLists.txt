# SPDX-License-Identifier: GPL-3.0-or-later
# JSystem J3D retained 3D kit (sonar::kit_j3d): built using sonar_add_kit() — the same mechanism available to
# third-party kits via cmake/SonarKit.cmake.
sonar_add_kit(j3d
    SOURCES src/j3d.cpp
    INCLUDE_DIRS include
    LINKS sonar::core sonar::fmt_gx sonar::fmt_rarc
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_j3d TIER unit SOURCES tests/j3d_test.cpp tests/j3d_c.c LIBRARIES sonar::kit_j3d)
endif()
