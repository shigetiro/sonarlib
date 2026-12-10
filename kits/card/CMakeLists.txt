# SPDX-License-Identifier: GPL-3.0-or-later
# The console card library's virtual memory card on the save store (card.h), and the store's cards read and changed
# outside a running game (store.h). Depends on core, formats/card, and formats/gx for a file's banner, decoded as its
# save's picture.
add_library(sonar_kit_card STATIC src/card_store.cpp src/card_ui.cpp src/memcard.cpp src/store.cpp)
add_library(sonar::kit_card ALIAS sonar_kit_card)
target_include_directories(sonar_kit_card PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
                                                 "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(sonar_kit_card PUBLIC sonar::core sonar::fmt_card PRIVATE sonar::fmt_gx)
sl_target_defaults(sonar_kit_card)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_card TIER unit SOURCES tests/memcard_test.cpp tests/memcard_c.c tests/store_test.cpp tests/store_c.c
                LIBRARIES sonar::kit_card)
    # The store cases write only below the build directory.
    if(TARGET kit_card)
        target_include_directories(kit_card PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit/core")
        target_compile_definitions(kit_card PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/kit_card")
    endif()
endif()
