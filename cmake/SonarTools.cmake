# Build steps a port adds to its own targets with sonarlib's host tools.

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

# sonar_add_schema(<target> <schema> PREFIX <prefix> [LANGUAGE C|CXX] [INCLUDES <headers...>])
#
# Runs sl-schema on <schema> whenever it changes and adds the converters it writes to <target>, compiled as LANGUAGE,
# C by default: "<prefix>_<Name>_from_console" and "<prefix>_<Name>_to_console" for each structure (porting-model.md,
# Data). CXX is for structure types only a C++ compiler reads, such as a class's nested structure. The header is named
# after the schema's file ("anim.schema.h" for "anim.schema"), so it never shadows a port header of the schema's own
# name; it includes each of INCLUDES for the port's structures, and the target finds it on its include path. Needs the
# tools in this build (SONAR_BUILD_TOOLS).
function(sonar_add_schema target schema)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "PREFIX;LANGUAGE" "INCLUDES")
    if(NOT TARGET sl-schema)
        message(FATAL_ERROR "sonar_add_schema(${target}): sonarlib's tools are not built (SONAR_BUILD_TOOLS)")
    endif()
    if(NOT arg_PREFIX)
        message(FATAL_ERROR "sonar_add_schema(${target}): give PREFIX")
    endif()
    if(NOT arg_LANGUAGE)
        set(arg_LANGUAGE C)
    elseif(NOT arg_LANGUAGE MATCHES "^(C|CXX)$")
        message(FATAL_ERROR "sonar_add_schema(${target}): LANGUAGE is C or CXX, not ${arg_LANGUAGE}")
    endif()
    get_filename_component(schema "${schema}" ABSOLUTE)
    get_filename_component(name "${schema}" NAME)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/${target}_schema")
    set(includes "")
    foreach(header IN LISTS arg_INCLUDES)
        list(APPEND includes --include "${header}")
    endforeach()
    add_custom_command(OUTPUT "${dir}/${name}.c" "${dir}/${name}.h"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
        COMMAND sl-schema "${schema}" -o "${dir}/${name}.c" -H "${dir}/${name}.h" --prefix "${arg_PREFIX}" ${includes}
        DEPENDS "${schema}" sl-schema
        COMMENT "Writing the converters of ${name}"
        VERBATIM)
    target_sources(${target} PRIVATE "${dir}/${name}.c" "${dir}/${name}.h")
    set_source_files_properties("${dir}/${name}.c" TARGET_DIRECTORY ${target} PROPERTIES LANGUAGE ${arg_LANGUAGE})
    target_include_directories(${target} PRIVATE "${dir}")
endfunction()

# _sonar_find_gdb_python(<gdb variable> <missing variable>)
#
# Sets <gdb variable> to gdb, found once per build directory, and <missing variable> to what is missing to run
# tools/schema/dwarf_check.py: "gdb" or "gdb's Python", or "" with both.
function(_sonar_find_gdb_python gdb_var missing_var)
    find_program(SONAR_GDB NAMES gdb)
    mark_as_advanced(SONAR_GDB)
    if(NOT SONAR_GDB)
        set(${missing_var} "gdb" PARENT_SCOPE)
        return()
    endif()
    if(NOT _SONAR_GDB_PYTHON_OF STREQUAL SONAR_GDB)
        execute_process(COMMAND "${SONAR_GDB}" -batch -nx -ex "python print(1)"
                        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_QUIET)
        if(result EQUAL 0 AND output MATCHES "^1")
            set(python ON)
        else()
            set(python OFF)
        endif()
        set(_SONAR_GDB_PYTHON ${python} CACHE INTERNAL "whether _SONAR_GDB_PYTHON_OF runs Python")
        set(_SONAR_GDB_PYTHON_OF "${SONAR_GDB}" CACHE INTERNAL "the gdb _SONAR_GDB_PYTHON is for")
    endif()
    set(${gdb_var} "${SONAR_GDB}" PARENT_SCOPE)
    if(_SONAR_GDB_PYTHON)
        set(${missing_var} "" PARENT_SCOPE)
    else()
        set(${missing_var} "gdb's Python" PARENT_SCOPE)
    endif()
endfunction()

# sonar_add_schema_check(<test> <schema> TARGET <target> [PORT_CONVERTS <ctype>.<path>...])
#
# Adds the test <test>, which checks each `same` structure of <schema> against the C type it names in <target>'s DWARF
# (porting-model.md, Data): tools/schema/dwarf_check.py, run in gdb's Python on the target's file and the schema as
# `sl-schema --describe` writes it. It fails on a member no line names, a field's element size or counts, a structure
# field's type, a bits line that is not the C bit-fields' run, two lines naming one member, and a schema with no
# `same` structure. PORT_CONVERTS lists the members the port converts in its own code, each as its C type, as the
# schema names it, and its member path; the check skips them, and fails on one the type does not have. The target
# needs debug information (Debug or RelWithDebInfo). Without gdb or gdb's Python, no test is added and a configure
# message names what is missing. Needs the tools in this build (SONAR_BUILD_TOOLS).
function(sonar_add_schema_check test schema)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "TARGET" "PORT_CONVERTS")
    if(NOT TARGET sl-schema)
        message(FATAL_ERROR "sonar_add_schema_check(${test}): sonarlib's tools are not built (SONAR_BUILD_TOOLS)")
    endif()
    if(NOT arg_TARGET)
        message(FATAL_ERROR "sonar_add_schema_check(${test}): give TARGET")
    endif()
    _sonar_find_gdb_python(gdb missing)
    if(missing)
        message(STATUS "sonar_add_schema_check(${test}): no test, since ${missing} is not found")
        return()
    endif()
    get_filename_component(schema "${schema}" ABSOLUTE)
    get_filename_component(name "${schema}" NAME)
    set(description "${CMAKE_CURRENT_BINARY_DIR}/${test}.describe")
    add_custom_command(OUTPUT "${description}"
        COMMAND sl-schema --describe "${schema}" -o "${description}"
        DEPENDS "${schema}" sl-schema
        COMMENT "Describing ${name} for ${test}"
        VERBATIM)
    add_custom_target(${test}_description ALL DEPENDS "${description}")
    add_test(NAME ${test}
        COMMAND "${gdb}" -batch -nx -iex "set debuginfod enabled off"
                -x "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/schema/dwarf_check.py"
                --args "$<TARGET_FILE:${arg_TARGET}>" "${description}" ${arg_PORT_CONVERTS})
endfunction()
