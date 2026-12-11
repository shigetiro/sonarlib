# SPDX-License-Identifier: GPL-3.0-or-later
# platform: the SDL3 backend for windows, displays, events and gamepads. Private to core: its header names no SDL type,
# and only core links it, and tests that read the platform back or act behind core's back (core_audio_device,
# core_window). Without SDL3 it builds as the null platform, and core runs headless.
if(SONAR_TARGET_CONSOLE STREQUAL "dreamcast")
    add_library(sonar_platform STATIC dreamcast/dreamcast_platform.cpp)
elseif(SONAR_WITH_SDL3)
    add_library(sonar_platform STATIC sdl3/sdl3_platform.cpp)
    target_link_libraries(sonar_platform PRIVATE ${SONAR_SDL3_TARGET})
else()
    add_library(sonar_platform STATIC null_platform.cpp)
endif()
target_include_directories(sonar_platform
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    # The input.h types the events carry; the backend calls nothing in core.
    PRIVATE "${PROJECT_SOURCE_DIR}/include" "${SONAR_GENERATED_INCLUDE_DIR}")
target_link_libraries(sonar_platform PUBLIC sonar::base)
sl_target_defaults(sonar_platform)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(dreamcast/dreamcast_platform.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()
