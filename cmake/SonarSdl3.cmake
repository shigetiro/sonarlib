# SPDX-License-Identifier: GPL-3.0-or-later
# SDL3 for the platform and GPU backends: an installed SDL 3.4 or later, else a pinned release built from source as
# a static library with only the subsystems sonarlib uses. Sets SONAR_SDL3_TARGET to the target to link.

set(SONAR_SDL3_VERSION 3.4.18)
set(SONAR_SDL3_SHA256 9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3)

find_package(SDL3 3.4 CONFIG QUIET)
if(SDL3_FOUND)
    if(TARGET SDL3::SDL3)
        set(SONAR_SDL3_TARGET SDL3::SDL3)
    else()
        set(SONAR_SDL3_TARGET SDL3::SDL3-static)
    endif()
    message(STATUS "sonarlib: SDL3 ${SDL3_VERSION} found")
    return()
endif()

if(NOT SONAR_FETCH_SDL3)
    message(FATAL_ERROR "sonarlib: SDL 3.4 or later not found. Install it, set SONAR_FETCH_SDL3=ON to build "
                        "SDL ${SONAR_SDL3_VERSION} from source, or set SONAR_WITH_SDL3=OFF to build without "
                        "windows.")
endif()

message(STATUS "sonarlib: building SDL ${SONAR_SDL3_VERSION} from source")
include(FetchContent)
# Only the static library, and only the subsystems the backends use: video, rendering (which backs the window
# surface's vsync), GPU (src/gpu's sdlgpu backend), joysticks and gamepads, and audio (the audio module's device sink).
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
# sonarlib's package installs it beside sonarlib's static libraries, which link it (cmake/SonarInstall.cmake).
if(SONAR_INSTALL)
    set(SDL_INSTALL ON CACHE BOOL "" FORCE)
    set(SDL_DISABLE_INSTALL OFF CACHE BOOL "" FORCE)
else()
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
endif()
set(SDL_AUDIO ON CACHE BOOL "" FORCE)
set(SDL_GPU ON CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
set(SDL_TRAY OFF CACHE BOOL "" FORCE)
set(SDL_POWER OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    URL "https://github.com/libsdl-org/SDL/releases/download/release-${SONAR_SDL3_VERSION}/SDL3-${SONAR_SDL3_VERSION}.tar.gz"
    URL_HASH SHA256=${SONAR_SDL3_SHA256}
    # SDL's headers are system headers to sonarlib, so its warnings never fail sonarlib's -Werror build.
    SYSTEM)
FetchContent_MakeAvailable(SDL3)
set(SONAR_SDL3_TARGET SDL3::SDL3-static)
