# SPDX-License-Identifier: GPL-3.0-or-later
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(SONAR_FFMPEG QUIET IMPORTED_TARGET libavformat libavcodec libswscale libavutil)
endif()

add_library(sonar_fmt_sfd STATIC src/sfd.cpp)
add_library(sonar::fmt_sfd ALIAS sonar_fmt_sfd)
target_include_directories(sonar_fmt_sfd PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_sfd PUBLIC sonar::base sonar::core)
if(SONAR_FFMPEG_FOUND)
    target_compile_definitions(sonar_fmt_sfd PRIVATE SONAR_SFD_FFMPEG=1)
    target_link_libraries(sonar_fmt_sfd PRIVATE PkgConfig::SONAR_FFMPEG)
endif()
sl_target_defaults(sonar_fmt_sfd)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/sfd.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_sfd TIER unit SOURCES tests/sfd_test.cpp tests/sfd_c.c LIBRARIES sonar::fmt_sfd)
endif()
