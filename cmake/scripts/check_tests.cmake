# SPDX-License-Identifier: GPL-3.0-or-later
# Runs every registered test, then fails unless each test in the manifest ran and passed.
# A test that exists but did not run (filtered out, missing executable, disabled) counts as a failure, so
# "test exists" is never mistaken for "test passes".
#
# Inputs: CTEST, BUILD_DIR, CONFIG, MANIFEST.
cmake_minimum_required(VERSION 3.25)

set(results "${BUILD_DIR}/sonar-test-results.xml")
file(REMOVE "${results}")
execute_process(
    COMMAND "${CTEST}" --test-dir "${BUILD_DIR}" -C "${CONFIG}" --output-on-failure --output-junit "${results}"
    RESULT_VARIABLE ctest_result)

file(STRINGS "${MANIFEST}" registered)
if(NOT EXISTS "${results}")
    message(FATAL_ERROR "ctest wrote no results (exit ${ctest_result})")
endif()
file(READ "${results}" xml)

set(problems "")
set(passed 0)
foreach(name IN LISTS registered)
    if(name STREQUAL "")
        continue()
    endif()
    string(REGEX MATCH "<testcase name=\"${name}\"[^>]*status=\"([a-z]+)\"" found "${xml}")
    if(NOT found)
        list(APPEND problems "${name}: never ran")
    elseif(NOT CMAKE_MATCH_1 STREQUAL "run")
        list(APPEND problems "${name}: ${CMAKE_MATCH_1}")
    elseif(found MATCHES "<testcase [^>]*>[ \t\r\n]*<failure")
        list(APPEND problems "${name}: failed")
    else()
        string(FIND "${xml}" "${found}" at)
        string(SUBSTRING "${xml}" ${at} 4096 tail)
        string(REGEX MATCH "^<testcase[^>]*>[ \t\r\n]*<(failure|skipped)" bad "${tail}")
        if(bad)
            list(APPEND problems "${name}: ${CMAKE_MATCH_1}")
        else()
            math(EXPR passed "${passed} + 1")
        endif()
    endif()
endforeach()

list(LENGTH registered total)
if(problems OR NOT ctest_result EQUAL 0)
    list(JOIN problems "\n  " text)
    message(FATAL_ERROR "check-tests: ${passed} of ${total} registered tests ran and passed\n  ${text}")
endif()
message(STATUS "check-tests: all ${total} registered tests ran and passed")
