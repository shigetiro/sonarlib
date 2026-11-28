add_library(sonar_fmt_afs STATIC src/afs.cpp)
add_library(sonar::fmt_afs ALIAS sonar_fmt_afs)
target_include_directories(sonar_fmt_afs PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_fmt_afs PUBLIC sonar::base)
sl_target_defaults(sonar_fmt_afs)
if(SONAR_BUILD_TESTS)
    sl_add_test(fmt_afs TIER unit SOURCES tests/afs_test.cpp tests/afs_c.c LIBRARIES sonar::fmt_afs)
endif()
