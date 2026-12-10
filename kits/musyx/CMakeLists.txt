# SPDX-License-Identifier: GPL-3.0-or-later
# MusyX's hardware layer under MusyX's names, on core's voices, buses and ARAM, for any GameCube port whose game links
# MusyX. Static in every build: MusyX's names are MusyX's interface, not sonarlib's API.
add_library(sonar_kit_musyx STATIC src/kit.c src/hardware.c src/dspctrl.c src/aram.c src/volume.c src/group.c)
add_library(sonar::kit_musyx ALIAS sonar_kit_musyx)
target_include_directories(sonar_kit_musyx PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_musyx PUBLIC sonar::core)
sl_target_defaults(sonar_kit_musyx)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/kit.c src/dspctrl.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_musyx TIER unit SOURCES tests/musyx_test.cpp tests/group_test.cpp tests/musyx_game.c tests/musyx_c.c
                LIBRARIES sonar::kit_musyx sonar_core_internal)
endif()
