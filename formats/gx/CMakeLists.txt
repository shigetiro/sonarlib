# GX formats: display lists, textures, meshes, materials and FIFO logs. Depends on base only (architecture.md rule 3).
add_library(sonar_fmt_gx STATIC src/dff.cpp src/display_list.cpp src/material.cpp src/mesh.cpp
    src/texture.cpp)
add_library(sonar::fmt_gx ALIAS sonar_fmt_gx)
target_include_directories(sonar_fmt_gx PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                              "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_gx PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_gx)

if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_gx_dff TIER unit SOURCES tests/dff_test.cpp tests/dff_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_display_list TIER unit SOURCES tests/display_list_test.cpp tests/display_list_c.c
        LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_material TIER unit SOURCES tests/material_test.cpp tests/material_c.c
        LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_mesh TIER unit SOURCES tests/mesh_test.cpp tests/mesh_c.c LIBRARIES sonar::fmt_gx)
    sl_add_test(fmt_gx_texture TIER unit SOURCES tests/texture_test.cpp tests/texture_c.c LIBRARIES sonar::fmt_gx)
endif()
