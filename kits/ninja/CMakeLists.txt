# SPDX-License-Identifier: GPL-3.0-or-later
# Sega's Ninja library and Ginja on core: resources, GVR and GVM textures as formats/gx levels, object trees' poses,
# chunk and Ginja models compiled into core models, and the screen's 2D draws, read from the console's bytes, for any
# port whose game carries Ninja or Ginja. Depends on core and formats/gx.
add_library(sonar_kit_ninja STATIC src/bindings.cpp src/check.cpp src/compile.cpp src/draw.cpp src/ginja.cpp
                                   src/ginja_draw.cpp src/host.cpp src/import.cpp src/morph.cpp src/pixel.cpp
                                   src/pose.cpp src/screen.cpp src/screen_backdrop.cpp src/shape.cpp src/source.cpp
                                   src/store.cpp src/texture.cpp)
add_library(sonar::kit_ninja ALIAS sonar_kit_ninja)
target_include_directories(sonar_kit_ninja PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_ninja PUBLIC sonar::core sonar::fmt_gx)
sl_target_defaults(sonar_kit_ninja)
if(SONAR_TARGET_CONSOLE AND NOT MSVC)
    set_source_files_properties(src/screen.cpp src/draw.cpp src/ginja_draw.cpp src/pose.cpp PROPERTIES
        COMPILE_OPTIONS "-O2")
endif()

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_ninja TIER unit SOURCES tests/bindings_test.cpp tests/compile_test.cpp tests/draw_test.cpp
        tests/ginja_test.cpp tests/import_test.cpp tests/morph_test.cpp tests/ninja_c.c tests/pose_test.cpp
        tests/screen_c.c tests/screen_test.cpp tests/shape_test.cpp tests/source_test.cpp tests/store_test.cpp
        tests/texture_test.cpp
        LIBRARIES sonar::kit_ninja)
    # The compile, draw and import tests again, each model they compile written and read by the store first.
    sl_add_test(kit_ninja_store TIER unit SOURCES tests/compile_test.cpp tests/draw_test.cpp tests/ginja_test.cpp
        tests/import_test.cpp tests/store_roundtrip.cpp
        LIBRARIES sonar::kit_ninja)
    foreach(test kit_ninja kit_ninja_store)
        if(TARGET ${test})
            # The compile's tests reach the kit's own headers.
            target_include_directories(${test} PRIVATE src)
        endif()
    endforeach()
    if(TARGET kit_ninja_store)
        target_compile_definitions(kit_ninja_store PRIVATE NINJA_TEST_ROUNDTRIP)
    endif()
endif()
