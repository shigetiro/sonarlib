# SPDX-License-Identifier: GPL-3.0-or-later
# Example external third-party kit for sonarlib (docs/writing-a-kit.md).
# Can be built either:
#   1. Standalone against an installed sonarlib:
#        cmake -B build -DCMAKE_PREFIX_PATH=/path/to/sonarlib-install
#   2. Side-loaded into sonarlib or a port via:
#        cmake -B build -DSONAR_EXTRA_KITS=/path/to/third_party_kit
cmake_minimum_required(VERSION 3.25)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(example_third_party_kit LANGUAGES C CXX)
    find_package(sonarlib REQUIRED)
    include(CTest)
endif()

sonar_add_kit(example_ext
    NAMESPACE thirdparty
    SOURCES src/example_ext.c
    INCLUDE_DIRS include
    LINKS sonar::core
)
