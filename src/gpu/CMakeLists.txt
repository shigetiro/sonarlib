# SPDX-License-Identifier: GPL-3.0-or-later
# gpu: the render hardware interface (RHI) and its backends. Private to core: its headers name no backend type, and only
# core and the gpu tests link it. The sdlgpu backend builds with SDL3; without it, creating a device fails with
# SL_ERROR_UNSUPPORTED.
add_library(sonar_gpu STATIC device.cpp format.cpp)
if(SONAR_WITH_SDL3)
    target_sources(sonar_gpu PRIVATE sdlgpu/sdlgpu_device.cpp)
    if(SONAR_WITH_GL)
        target_sources(sonar_gpu PRIVATE gl/gl_device.cpp)
        target_compile_definitions(sonar_gpu PRIVATE SONAR_WITH_GL=1)
    endif()
    target_link_libraries(sonar_gpu PRIVATE ${SONAR_SDL3_TARGET})
    if(SONAR_SDL3_RAYS)
        target_compile_definitions(sonar_gpu PRIVATE SONAR_SDL3_RAYS=1)
    endif()
    if(SONAR_SDL3_PIPELINE_CACHE)
        target_compile_definitions(sonar_gpu PRIVATE SONAR_SDL3_PIPELINE_CACHE=1)
    endif()
    if(SONAR_SDL3_SHADERCROSS)
        target_link_libraries(sonar_gpu PRIVATE ${SONAR_SDL3_SHADERCROSS_TARGET})
        target_compile_definitions(sonar_gpu PRIVATE SONAR_SDL3_SHADERCROSS=1)
    endif()
else()
    target_sources(sonar_gpu PRIVATE null_gpu.cpp)
endif()
target_include_directories(sonar_gpu
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(sonar_gpu PUBLIC sonar::base)
sl_target_defaults(sonar_gpu)
