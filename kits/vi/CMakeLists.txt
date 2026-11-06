# The Dolphin SDK's video library on the runtime's retrace clock (decisions.md D44). Depends on core only
# (architecture.md rule 4).
add_library(sonar_kit_vi STATIC src/vi.cpp)
add_library(sonar::kit_vi ALIAS sonar_kit_vi)
target_include_directories(sonar_kit_vi PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                               "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_vi PUBLIC sonar::core)
sl_target_defaults(sonar_kit_vi)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_vi TIER unit SOURCES tests/vi_test.cpp tests/vi_c.c LIBRARIES sonar::kit_vi)
endif()
