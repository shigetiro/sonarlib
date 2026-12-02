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

# sonar_port_tree_lock(<test>...)
#
# The tests given change the build's tree while ctest runs: they build a target in it, or run sl_port.py on its sl_port
# folder, whose reports, depfile and caches the commands write in place. Each takes ctest's RESOURCE_LOCK named by the
# tree, so a parallel ctest (-j) runs them one at a time and every other test beside them. The tests of
# sonar_port_declarations and sonar_port_puns take it; a port gives it to its own such tests.
function(sonar_port_tree_lock)
    if(ARGC GREATER 0)
        set_property(TEST ${ARGN} APPEND PROPERTY RESOURCE_LOCK "sonar_port_tree:${CMAKE_BINARY_DIR}")
    endif()
endfunction()

# sonar_port_declarations(NAME <test> TARGETS <target>... REVIEWED <file> [JOBS <n>])
#
# The test <test>: no declaration of a name in one of the targets' units disagrees with another's, but those the
# reviewed list names (sl_port.py declarations). With GCC 15 or later, each target's units compile with GCC's LTO
# bytecode beside their code (-flto -ffat-lto-objects), and each program that links one links that code
# without LTO (-fno-lto, as the targets' usage requirement). The target <test>_link, out of the build's default, joins
# their bytecode in a relocatable LTO link, JOBS jobs at once (default 4), with -Wlto-type-mismatch and -Wodr, writing
# the link's diagnostics to <test>.sarif and no program. The test <test>_link builds it and <test> reads that file. By
# another compiler, <test> is there and skipped: GCC's LTO is what compares the units' declarations. The targets are
# OBJECT libraries, or static ones, whose objects are what their programs link.
function(sonar_port_declarations)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "NAME;REVIEWED;JOBS" "TARGETS")
    if(NOT arg_NAME OR NOT arg_TARGETS OR NOT arg_REVIEWED)
        message(FATAL_ERROR "sonar_port_declarations: NAME, TARGETS and REVIEWED are required")
    endif()
    if(NOT arg_JOBS)
        set(arg_JOBS 4)
    endif()
    get_filename_component(reviewed "${arg_REVIEWED}" ABSOLUTE)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
       OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15)
        add_test(NAME ${arg_NAME} COMMAND "${CMAKE_COMMAND}" -E echo
                 "${arg_NAME}: skipped, GCC 15 or later's LTO compares the declarations, and this build is "
                 "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
        set_tests_properties(${arg_NAME} PROPERTIES SKIP_REGULAR_EXPRESSION "${arg_NAME}: skipped, ")
        return()
    endif()
    find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
    set(objects "")
    foreach(target IN LISTS arg_TARGETS)
        target_compile_options(${target} PRIVATE -flto -ffat-lto-objects)
        target_link_options(${target} INTERFACE -fno-lto)
        list(APPEND objects "$<TARGET_OBJECTS:${target}>")
    endforeach()
    # The objects by a response file, as a game's are too many for one command line.
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/${arg_NAME}")
    file(GENERATE OUTPUT "${dir}/objects.rsp" CONTENT "\"$<JOIN:${objects},\"\n\">\"\n")
    set(sarif "${dir}/${arg_NAME}.sarif")
    add_custom_command(OUTPUT "${sarif}"
                       COMMAND "${CMAKE_COMMAND}" -E rm -f "${sarif}"
                       COMMAND "${CMAKE_CXX_COMPILER}" -r -flinker-output=rel -nostdlib -flto=${arg_JOBS}
                               -Wlto-type-mismatch -Wodr -fdiagnostics-add-output=sarif:file=${sarif}
                               "@${dir}/objects.rsp" -o "${dir}/joined.o"
                       COMMAND "${CMAKE_COMMAND}" -E rm -f "${dir}/joined.o"
                       DEPENDS ${arg_TARGETS} ${objects} "${dir}/objects.rsp"
                       WORKING_DIRECTORY "${dir}"
                       COMMENT "Joining the bytecode of ${arg_TARGETS} by GCC's LTO for ${arg_NAME}"
                       VERBATIM)
    add_custom_target(${arg_NAME}_link DEPENDS "${sarif}")
    add_test(NAME ${arg_NAME}_link COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ${arg_NAME}_link)
    set_tests_properties(${arg_NAME}_link PROPERTIES FIXTURES_SETUP ${arg_NAME}_sarif)
    set(tool "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/port/sl_port.py")
    add_test(NAME ${arg_NAME} COMMAND "${Python3_EXECUTABLE}" "${tool}" --port "${CMAKE_CURRENT_SOURCE_DIR}"
             declarations --reviewed "${reviewed}" --out "${CMAKE_CURRENT_BINARY_DIR}/sl_port" "${sarif}")
    set_tests_properties(${arg_NAME} PROPERTIES FIXTURES_REQUIRED ${arg_NAME}_sarif)
    sonar_port_tree_lock(${arg_NAME}_link ${arg_NAME})
endfunction()

# sonar_port_puns(NAME <test> SAFE <file> [JOBS <n>])
#
# The test <test>: no byte-order pun in the code the build compiles, the units of its tree with the overrides' bodies,
# but those the safe list names, and no entry of the list no finding's (sl_port.py puns): a pointer cast, a byte of a
# wider value, a copy or a union member whose bytes do not line up with what wrote them. It parses the tree's units
# JOBS at once (default: the host's processors, up to 8), into its own cache, so a second run parses only the units
# that changed. Without libclang or the build's compile_commands.json (CMAKE_EXPORT_COMPILE_COMMANDS), it is skipped.
function(sonar_port_puns)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "NAME;SAFE;JOBS" "")
    if(NOT arg_NAME OR NOT arg_SAFE)
        message(FATAL_ERROR "sonar_port_puns: NAME and SAFE are required")
    endif()
    get_filename_component(safe "${arg_SAFE}" ABSOLUTE)
    find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
    set(jobs "")
    if(arg_JOBS)
        set(jobs --jobs ${arg_JOBS})
    endif()
    set(tool "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/port/sl_port.py")
    add_test(NAME ${arg_NAME} COMMAND "${Python3_EXECUTABLE}" "${tool}" --port "${CMAKE_CURRENT_SOURCE_DIR}"
             puns --safe "${safe}" --out "${CMAKE_CURRENT_BINARY_DIR}/sl_port" ${jobs} --skip-missing ${arg_NAME}
             "${CMAKE_BINARY_DIR}/compile_commands.json")
    set_tests_properties(${arg_NAME} PROPERTIES SKIP_REGULAR_EXPRESSION "${arg_NAME}: skipped, ")
    sonar_port_tree_lock(${arg_NAME})
endfunction()
