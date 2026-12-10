# SPDX-License-Identifier: GPL-3.0-or-later
# Clean-room high-performance MusyX 2.0 runtime replacement, on core's voices, buses, effects, and aux memory.
# Static in every build: MusyX's names are MusyX's interface, not sonarlib's API.
add_library(sonar_kit_newsyx STATIC
    src/adsr.cpp
    src/api.cpp
    src/aux.cpp
    src/bank.cpp
    src/macro.cpp
    src/seq.cpp
    src/stream.cpp
    src/synth.cpp)
add_library(sonar::kit_newsyx ALIAS sonar_kit_newsyx)
target_include_directories(sonar_kit_newsyx PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                   "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_newsyx PUBLIC sonar::core)
sl_target_defaults(sonar_kit_newsyx)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/adsr.cpp src/api.cpp src/aux.cpp src/bank.cpp src/macro.cpp src/seq.cpp
                                src/stream.cpp src/synth.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_newsyx TIER unit SOURCES tests/newsyx_test.cpp tests/newsyx_c.c
                LIBRARIES sonar::kit_newsyx sonar_core_internal)
endif()
