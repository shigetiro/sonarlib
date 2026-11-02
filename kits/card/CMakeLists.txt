# The console card library's virtual memory card on the save store (memcard.h). Depends on core and formats/card
# (architecture.md rule 4).
add_library(sonar_kit_card STATIC src/memcard.cpp)
add_library(sonar::kit_card ALIAS sonar_kit_card)
target_include_directories(sonar_kit_card PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                 "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_card PUBLIC sonar::core sonar::fmt_card)
sl_target_defaults(sonar_kit_card)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_card TIER unit SOURCES tests/memcard_test.cpp tests/memcard_c.c LIBRARIES sonar::kit_card)
endif()
