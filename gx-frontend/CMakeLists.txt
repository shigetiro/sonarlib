# SPDX-License-Identifier: GPL-3.0-or-later
# The GX front end: GX command streams into native frames, a test scaffold and porting aid. sonarlib's tests link
# it; a player's build and a port do not, and it is not installed.
add_library(sonar_gx_frontend STATIC src/gx_frontend.cpp)
add_library(sonar::gx_frontend ALIAS sonar_gx_frontend)
target_include_directories(sonar_gx_frontend PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                   "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_gx_frontend PUBLIC sonar::core sonar::fmt_gx)
sl_target_defaults(sonar_gx_frontend)

if(SONAR_BUILD_TESTS)
    sl_add_test(gx_frontend TIER unit SOURCES tests/gx_frontend_test.cpp tests/gx_frontend_capture_test.cpp
        tests/gx_frontend_c.c LIBRARIES sonar::gx_frontend)
    target_include_directories(gx_frontend PRIVATE "${PROJECT_SOURCE_DIR}/formats/gc/gx/tests") # dff_log.hpp
endif()
