# A port built from a decompilation it never edits (docs/steps/m7-1a.md; decisions.md D15, D48, D49): its units,
# the overlays that carry its overrides, and its include directories, from tools/port/sl_port.py.

include("${CMAKE_CURRENT_LIST_DIR}/SonarDecomp.cmake")

# Runs sl_port.py configure for the port at root, writing into out; sets <out_head> in the caller's scope to the
# decompilation's HEAD file. A function, so it finds sl_port.py beside this file wherever it is called from.
function(_sonar_port_configure prefix root out out_head)
    find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
    find_package(Git REQUIRED)
    set(tool "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/port/sl_port.py")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${tool}" configure --port "${root}" --out "${out}"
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

# sonar_port_read(PREFIX <prefix> PORT <port root>)
#
# A macro, so what it sets lands in the caller's scope: runs sl_port.py configure --out
# ${CMAKE_CURRENT_BINARY_DIR}/sl_port, which runs the decompilation's configure where needed, checks the port and
# writes the overlays and sl_port.cmake; includes that file; and reads the units with sonar_decomp_read_units. Sets
# <prefix>_DECOMP_ROOT, _OBJDIFF, _DECOMP_COMMIT, _PORT_UNITS, _PORT_REPLACED, _PORT_LEFT_OUT, _PORT_MISSING,
# _PORT_INCLUDE_DIRS, _PORT_DEPENDS and _UNIT_<name>_OVERLAY, then each unit's variables. CMake configures again when
# the port's depends change, the decompilation's HEAD moves, or a file is added to override/ or include/.
macro(sonar_port_read)
    cmake_parse_arguments(_sonar_port "" "PREFIX;PORT" "" ${ARGN})
    if(NOT _sonar_port_PREFIX OR NOT _sonar_port_PORT)
        message(FATAL_ERROR "sonar_port_read: PREFIX and PORT are required")
    endif()
    get_filename_component(_sonar_port_PORT "${_sonar_port_PORT}" ABSOLUTE)
    _sonar_port_configure(${_sonar_port_PREFIX} "${_sonar_port_PORT}" "${CMAKE_CURRENT_BINARY_DIR}/sl_port"
                          _sonar_port_head)
    include("${CMAKE_CURRENT_BINARY_DIR}/sl_port/sl_port.cmake")
    sonar_decomp_read_units(PREFIX ${_sonar_port_PREFIX} OBJDIFF "${${_sonar_port_PREFIX}_OBJDIFF}")
    file(GLOB_RECURSE _sonar_port_edits CONFIGURE_DEPENDS LIST_DIRECTORIES false
         "${_sonar_port_PORT}/override/*" "${_sonar_port_PORT}/include/*")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 ${${_sonar_port_PREFIX}_PORT_DEPENDS} "${_sonar_port_head}")
    unset(_sonar_port_edits)
    unset(_sonar_port_head)
endmacro()
