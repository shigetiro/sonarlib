# gpu: the render hardware interface (RHI) and its backends (rendering.md, GPU layer). Private to core: its headers
# name no backend type, and only core and the gpu tests link it. The sdlgpu backend builds with SDL3; without it,
# creating a device fails with SL_ERROR_UNSUPPORTED.
add_library(sonar_gpu STATIC device.cpp format.cpp)
if(SONAR_WITH_SDL3)
    target_sources(sonar_gpu PRIVATE sdlgpu/sdlgpu_device.cpp)
    target_link_libraries(sonar_gpu PRIVATE ${SONAR_SDL3_TARGET})
else()
    target_sources(sonar_gpu PRIVATE null_gpu.cpp)
endif()
target_include_directories(sonar_gpu
    # sonar.h for sl_result; the gpu layer calls nothing in core.
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>" "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(sonar_gpu PUBLIC sonar::base)
sl_target_defaults(sonar_gpu)
