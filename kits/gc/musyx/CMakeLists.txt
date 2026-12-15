# SPDX-License-Identifier: GPL-3.0-or-later
# MusyX's hardware layer under MusyX's names, on core's voices, buses and ARAM, for any GameCube port whose game links
# MusyX. Static in every build: MusyX's names are MusyX's interface, not sonarlib's API.
sonar_add_kit(musyx
    SOURCES src/kit.c src/hardware.c src/dspctrl.c src/aram.c src/volume.c src/group.c
    DEFINES_FOREIGN_ABI
)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/kit.c src/dspctrl.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_musyx TIER unit SOURCES tests/musyx_test.cpp tests/group_test.cpp tests/musyx_game.c tests/musyx_c.c
                LIBRARIES sonar::kit_musyx sonar_core_internal)
endif()
