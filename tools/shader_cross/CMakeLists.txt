# SPDX-License-Identifier: GPL-3.0-or-later
# sl-shader-cross, a host tool of the shader build (cmake/SonarShaders.cmake). It is its own project, built for the
# machine running the build with that build's compiler but none of its flags, so a sanitizer or cross build never
# reaches it. SPIRV-Cross comes from SONAR_SPIRV_CROSS_URL, checked against SONAR_SPIRV_CROSS_SHA256.
cmake_minimum_required(VERSION 3.25)
project(sl_shader_cross LANGUAGES CXX)

option(SONAR_WARNINGS_AS_ERRORS "Treat warnings in sl-shader-cross as errors" OFF)
if(NOT SONAR_SPIRV_CROSS_URL OR NOT SONAR_SPIRV_CROSS_SHA256)
    message(FATAL_ERROR "sl-shader-cross: set SONAR_SPIRV_CROSS_URL and SONAR_SPIRV_CROSS_SHA256")
endif()

include(FetchContent)
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_STATIC ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(spirv_cross
    URL "${SONAR_SPIRV_CROSS_URL}"
    URL_HASH SHA256=${SONAR_SPIRV_CROSS_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    SYSTEM)
FetchContent_MakeAvailable(spirv_cross)

add_executable(sl-shader-cross main.cpp)
target_link_libraries(sl-shader-cross PRIVATE spirv-cross-msl spirv-cross-glsl spirv-cross-core)
set_target_properties(sl-shader-cross PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(sl-shader-cross PRIVATE /W4 /permissive- /utf-8 /EHsc)
    if(SONAR_WARNINGS_AS_ERRORS)
        target_compile_options(sl-shader-cross PRIVATE /WX)
    endif()
else()
    target_compile_options(sl-shader-cross PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    if(SONAR_WARNINGS_AS_ERRORS)
        target_compile_options(sl-shader-cross PRIVATE -Werror)
    endif()
endif()
install(TARGETS sl-shader-cross RUNTIME DESTINATION bin)
