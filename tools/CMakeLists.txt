# Host tools (architecture.md, Layers): command lines over library code, built for the machine running the build.
# They may use base and core's internals.
add_executable(sl-symbols symbols/main.cpp)
add_executable(sl-dump-compare dump_compare/main.cpp)
foreach(tool sl-symbols sl-dump-compare)
    target_include_directories(${tool} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common")
    target_link_libraries(${tool} PRIVATE sonar_core_internal)
    sl_target_defaults(${tool})
endforeach()
add_executable(sl-disc disc/main.cpp)
target_link_libraries(sl-disc PRIVATE sonar::fmt_disc)
sl_target_defaults(sl-disc)
# sl-shader-cross (shader_cross/) is not built here. cmake/SonarShaders.cmake builds it as a separate project, so it
# gets the pinned SPIRV-Cross and none of this build's flags.
