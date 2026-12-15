// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: fmt/card/card.h must be valid C. */
#include <sonar/fmt/card/card.h>

#include <string.h>

int sl_test_card_format_c(void);

int sl_test_card_format_c(void) {
    unsigned char bytes[SL_CARD_DIR_ENTRY_SIZE];
    char name[SL_CARD_GCI_NAME_SIZE];
    size_t length = 0, offset = 0;
    sl_card_dir_entry entry;
    sl_card_image* image = NULL;
    memset(bytes, 0xff, sizeof bytes);
    sl_card_dir_entry_decode(bytes, &entry);
    if (!sl_card_dir_entry_is_free(&entry))
        return 1;
    if (sl_card_gci_read(bytes, sizeof bytes, &entry) != SL_CARD_BAD_FILE)
        return 2;
    if (sl_card_savefile_read(bytes, sizeof bytes, &entry, &offset) != SL_CARD_BAD_FILE)
        return 3;
    /* Each of the 38 bytes 0xFF is U+00FF in CP1252, two bytes of UTF-8. */
    if (sl_card_gci_file_name(&entry, 0, name, sizeof name, &length) != SL_CARD_OK || length != 82)
        return 4;
    if (sl_card_image_add_file_at(bytes, sizeof bytes, &entry, bytes, 0) != SL_CARD_INVALID_ARGUMENT)
        return 5;
    if (sl_card_image_open(bytes, sizeof bytes, &image) != SL_CARD_TRUNCATED || image != NULL)
        return 6;
    sl_card_image_close(image);
    return sl_card_image_get_info(NULL) == NULL ? 0 : 7;
}
