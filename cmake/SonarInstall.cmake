# Installs sonarlib as the CMake package sonarlib (architecture.md, Dependencies): find_package(sonarlib) provides
# sonar::base, sonar::legacy, sonar::core, sonar::fmt_card, sonar::fmt_disc, sonar::fmt_gx, sonar::kit_card,
# sonar::kit_dolphin_os, sonar::kit_dolphin_sdk, sonar::kit_emu64, sonar::kit_jaudio, sonar::kit_jsys, sonar::kit_pad, sonar::kit_vi,
# sonar::gx_frontend.
# The libraries are static, so the private ones they link (the platform and GPU backends, the built-in shaders,
# basis_universal's transcoder and, with the overlay, RmlUi) install too, without headers, and the package finds SDL3 the way this build did. SDL
# built from source installs beside sonarlib (cmake/SonarSdl3.cmake). sonar_add_shaders and the host tools are not
# part of the package.

include(CMakePackageConfigHelpers)
set(SONAR_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/sonarlib")

set(_sl_install_targets sonar_base sonar_legacy sonar_platform sonar_gpu sonar_core sonar_fmt_card sonar_fmt_disc
    sonar_fmt_gx sonar_kit_card sonar_kit_dolphin_os sonar_kit_dolphin_sdk sonar_kit_emu64 sonar_kit_jaudio sonar_kit_jsys sonar_kit_pad
    sonar_kit_vi sonar_gx_frontend sonar_basisu)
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
set_target_properties(sonar_gx_frontend PROPERTIES EXPORT_NAME gx_frontend)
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

install(TARGETS ${_sl_install_targets} EXPORT sonarlibTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(EXPORT sonarlibTargets NAMESPACE sonar:: DESTINATION "${SONAR_INSTALL_CMAKEDIR}")

# The public headers: core's, base's, the format modules', the kits' and the front end's.
foreach(dir include src/base/include formats/card/include formats/disc/include formats/gx/include kits/card/include
        kits/dolphin_os/include kits/emu64/include kits/jaudio/include kits/jsys/include kits/pad/include kits/vi/include
        gx-frontend/include)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/${dir}/" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
endforeach()
if(TARGET sonar_rmlui)
    # The overlay's fonts' licenses, which their OFL and ISC terms ask to go with them (architecture.md, Licenses).
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/figtree/OFL.txt"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/sonarlib/fonts/figtree")
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/jetbrains-mono/OFL.txt"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/sonarlib/fonts/jetbrains-mono")
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/fonts/lucide/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/sonarlib/fonts/lucide")
endif()

# basis_universal's license and notice, which Apache 2.0 asks to go with its object code (architecture.md, Licenses).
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
write_basic_package_version_file("${PROJECT_BINARY_DIR}/sonarlibConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(FILES "${PROJECT_BINARY_DIR}/sonarlibConfig.cmake" "${PROJECT_BINARY_DIR}/sonarlibConfigVersion.cmake"
    DESTINATION "${SONAR_INSTALL_CMAKEDIR}")
