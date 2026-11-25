# SPDX-License-Identifier: GPL-3.0-or-later
# A profile-guided build: every target that links sonar::base, the library's and a port's alike, built from counts of
# the build's own runs.
#
#   SONAR_PROFILE=GENERATE   builds them to count their branches and calls into SONAR_PROFILE_DIR as they run;
#                            ctest -L profile_training runs the training: the preparations a port adds, then a
#                            reset that removes the counts every run before it wrote, then the library's budget
#                            runs and the runs a port adds by sonar_profile_training.
#   SONAR_PROFILE=USE        builds them again from those counts, in the same tree: GCC checks each function's
#                            source by its file's path, and a source a build generates has another in another tree.
#   SONAR_PROFILE=OFF        neither, the default.
#
# The flags are sonar_profile's, which sonar_base links in the build's interface alone, so an installed library
# carries none of them; a GENERATE build's installed sonar_base links the counting runtime its archives need. In a
# GENERATE build every link that takes them wraps _Exit and _exit, whose wrappers in sonar_base write the counts first
# (src/base/profile_exit.c): a program that ends by either skips the handlers that would.

set(SONAR_PROFILE "OFF" CACHE STRING
    "Profile-guided build: OFF, GENERATE (count the build's runs) or USE (build from the counts)")
set_property(CACHE SONAR_PROFILE PROPERTY STRINGS OFF GENERATE USE)
set(SONAR_PROFILE_DIR "${CMAKE_BINARY_DIR}/profile" CACHE PATH
    "Where a GENERATE build's runs write their counts and a USE build reads them")

add_library(sonar_profile INTERFACE)

# sonar_profile_training(<name> [PREPARE <command...>] COMMAND <command...>)
#
# A run that trains a GENERATE build: a test named profile_training_<name>, labelled profile_training, run with SDL's
# offscreen video and dummy audio, so nothing opens on the desktop or plays. A port adds the runs its players make,
# such as play at a display's rate: its other tests check what a player's runs never do, and counts of them would
# leave the code play runs cooler than it is. PREPARE adds a test, profile_training_<name>_prepare, in the same
# environment, that runs before the training's reset, so its counts are dropped: what the run needs made first, such
# as a recording of play to replay. Other builds add nothing.
function(sonar_profile_training name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "PREPARE;COMMAND")
    if(NOT arg_COMMAND)
        message(FATAL_ERROR "sonar_profile_training(${name}): give COMMAND")
    endif()
    if(NOT SONAR_PROFILE STREQUAL "GENERATE")
        return()
    endif()
    set(environment "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy")
    add_test(NAME profile_training_${name} COMMAND ${arg_COMMAND})
    set_tests_properties(profile_training_${name} PROPERTIES ENVIRONMENT "${environment}")
    sonar_profile_train_with(profile_training_${name})
    if(arg_PREPARE)
        add_test(NAME profile_training_${name}_prepare COMMAND ${arg_PREPARE})
        set_tests_properties(profile_training_${name}_prepare PROPERTIES ENVIRONMENT "${environment}"
            LABELS profile_training FIXTURES_SETUP sonar_profile_preparation)
    endif()
endfunction()

# sonar_profile_train_with(<test>...)
#
# Puts tests already added in a GENERATE build's training: labels each profile_training, to run after the training's
# reset, profile_training_reset (cmake/scripts/profile_reset.cmake), which removes the counts in SONAR_PROFILE_DIR that
# any run before it wrote, the build's own tools' as it builds and the preparations' among them, so a USE build reads
# the training's alone. Other builds add nothing.
function(sonar_profile_train_with)
    if(NOT SONAR_PROFILE STREQUAL "GENERATE")
        return()
    endif()
    get_property(reset_added GLOBAL PROPERTY sonar_profile_reset_added)
    if(NOT reset_added)
        set_property(GLOBAL PROPERTY sonar_profile_reset_added TRUE)
        add_test(NAME profile_training_reset COMMAND "${CMAKE_COMMAND}" "-DDIR=${SONAR_PROFILE_DIR}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/scripts/profile_reset.cmake")
        # After every preparation, before every training run.
        set_tests_properties(profile_training_reset PROPERTIES LABELS profile_training
            FIXTURES_REQUIRED sonar_profile_preparation FIXTURES_SETUP sonar_profile_training)
    endif()
    foreach(test IN LISTS ARGN)
        set_property(TEST ${test} APPEND PROPERTY LABELS profile_training)
        set_property(TEST ${test} APPEND PROPERTY FIXTURES_REQUIRED sonar_profile_training)
    endforeach()
endfunction()

if(SONAR_PROFILE STREQUAL "OFF")
    return()
endif()
if(NOT SONAR_PROFILE MATCHES "^(GENERATE|USE)$")
    message(FATAL_ERROR "SONAR_PROFILE must be OFF, GENERATE or USE, not '${SONAR_PROFILE}'")
endif()
if(NOT CMAKE_C_COMPILER_ID STREQUAL CMAKE_CXX_COMPILER_ID)
    message(FATAL_ERROR "SONAR_PROFILE needs the same compiler for C and C++, not ${CMAKE_C_COMPILER_ID} and "
                        "${CMAKE_CXX_COMPILER_ID}")
endif()
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    set(sonar_profile_compiler GNU)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang$")
    set(sonar_profile_compiler Clang)
else()
    message(FATAL_ERROR "SONAR_PROFILE: no profile-guided build for ${CMAKE_C_COMPILER_ID}; it takes GCC or Clang")
endif()

set(sonar_profile_dir "${SONAR_PROFILE_DIR}")
if(SONAR_PROFILE STREQUAL "GENERATE")
    if(sonar_profile_compiler STREQUAL "GNU")
        # Names relative to the build's tree, so the USE build finds them whatever directory compiles a source.
        set(sonar_profile_flags "-fprofile-generate=${sonar_profile_dir}" "-fprofile-prefix-path=${CMAKE_BINARY_DIR}"
            -fprofile-update=prefer-atomic)
    else()
        set(sonar_profile_flags "-fprofile-generate=${sonar_profile_dir}" -fprofile-update=atomic)
    endif()
    target_compile_options(sonar_profile INTERFACE ${sonar_profile_flags})
    target_link_options(sonar_profile INTERFACE ${sonar_profile_flags})
    if(NOT APPLE)
        # Named undefined, so each link takes the wrappers from sonar_base wherever an archive that calls an exit sits.
        target_link_options(sonar_profile INTERFACE "LINKER:--wrap=_Exit" "LINKER:--wrap=_exit"
            "LINKER:--undefined=__wrap__Exit" "LINKER:--undefined=__wrap__exit")
    endif()
    message(STATUS "sonarlib: profile-guided build, counting into ${sonar_profile_dir}; train with "
                   "ctest -L profile_training, then configure SONAR_PROFILE=USE")
    return()
endif()

if(sonar_profile_compiler STREQUAL "GNU")
    file(GLOB_RECURSE sonar_profile_counts "${sonar_profile_dir}/*.gcda")
    if(NOT sonar_profile_counts)
        message(FATAL_ERROR "SONAR_PROFILE=USE: no counts in ${sonar_profile_dir}; build with "
                            "SONAR_PROFILE=GENERATE and run ctest -L profile_training first")
    endif()
    # A function the runs never reached is built as without a profile; counts that threads raced on are corrected;
    # a function changed since its counts warns and is built without them.
    target_compile_options(sonar_profile INTERFACE "-fprofile-use=${sonar_profile_dir}"
        "-fprofile-prefix-path=${CMAKE_BINARY_DIR}" -fprofile-partial-training -fprofile-correction
        -Wno-missing-profile -Wno-error=coverage-mismatch)
else()
    file(GLOB_RECURSE sonar_profile_raw "${sonar_profile_dir}/*.profraw")
    if(NOT sonar_profile_raw)
        message(FATAL_ERROR "SONAR_PROFILE=USE: no counts in ${sonar_profile_dir}; build with "
                            "SONAR_PROFILE=GENERATE and run ctest -L profile_training first")
    endif()
    get_filename_component(sonar_profile_bin "${CMAKE_C_COMPILER}" DIRECTORY)
    string(REGEX MATCH "^[0-9]+" sonar_profile_major "${CMAKE_C_COMPILER_VERSION}")
    find_program(SONAR_LLVM_PROFDATA NAMES llvm-profdata-${sonar_profile_major} llvm-profdata
        HINTS "${sonar_profile_bin}")
    if(NOT SONAR_LLVM_PROFDATA)
        message(FATAL_ERROR "SONAR_PROFILE=USE: Clang's counts need llvm-profdata, which was not found")
    endif()
    set(sonar_profile_merged "${sonar_profile_dir}/sonar.profdata")
    execute_process(COMMAND "${SONAR_LLVM_PROFDATA}" merge -o "${sonar_profile_merged}" ${sonar_profile_raw}
        RESULT_VARIABLE sonar_profile_result)
    if(NOT sonar_profile_result EQUAL 0)
        message(FATAL_ERROR "SONAR_PROFILE=USE: llvm-profdata could not merge the counts in ${sonar_profile_dir}")
    endif()
    target_compile_options(sonar_profile INTERFACE "-fprofile-use=${sonar_profile_merged}" -Wno-profile-instr-unprofiled
        -Wno-profile-instr-out-of-date -Wno-backend-plugin)
endif()
message(STATUS "sonarlib: profile-guided build from the counts in ${sonar_profile_dir}")
