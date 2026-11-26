# SPDX-License-Identifier: GPL-3.0-or-later
# A port's build from a decompilation's units: which sources it compiles, and the flags of the original build that
# change what the code means.

# sonar_decomp_read_units(PREFIX <prefix> OBJDIFF <objdiff.json>)
#
# Reads the units of a decompilation built with decomp-toolkit's project template from the objdiff.json its configure
# step writes, through cmake/scripts/decomp_units.py (Python 3, which those builds need anyway). Sets, in the caller's
# scope:
#
#   <prefix>_UNITS                 every unit's name, such as "foresta/game/m_play"
#   <prefix>_UNIT_<name>_SOURCE    its source, relative to the decompilation's root; empty for a unit not decompiled
#   <prefix>_UNIT_<name>_LANGUAGE  C, CXX or ASM
#   <prefix>_UNIT_<name>_CHAR      SIGNED or UNSIGNED: plain char's signedness, or empty for the compiler's default
#   <prefix>_UNIT_<name>_FP_CONTRACT  ON, OFF or empty: whether the original fused multiply-adds
#   <prefix>_UNIT_<name>_DEFINES   the unit's macros in order, NAME or NAME=VALUE, and -NAME for one undefined
#   <prefix>_UNIT_<name>_COMPLETE  TRUE when the unit matches
#
# Configuring again reads the file again when it changes.
function(sonar_decomp_read_units)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "PREFIX;OBJDIFF" "")
    if(NOT arg_PREFIX OR NOT arg_OBJDIFF)
        message(FATAL_ERROR "sonar_decomp_read_units: PREFIX and OBJDIFF are required")
    endif()
    if(NOT EXISTS "${arg_OBJDIFF}")
        message(FATAL_ERROR "sonar_decomp_read_units: ${arg_OBJDIFF} does not exist; run the decompilation's "
                            "configure step first")
    endif()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/scripts/decomp_units.py")
    set(out "${CMAKE_CURRENT_BINARY_DIR}/sonar_decomp/${arg_PREFIX}_units.cmake")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sonar_decomp")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${script}" "${arg_OBJDIFF}" "${arg_PREFIX}"
                            "${out}"
                    RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "sonar_decomp_read_units: reading ${arg_OBJDIFF} failed")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${arg_OBJDIFF}" "${script}")
    include("${out}")
    foreach(name IN LISTS ${arg_PREFIX}_UNITS)
        foreach(field SOURCE LANGUAGE CHAR FP_CONTRACT DEFINES COMPLETE)
            set(${arg_PREFIX}_UNIT_${name}_${field} "${${arg_PREFIX}_UNIT_${name}_${field}}" PARENT_SCOPE)
        endforeach()
    endforeach()
    set(${arg_PREFIX}_UNITS "${${arg_PREFIX}_UNITS}" PARENT_SCOPE)
endfunction()

# sonar_decomp_add_units(<target> PREFIX <prefix> ROOT <decomp root> UNITS <name>... [DROP_DEFINES <macro>...])
#
# Adds the units' sources to a target, read by sonar_decomp_read_units, each with its char signedness and its macros,
# and without CMake's scan for C++20 modules, which decompiled code has none of. C units compile as gnu17 on GCC and
# Clang: decompiled C is older than C23, which made f() mean f(void).
# A unit with <prefix>_UNIT_<name>_OVERLAY, which sonar_port_read sets, compiles that file in place of its source.
# DROP_DEFINES leaves out macros that select the matching build, such as MUST_MATCH. Host contraction stays off whatever
# the original did, so FP_CONTRACT is not applied. Units without a source, and assembly units, are an error: a port
# leaves them out or substitutes its own file.
function(sonar_decomp_add_units target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "PREFIX;ROOT" "UNITS;DROP_DEFINES")
    if(NOT arg_PREFIX OR NOT arg_ROOT)
        message(FATAL_ERROR "sonar_decomp_add_units(${target}): PREFIX and ROOT are required")
    endif()
    if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        set(signed_char "")
        set(unsigned_char "/J")
    else()
        set(signed_char "-fsigned-char")
        set(unsigned_char "-funsigned-char")
    endif()
    set(sources "")
    foreach(name IN LISTS arg_UNITS)
        set(key ${arg_PREFIX}_UNIT_${name})
        if(NOT DEFINED ${key}_SOURCE)
            message(FATAL_ERROR "sonar_decomp_add_units(${target}): no unit ${name}")
        endif()
        if(${key}_SOURCE STREQUAL "" OR ${key}_LANGUAGE STREQUAL "ASM" OR ${key}_LANGUAGE STREQUAL "")
            message(FATAL_ERROR "sonar_decomp_add_units(${target}): ${name} has no C or C++ source; leave it out or "
                                "substitute a port file")
        endif()
        # A port's overlay (SonarPort.cmake) carries its overrides in place of the source.
        if(DEFINED ${key}_OVERLAY)
            set(source "${${key}_OVERLAY}")
        else()
            set(source "${arg_ROOT}/${${key}_SOURCE}")
        endif()
        set(defines "")
        set(undefines "")
        foreach(define IN LISTS ${key}_DEFINES)
            string(REGEX REPLACE "=.*" "" macro "${define}")
            string(REGEX REPLACE "^-" "" macro "${macro}")
            if(macro IN_LIST arg_DROP_DEFINES)
                continue()
            endif()
            if(define MATCHES "^-")
                list(APPEND undefines "${macro}")
                list(REMOVE_ITEM defines "${macro}")
                list(FILTER defines EXCLUDE REGEX "^${macro}=")
            else()
                list(REMOVE_ITEM undefines "${macro}")
                list(APPEND defines "${define}")
            endif()
        endforeach()
        set(options "")
        if(${key}_LANGUAGE STREQUAL "C" AND NOT CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            list(APPEND options -std=gnu17)
        endif()
        if(${key}_CHAR STREQUAL "SIGNED")
            list(APPEND options ${signed_char})
        elseif(${key}_CHAR STREQUAL "UNSIGNED")
            list(APPEND options ${unsigned_char})
        endif()
        foreach(macro IN LISTS undefines)
            list(APPEND options "-U${macro}")
        endforeach()
        # The layout pass (SonarPort.cmake) names fields by __builtin_offsetof in classes that are not standard-layout,
        # which GCC and Clang lay out as their ABIs say and warn of. A class with a virtual base is not one it names.
        if(${key}_LANGUAGE STREQUAL "CXX" AND "layout" IN_LIST ${arg_PREFIX}_REWRITE_PASSES
           AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            list(APPEND options -Wno-invalid-offsetof)
        endif()
        set_source_files_properties("${source}" TARGET_DIRECTORY ${target} PROPERTIES
            LANGUAGE ${${key}_LANGUAGE}
            COMPILE_DEFINITIONS "${defines}"
            COMPILE_OPTIONS "${options}"
            CXX_SCAN_FOR_MODULES OFF)
        list(APPEND sources "${source}")
    endforeach()
    target_sources(${target} PRIVATE ${sources})
    # A port's rewrite passes (SonarPort.cmake) write the units' files before any compiles.
    if(TARGET ${arg_PREFIX}_rewrite)
        add_dependencies(${target} ${arg_PREFIX}_rewrite)
    endif()
endfunction()
