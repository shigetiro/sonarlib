# SPDX-License-Identifier: GPL-3.0-or-later
# The Dolphin SDK's OS objects on core os. Depends on core only.
add_library(sonar_kit_dolphin_os STATIC src/os.cpp)
add_library(sonar::kit_dolphin_os ALIAS sonar_kit_dolphin_os)
target_include_directories(sonar_kit_dolphin_os PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                       "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_dolphin_os PUBLIC sonar::core)
sl_target_defaults(sonar_kit_dolphin_os)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_dolphin_os TIER unit
                SOURCES tests/os_test.cpp tests/os_thread_test.cpp tests/os_system_test.cpp tests/os_c.c
                LIBRARIES sonar::kit_dolphin_os sonar_core_internal)
endif()
