add_library(sonar_fmt_prs STATIC src/prs.cpp)
add_library(sonar::fmt_prs ALIAS sonar_fmt_prs)
target_include_directories(sonar_fmt_prs PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_prs PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_prs)
if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_prs TIER unit SOURCES tests/prs_test.cpp tests/prs_c.c LIBRARIES sonar::fmt_prs)
endif()
