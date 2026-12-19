# SPDX-License-Identifier: GPL-3.0-or-later
# Checks the files git tracks: no game data, no oversized files, no local absolute paths, no agent or session
# notes, and each library header's include guard named after its path below sonar/ (sonar/kit/pad/pad.h has
# SONAR_KIT_PAD_PAD_H). Run as a unit test:
# cmake -DGIT=<git> -DSOURCE_DIR=<repo> -P hygiene.cmake
cmake_minimum_required(VERSION 3.25)

execute_process(COMMAND "${GIT}" -c core.quotePath=false ls-files WORKING_DIRECTORY "${SOURCE_DIR}"
                OUTPUT_VARIABLE listing RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "hygiene: git ls-files failed")
endif()
string(REPLACE "\n" ";" files "${listing}")

# Discs, executables, archives, captures and saves from the games, and console key material.
set(game_extensions iso gcm rvz wbfs ciso gcz wia nkit dol rel arc rarc szs sarc u8 afs bfsar brsar brstm dsp adp
                    dff gci sav raw keys nca nsp xci)
set(text_extensions md txt cmake json yml yaml c h cpp hpp in py sh)
set(agent_names CLAUDE.md AGENTS.md GEMINI.md .cursorrules copilot-instructions.md)
set(max_bytes 2097152)
# The brackets keep these patterns from matching this file.
set(local_path "(/hom[e]/|/User[s]/|[A-Za-z]:[/\\\\]User[s][/\\\\])[A-Za-z0-9_.-]+")

set(problems "")
set(checked 0)
foreach(path IN LISTS files)
    if(path STREQUAL "" OR path MATCHES "^third_party/")
        continue()
    endif()
    math(EXPR checked "${checked} + 1")
    get_filename_component(name "${path}" NAME)
    get_filename_component(extension "${path}" LAST_EXT)
    string(TOLOWER "${extension}" extension)
    string(REGEX REPLACE "^\\." "" extension "${extension}")
    if(extension IN_LIST game_extensions)
        list(APPEND problems "${path}: game data or key material is tracked")
    endif()
    if(name IN_LIST agent_names OR path MATCHES "^\\.(claude|cursor)/")
        list(APPEND problems "${path}: agent notes are tracked")
    endif()
    if(extension STREQUAL "md" AND name MATCHES "[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]")
        list(APPEND problems "${path}: dated document")
    endif()
    file(SIZE "${SOURCE_DIR}/${path}" size)
    if(size GREATER max_bytes)
        list(APPEND problems "${path}: ${size} bytes, over the ${max_bytes} byte limit")
    endif()
    if(extension IN_LIST text_extensions OR name STREQUAL "CMakeLists.txt")
        file(STRINGS "${SOURCE_DIR}/${path}" hits REGEX "${local_path}")
        if(hits)
            list(APPEND problems "${path}: names a local absolute path")
        endif()
    endif()
    # sonar/kit/pad/pad.h is guarded by SONAR_KIT_PAD_PAD_H.
    if(path MATCHES "(^|/)include/sonar/(.+)\\.h$")
        string(MAKE_C_IDENTIFIER "SONAR_${CMAKE_MATCH_2}_H" guard)
        string(TOUPPER "${guard}" guard)
        file(STRINGS "${SOURCE_DIR}/${path}" guard_lines REGEX "^#(ifndef|define) ${guard}$")
        list(LENGTH guard_lines guard_count)
        if(NOT guard_count EQUAL 2)
            list(APPEND problems "${path}: its include guard is not ${guard}")
        endif()
    endif()
endforeach()

if(problems)
    list(LENGTH problems count)
    list(JOIN problems "\n  " text)
    message(FATAL_ERROR "hygiene: ${count} problems in ${checked} tracked files\n  ${text}")
endif()
message(STATUS "hygiene: ${checked} tracked files are clean")
