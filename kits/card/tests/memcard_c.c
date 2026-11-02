/* Compiled as C11: card/memcard.h must be valid C. Runs with the kit started and both slots empty. */
#include <sonar/card/memcard.h>

int sl_test_card_memcard_c(void);

int sl_test_card_memcard_c(void) {
    sl_memcard_file file = {.slot = 1, .file_no = 0, .length = SL_CARD_BLOCK_SIZE};
    unsigned char buffer[SL_MEMCARD_READ_SIZE];
    uint32_t mbits = 0;
    if (sl_memcard_probe(1, &mbits, NULL) != SL_MEMCARD_NO_CARD)
        return 1;
    if (sl_memcard_read(&file, buffer, sizeof buffer, 0, NULL, NULL) != SL_MEMCARD_NO_CARD)
        return 2;
    return sl_memcard_get_result(1) == SL_MEMCARD_NO_CARD ? 0 : 3;
}
