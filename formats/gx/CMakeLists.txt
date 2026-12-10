# SPDX-License-Identifier: GPL-3.0-or-later
# GX formats: display lists, textures, meshes, materials, copies and FIFO logs, and the texture cache. Depends on
# base, and on core for the texture cache's native textures and the copies' descriptions.
add_library(sonar_fmt_gx STATIC src/copy.cpp src/dff.cpp src/display_list.cpp src/fog.cpp src/light.cpp
    src/material.cpp src/mesh.cpp src/pack_name.cpp src/projection.cpp src/texture.cpp src/texture_cache.cpp
    src/triangulate.cpp)
add_library(sonar::fmt_gx ALIAS sonar_fmt_gx)
target_include_directories(sonar_fmt_gx PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                              "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_gx PUBLIC sonar::base sonar::core)
sl_target_defaults(sonar_fmt_gx)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/texture.cpp src/texture_cache.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_gx_copy TIER unit SOURCES tests/copy_test.cpp tests/copy_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_dff TIER unit SOURCES tests/dff_test.cpp tests/dff_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_display_list TIER unit SOURCES tests/display_list_test.cpp tests/display_list_c.c
        LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_fog TIER unit SOURCES tests/fog_test.cpp tests/fog_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_light TIER unit SOURCES tests/light_test.cpp tests/light_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_material TIER unit SOURCES tests/material_test.cpp tests/material_c.c
        LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_mesh TIER unit SOURCES tests/mesh_test.cpp tests/mesh_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_projection TIER unit SOURCES tests/projection_test.cpp tests/projection_c.c
        LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_texture TIER unit SOURCES tests/texture_test.cpp tests/texture_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_texture_cache TIER unit SOURCES tests/texture_cache_test.cpp tests/texture_cache_c.c
        LIBRARIES sonar::fmt_gx)
    # The texture pack cases test the names' code and make user directories below the build directory, with the
    # core tests' file helpers.
    if(TARGET fmt_gx_texture_cache)
        target_include_directories(fmt_gx_texture_cache PRIVATE src "${PROJECT_SOURCE_DIR}/tests/unit/core")
        target_compile_definitions(fmt_gx_texture_cache PRIVATE
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/fmt_gx_texture_cache")
    endif()
endif()
