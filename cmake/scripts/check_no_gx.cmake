# SPDX-License-Identifier: GPL-3.0-or-later
# The kits_no_gx test: no kit calls or defines a GX function, or reaches the GX front end. A kit builds core's
# materials and draws itself; GX's interface stays the game's, and the front end is a test scaffold.
#
# cmake -DNM=<nm> -DLIBRARIES=<the kits' static libraries, joined with |> -P check_no_gx.cmake
cmake_minimum_required(VERSION 3.25)

string(REPLACE "|" ";" libraries "${LIBRARIES}")
if(NOT libraries)
    message(FATAL_ERROR "kits_no_gx: no libraries given")
endif()
set(found "")
foreach(library IN LISTS libraries)
    execute_process(COMMAND "${NM}" -P "${library}" RESULT_VARIABLE result OUTPUT_VARIABLE output
                    ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "kits_no_gx: ${NM} could not read ${library} (${result}):\n${error}")
    endif()
    # Each line is "name type [value size]"; members' headers end in a colon. GX's functions are GX and a capital,
    # with C linkage; the front end's are sl_gxf_.
    string(REPLACE "\n" ";" lines "${output}")
    set(symbols 0)
    foreach(line IN LISTS lines)
        if(line MATCHES "^([^ ]+) [A-Za-z]")
            math(EXPR symbols "${symbols} + 1")
            if(CMAKE_MATCH_1 MATCHES "^_?(GX[A-Z]|sl_gxf_)")
                get_filename_component(name "${library}" NAME)
                list(APPEND found "${name}: ${line}")
            endif()
        endif()
    endforeach()
    # A library nm reads as empty proves nothing: an object it cannot see into would read the same.
    if(symbols EQUAL 0)
        message(FATAL_ERROR "kits_no_gx: ${NM} lists no symbols in ${library}")
    endif()
endforeach()
if(found)
    list(JOIN found "\n  " text)
    message(FATAL_ERROR "kits_no_gx: kits name GX's functions or the GX front end's:\n  ${text}")
endif()
list(LENGTH libraries count)
message(STATUS "kits_no_gx: ${count} kits, no GX name")
