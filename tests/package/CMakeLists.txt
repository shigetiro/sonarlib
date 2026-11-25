# SPDX-License-Identifier: GPL-3.0-or-later
# A port's build reduced to its use of sonarlib: the installed package, found with find_package. The package test
# (tests/CMakeLists.txt) installs sonarlib, then configures, builds and runs this.
cmake_minimum_required(VERSION 3.25)
project(sonarlib_package_test LANGUAGES C CXX)

find_package(sonarlib REQUIRED)

add_executable(package_test main.c)
target_link_libraries(package_test PRIVATE sonar::core sonar::fmt_card sonar::fmt_disc sonar::fmt_gx sonar::kit_card
    sonar::kit_dolphin_os sonar::kit_dolphin_sdk sonar::kit_emu64 sonar::kit_jaudio sonar::kit_jsys sonar::kit_pad
    sonar::kit_vi)
# The headers it was built with name the version the package says it is.
target_compile_definitions(package_test PRIVATE PACKAGE_VERSION_MAJOR=${sonarlib_VERSION_MAJOR}
    PACKAGE_VERSION_MINOR=${sonarlib_VERSION_MINOR} PACKAGE_VERSION_PATCH=${sonarlib_VERSION_PATCH})
