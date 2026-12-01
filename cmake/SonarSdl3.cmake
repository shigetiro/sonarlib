# SPDX-License-Identifier: GPL-3.0-or-later
# SDL3 for the platform and GPU backends: an installed SDL 3.4 or later, else a pinned release built from source as
# a static library with only the subsystems sonarlib uses. Sets SONAR_SDL3_TARGET to the target to link.
#
# SONAR_SDL3_RAYS always builds the pinned release, with sonarlib's own patches applied in order: ray queries on
# SDL_GPU (third_party/sdl3/patches, step 17l.1). An installed SDL cannot carry them.

set(SONAR_SDL3_VERSION 3.4.18)
set(SONAR_SDL3_SHA256 9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3)

if(SONAR_SDL3_RAYS)
    if(NOT SONAR_FETCH_SDL3)
        message(FATAL_ERROR "sonarlib: SONAR_SDL3_RAYS patches SDL ${SONAR_SDL3_VERSION} built from source; "
                            "set SONAR_FETCH_SDL3=ON or SONAR_SDL3_RAYS=OFF.")
    endif()
else()
    find_package(SDL3 3.4 CONFIG QUIET)
endif()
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
set(_sl_sdl3_patch)
if(SONAR_SDL3_RAYS)
    # The patched tree lives apart from a plain one, so turning the option off never builds a patched SDL, and is
    # named by its patches, so a changed patch is applied to a fresh tree instead of skipped on one patched before.
    find_package(Git REQUIRED)
    file(GLOB _sl_sdl3_patches "${PROJECT_SOURCE_DIR}/third_party/sdl3/patches/*.patch")
    list(SORT _sl_sdl3_patches)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_sl_sdl3_patches})
    set(_sl_sdl3_sums)
    foreach(_sl_sdl3_file IN LISTS _sl_sdl3_patches)
        file(SHA256 "${_sl_sdl3_file}" _sl_sdl3_sum)
        string(APPEND _sl_sdl3_sums "${_sl_sdl3_sum}")
    endforeach()
    string(SHA256 _sl_sdl3_id "${_sl_sdl3_sums}")
    string(SUBSTRING "${_sl_sdl3_id}" 0 12 _sl_sdl3_id)
    set(_sl_sdl3_patch
        SOURCE_DIR "${FETCHCONTENT_BASE_DIR}/sdl3-rays-${_sl_sdl3_id}-src"
        BINARY_DIR "${FETCHCONTENT_BASE_DIR}/sdl3-rays-${_sl_sdl3_id}-build"
        SUBBUILD_DIR "${FETCHCONTENT_BASE_DIR}/sdl3-rays-${_sl_sdl3_id}-subbuild"
        PATCH_COMMAND "${CMAKE_COMMAND}" "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}"
                      "-DPATCH_DIR=${PROJECT_SOURCE_DIR}/third_party/sdl3/patches" -DSOURCE_DIR=<SOURCE_DIR>
                      -P "${PROJECT_SOURCE_DIR}/cmake/SonarApplyPatches.cmake")
    message(STATUS "sonarlib: SDL ${SONAR_SDL3_VERSION} with sonarlib's ray query patches")
endif()
FetchContent_Declare(SDL3
    URL "https://github.com/libsdl-org/SDL/releases/download/release-${SONAR_SDL3_VERSION}/SDL3-${SONAR_SDL3_VERSION}.tar.gz"
    URL_HASH SHA256=${SONAR_SDL3_SHA256}
    ${_sl_sdl3_patch}
    # SDL's headers are system headers to sonarlib, so its warnings never fail sonarlib's -Werror build.
    SYSTEM)
FetchContent_MakeAvailable(SDL3)
set(SONAR_SDL3_TARGET SDL3::SDL3-static)
