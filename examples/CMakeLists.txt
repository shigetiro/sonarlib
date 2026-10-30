# Small programs that exercise the public API. Each example's game code is a library, so the tests can run it too.

add_library(sonar_example_tick30 STATIC tick30/scene.c)
target_include_directories(sonar_example_tick30 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tick30")
target_link_libraries(sonar_example_tick30 PUBLIC sonar::core)
sl_target_defaults(sonar_example_tick30)

if(SONAR_BUILD_EXAMPLES)
    add_executable(tick30 tick30/main.c)
    target_link_libraries(tick30 PRIVATE sonar_example_tick30)
    sl_target_defaults(tick30)
endif()
