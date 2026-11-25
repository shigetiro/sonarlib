# SPDX-License-Identifier: GPL-3.0-or-later
# emu64's entry points, which record its tasks into frames (emu64/emu64.h), and its materials and textures on cached
# native materials and native textures (the kit's own src/material.h and src/texture.h). Depends on core and
# formats/gx.
add_library(sonar_kit_emu64 STATIC src/combine.cpp src/compile.cpp src/emu64.cpp src/material.cpp src/record.cpp
    src/render_mode.cpp src/replay.cpp src/texconv.cpp src/texture.cpp src/tiles.cpp)
add_library(sonar::kit_emu64 ALIAS sonar_kit_emu64)
target_include_directories(sonar_kit_emu64 PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_emu64 PUBLIC sonar::core sonar::fmt_gx)
sl_target_defaults(sonar_kit_emu64)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_emu64 TIER unit SOURCES tests/combine_test.cpp tests/compile_test.cpp tests/emu64_test.cpp
        tests/emu64_c.c tests/gfx_c.c tests/material_test.cpp tests/material_c.c tests/record_test.cpp
        tests/render_mode_test.cpp tests/replay_test.cpp tests/texture_test.cpp tests/texture_c.c tests/tiles_test.cpp
        LIBRARIES sonar::kit_emu64)
    if(TARGET kit_emu64)
        # The combiner's and render state's tests reach the kit's own headers.
        target_include_directories(kit_emu64 PRIVATE src)
    endif()
    # Its own executable: it replaces the global operator new, which is process-wide.
    sl_add_test(kit_emu64_new TIER unit SOURCES tests/alloc_new_test.cpp LIBRARIES sonar::kit_emu64)
endif()
