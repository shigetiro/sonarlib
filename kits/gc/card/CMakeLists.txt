# SPDX-License-Identifier: GPL-3.0-or-later
# The console card library's virtual memory card on the save store (card.h), and the store's cards read and changed
# outside a running game (store.h). Depends on core, formats/gc/card, and formats/gc/gx for a file's banner, decoded as
# its save's picture.
sonar_add_kit(card
    SOURCES src/card_store.cpp src/card_ui.cpp src/memcard.cpp src/store.cpp
    LINKS sonar::fmt_card
    PRIVATE_LINKS sonar::fmt_gx
)

if(SONAR_BUILD_TESTS)
    sl_add_test(kit_card TIER unit SOURCES tests/memcard_test.cpp tests/memcard_c.c tests/store_test.cpp tests/store_c.c
                LIBRARIES sonar::kit_card)
    # The store cases write only below the build directory.
    if(TARGET kit_card)
        target_include_directories(kit_card PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit/core")
        target_compile_definitions(kit_card PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/kit_card")
    endif()
endif()
