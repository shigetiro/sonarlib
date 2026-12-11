# SPDX-License-Identifier: GPL-3.0-or-later
# CMake toolchain for Sega Dreamcast (SH-4 @ 200 MHz, 16 MB RAM, 8 MB VRAM, PowerVR2 CLX2) using KallistiOS PowerVR2.
#
# Usage:
#   source /opt/toolchains/dc/kos/environ.sh
#   cmake --preset dreamcast-kos
#   cmake --build --preset dreamcast-kos
#
# Or directly:
#   cmake -B build/dreamcast -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/dreamcast-kos.cmake -G Ninja

if(DEFINED ENV{KOS_CMAKE_TOOLCHAIN} AND EXISTS "$ENV{KOS_CMAKE_TOOLCHAIN}")
    include("$ENV{KOS_CMAKE_TOOLCHAIN}")
elseif(DEFINED ENV{KOS_BASE} AND EXISTS "$ENV{KOS_BASE}/utils/cmake/dreamcast.toolchain.cmake")
    include("$ENV{KOS_BASE}/utils/cmake/dreamcast.toolchain.cmake")
elseif(EXISTS "/opt/toolchains/dc/kos/utils/cmake/dreamcast.toolchain.cmake")
    set(ENV{KOS_BASE} "/opt/toolchains/dc/kos")
    include("/opt/toolchains/dc/kos/utils/cmake/dreamcast.toolchain.cmake")
elseif(DEFINED ENV{KOS_BASE} AND EXISTS "$ENV{KOS_BASE}/utils/cmake/kallistios.cmake")
    include("$ENV{KOS_BASE}/utils/cmake/kallistios.cmake")
else()
    message(FATAL_ERROR
        "sonarlib dreamcast-kos toolchain: KallistiOS not found.\n"
        "Run inside docker.io/kallistios/dc-kos-toolchain:latest, or install KallistiOS + kos-ports\n"
        "(freetype when SONAR_WITH_UI=ON) and source environ.sh so KOS_BASE / KOS_CMAKE_TOOLCHAIN are set.")
endif()

# kos-cc / kos-c++ already supplies the exact KOS_SH4_PRECISION ABI flags (-m4-single, -ml, etc.).
set(SONAR_CONSOLE_C_FLAGS "-O3" CACHE STRING "Dreamcast SH-4 C flags")
set(SONAR_CONSOLE_CXX_FLAGS "-O3 -fno-exceptions -fno-rtti" CACHE STRING "Dreamcast SH-4 C++ flags")

# Default sonarlib options for Dreamcast: shared FixedSink over native KOS PowerVR2 PvrDriver, zero shaders, zero SDL3,
# full RmlUi overlay kept enabled with compact console fonts (saves ~383 KB of RAM/ROM).
set(SONAR_TARGET_CONSOLE "dreamcast" CACHE STRING "" FORCE)
set(SONAR_GPU_PROFILE "legacy" CACHE STRING "" FORCE)
set(SONAR_WITH_SDL3 OFF CACHE BOOL "" FORCE)
set(SONAR_WITH_GL OFF CACHE BOOL "" FORCE)
set(SONAR_WITH_SHADERCROSS "OFF" CACHE STRING "" FORCE)
set(SONAR_BUILD_SHADERS OFF CACHE BOOL "" FORCE)
set(SONAR_WITH_UI ON CACHE BOOL "" FORCE)
set(SONAR_UI_COMPACT_FONTS ON CACHE BOOL "" FORCE)
set(SONAR_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(SONAR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SONAR_BUILD_EXAMPLES ON CACHE BOOL "" FORCE)
set(SONAR_INSTALL OFF CACHE BOOL "" FORCE)
