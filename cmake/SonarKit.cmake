# SPDX-License-Identifier: GPL-3.0-or-later
# Kit authoring helper for both built-in sonarlib kits and external third-party kits.
#
# Installed with sonarlib's CMake package (find_package(sonarlib REQUIRED)) and included in sonarlib's own build
# (and via add_subdirectory(sonarlib)), so third-party authors can create kits in three ways:
#   1. Standalone project using find_package(sonarlib REQUIRED) + sonar_add_kit(...)
#   2. Side-loaded into sonarlib via -DSONAR_EXTRA_KITS="/path/to/mykit;/path/to/other"
#   3. Added directly inside a port's CMakeLists.txt via add_subdirectory(...) + sonar_add_kit(...)
#
# Every kit defined with sonar_add_kit gets:
#   - C11 / C++20 language standards, -ffp-contract=off, and strict warnings matching sonarlib
#   - Proper BUILD_INTERFACE / INSTALL_INTERFACE include directories
#   - Automatic link to sonar::core (plus any extra LINKS such as sonar::fmt_gx)
#   - Automatic check_no_gx audit verifying the kit never references GX* or sl_gxf_* symbols

include_guard(GLOBAL)
include(GNUInstallDirs)

# Locate check_no_gx.cmake whether invoked from sonarlib's source tree or from an installed package.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/scripts/check_no_gx.cmake")
    set(_SONAR_CHECK_NO_GX_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/scripts/check_no_gx.cmake")
elseif(EXISTS "${CMAKE_CURRENT_LIST_DIR}/check_no_gx.cmake")
    set(_SONAR_CHECK_NO_GX_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/check_no_gx.cmake")
else()
    set(_SONAR_CHECK_NO_GX_SCRIPT "")
endif()

# Applies sonarlib's standard kit compile flags (C11, C++20, -ffp-contract=off) even when used outside sonarlib's build.
function(_sonar_kit_apply_defaults target)
    if(COMMAND sl_target_defaults)
        sl_target_defaults(${target})
        return()
    endif()
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
        CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /fp:precise)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow -ffp-contract=off)
    endif()
endfunction()

# sonar_check_kit_no_gx(<target> [TEST_NAME <name>])
#
# Registers a CTest test verifying that the static library <target> contains zero references to GX* or sl_gxf_*
# symbols. Works for external third-party kits built with find_package(sonarlib) as well as in-tree kits.
function(sonar_check_kit_no_gx target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "TEST_NAME" "")
    if(NOT arg_TEST_NAME)
        set(arg_TEST_NAME "${target}_no_gx")
    endif()
    if(NOT _SONAR_CHECK_NO_GX_SCRIPT)
        return()
    endif()
    if(UNIX AND NOT APPLE AND CMAKE_NM)
        add_test(NAME "${arg_TEST_NAME}"
            COMMAND "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}" "-DLIBRARIES=$<TARGET_FILE:${target}>"
                    -P "${_SONAR_CHECK_NO_GX_SCRIPT}")
    endif()
endfunction()

# sonar_add_kit(<name>
#     SOURCES <files...>
#     [INCLUDE_DIRS <dirs...>]        # public header roots; defaults to ${CMAKE_CURRENT_SOURCE_DIR}/include if present
#     [LINKS <targets...>]            # additional public dependencies beside sonar::core (e.g. sonar::fmt_gx)
#     [PRIVATE_LINKS <targets...>]    # additional private dependencies (e.g. sonar::fmt_gx)
#     [NAMESPACE <ns>]                # target alias namespace; defaults to "sonar" in-tree / SONAR_EXTRA_KITS
#     [TARGET_NAME <tgt>]             # CMake target name; defaults to "${ns}_kit_${name}"
#     [DEFINES_FOREIGN_ABI]           # defines non-sl_ C linkage symbols (kept static beside libsonar in shared builds)
#     [NO_GX_CHECK]                   # skip automatic GX symbol audit (only for special test harnesses)
# )
#
# Creates a static kit library target and its <ns>::kit_<name> alias. When invoked while configuring sonarlib itself
# (either an in-tree kit under kits/ or a third-party kit listed in SONAR_EXTRA_KITS), registers the kit automatically
# with sonar::sonar, libsonar shared builds, sonarlib installation, and sonarlib's kits_no_gx audit.
function(sonar_add_kit name)
    cmake_parse_arguments(PARSE_ARGV 1 arg
        "DEFINES_FOREIGN_ABI;NO_GX_CHECK"
        "NAMESPACE;TARGET_NAME"
        "SOURCES;INCLUDE_DIRS;LINKS;PRIVATE_LINKS")

    if(NOT arg_SOURCES)
        message(FATAL_ERROR "sonar_add_kit(${name}): SOURCES is required")
    endif()

    set(_in_sonar_build FALSE)
    if(DEFINED _SONAR_COLLECTING_KITS AND _SONAR_COLLECTING_KITS)
        set(_in_sonar_build TRUE)
    endif()

    if(NOT arg_NAMESPACE)
        set(arg_NAMESPACE "sonar")
    endif()
    if(NOT arg_TARGET_NAME)
        set(arg_TARGET_NAME "${arg_NAMESPACE}_kit_${name}")
    endif()
    set(_alias "${arg_NAMESPACE}::kit_${name}")

    add_library(${arg_TARGET_NAME} STATIC ${arg_SOURCES})
    add_library(${_alias} ALIAS ${arg_TARGET_NAME})
    set_target_properties(${arg_TARGET_NAME} PROPERTIES EXPORT_NAME "kit_${name}")

    if(NOT arg_INCLUDE_DIRS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/include")
        set(arg_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/include")
    endif()
    foreach(_inc IN LISTS arg_INCLUDE_DIRS)
        get_filename_component(_abs_inc "${_inc}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        target_include_directories(${arg_TARGET_NAME} PUBLIC
            "$<BUILD_INTERFACE:${_abs_inc}>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    endforeach()

    set(_links sonar::core)
    foreach(_dep IN LISTS arg_LINKS)
        if(NOT _dep STREQUAL "sonar::core")
            list(APPEND _links "${_dep}")
        endif()
    endforeach()
    target_link_libraries(${arg_TARGET_NAME} PUBLIC ${_links})
    if(arg_PRIVATE_LINKS)
        target_link_libraries(${arg_TARGET_NAME} PRIVATE ${arg_PRIVATE_LINKS})
    endif()
    _sonar_kit_apply_defaults(${arg_TARGET_NAME})

    if(_in_sonar_build)
        set_property(GLOBAL APPEND PROPERTY SONAR_REGISTERED_KIT_TARGETS "${arg_TARGET_NAME}")
        if(NOT arg_NO_GX_CHECK)
            set_property(GLOBAL APPEND PROPERTY SONAR_NO_GX_KIT_TARGETS "${arg_TARGET_NAME}")
        endif()
        foreach(_inc IN LISTS arg_INCLUDE_DIRS)
            get_filename_component(_abs_inc "${_inc}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
            set_property(GLOBAL APPEND PROPERTY SONAR_REGISTERED_KIT_HEADER_DIRS "${_abs_inc}")
        endforeach()
        if(arg_DEFINES_FOREIGN_ABI)
            set_property(GLOBAL APPEND PROPERTY SONAR_REGISTERED_FOREIGN_KITS "${name}")
        else()
            set_property(GLOBAL APPEND PROPERTY SONAR_REGISTERED_LIBRARY_KIT_TARGETS "${arg_TARGET_NAME}")
            if(arg_TARGET_NAME STREQUAL "sonar_kit_${name}")
                set_property(GLOBAL APPEND PROPERTY SONAR_REGISTERED_LIBRARY_KITS "kit_${name}")
            endif()
        endif()
    else()
        # Standalone / third-party kit built outside sonarlib's kits/ tree.
        target_compile_definitions(${arg_TARGET_NAME} PRIVATE SONAR_THIRD_PARTY_KIT=1)
        if(NOT arg_NO_GX_CHECK AND BUILD_TESTING)
            sonar_check_kit_no_gx(${arg_TARGET_NAME})
        endif()
    endif()
endfunction()
