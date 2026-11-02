/* Compiled as C11: card/format.h must be valid C. */
#include <sonar/card/format.h>

#include <string.h>

int sl_test_card_format_c(void);

int sl_test_card_format_c(void) {
    unsigned char bytes[SL_CARD_DIR_ENTRY_SIZE];
    sl_card_dir_entry entry;
    sl_card_image image;
    memset(bytes, 0xff, sizeof bytes);
    sl_card_dir_entry_decode(bytes, &entry);
    if (!sl_card_dir_entry_is_free(&entry))
        return 1;
    if (sl_card_gci_read(bytes, sizeof bytes, &entry) != SL_CARD_BAD_FILE)
        return 2;
    return sl_card_image_open(bytes, sizeof bytes, &image) == SL_CARD_TRUNCATED ? 0 : 3;
}
