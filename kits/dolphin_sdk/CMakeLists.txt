# SPDX-License-Identifier: GPL-3.0-or-later
# The Dolphin SDK's functions under their own names, for any GameCube port. The one kit that rests on other kits: the
# SDK's own, dolphin_os, vi, pad and card.
add_library(sonar_kit_dolphin_sdk STATIC
            src/sdk.c src/os.c src/os_alloc.c src/ppc.c src/dvd.c src/card.c src/vi.c src/pad.c src/si.c src/exi.c
            src/gba.c src/ar.cpp src/ai.c src/dsp.c src/mtx.c src/render_mode.c)
add_library(sonar::kit_dolphin_sdk ALIAS sonar_kit_dolphin_sdk)
target_include_directories(sonar_kit_dolphin_sdk PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_dolphin_sdk PUBLIC sonar::core sonar::kit_dolphin_os sonar::kit_vi sonar::kit_pad
                                                   sonar::kit_card)
sl_target_defaults(sonar_kit_dolphin_sdk)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/mtx.c src/ar.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_dolphin_sdk TIER unit SOURCES tests/sdk_test.cpp tests/sdk_c.c LIBRARIES sonar::kit_dolphin_sdk)
    sl_add_test(kit_dolphin_sdk_os TIER unit SOURCES tests/os_test.cpp tests/os_alloc_test.cpp
                LIBRARIES sonar::kit_dolphin_sdk sonar_core_internal)
    # The disc test also runs on a package, which it imports with sonar::import. That target is made after this
    # file is read (tools/, which tests always build), so it is named here and found when the build is generated.
    sl_add_test(kit_dolphin_sdk_dvd TIER unit SOURCES tests/dvd_test.cpp
                LIBRARIES sonar::kit_dolphin_sdk sonar::import)
    sl_add_test(kit_dolphin_sdk_card TIER unit SOURCES tests/card_test.cpp LIBRARIES sonar::kit_dolphin_sdk)
    sl_add_test(kit_dolphin_sdk_devices TIER unit SOURCES tests/devices_test.cpp
                LIBRARIES sonar::kit_dolphin_sdk sonar_core_internal)
    sl_add_test(kit_dolphin_sdk_mtx TIER unit SOURCES tests/mtx_test.cpp LIBRARIES sonar::kit_dolphin_sdk)
    sl_add_test(kit_dolphin_sdk_render_mode TIER unit SOURCES tests/render_mode_test.cpp
                LIBRARIES sonar::kit_dolphin_sdk)

    # The disc and card cases write only below the build directory.
    foreach(test kit_dolphin_sdk_dvd kit_dolphin_sdk_card)
        if(TARGET ${test})
            target_compile_definitions(${test} PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/${test}")
        endif()
    endforeach()
endif()
