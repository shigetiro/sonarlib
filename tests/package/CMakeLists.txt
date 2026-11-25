# SPDX-License-Identifier: GPL-3.0-or-later
# A port's build reduced to its use of sonarlib: the installed package, found with find_package, with its Tools
# component. The package test (tests/CMakeLists.txt) installs sonarlib, then configures, builds and runs this.
cmake_minimum_required(VERSION 3.25)
project(sonarlib_package_test LANGUAGES C CXX)

find_package(sonarlib REQUIRED COMPONENTS Tools)

add_executable(package_test main.c)
target_link_libraries(package_test PRIVATE sonar::core sonar::fmt_card sonar::fmt_disc sonar::fmt_gx sonar::kit_card
    sonar::kit_dolphin_os sonar::kit_dolphin_sdk sonar::kit_emu64 sonar::kit_jaudio sonar::kit_jsys sonar::kit_pad
    sonar::kit_vi sonar::import)
# The converters of a console structure, written by the installed sl-schema.
sonar_add_schema(package_test package.schema PREFIX pkg INCLUDES package_schema.h)
target_include_directories(package_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# The headers it was built with name the version the package says it is.
target_compile_definitions(package_test PRIVATE PACKAGE_VERSION_MAJOR=${sonarlib_VERSION_MAJOR}
    PACKAGE_VERSION_MINOR=${sonarlib_VERSION_MINOR} PACKAGE_VERSION_PATCH=${sonarlib_VERSION_PATCH})

# Every installed header compiles as C in a translation unit of its own, so none leans on another being included
# first. Two kinds are left out: the legacy headers, which sonar::legacy puts before each of a port's sources itself,
# and the Dolphin SDK kit's layout check, which a port includes after its own SDK headers to check them.
get_target_property(sl_include_dirs sonar::core INTERFACE_INCLUDE_DIRECTORIES)
list(GET sl_include_dirs 0 sl_include_dir)
file(GLOB_RECURSE sl_headers RELATIVE "${sl_include_dir}" "${sl_include_dir}/sonar/*.h")
list(FILTER sl_headers EXCLUDE REGEX "^sonar/legacy/|^sonar/kit/dolphin_sdk/layout_check\\.h$")
foreach(header IN LISTS sl_headers)
    string(MAKE_C_IDENTIFIER "${header}" name)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/headers/${name}.c"
         CONTENT "#include <${header}>\ntypedef int sl_package_header_check;\n")
    list(APPEND sl_header_sources "${CMAKE_CURRENT_BINARY_DIR}/headers/${name}.c")
endforeach()
add_library(package_headers OBJECT ${sl_header_sources})
target_link_libraries(package_headers PRIVATE sonar::core sonar::fmt_card sonar::fmt_disc sonar::fmt_gx
    sonar::kit_card sonar::kit_dolphin_os sonar::kit_dolphin_sdk sonar::kit_emu64 sonar::kit_jaudio sonar::kit_jsys
    sonar::kit_pad sonar::kit_vi)
add_dependencies(package_test package_headers)
