# JSystem's J2D and JUTResFont on the kit (jsys/j2d.h, jsys/font.h): J2D's port, orthographic projection, quads and
# lines, and the font's glyphs, as core's views and frame meshes, for any JSystem game. Depends on core and on
# formats/gx, for the font's pages (architecture.md rule 4).
add_library(sonar_kit_jsys STATIC src/font.cpp src/j2d.cpp)
add_library(sonar::kit_jsys ALIAS sonar_kit_jsys)
target_include_directories(sonar_kit_jsys PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                 "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_jsys PUBLIC sonar::core sonar::fmt_gx)
sl_target_defaults(sonar_kit_jsys)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_jsys TIER unit SOURCES tests/font_test.cpp tests/j2d_test.cpp tests/j2d_c.c LIBRARIES sonar::kit_jsys)
endif()
