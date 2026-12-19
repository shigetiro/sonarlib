# SPDX-License-Identifier: GPL-3.0-or-later
# State dumps on the tick30 test program: two runs dump the same tick and compare equal, and a run with a planted
# divergence is reported by the name of the variable it changed.
#
# cmake -DTICK30=<exe> -DCOMPARE=<sl-dump-compare> -DWORK_DIR=<dir> -P dump_tick30.cmake
cmake_minimum_required(VERSION 3.25)

foreach(var TICK30 COMPARE WORK_DIR)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "dump_tick30.cmake: ${var} is not set")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")

function(run_tick30 name)
    execute_process(
        COMMAND "${TICK30}" --deterministic --ticks 60 --dump "${WORK_DIR}/${name}" --dump-tick 40 ${ARGN}
        RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors)
    if(NOT result EQUAL 0 OR NOT EXISTS "${WORK_DIR}/${name}/tick30.sldump")
        message(FATAL_ERROR "tick30 ${ARGN} failed (${result}): ${errors}")
    endif()
endfunction()

function(compare a b expected out)
    execute_process(
        COMMAND "${COMPARE}" --symbols "${TICK30}.slsym" "${WORK_DIR}/${a}/tick30.sldump"
                "${WORK_DIR}/${b}/tick30.sldump"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    message(STATUS "sl-dump-compare ${a} ${b}:\n${output}${errors}")
    if(NOT result EQUAL expected)
        message(FATAL_ERROR "sl-dump-compare ${a} ${b} exited ${result}, expected ${expected}")
    endif()
    set(${out} "${output}" PARENT_SCOPE)
endfunction()

run_tick30(a)
run_tick30(b)
run_tick30(planted --plant 20)

compare(a b 0 output)
compare(a planted 1 output)
if(NOT output MATCHES "first difference: tick30_jumps at \\+0x0 of 4 bytes")
    message(FATAL_ERROR "the planted divergence was not reported as tick30_jumps")
endif()
if(NOT output MATCHES "summary: 1 of 5 variables differ")
    message(FATAL_ERROR "variables other than tick30_jumps were reported")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
