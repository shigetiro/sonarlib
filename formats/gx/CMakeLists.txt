# GX formats: texture decoders. Depends on base only (architecture.md rule 3).
add_library(sonar_fmt_gx STATIC src/texture.cpp)
add_library(sonar::fmt_gx ALIAS sonar_fmt_gx)
target_include_directories(sonar_fmt_gx PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(sonar_fmt_gx PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_gx)

if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_gx_texture TIER unit SOURCES tests/texture_test.cpp tests/texture_c.c LIBRARIES sonar::fmt_gx)
endif()
