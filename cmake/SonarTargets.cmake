# SPDX-License-Identifier: GPL-3.0-or-later
# Target defaults and test registration shared by every sonarlib module.

set(SONAR_KNOWN_TIERS unit synthetic gpu corpus port dolphin)

# Warnings, language levels and per-compiler flags for one sonarlib target.
function(sl_target_defaults target)
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
        CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    # Floating-point contraction is off on every host, so simulation code gives the same results everywhere.
    # MSVC's /fp:precise fuses nothing unless /fp:contract is also given.
    if(MSVC)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /fp:precise)
        if(SONAR_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow -ffp-contract=off)
        if(SONAR_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# sl_add_test(<name> TIER <tier> SOURCES <files...> [LIBRARIES <targets...>])
# sl_add_test(<name> TIER <tier> COMMAND <command...>)
#
# Registers a test in one tier. A test whose tier this build does not run is not built, and the configure log lists it.
# check-tests fails when a registered test of an enabled tier did not run and pass.
function(sl_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "TIER" "SOURCES;LIBRARIES;COMMAND")
    if(NOT arg_TIER IN_LIST SONAR_KNOWN_TIERS)
        message(FATAL_ERROR "Test ${name}: TIER must be one of ${SONAR_KNOWN_TIERS}, not '${arg_TIER}'")
    endif()
    if(NOT arg_SOURCES AND NOT arg_COMMAND)
        message(FATAL_ERROR "Test ${name}: give SOURCES or COMMAND")
    endif()
    if(NOT arg_TIER IN_LIST SONAR_TEST_TIERS)
        set_property(GLOBAL APPEND PROPERTY SONAR_SKIPPED_TESTS "${arg_TIER}:${name}")
        return()
    endif()
    if(arg_SOURCES)
        add_executable(${name} ${arg_SOURCES})
        sl_target_defaults(${name})
        target_link_libraries(${name} PRIVATE sonar_test_harness ${arg_LIBRARIES})
        add_test(NAME ${name} COMMAND ${name})
        set_property(GLOBAL APPEND PROPERTY SONAR_TEST_EXECUTABLES ${name})
    else()
        add_test(NAME ${name} COMMAND ${arg_COMMAND})
    endif()
    set_tests_properties(${name} PROPERTIES LABELS ${arg_TIER})
    set_property(GLOBAL APPEND PROPERTY SONAR_REGISTERED_TESTS "${name}")
endfunction()

# Writes the list of registered tests and adds check-tests: run them all, then prove each one ran and passed.
function(sl_finalize_tests)
    get_property(registered GLOBAL PROPERTY SONAR_REGISTERED_TESTS)
    get_property(skipped GLOBAL PROPERTY SONAR_SKIPPED_TESTS)
    if(skipped)
        list(LENGTH skipped count)
        message(STATUS "sonarlib: ${count} tests in tiers this build does not run: ${skipped}")
    endif()
    set(manifest "${CMAKE_BINARY_DIR}/sonar-registered-tests.txt")
    list(JOIN registered "\n" text)
    file(GENERATE OUTPUT "${manifest}" CONTENT "${text}\n")
    add_custom_target(check-tests
        COMMAND "${CMAKE_COMMAND}" -DCTEST=${CMAKE_CTEST_COMMAND} -DBUILD_DIR=${CMAKE_BINARY_DIR}
                -DCONFIG=$<CONFIG> -DMANIFEST=${manifest}
                -P "${PROJECT_SOURCE_DIR}/cmake/scripts/check_tests.cmake"
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        COMMENT "Running every registered test and checking that each one ran"
        USES_TERMINAL VERBATIM)
    get_property(executables GLOBAL PROPERTY SONAR_TEST_EXECUTABLES)
    if(executables)
        add_dependencies(check-tests ${executables})
    endif()
endfunction()
