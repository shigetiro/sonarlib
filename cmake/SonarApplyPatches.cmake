# SPDX-License-Identifier: GPL-3.0-or-later
# Applies every PATCH_DIR/*.patch to SOURCE_DIR in name order, with git apply outside any repository: FetchContent's
# patch step for a pinned third-party release (cmake/SonarSdl3.cmake). A patch whose name matches the regular
# expression SKIP, if given, is left out. A patch already applied is skipped, so the step can run again on the same
# tree; one that applies neither way stops the configure.
#   cmake -DGIT_EXECUTABLE=git -DPATCH_DIR=<patches> [-DSKIP=<regex>] -DSOURCE_DIR=<tree> -P SonarApplyPatches.cmake
cmake_minimum_required(VERSION 3.25)

foreach(_var GIT_EXECUTABLE PATCH_DIR SOURCE_DIR)
    if(NOT DEFINED ${_var})
        message(FATAL_ERROR "SonarApplyPatches: ${_var} is not set")
    endif()
endforeach()

file(REAL_PATH "${SOURCE_DIR}" _tree)
# The tree sits inside sonarlib's build folder, often inside a git checkout: git must not take it for part of that
# repository, or it would silently skip patch paths outside the build subdirectory. GIT_CEILING_DIRECTORIES fails when
# native Windows CMake invokes MSYS2/POSIX git (drive colons split the list), so isolate ${_tree} as its own temporary
# repository for the duration of git apply.
set(_temp_git FALSE)
if(NOT EXISTS "${_tree}/.git")
    execute_process(COMMAND "${GIT_EXECUTABLE}" init -q
                    WORKING_DIRECTORY "${_tree}" RESULT_VARIABLE _init_res ERROR_VARIABLE _init_err)
    if(NOT _init_res EQUAL 0)
        message(FATAL_ERROR "SonarApplyPatches: git init failed in ${_tree}:\n${_init_err}")
    endif()
    set(_temp_git TRUE)
endif()

file(GLOB _patches "${PATCH_DIR}/*.patch")
if(DEFINED SKIP)
    list(FILTER _patches EXCLUDE REGEX "${SKIP}[^/]*$")
endif()
list(SORT _patches)
if(NOT _patches)
    if(_temp_git)
        file(REMOVE_RECURSE "${_tree}/.git")
    endif()
    message(FATAL_ERROR "SonarApplyPatches: no patches in ${PATCH_DIR}")
endif()
foreach(_patch IN LISTS _patches)
    get_filename_component(_name "${_patch}" NAME)
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change --ignore-whitespace --check --reverse "${_patch}"
                    WORKING_DIRECTORY "${_tree}" RESULT_VARIABLE _applied OUTPUT_QUIET ERROR_QUIET)
    if(_applied EQUAL 0)
        message(STATUS "${_name}: already applied")
        continue()
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" apply --ignore-space-change --ignore-whitespace "${_patch}"
                    WORKING_DIRECTORY "${_tree}" RESULT_VARIABLE _result ERROR_VARIABLE _error)
    if(NOT _result EQUAL 0)
        if(_temp_git)
            file(REMOVE_RECURSE "${_tree}/.git")
        endif()
        message(FATAL_ERROR "SonarApplyPatches: ${_name} does not apply to ${_tree}:\n${_error}")
    endif()
    message(STATUS "${_name}: applied")
endforeach()
if(_temp_git)
    file(REMOVE_RECURSE "${_tree}/.git")
endif()
