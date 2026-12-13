# SPDX-License-Identifier: GPL-3.0-or-later
add_library(sonar_fmt_yaz0 STATIC src/yaz0.cpp)
add_library(sonar::fmt_yaz0 ALIAS sonar_fmt_yaz0)
target_include_directories(sonar_fmt_yaz0 PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                 "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_yaz0 PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_yaz0)
if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_yaz0 TIER unit SOURCES tests/yaz0_test.cpp tests/yaz0_c.c LIBRARIES sonar::fmt_yaz0)
endif()
