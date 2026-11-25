# SPDX-License-Identifier: GPL-3.0-or-later
# The dolphin tier: sonarlib's card images and save files checked by Dolphin's own card code, linked
# from the build tree of Dolphin's tag 2609 that SONAR_DOLPHIN_BUILD names. Like every tier it never skips: with the
# tier on and no such build, configure fails.
if(dolphin IN_LIST SONAR_TEST_TIERS)
    set(build "${SONAR_DOLPHIN_BUILD}")
    if(NOT build OR NOT EXISTS "${build}/CMakeCache.txt")
        message(FATAL_ERROR "The dolphin tier needs SONAR_DOLPHIN_BUILD, a build tree of Dolphin's tag 2609; "
                            "'${build}' has no CMakeCache.txt")
    endif()
    # The source tree, and the fmt Dolphin's build found: the system's, or its own from Externals.
    load_cache("${build}" READ_WITH_PREFIX DOLPHIN_ dolphin-emu_SOURCE_DIR FMT_TYPE pkgcfg_lib_FMT_fmt FMT_INCLUDE_DIRS
               FMT_SOURCE_DIR FMT_BINARY_DIR)
    set(scmrev "${build}/Source/Core/Common/scmrev.h")
    set(desc "")
    if(EXISTS "${scmrev}")
        file(STRINGS "${scmrev}" desc REGEX "^#define SCM_DESC_STR ")
    endif()
    if(NOT desc STREQUAL "#define SCM_DESC_STR \"2609\"")
        message(FATAL_ERROR "SONAR_DOLPHIN_BUILD is not a build of Dolphin's tag 2609: ${scmrev} has '${desc}'")
    endif()
    if(DOLPHIN_FMT_TYPE STREQUAL "System")
        set(fmt_library "${DOLPHIN_pkgcfg_lib_FMT_fmt}")
        set(fmt_include "${DOLPHIN_FMT_INCLUDE_DIRS}")
    elseif(DOLPHIN_FMT_TYPE STREQUAL "Bundled")
        find_library(fmt_library NAMES fmt fmtd PATHS "${DOLPHIN_FMT_BINARY_DIR}" NO_DEFAULT_PATH NO_CACHE)
        set(fmt_include "${DOLPHIN_FMT_SOURCE_DIR}/include")
    endif()
    if(NOT fmt_library OR NOT EXISTS "${fmt_library}")
        message(FATAL_ERROR "The fmt of the Dolphin build in SONAR_DOLPHIN_BUILD is not found: '${fmt_library}'")
    endif()
    set(objects "${build}/Source/Core/Core/CMakeFiles/core.dir/HW/GCMemcard/GCMemcard.cpp.o"
                "${build}/Source/Core/Core/CMakeFiles/core.dir/HW/GCMemcard/GCMemcardUtils.cpp.o"
                "${build}/Source/Core/Common/libcommon.a")
    foreach(object IN LISTS objects)
        if(NOT EXISTS "${object}")
            message(FATAL_ERROR "The Dolphin build in SONAR_DOLPHIN_BUILD has no ${object}")
        endif()
    endforeach()

    # Dolphin's card code on its own, built as Dolphin builds it and without sonarlib's flags.
    add_executable(card_checker card_checker.cpp)
    set_target_properties(card_checker PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_include_directories(card_checker PRIVATE "${DOLPHIN_dolphin-emu_SOURCE_DIR}/Source/Core" ${fmt_include})
    target_link_libraries(card_checker PRIVATE ${objects} "${fmt_library}")
    # The inputs and the game's own writes, through formats/card and kits/card.
    add_executable(card_fixtures card_fixtures.cpp)
    target_link_libraries(card_fixtures PRIVATE sonar::kit_card)
    sl_target_defaults(card_fixtures)
endif()

# sl-card's imports, exports and extracts against Dolphin's, compared byte for byte (card_dolphin.cmake).
sl_add_test(card_dolphin TIER dolphin COMMAND "${CMAKE_COMMAND}" -DFIXTURES=$<TARGET_FILE:card_fixtures>
            -DSL_CARD=$<TARGET_FILE:sl-card> -DCHECKER=$<TARGET_FILE:card_checker>
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/card_dolphin -P "${CMAKE_CURRENT_SOURCE_DIR}/card_dolphin.cmake")
