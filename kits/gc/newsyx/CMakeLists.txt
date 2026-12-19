# SPDX-License-Identifier: GPL-3.0-or-later
# Clean-room high-performance MusyX 2.0 runtime replacement, on core's voices, buses, effects, and aux memory.
# Static in every build: MusyX's names are MusyX's interface, not sonarlib's API.
sonar_add_kit(newsyx
    SOURCES src/adsr.cpp src/api.cpp src/aux_bus.cpp src/bank.cpp src/macro.cpp src/seq.cpp src/stream.cpp src/synth.cpp
    DEFINES_FOREIGN_ABI
)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/adsr.cpp src/api.cpp src/aux_bus.cpp src/bank.cpp src/macro.cpp src/seq.cpp
                                src/stream.cpp src/synth.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_newsyx TIER unit SOURCES tests/newsyx_test.cpp tests/newsyx_c.c
                LIBRARIES sonar::kit_newsyx sonar_core_internal)
endif()
