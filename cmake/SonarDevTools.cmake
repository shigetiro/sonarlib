# SPDX-License-Identifier: GPL-3.0-or-later
# Build steps a port adds with sonarlib's development tools, which build with sonarlib as a subdirectory and do not
# install, like the headers in sonar/dev/.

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
