# The fixture port's build: the decompilation's units through sonar_port_read, its own boot in place of one.
cmake_minimum_required(VERSION 3.25)
project(fixture_port LANGUAGES C CXX)

if(NOT SONARLIB_DIR)
    set(SONARLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/sonarlib")
endif()
include("${SONARLIB_DIR}/cmake/SonarPort.cmake")

sonar_port_read(PREFIX FX PORT "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(fixture_port seam/boot.cpp)
sonar_decomp_add_units(fixture_port PREFIX FX ROOT "${FX_DECOMP_ROOT}" UNITS ${FX_PORT_UNITS})
target_include_directories(fixture_port PRIVATE ${FX_PORT_INCLUDE_DIRS})
