# SPDX-License-Identifier: GPL-3.0-or-later
# Sega's Ninja library and Ginja on core: resources, GVR and GVM textures as formats/gx levels, and object trees'
# poses, read from the console's bytes, for any port whose game carries Ninja or Ginja. Depends on core and formats/gx.
add_library(sonar_kit_ninja STATIC src/pose.cpp src/source.cpp src/texture.cpp)
add_library(sonar::kit_ninja ALIAS sonar_kit_ninja)
target_include_directories(sonar_kit_ninja PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_ninja PUBLIC sonar::core sonar::fmt_gx)
sl_target_defaults(sonar_kit_ninja)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_ninja TIER unit SOURCES tests/ninja_c.c tests/pose_test.cpp tests/source_test.cpp
        tests/texture_test.cpp LIBRARIES sonar::kit_ninja)
endif()
