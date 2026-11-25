# SPDX-License-Identifier: GPL-3.0-or-later
# A port's build reduced to its use of sonarlib: the installed package, found with find_package. The package test
# (tests/CMakeLists.txt) installs sonarlib, then configures, builds and runs this.
cmake_minimum_required(VERSION 3.25)
project(sonarlib_package_test LANGUAGES C CXX)

find_package(sonarlib REQUIRED)

add_executable(package_test main.c)
target_link_libraries(package_test PRIVATE sonar::core sonar::fmt_card sonar::fmt_disc sonar::kit_card
    sonar::kit_dolphin_os sonar::kit_emu64 sonar::kit_jaudio sonar::kit_jsys sonar::kit_pad sonar::kit_vi
    sonar::gx_frontend)
