# SPDX-License-Identifier: GPL-3.0-or-later
# cmake -DPROBE=<probe> -DDIR=<the profile's directory> -DCOMPILER=<GNU or Clang> -P profile_exit_check.cmake
#
# A profile-generating build's run that ends by _Exit, then one that ends by _exit, each writes its counts: without
# the wrappers neither would, since both skip the exit handlers that write them.
cmake_minimum_required(VERSION 3.25)
foreach(mode _Exit _exit)
    if(COMPILER STREQUAL "GNU")
        file(GLOB_RECURSE old "${DIR}/*profile_exit_probe.c.gcda")
        if(old)
            file(REMOVE ${old})
        endif()
        execute_process(COMMAND "${PROBE}" ${mode} RESULT_VARIABLE result)
        file(GLOB_RECURSE written "${DIR}/*profile_exit_probe.c.gcda")
    else()
        set(file "${DIR}/profile_exit_probe${mode}.profraw")
        file(REMOVE "${file}")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env "LLVM_PROFILE_FILE=${file}" "${PROBE}" ${mode}
            RESULT_VARIABLE result)
        file(GLOB written "${file}")
    endif()
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "The probe ending by ${mode} returned ${result}")
    endif()
    if(NOT written)
        message(FATAL_ERROR "The probe ending by ${mode} wrote no counts in ${DIR}")
    endif()
    message(STATUS "${mode}: the counts written, ${written}")
endforeach()
