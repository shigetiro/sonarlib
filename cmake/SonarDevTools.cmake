# SPDX-License-Identifier: GPL-3.0-or-later
# Build steps a port adds with sonarlib's development tools, which build with sonarlib as a subdirectory and do not
# install, like the headers in sonar/dev/.

# The clang-format release whose output the format tests hold the sources to. Another release lays some lines out
# differently, so with no clang-format of this major version found, the tests are not added.
set(SONAR_CLANG_FORMAT_MAJOR 23 CACHE STRING "The clang-format major version the format tests check with")
set(SONAR_DEV_TOOLS_SCRIPTS "${CMAKE_CURRENT_LIST_DIR}/scripts" CACHE INTERNAL "")

# sonar_find_clang_format(<variable>)
#
# Sets <variable> to a clang-format of major version SONAR_CLANG_FORMAT_MAJOR, or to "" when there is none.
function(sonar_find_clang_format variable)
    find_program(SONAR_CLANG_FORMAT NAMES clang-format-${SONAR_CLANG_FORMAT_MAJOR} clang-format)
    set(found "")
    if(SONAR_CLANG_FORMAT)
        execute_process(COMMAND "${SONAR_CLANG_FORMAT}" --version OUTPUT_VARIABLE version ERROR_QUIET)
        if(version MATCHES "clang-format version ([0-9]+)\\." AND CMAKE_MATCH_1 EQUAL SONAR_CLANG_FORMAT_MAJOR)
            set(found "${SONAR_CLANG_FORMAT}")
        endif()
    endif()
    set(${variable} "${found}" PARENT_SCOPE)
endfunction()

# sonar_format_test_command(<variable> [SOURCE_DIR <dir>] [EXCLUDE <regex...>])
#
# Sets <variable> to the command of a test that every C and C++ file git tracks in SOURCE_DIR (the calling project's
# source directory by default) is as clang-format writes it, by that directory's .clang-format. A file under
# third_party/ or whose path from SOURCE_DIR matches an EXCLUDE pattern is left out. Sets it to "" when no
# clang-format of the pinned version or no git checkout is found, so that a caller adds no test.
function(sonar_format_test_command variable)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "SOURCE_DIR" "EXCLUDE")
    if(NOT arg_SOURCE_DIR)
        set(arg_SOURCE_DIR "${PROJECT_SOURCE_DIR}")
    endif()
    set(${variable} "" PARENT_SCOPE)
    sonar_find_clang_format(clang_format)
    find_package(Git QUIET)
    if(NOT clang_format)
        message(STATUS "No format test for ${arg_SOURCE_DIR}: no clang-format ${SONAR_CLANG_FORMAT_MAJOR} found")
        return()
    endif()
    if(NOT GIT_FOUND OR NOT EXISTS "${arg_SOURCE_DIR}/.git")
        message(STATUS "No format test for ${arg_SOURCE_DIR}: not a git checkout")
        return()
    endif()
    # One regular expression, as a list would split the test's command.
    set(excludes "")
    foreach(pattern IN LISTS arg_EXCLUDE)
        string(APPEND excludes "|(${pattern})")
    endforeach()
    if(excludes)
        string(SUBSTRING "${excludes}" 1 -1 excludes)
    endif()
    set(${variable} "${CMAKE_COMMAND}" -DGIT=${GIT_EXECUTABLE} -DCLANG_FORMAT=${clang_format}
        -DSOURCE_DIR=${arg_SOURCE_DIR} "-DEXCLUDE=${excludes}" -P "${SONAR_DEV_TOOLS_SCRIPTS}/check_format.cmake"
        PARENT_SCOPE)
endfunction()

# sonar_add_format_test(<name> [SOURCE_DIR <dir>] [EXCLUDE <regex...>])
#
# Adds the test sonar_format_test_command describes, named <name>, when it can.
function(sonar_add_format_test name)
    sonar_format_test_command(command ${ARGN})
    if(command)
        add_test(NAME ${name} COMMAND ${command})
    endif()
endfunction()

# sonar_add_symbol_manifest(<target> [INCLUDE <patterns...>] [EXCLUDE <patterns...>])
#
# Writes "<the target's file>.slsym" after each build of an executable or shared library: the symbol manifest
# sl-dump-compare reads the target's state dumps with (dump.h). The patterns choose the variables compared, as
# sl-symbols' --include and --exclude: a name or a demangled name, or FILE:NAME for a file-local variable, so
# EXCLUDE "adapter.c:*" leaves out every file-local variable of adapter.c and no other file's of the same names.
# sl-symbols warns when more than one object's source has the file name a pattern matches by. Building the target
# builds sl-symbols and sl-dump-compare. Needs the tools in this build (SONAR_BUILD_TOOLS). sl-symbols reads ELF only,
# so for other executable formats this does nothing.
function(sonar_add_symbol_manifest target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "INCLUDE;EXCLUDE")
    if(NOT CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF")
        message(STATUS "sonar_add_symbol_manifest(${target}): no symbol manifest for ${CMAKE_EXECUTABLE_FORMAT} executables")
        return()
    endif()
    if(NOT TARGET sl-symbols OR NOT TARGET sl-dump-compare)
        message(FATAL_ERROR "sonar_add_symbol_manifest(${target}): sonarlib's tools are not built (SONAR_BUILD_TOOLS)")
    endif()
    set(patterns "")
    foreach(pattern IN LISTS arg_INCLUDE)
        list(APPEND patterns --include "${pattern}")
    endforeach()
    foreach(pattern IN LISTS arg_EXCLUDE)
        list(APPEND patterns --exclude "${pattern}")
    endforeach()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND sl-symbols ${patterns} -o "$<TARGET_FILE:${target}>.slsym" "$<TARGET_FILE:${target}>"
        COMMENT "Writing the symbol manifest of ${target}"
        VERBATIM)
    add_dependencies(${target} sl-symbols sl-dump-compare)
endfunction()
