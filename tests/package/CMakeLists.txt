# SPDX-License-Identifier: GPL-3.0-or-later
# A port's build reduced to its use of sonarlib: the installed package, found with find_package, with its Tools
# component. The package test (tests/CMakeLists.txt) installs sonarlib, then configures, builds and runs this.
cmake_minimum_required(VERSION 3.25)
project(sonarlib_package_test LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(SONARLIB_EXPECT_TOOLS "Expect the Tools component and sonar::import in the installed package" ON)
if(SONARLIB_EXPECT_TOOLS)
    find_package(sonarlib REQUIRED COMPONENTS Tools)
else()
    find_package(sonarlib REQUIRED)
endif()
# sonar::sonar is libsonar in a shared build's install, and the static libraries' interface target otherwise.
get_target_property(sl_type sonar::sonar TYPE)
if(SONARLIB_EXPECT_SHARED AND NOT sl_type STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "the package's sonar::sonar is a ${sl_type}, not libsonar")
elseif(NOT SONARLIB_EXPECT_SHARED AND NOT sl_type STREQUAL "INTERFACE_LIBRARY")
    message(FATAL_ERROR "the package's sonar::sonar is a ${sl_type}, not the static libraries' interface target")
endif()

add_executable(package_test main.c)
target_link_libraries(package_test PRIVATE sonar::core sonar::fmt_afs sonar::fmt_card sonar::fmt_disc sonar::fmt_gx
    sonar::fmt_prs sonar::fmt_rarc sonar::fmt_sfd sonar::fmt_yaz0 sonar::kit_avetcp sonar::kit_card
    sonar::kit_dolphin_os sonar::kit_dolphin_sdk sonar::kit_emu64 sonar::kit_j3d sonar::kit_jaudio sonar::kit_jsys
    sonar::kit_musyx sonar::kit_newsyx sonar::kit_ninja sonar::kit_pad sonar::kit_vi)
if(SONARLIB_EXPECT_TOOLS)
    target_link_libraries(package_test PRIVATE sonar::import)
    # The converters of a console structure, written by the installed sl-schema.
    sonar_add_schema(package_test package.schema PREFIX pkg INCLUDES package_schema.h)
    target_compile_definitions(package_test PRIVATE PACKAGE_WITH_TOOLS=1)
else()
    target_compile_definitions(package_test PRIVATE PACKAGE_WITH_TOOLS=0)
endif()
target_include_directories(package_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# The headers it was built with name the version the package says it is.
target_compile_definitions(package_test PRIVATE PACKAGE_VERSION_MAJOR=${sonarlib_VERSION_MAJOR}
    PACKAGE_VERSION_MINOR=${sonarlib_VERSION_MINOR} PACKAGE_VERSION_PATCH=${sonarlib_VERSION_PATCH})

# Every installed header compiles as C in a translation unit of its own, so none leans on another being included
# first. Two kinds are left out: the legacy headers, which sonar::legacy puts before each of a port's sources itself,
# and the AVE-TCP, Dolphin SDK and MusyX kits' layout checks, which a port includes after its own network, SDK or
# MusyX headers to check them.
# The installed include directory is libsonar's in a shared install, and sonar::core's in a static one.
foreach(target IN ITEMS sonar::sonar sonar::core)
    get_target_property(sl_include_dirs ${target} INTERFACE_INCLUDE_DIRECTORIES)
    if(sl_include_dirs)
        break()
    endif()
endforeach()
list(GET sl_include_dirs 0 sl_include_dir)
file(GLOB_RECURSE sl_headers RELATIVE "${sl_include_dir}" "${sl_include_dir}/sonar/*.h")
list(FILTER sl_headers EXCLUDE REGEX "^sonar/legacy/|^sonar/kit/(avetcp|dolphin_sdk|musyx|newsyx)/layout_check\\.h$")
foreach(header IN LISTS sl_headers)
    string(MAKE_C_IDENTIFIER "${header}" name)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/headers/${name}.c"
         CONTENT "#include <${header}>\ntypedef int sl_package_header_check;\n")
    list(APPEND sl_header_sources "${CMAKE_CURRENT_BINARY_DIR}/headers/${name}.c")
endforeach()
add_library(package_headers OBJECT ${sl_header_sources})
target_link_libraries(package_headers PRIVATE sonar::sonar sonar::kit_dolphin_sdk)
add_dependencies(package_test package_headers)
