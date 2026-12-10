# SPDX-License-Identifier: GPL-3.0-or-later
# Middleware kits: each replaces a middleware library's hardware-facing backend with core calls.
add_subdirectory(avetcp)
add_subdirectory(card)
add_subdirectory(dolphin_os)
add_subdirectory(emu64)
add_subdirectory(jaudio)
add_subdirectory(jsys)
add_subdirectory(musyx)
add_subdirectory(newsyx)
add_subdirectory(ninja)
add_subdirectory(pad)
add_subdirectory(vi)
# Last: it rests on the SDK kits above.
add_subdirectory(dolphin_sdk)

# No kit names GX's functions or the GX front end's (cmake/scripts/check_no_gx.cmake). ELF hosts, where nm reads the
# static libraries.
if(SONAR_BUILD_TESTS AND UNIX AND NOT APPLE AND CMAKE_NM)
    # Every kit: each subdirectory's static libraries named sonar_kit_*.
    set(kit_libraries "")
    get_property(kit_dirs DIRECTORY PROPERTY SUBDIRECTORIES)
    foreach(dir IN LISTS kit_dirs)
        get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(target IN LISTS targets)
            get_target_property(type ${target} TYPE)
            if(target MATCHES "^sonar_kit_" AND type STREQUAL "STATIC_LIBRARY")
                list(APPEND kit_libraries "$<TARGET_FILE:${target}>")
            endif()
        endforeach()
    endforeach()
    list(JOIN kit_libraries "|" kit_libraries)
    sl_add_test(kits_no_gx TIER unit COMMAND "${CMAKE_COMMAND}" -DNM=${CMAKE_NM} "-DLIBRARIES=${kit_libraries}"
                -P "${PROJECT_SOURCE_DIR}/cmake/scripts/check_no_gx.cmake")
endif()
