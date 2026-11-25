// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: card/store.h must be valid C. Calls every function of it on the file store store_test.cpp opens
   below the build directory. */
#include <sonar/kit/card/store.h>

#include <string.h>

int sl_test_card_store_c(sl_save_store store);

static int count_card(void* user, const char* card) {
    (void)card;
    ++*(int*)user;
    return 0;
}

static int count_file(void* user, uint32_t file_no, const sl_card_dir_entry* entry, const void* gci, size_t size) {
    (void)file_no;
    (void)entry;
    (void)gci;
    (void)size;
    ++*(int*)user;
    return 0;
}

int sl_test_card_store_c(sl_save_store store) {
    static unsigned char gci[SL_CARD_GCI_HEADER_SIZE + SL_CARD_BLOCK_SIZE];
    static unsigned char image[4 * SL_CARD_MBIT_BYTES];
    if (sl_memcard_store_valid_name("c-card") != 1 || sl_memcard_store_valid_name("C card") != 0)
        return 1;

    sl_card_format_desc format = {SL_SIZE(sl_card_format_desc), .size_mbits = 4};
    sl_memcard_store_new_serial("c-card", 0, format.serial);
    if (sl_memcard_store_create(store, "c-card", &format, 0) != SL_MEMCARD_READY)
        return 2;

    sl_card_dir_entry entry = {.game_code = {'G', 'A', 'F', 'E'}, .maker_code = {'0', '1'}, .block_count = 1};
    memcpy(entry.file_name, "c", 1);
    memset(gci, 0x5A, sizeof gci);
    sl_card_dir_entry_encode(&entry, gci);
    uint32_t file_no = 99;
    if (sl_memcard_store_add_gci(store, "c-card", gci, sizeof gci, 0, &file_no) != SL_MEMCARD_READY || file_no != 0)
        return 3;

    sl_card_image_info info;
    if (sl_memcard_store_info(store, "c-card", &info) != SL_MEMCARD_READY || info.blocks != 59 ||
        info.free_blocks != 58 || info.file_count != 1)
        return 4;
    int files = 0;
    if (sl_memcard_store_files(store, "c-card", count_file, &files) != SL_MEMCARD_READY || files != 1)
        return 5;
    size_t size = 0;
    if (sl_memcard_store_get_gci(store, "c-card", 0, NULL, 0, &size) != SL_MEMCARD_READY || size != sizeof gci)
        return 6;
    if (sl_memcard_store_export_image(store, "c-card", image, sizeof image, &size) != SL_MEMCARD_READY ||
        size != sizeof image)
        return 7;
    if (sl_memcard_store_import_image(store, "c-copy", image, size, 0) != SL_MEMCARD_READY)
        return 8;
    int cards = 0;
    if (sl_memcard_store_cards(store, count_card, &cards) != SL_MEMCARD_READY || cards != 2)
        return 9;
    if (sl_memcard_store_remove_file(store, "c-card", 0) != SL_MEMCARD_READY)
        return 10;
    if (sl_memcard_store_remove(store, "c-copy") != SL_MEMCARD_READY)
        return 11;
    const void* gcis[1] = {gci};
    const size_t sizes[1] = {sizeof gci};
    if (sl_memcard_store_import_gcis(store, "c-gcis", &format, gcis, sizes, 1, 0) != SL_MEMCARD_READY)
        return 12;
    files = 0;
    if (sl_memcard_store_files(store, "c-gcis", count_file, &files) != SL_MEMCARD_READY || files != 1)
        return 13;
    if (strcmp(sl_memcard_result_string(SL_MEMCARD_NO_CARD), "no such card") != 0)
        return 14;
    return 0;
}
