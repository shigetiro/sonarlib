# SPDX-License-Identifier: GPL-3.0-or-later
# Middleware kits: each replaces a middleware library's hardware-facing backend with core calls.
# Cross-platform kits live directly under kits/; console-specific kits live under kits/<system>/ (e.g. kits/gc/).
# Both in-tree kits (via add_subdirectory below) and external third-party kits (via SONAR_EXTRA_KITS)
# use sonar_add_kit() from cmake/SonarKit.cmake and are audited together by kits_no_gx.
set(_SONAR_COLLECTING_KITS ON)

add_subdirectory(ninja)
add_subdirectory(gc)

# Optional external / third-party kit directories supplied by a user or port via -DSONAR_EXTRA_KITS="dir1;dir2".
if(SONAR_EXTRA_KITS)
    set(_sl_extra_idx 0)
    foreach(_sl_extra_dir IN LISTS SONAR_EXTRA_KITS)
        get_filename_component(_sl_extra_abs "${_sl_extra_dir}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
        if(NOT EXISTS "${_sl_extra_abs}/CMakeLists.txt")
            message(FATAL_ERROR "SONAR_EXTRA_KITS: '${_sl_extra_dir}' has no CMakeLists.txt (resolved: ${_sl_extra_abs})")
        endif()
        get_filename_component(_sl_extra_name "${_sl_extra_abs}" NAME)
        message(STATUS "sonarlib: adding external kit from ${_sl_extra_abs}")
        add_subdirectory("${_sl_extra_abs}" "${CMAKE_CURRENT_BINARY_DIR}/extra_${_sl_extra_idx}_${_sl_extra_name}")
        math(EXPR _sl_extra_idx "${_sl_extra_idx} + 1")
    endforeach()
endif()

set(_SONAR_COLLECTING_KITS OFF)

# No kit names GX's functions or the GX front end's (cmake/scripts/check_no_gx.cmake). ELF hosts, where nm reads the
# static libraries. Covers both built-in kits and any external kit registered via sonar_add_kit().
if(SONAR_BUILD_TESTS AND UNIX AND NOT APPLE AND CMAKE_NM)
    set(kit_libraries "")
    get_property(_sl_registered_no_gx GLOBAL PROPERTY SONAR_NO_GX_KIT_TARGETS)
    foreach(target IN LISTS _sl_registered_no_gx)
        if(TARGET ${target})
            list(APPEND kit_libraries "$<TARGET_FILE:${target}>")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES kit_libraries)
    if(NOT kit_libraries)
        message(FATAL_ERROR "kits_no_gx: no kits registered via sonar_add_kit()")
    endif()
    list(JOIN kit_libraries "|" kit_libraries)
    sl_add_test(kits_no_gx TIER unit COMMAND "${CMAKE_COMMAND}" -DNM=${CMAKE_NM} "-DLIBRARIES=${kit_libraries}"
                -P "${PROJECT_SOURCE_DIR}/cmake/scripts/check_no_gx.cmake")
endif()
