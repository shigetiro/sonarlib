# SPDX-License-Identifier: GPL-3.0-or-later
# SDL_shadercross (optional): runtime SPIR-V to DXIL/MSL cross-compilation inside the sdlgpu backend, so Direct3D 12
# and Metal devices can compile SPIR-V shaders (including dynamically lowered classic materials on D3D12) using SDL's
# built-in shader cross-compiler. AUTO enables it when an installed SDL3_shadercross CMake package is found.
set(SONAR_SDL3_SHADERCROSS OFF)
set(SONAR_SDL3_SHADERCROSS_TARGET "")

if(NOT SONAR_WITH_SHADERCROSS STREQUAL "OFF")
    find_package(SDL3_shadercross QUIET)
    if(TARGET SDL3_shadercross::SDL3_shadercross)
        set(SONAR_SDL3_SHADERCROSS ON)
        set(SONAR_SDL3_SHADERCROSS_TARGET SDL3_shadercross::SDL3_shadercross)
    elseif(TARGET SDL3_shadercross::SDL3_shadercross-static)
        set(SONAR_SDL3_SHADERCROSS ON)
        set(SONAR_SDL3_SHADERCROSS_TARGET SDL3_shadercross::SDL3_shadercross-static)
    elseif(TARGET SDL3_shadercross::SDL3_shadercross-shared)
        set(SONAR_SDL3_SHADERCROSS ON)
        set(SONAR_SDL3_SHADERCROSS_TARGET SDL3_shadercross::SDL3_shadercross-shared)
    endif()
endif()

if(SONAR_SDL3_SHADERCROSS)
    message(STATUS "sonarlib: SDL3_shadercross found (${SONAR_SDL3_SHADERCROSS_TARGET})")
elseif(SONAR_WITH_SHADERCROSS STREQUAL "ON")
    message(FATAL_ERROR "sonarlib: SONAR_WITH_SHADERCROSS is ON but SDL3_shadercross was not found. Install "
                        "SDL3_shadercross or point CMAKE_PREFIX_PATH / SDL3_shadercross_DIR at it.")
endif()
