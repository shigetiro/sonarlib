# SPDX-License-Identifier: GPL-3.0-or-later
# A port built from a decompilation it never edits: its units, the overlays that carry its overrides, and its include
# directories, from tools/port/sl_port.py.

include("${CMAKE_CURRENT_LIST_DIR}/SonarDecomp.cmake")

# Runs sl_port.py configure for the port at root, writing into out, with a --rewrite for each of the passes; sets
# <out_head> in the caller's scope to the decompilation's HEAD file. A function, so it finds sl_port.py beside this
# file wherever it is called from.
function(_sonar_port_configure prefix root out out_head passes)
    find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
    find_package(Git REQUIRED)
    set(tool "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/port/sl_port.py")
    set(rewrite "")
    foreach(pass IN LISTS passes)
        list(APPEND rewrite --rewrite ${pass})
    endforeach()
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${tool}" configure --port "${root}" --out "${out}" ${rewrite}
                    RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "sonar_port_read(${prefix}): sl_port.py configure failed for ${root}")
    endif()
    include("${out}/sl_port.cmake")
    if(NOT DEFINED ${prefix}_DECOMP_ROOT)
        message(FATAL_ERROR "sonar_port_read: PREFIX ${prefix} is not port.toml's port.prefix")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --git-path HEAD
                    WORKING_DIRECTORY "${${prefix}_DECOMP_ROOT}"
                    OUTPUT_VARIABLE head OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "sonar_port_read(${prefix}): ${${prefix}_DECOMP_ROOT} is not a git repository")
    endif()
    get_filename_component(head "${head}" ABSOLUTE BASE_DIR "${${prefix}_DECOMP_ROOT}")
    set(${out_head} "${head}" PARENT_SCOPE)
endfunction()

# The build step that runs the port's rewrite passes, sl_port.py rewrite, before any unit compiles, and the target
# <prefix>_rewrite that runs it. It reads compile_commands.json, writes every unit's file in out/tree/ and each pass's
# report, and runs again when a file its parses read changes.
function(_sonar_port_rewrite prefix root out)
    find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
    set(tools "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/port")
    file(GLOB sources "${tools}/sl_port.py" "${tools}/slport/*.py")
    set(passes "")
    foreach(pass IN LISTS ${prefix}_REWRITE_PASSES)
        list(APPEND passes --pass ${pass})
    endforeach()
    # CMake writes compile_commands.json again at each configure, its text the same, so the step reads a copy that
    # changes only with it: a port that configures before each build does not run its passes again for nothing.
    set(commands "${out}/rewrite/compile_commands.json")
    add_custom_command(OUTPUT "${commands}"
                       COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_BINARY_DIR}/compile_commands.json"
                               "${commands}"
                       DEPENDS "${CMAKE_BINARY_DIR}/compile_commands.json"
                       VERBATIM)
    list(JOIN ${prefix}_REWRITE_PASSES ", " names)
    add_custom_command(OUTPUT ${${prefix}_REWRITE_OUTPUTS}
                       COMMAND "${Python3_EXECUTABLE}" "${tools}/sl_port.py" rewrite --port "${root}" --out "${out}"
                               ${passes} "${commands}"
                       DEPENDS "${commands}" ${${prefix}_PORT_DEPENDS} ${sources}
                       DEPFILE "${${prefix}_REWRITE_DEPFILE}"
                       COMMENT "sl_port: rewrite passes ${names}"
                       VERBATIM)
    add_custom_target(${prefix}_rewrite DEPENDS ${${prefix}_REWRITE_OUTPUTS})
endfunction()

# sonar_port_read(PREFIX <prefix> PORT <port root> [REWRITE <pass>...])
#
# A macro, so what it sets lands in the caller's scope: runs sl_port.py configure --out
# ${CMAKE_CURRENT_BINARY_DIR}/sl_port, which runs the decompilation's configure where needed, checks the port and
# writes the overlays and sl_port.cmake; includes that file; and reads the units with sonar_decomp_read_units. Sets
# <prefix>_DECOMP_ROOT, _OBJDIFF, _DECOMP_COMMIT, _PORT_UNITS, _PORT_REPLACED, _PORT_LEFT_OUT, _PORT_MISSING,
# _PORT_INCLUDE_DIRS, _PORT_DEPENDS, _REWRITE_PASSES, _REWRITE_OUTPUTS, _REWRITE_DEPFILE and _UNIT_<name>_OVERLAY,
# then each unit's variables. CMake configures again when the port's depends change, the decompilation's HEAD moves,
# or a file is added to override/ or include/.
#
# With REWRITE, every unit compiles from its file in the overlay tree, which a build step writes with the passes'
# edits (sl_port.py rewrite, needing libclang's Python bindings): the target <prefix>_rewrite, which
# sonar_decomp_add_units makes each target depend on. It turns CMAKE_EXPORT_COMPILE_COMMANDS on, which the step
# reads, for the targets made after it.
macro(sonar_port_read)
    cmake_parse_arguments(_sonar_port "" "PREFIX;PORT" "REWRITE" ${ARGN})
    if(NOT _sonar_port_PREFIX OR NOT _sonar_port_PORT)
        message(FATAL_ERROR "sonar_port_read: PREFIX and PORT are required")
    endif()
    get_filename_component(_sonar_port_PORT "${_sonar_port_PORT}" ABSOLUTE)
    _sonar_port_configure(${_sonar_port_PREFIX} "${_sonar_port_PORT}" "${CMAKE_CURRENT_BINARY_DIR}/sl_port"
                          _sonar_port_head "${_sonar_port_REWRITE}")
    include("${CMAKE_CURRENT_BINARY_DIR}/sl_port/sl_port.cmake")
    if(${_sonar_port_PREFIX}_REWRITE_PASSES)
        set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
        _sonar_port_rewrite(${_sonar_port_PREFIX} "${_sonar_port_PORT}" "${CMAKE_CURRENT_BINARY_DIR}/sl_port")
    endif()
    sonar_decomp_read_units(PREFIX ${_sonar_port_PREFIX} OBJDIFF "${${_sonar_port_PREFIX}_OBJDIFF}")
    file(GLOB_RECURSE _sonar_port_edits CONFIGURE_DEPENDS LIST_DIRECTORIES false
         "${_sonar_port_PORT}/override/*" "${_sonar_port_PORT}/include/*")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 ${${_sonar_port_PREFIX}_PORT_DEPENDS} "${_sonar_port_head}")
    unset(_sonar_port_edits)
    unset(_sonar_port_head)
endmacro()
