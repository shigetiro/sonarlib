cmake_minimum_required(VERSION 3.25)
project(sonarlib VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(WARNING "sonarlib targets 64-bit hosts (decisions.md D35); 32-bit builds are transitional only.")
endif()
include(TestBigEndian)
test_big_endian(SONAR_HOST_BIG_ENDIAN)
if(SONAR_HOST_BIG_ENDIAN)
    message(FATAL_ERROR "Big-endian hosts are not supported (decisions.md D35).")
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(SonarTargets)
include(SonarTools)

option(SONAR_WARNINGS_AS_ERRORS "Treat compiler warnings as errors (the CI presets enable this)" OFF)
option(SONAR_BUILD_TESTS "Build sonarlib's tests" ${PROJECT_IS_TOP_LEVEL})
option(SONAR_BUILD_EXAMPLES "Build the example programs" ${PROJECT_IS_TOP_LEVEL})
option(SONAR_BUILD_TOOLS "Build sonarlib's host tools: sl-symbols, sl-dump-compare" ON)
set(SONAR_TEST_TIERS "unit;synthetic" CACHE STRING
    "Test tiers this build runs (unit, synthetic, corpus, port); check-tests fails if any of their tests did not run")

option(SONAR_WITH_SDL3 "Build the SDL3 platform backend: windows, displays and devices (OFF: headless only)" ON)
option(SONAR_FETCH_SDL3 "Build a pinned SDL3 release from source when no installed SDL 3.4 is found" ON)

find_package(Threads REQUIRED)
if(SONAR_WITH_SDL3)
    include(SonarSdl3)
endif()

add_subdirectory(src/base)
add_subdirectory(src/platform)
add_subdirectory(src/core)
if(SONAR_BUILD_TOOLS OR SONAR_BUILD_TESTS)
    add_subdirectory(tools)
endif()
# The tests run the examples, so they build with either.
if(SONAR_BUILD_EXAMPLES OR SONAR_BUILD_TESTS)
    add_subdirectory(examples)
endif()

if(SONAR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    sl_finalize_tests()
endif()
