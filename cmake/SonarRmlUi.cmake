# SPDX-License-Identifier: GPL-3.0-or-later
# RmlUi for the overlay (the ui module): a pinned release built from source as the private static library sonar_rmlui,
# from its core, its elements, its layout engine and its FreeType font engine only. RmlUi's own CMake project is not
# used: its samples, backends, plugins, debugger and Lua are left out. No public header of sonarlib names RmlUi.
# FETCHCONTENT_SOURCE_DIR_RMLUI may name a local copy of the same release for builds without network access.
#
# FreeType, which RmlUi renders glyphs with: the system's when CMake finds it, else a pinned release built from source
# as a static library without its optional zlib, PNG, HarfBuzz, Brotli and bzip2. Sets SONAR_FREETYPE_TARGET to the
# target linked, and SONAR_FREETYPE_FETCHED.

set(SONAR_RMLUI_VERSION 6.3)
set(SONAR_RMLUI_SHA256 d977298bb6147610e5984d5db85ddf284020d655a8713913f6982074f1dbdede)
set(SONAR_FREETYPE_VERSION 2.15.0)
set(SONAR_FREETYPE_SHA256 93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5)

if(NOT SONAR_FETCH_RMLUI AND NOT FETCHCONTENT_SOURCE_DIR_RMLUI)
    message(FATAL_ERROR "sonarlib: the overlay needs RmlUi ${SONAR_RMLUI_VERSION}. Set SONAR_FETCH_RMLUI=ON to "
                        "download it, FETCHCONTENT_SOURCE_DIR_RMLUI to a copy of it, or SONAR_WITH_UI=OFF to build "
                        "without the overlay.")
endif()

include(FetchContent)

find_package(Freetype QUIET)
if(FREETYPE_FOUND)
    set(SONAR_FREETYPE_TARGET Freetype::Freetype)
    set(SONAR_FREETYPE_FETCHED OFF)
    message(STATUS "sonarlib: FreeType ${FREETYPE_VERSION_STRING} found")
else()
    if(NOT SONAR_FETCH_FREETYPE)
        message(FATAL_ERROR "sonarlib: FreeType not found. Install it, set SONAR_FETCH_FREETYPE=ON to build "
                            "FreeType ${SONAR_FREETYPE_VERSION} from source, or set SONAR_WITH_UI=OFF to build "
                            "without the overlay.")
    endif()
    message(STATUS "sonarlib: building FreeType ${SONAR_FREETYPE_VERSION} from source")
    set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
    set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
    # sonarlib's package installs it beside sonarlib's static libraries, which link it (cmake/SonarInstall.cmake).
    if(SONAR_INSTALL)
        set(SKIP_INSTALL_ALL OFF CACHE BOOL "" FORCE)
    else()
        set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    endif()
    set(_sl_shared ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_Declare(freetype
        URL "https://download.savannah.gnu.org/releases/freetype/freetype-${SONAR_FREETYPE_VERSION}.tar.xz"
        URL_HASH SHA256=${SONAR_FREETYPE_SHA256}
        SYSTEM)
    FetchContent_MakeAvailable(freetype)
    set(BUILD_SHARED_LIBS ${_sl_shared})
    set(SONAR_FREETYPE_TARGET freetype)
    set(SONAR_FREETYPE_FETCHED ON)
endif()

message(STATUS "sonarlib: building RmlUi ${SONAR_RMLUI_VERSION} from source")
FetchContent_Declare(rmlui
    URL "https://github.com/mikke89/RmlUi/archive/refs/tags/${SONAR_RMLUI_VERSION}.tar.gz"
    URL_HASH SHA256=${SONAR_RMLUI_SHA256})
# Populated only: its CMake project is not added, and the sources below are built.
FetchContent_GetProperties(rmlui)
if(NOT rmlui_POPULATED)
    if(POLICY CMP0169)
        cmake_policy(PUSH)
        cmake_policy(SET CMP0169 OLD)
        FetchContent_Populate(rmlui)
        cmake_policy(POP)
    else()
        FetchContent_Populate(rmlui)
    endif()
endif()

file(GLOB _sl_rmlui_sources CONFIGURE_DEPENDS
    "${rmlui_SOURCE_DIR}/Source/Core/*.cpp"
    "${rmlui_SOURCE_DIR}/Source/Core/Elements/*.cpp"
    "${rmlui_SOURCE_DIR}/Source/Core/Layout/*.cpp"
    "${rmlui_SOURCE_DIR}/Source/Core/FontEngineDefault/*.cpp")
add_library(sonar_rmlui STATIC ${_sl_rmlui_sources})
# RmlUi's headers are system headers to sonarlib, so its warnings never fail sonarlib's -Werror build; its own sources
# build without sonarlib's warning set. Floating-point contraction stays off, as everywhere else.
target_include_directories(sonar_rmlui SYSTEM PUBLIC "$<BUILD_INTERFACE:${rmlui_SOURCE_DIR}/Include>")
target_compile_definitions(sonar_rmlui PUBLIC RMLUI_STATIC_LIB
    PRIVATE RMLUI_FONT_ENGINE_FREETYPE "RMLUI_VERSION=\"${SONAR_RMLUI_VERSION}\"")
target_link_libraries(sonar_rmlui PRIVATE ${SONAR_FREETYPE_TARGET})
if(SONAR_TARGET_CONSOLE STREQUAL "dreamcast" AND NOT SONAR_FREETYPE_FETCHED)
    # kos-ports' static libfreetype.a enables PNG/gzip/bzip2 font readers, so link its transitive static libraries.
    target_link_libraries(sonar_rmlui PRIVATE png z bz2)
endif()
set_target_properties(sonar_rmlui PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE "${CMAKE_POSITION_INDEPENDENT_CODE}")
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(sonar_rmlui PRIVATE /W0 /utf-8 /fp:precise)
else()
    target_compile_options(sonar_rmlui PRIVATE -w -ffp-contract=off)
endif()
