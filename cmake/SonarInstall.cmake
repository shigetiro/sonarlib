# SPDX-License-Identifier: GPL-3.0-or-later
# Installs sonarlib as the CMake package sonarlib: find_package(sonarlib) provides
# sonar::base, sonar::legacy, sonar::core, sonar::fmt_card, sonar::fmt_disc, sonar::fmt_gx, sonar::kit_card,
# sonar::kit_dolphin_os, sonar::kit_dolphin_sdk, sonar::kit_emu64, sonar::kit_jaudio, sonar::kit_jsys, sonar::kit_pad and
# sonar::kit_vi, with their C headers and the generated sonar/version.h. The GX front end, which only sonarlib's tests
# use, is not installed.
# The libraries are static, so the private ones they link (the platform and GPU backends, the built-in shaders,
# basis_universal's transcoder and, with the overlay, RmlUi) install too, without headers, and the package finds SDL3
# the way this build did. SDL built from source installs beside sonarlib (cmake/SonarSdl3.cmake).
# With the tools built (SONAR_BUILD_TOOLS), the package's Tools component has the host tools a port's build and its
# players run, as sonar::sl-schema, sonar::sl-seam-audit, sonar::sl-disc, sonar::sl-card and sonar::sl-package, and
# cmake/SonarTools.cmake's functions, which run them; sonar::import, which a port's importer links, installs with them.
# The development tools and sonar_add_shaders are not part of the package.

include(CMakePackageConfigHelpers)
set(SONAR_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/sonarlib")

set(_sl_install_targets sonar_base sonar_legacy sonar_platform sonar_gpu sonar_core sonar_fmt_card sonar_fmt_disc
    sonar_fmt_gx sonar_kit_card sonar_kit_dolphin_os sonar_kit_dolphin_sdk sonar_kit_emu64 sonar_kit_jaudio sonar_kit_jsys sonar_kit_pad
    sonar_kit_vi sonar_basisu)
set_target_properties(sonar_base PROPERTIES EXPORT_NAME base)
set_target_properties(sonar_legacy PROPERTIES EXPORT_NAME legacy)
set_target_properties(sonar_platform PROPERTIES EXPORT_NAME platform)
set_target_properties(sonar_gpu PROPERTIES EXPORT_NAME gpu)
set_target_properties(sonar_core PROPERTIES EXPORT_NAME core)
set_target_properties(sonar_fmt_card PROPERTIES EXPORT_NAME fmt_card)
set_target_properties(sonar_fmt_disc PROPERTIES EXPORT_NAME fmt_disc)
set_target_properties(sonar_fmt_gx PROPERTIES EXPORT_NAME fmt_gx)
set_target_properties(sonar_kit_card PROPERTIES EXPORT_NAME kit_card)
set_target_properties(sonar_kit_dolphin_os PROPERTIES EXPORT_NAME kit_dolphin_os)
set_target_properties(sonar_kit_dolphin_sdk PROPERTIES EXPORT_NAME kit_dolphin_sdk)
set_target_properties(sonar_kit_emu64 PROPERTIES EXPORT_NAME kit_emu64)
set_target_properties(sonar_kit_jaudio PROPERTIES EXPORT_NAME kit_jaudio)
set_target_properties(sonar_kit_jsys PROPERTIES EXPORT_NAME kit_jsys)
set_target_properties(sonar_kit_pad PROPERTIES EXPORT_NAME kit_pad)
set_target_properties(sonar_kit_vi PROPERTIES EXPORT_NAME kit_vi)
set_target_properties(sonar_basisu PROPERTIES EXPORT_NAME basisu)
if(TARGET sonar_shaders)
    set_target_properties(sonar_shaders PROPERTIES EXPORT_NAME shaders)
    list(APPEND _sl_install_targets sonar_shaders)
endif()
if(TARGET sonar_material_ir)
    set_target_properties(sonar_material_ir PROPERTIES EXPORT_NAME material_ir)
    list(APPEND _sl_install_targets sonar_material_ir)
endif()
if(TARGET sonar_rmlui)
    set_target_properties(sonar_rmlui PROPERTIES EXPORT_NAME rmlui)
    list(APPEND _sl_install_targets sonar_rmlui)
    # FreeType built from source installs beside it (cmake/SonarRmlUi.cmake).
endif()

# The Tools component (sonarlibConfig.cmake.in). The programs are an export set of their own, with no link
# dependencies, so a cross build can take them from a host install of the same version.
if(SONAR_BUILD_TOOLS)
    set(_sl_tools sl-schema sl-seam-audit sl-disc sl-card sl-package)
    # The shared libraries they link, such as SDL built from source, install beside the package's.
    if(APPLE)
        set_target_properties(${_sl_tools} PROPERTIES INSTALL_RPATH "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
    elseif(UNIX)
        set_target_properties(${_sl_tools} PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    endif()
    install(TARGETS ${_sl_tools} EXPORT sonarlibToolsTargets RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(EXPORT sonarlibToolsTargets NAMESPACE sonar:: DESTINATION "${SONAR_INSTALL_CMAKEDIR}")
    install(FILES "${PROJECT_SOURCE_DIR}/cmake/SonarTools.cmake" "${PROJECT_SOURCE_DIR}/tools/schema/dwarf_check.py"
        DESTINATION "${SONAR_INSTALL_CMAKEDIR}")
    set_target_properties(sonar_import PROPERTIES EXPORT_NAME import)
    list(APPEND _sl_install_targets sonar_import)
    install(FILES "${PROJECT_SOURCE_DIR}/tools/import/include/sonar/import.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/sonar")
endif()

install(TARGETS ${_sl_install_targets} EXPORT sonarlibTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(EXPORT sonarlibTargets NAMESPACE sonar:: DESTINATION "${SONAR_INSTALL_CMAKEDIR}")

# The public headers: core's, base's, the format modules' and the kits'. Only the C headers outside sonar/base/, which
# holds base's internals, and sonar/dev/, which holds the test and measurement tools' headers that the version promise
# does not cover.
foreach(dir include src/base/include formats/card/include formats/disc/include formats/gx/include kits/card/include
        kits/dolphin_os/include kits/dolphin_sdk/include kits/emu64/include kits/jaudio/include kits/jsys/include
        kits/pad/include kits/vi/include)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/${dir}/" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        FILES_MATCHING PATTERN "*.h" PATTERN "sonar/base" EXCLUDE PATTERN "sonar/dev" EXCLUDE)
endforeach()
install(FILES "${SONAR_GENERATED_INCLUDE_DIR}/sonar/version.h" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/sonar")
if(TARGET sonar_rmlui)
    # The overlay's fonts' licenses, which their OFL and ISC terms ask to go with them.
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/figtree/OFL.txt"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/sonarlib/fonts/figtree")
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/jetbrains-mono/OFL.txt"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/sonarlib/fonts/jetbrains-mono")
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/lucide/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/sonarlib/fonts/lucide")
endif()

# basis_universal's license and notice, which Apache 2.0 asks to go with its object code.
install(FILES "${PROJECT_SOURCE_DIR}/third_party/basisu/LICENSE" "${PROJECT_SOURCE_DIR}/third_party/basisu/NOTICE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/sonarlib/basisu")

if(SONAR_WITH_SDL3)
    set(SONAR_PACKAGE_SDL3 "${SONAR_SDL3_TARGET}")
else()
    set(SONAR_PACKAGE_SDL3 "")
endif()
# FreeType, which RmlUi links: found again the way this build found it, or the copy built from source and installed
# here.
if(TARGET sonar_rmlui)
    set(SONAR_PACKAGE_FREETYPE ON)
else()
    set(SONAR_PACKAGE_FREETYPE OFF)
endif()
configure_package_config_file("${PROJECT_SOURCE_DIR}/cmake/sonarlibConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/sonarlibConfig.cmake" INSTALL_DESTINATION "${SONAR_INSTALL_CMAKEDIR}")
# The rule sl_init applies (sonar.h): before 1.0 only the same minor version is compatible, from 1.0 the same major.
if(sonarlib_VERSION_MAJOR EQUAL 0)
    set(_sl_compatibility SameMinorVersion)
else()
    set(_sl_compatibility SameMajorVersion)
endif()
write_basic_package_version_file("${PROJECT_BINARY_DIR}/sonarlibConfigVersion.cmake"
    VERSION "${sonarlib_VERSION}" COMPATIBILITY ${_sl_compatibility})
install(FILES "${PROJECT_BINARY_DIR}/sonarlibConfig.cmake" "${PROJECT_BINARY_DIR}/sonarlibConfigVersion.cmake"
    DESTINATION "${SONAR_INSTALL_CMAKEDIR}")
