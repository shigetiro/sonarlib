# SPDX-License-Identifier: GPL-3.0-or-later
# sonar::sonar: the whole stable library as one target. It holds base, core, the format modules, the kits other than
# the AVE-TCP, Dolphin SDK and MusyX kits, and sonar::import when the tools are built.
#
# A static build makes it an interface target over those static libraries. A shared build (SONAR_BUILD_SHARED) makes
# it libsonar: one shared library that holds them and the private libraries they link, and exports only the names
# their installed headers declare SL_API. The install of a shared build has libsonar in place of the static
# libraries, under the same target names, so a port's build works with either install unchanged
# (cmake/SonarInstall.cmake). In the build tree the module targets stay static in both, for the tests and tools,
# which use internals.
#
# The AVE-TCP, Dolphin SDK and MusyX kits stay static libraries in both. They define AVE-TCP's, the SDK's and MusyX's
# own names, which are those libraries' interfaces, not sonarlib's API, and carry no export marker. A shared build
# compiles them a second time, against libsonar, for the install.
# sonar::legacy stays an interface target, with its compile options over sonar::sonar and CodeWarrior's runtime, a
# static library in both builds.

# The directories of the public headers. Below each, sonar/ holds them; its base/ (base's internal headers) and dev/
# (for tests and tools, outside the version promise) are not public and not installed.
set(SONAR_PUBLIC_HEADER_DIRS include src/base/include formats/afs/include formats/card/include formats/disc/include
    formats/gx/include formats/prs/include formats/rarc/include formats/yaz0/include kits/avetcp/include kits/card/include kits/dolphin_os/include kits/dolphin_sdk/include kits/emu64/include
    kits/jaudio/include kits/jsys/include kits/musyx/include kits/newsyx/include kits/ninja/include kits/pad/include
    kits/vi/include)
set(SONAR_LIBRARY_MODULES base core fmt_afs fmt_card fmt_disc fmt_gx fmt_prs fmt_rarc fmt_yaz0 kit_card kit_dolphin_os kit_emu64 kit_jaudio
    kit_jsys kit_ninja kit_pad kit_vi)
# Kits registered via sonar_add_kit() (both in-tree and SONAR_EXTRA_KITS) join sonar::sonar automatically.
get_property(_sl_reg_lib_kits GLOBAL PROPERTY SONAR_REGISTERED_LIBRARY_KITS)
foreach(_sl_rk IN LISTS _sl_reg_lib_kits)
    if(NOT _sl_rk IN_LIST SONAR_LIBRARY_MODULES)
        list(APPEND SONAR_LIBRARY_MODULES "${_sl_rk}")
    endif()
endforeach()
get_property(_sl_reg_kit_hdrs GLOBAL PROPERTY SONAR_REGISTERED_KIT_HEADER_DIRS)
foreach(_sl_rhd IN LISTS _sl_reg_kit_hdrs)
    file(RELATIVE_PATH _sl_rel "${PROJECT_SOURCE_DIR}" "${_sl_rhd}")
    if(NOT _sl_rel MATCHES "^\\.\\." AND NOT _sl_rel IN_LIST SONAR_PUBLIC_HEADER_DIRS)
        list(APPEND SONAR_PUBLIC_HEADER_DIRS "${_sl_rel}")
    endif()
endforeach()
if(SONAR_BUILD_TOOLS)
    list(APPEND SONAR_LIBRARY_MODULES import)
    list(APPEND SONAR_PUBLIC_HEADER_DIRS tools/import/include)
endif()
set(_sl_modules "")
foreach(module IN LISTS SONAR_LIBRARY_MODULES)
    list(APPEND _sl_modules sonar_${module})
endforeach()
get_property(_sl_reg_lib_kit_targets GLOBAL PROPERTY SONAR_REGISTERED_LIBRARY_KIT_TARGETS)
foreach(_sl_rkt IN LISTS _sl_reg_lib_kit_targets)
    if(NOT _sl_rkt IN_LIST _sl_modules)
        list(APPEND _sl_modules "${_sl_rkt}")
    endif()
endforeach()

if(NOT SONAR_BUILD_SHARED)
    add_library(sonar_all INTERFACE)
    add_library(sonar::sonar ALIAS sonar_all)
    target_link_libraries(sonar_all INTERFACE ${_sl_modules})
    set_target_properties(sonar_all PROPERTIES EXPORT_NAME sonar)
    return()
endif()

# Each object in libsonar defines SL_API as exported (sonar/config.h). Everything is position-independent, with hidden
# visibility, from the top-level CMakeLists.txt.
foreach(target IN LISTS _sl_modules ITEMS sonar_platform sonar_gpu sonar_material_ir sonar_shaders)
    if(TARGET ${target})
        target_compile_definitions(${target} PRIVATE SONAR_SHARED SONAR_BUILDING)
    endif()
endforeach()

# Its version: 0.<minor> before 1.0, when each minor release may break the ABI, and the major after.
if(sonarlib_VERSION_MAJOR EQUAL 0)
    set(SONAR_SOVERSION "0.${sonarlib_VERSION_MINOR}")
else()
    set(SONAR_SOVERSION "${sonarlib_VERSION_MAJOR}")
endif()

add_library(sonar_shared SHARED "${PROJECT_SOURCE_DIR}/src/shared/libsonar.cpp")
add_library(sonar::sonar ALIAS sonar_shared)
set_target_properties(sonar_shared PROPERTIES OUTPUT_NAME sonar EXPORT_NAME sonar VERSION "${PROJECT_VERSION}"
    SOVERSION "${SONAR_SOVERSION}")
# The modules' static libraries go in whole, wherever they appear among each other's dependencies. The private ones
# they link go in as far as they are used.
list(JOIN _sl_modules "," _sl_whole)
target_link_libraries(sonar_shared PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,${_sl_whole}>")
set_property(TARGET sonar_shared PROPERTY LINK_LIBRARY_OVERRIDE "WHOLE_ARCHIVE,${_sl_whole}")
# A program that links it compiles with SL_API importing, and with the modules' public headers.
target_compile_definitions(sonar_shared INTERFACE SONAR_SHARED)
foreach(target IN LISTS _sl_modules)
    target_include_directories(sonar_shared INTERFACE
        "$<BUILD_INTERFACE:$<TARGET_PROPERTY:${target},INTERFACE_INCLUDE_DIRECTORIES>>")
endforeach()
target_include_directories(sonar_shared INTERFACE "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
sl_target_defaults(sonar_shared)
# On ELF hosts a version script keeps everything but the sl_ names local, such as the C++ standard library's template
# code, and every symbol must resolve when it links. Hidden visibility does the first on the others, and only Linux
# has been tested.
if(UNIX AND NOT APPLE)
    set(_sl_map "${PROJECT_SOURCE_DIR}/src/shared/libsonar.map")
    target_link_options(sonar_shared PRIVATE "LINKER:--version-script=${_sl_map}")
    set_property(TARGET sonar_shared APPEND PROPERTY LINK_DEPENDS "${_sl_map}")
    # A sanitizer's runtime is the program's, so its names stay undefined here.
    if(NOT CMAKE_C_FLAGS MATCHES "-fsanitize" AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
        target_link_options(sonar_shared PRIVATE "LINKER:--no-undefined")
    endif()
endif()

# The install's per-module targets, each libsonar under the module's name.
foreach(module IN LISTS SONAR_LIBRARY_MODULES)
    add_library(sonar_shared_${module} INTERFACE)
    target_link_libraries(sonar_shared_${module} INTERFACE sonar_shared)
    set_target_properties(sonar_shared_${module} PROPERTIES EXPORT_NAME ${module})
endforeach()
add_library(sonar_shared_legacy INTERFACE)
target_link_libraries(sonar_shared_legacy INTERFACE sonar_shared sonar_legacy_runtime)
sl_legacy_usage(sonar_shared_legacy)
set_target_properties(sonar_shared_legacy PROPERTIES EXPORT_NAME legacy)

# The AVE-TCP, Dolphin SDK, MusyX and NewSyX kits against libsonar. They read their sized descs with base's sized-struct
# helper, which libsonar does not export, so each takes its own copy.
set(_sl_foreign_kits avetcp dolphin_sdk musyx newsyx)
get_property(_sl_reg_foreign_kits GLOBAL PROPERTY SONAR_REGISTERED_FOREIGN_KITS)
foreach(_sl_rfk IN LISTS _sl_reg_foreign_kits)
    if(NOT _sl_rfk IN_LIST _sl_foreign_kits)
        list(APPEND _sl_foreign_kits "${_sl_rfk}")
    endif()
endforeach()
foreach(kit IN LISTS _sl_foreign_kits)
    get_target_property(_sl_kit_sources sonar_kit_${kit} SOURCES)
    get_target_property(_sl_kit_dir sonar_kit_${kit} SOURCE_DIR)
    list(TRANSFORM _sl_kit_sources PREPEND "${_sl_kit_dir}/")
    add_library(sonar_shared_kit_${kit} STATIC ${_sl_kit_sources} "${PROJECT_SOURCE_DIR}/src/base/sized.cpp")
    target_include_directories(sonar_shared_kit_${kit} PUBLIC "$<BUILD_INTERFACE:${_sl_kit_dir}/include>"
                                                              "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    target_link_libraries(sonar_shared_kit_${kit} PUBLIC sonar_shared)
    set_target_properties(sonar_shared_kit_${kit} PROPERTIES OUTPUT_NAME sonar_kit_${kit} EXPORT_NAME kit_${kit})
    sl_target_defaults(sonar_shared_kit_${kit})
endforeach()

# libsonar's interface baseline for this platform, in abi/, which the abi_check test compares each build against
# (cmake/scripts/check_abi.py). Recording one, with the abi_baseline target, needs libabigail's abidw, Python 3 and an
# ELF host; the release records it.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _sl_cpu)
if(_sl_cpu MATCHES "^(x86_64|amd64|x64|i[3-6]86|x86)$")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_sl_cpu x86_64)
    else()
        set(_sl_cpu x86)
    endif()
elseif(_sl_cpu MATCHES "^(aarch64|arm64)$")
    set(_sl_cpu aarch64)
endif()
string(TOLOWER "${CMAKE_SYSTEM_NAME}" _sl_system)
set(SONAR_ABI_BASELINE "${PROJECT_SOURCE_DIR}/abi/libsonar-${_sl_system}-${_sl_cpu}.abi")
find_program(SONAR_ABIDW abidw DOC "libabigail's abidw, which records libsonar's interface")
find_program(SONAR_ABIDIFF abidiff DOC "libabigail's abidiff, which compares libsonar's interface to its baseline")
find_package(Python3 COMPONENTS Interpreter QUIET)
if(UNIX AND NOT APPLE AND SONAR_ABIDW AND Python3_Interpreter_FOUND)
    # The script's arguments other than --abidiff, --work-dir and --record.
    set(SONAR_ABI_CHECK_COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/cmake/scripts/check_abi.py"
        --abidw "${SONAR_ABIDW}" --library "$<TARGET_FILE:sonar_shared>" --baseline "${SONAR_ABI_BASELINE}"
        --source-dir "${PROJECT_SOURCE_DIR}" --headers-dir "${SONAR_GENERATED_INCLUDE_DIR}")
    foreach(dir IN LISTS SONAR_PUBLIC_HEADER_DIRS)
        list(APPEND SONAR_ABI_CHECK_COMMAND --headers-dir "${PROJECT_SOURCE_DIR}/${dir}")
    endforeach()
    add_custom_target(abi_baseline
        COMMAND ${SONAR_ABI_CHECK_COMMAND} --work-dir "${PROJECT_BINARY_DIR}/abi_baseline" --record
        DEPENDS sonar_shared
        COMMENT "Recording libsonar's interface in ${SONAR_ABI_BASELINE}"
        VERBATIM)
endif()
