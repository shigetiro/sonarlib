# Build steps a port adds to its own targets with sonarlib's host tools.

# sonar_add_symbol_manifest(<target> [INCLUDE <patterns...>] [EXCLUDE <patterns...>])
#
# Writes "<the target's file>.slsym" after each build of an executable or shared library: the symbol manifest
# sl-dump-compare reads the target's state dumps with (dump.h). The patterns choose the variables compared, as
# sl-symbols' --include and --exclude. Needs the tools in this build (SONAR_BUILD_TOOLS). sl-symbols reads ELF only,
# so for other executable formats this does nothing.
function(sonar_add_symbol_manifest target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "INCLUDE;EXCLUDE")
    if(NOT CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF")
        message(STATUS "sonar_add_symbol_manifest(${target}): no symbol manifest for ${CMAKE_EXECUTABLE_FORMAT} executables")
        return()
    endif()
    if(NOT TARGET sl-symbols)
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
    add_dependencies(${target} sl-symbols)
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
