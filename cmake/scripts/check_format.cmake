# SPDX-License-Identifier: GPL-3.0-or-later
# Checks that every C and C++ file git tracks is as clang-format writes it, by the repository's .clang-format. A file
# under third_party/ or matching the regular expression EXCLUDE is left out. Run as a unit test:
# cmake -DGIT=<git> -DCLANG_FORMAT=<clang-format> -DSOURCE_DIR=<repo> [-DEXCLUDE=<regex>] -P check_format.cmake
cmake_minimum_required(VERSION 3.25)

execute_process(COMMAND "${GIT}" -c core.quotePath=false ls-files -- "*.c" "*.cc" "*.cpp" "*.h" "*.hpp" "*.inl"
                WORKING_DIRECTORY "${SOURCE_DIR}" OUTPUT_VARIABLE listing RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "format: git ls-files failed")
endif()
string(REPLACE "\n" ";" files "${listing}")

set(checked "")
foreach(path IN LISTS files)
    if(path STREQUAL "" OR path MATCHES "^third_party/")
        continue()
    endif()
    if(EXCLUDE AND path MATCHES "${EXCLUDE}")
        continue()
    endif()
    list(APPEND checked "${path}")
endforeach()

list(LENGTH checked count)
set(bad "")
# In batches of 100, so that no command line grows past what a host takes.
set(start 0)
while(start LESS count)
    list(SUBLIST checked ${start} 100 batch)
    math(EXPR start "${start} + 100")
    execute_process(COMMAND "${CLANG_FORMAT}" --dry-run --Werror ${batch} WORKING_DIRECTORY "${SOURCE_DIR}"
                    RESULT_VARIABLE result ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        string(REGEX MATCHALL "[^\n]+: error: code should be clang-formatted" lines "${errors}")
        if(NOT lines)
            message(FATAL_ERROR "format: ${CLANG_FORMAT} failed:\n${errors}")
        endif()
        foreach(line IN LISTS lines)
            string(REGEX REPLACE ":[0-9]+:[0-9]+: error: code should be clang-formatted$" "" file "${line}")
            list(APPEND bad "${file}")
        endforeach()
    endif()
endwhile()

if(bad)
    list(REMOVE_DUPLICATES bad)
    list(JOIN bad "\n  " shown)
    message(FATAL_ERROR "format: not as clang-format writes them (clang-format -i <file>):\n  ${shown}")
endif()
message(STATUS "format: ${count} files as clang-format writes them")
