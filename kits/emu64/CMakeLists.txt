# emu64's combiner and render state on classic materials (emu64/combine.h, emu64/render_mode.h). Depends on core only
# (architecture.md rule 4).
add_library(sonar_kit_emu64 STATIC src/combine.cpp src/render_mode.cpp)
add_library(sonar::kit_emu64 ALIAS sonar_kit_emu64)
target_include_directories(sonar_kit_emu64 PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_emu64 PUBLIC sonar::core)
sl_target_defaults(sonar_kit_emu64)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_emu64 TIER unit SOURCES tests/combine_test.cpp tests/combine_c.c tests/render_mode_test.cpp
        tests/render_mode_c.c LIBRARIES sonar::kit_emu64)
endif()
