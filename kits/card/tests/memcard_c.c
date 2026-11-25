// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: kit/card/card.h must be valid C. Runs with the kit started and both slots empty. */
#include <sonar/kit/card/card.h>

#include <string.h>

int sl_test_card_memcard_c(void);

static void copy_view(void* user, const sl_card_dir_entry* entry, const void* from, void* to, uint32_t length) {
    (void)user;
    (void)entry;
    memcpy(to, from, length);
}

int sl_test_card_memcard_c(void) {
    /* A desc with one view, filled from C: the kit is started, so init refuses it as started, after its checks. */
    static const sl_memcard_view view = {.prefix = "save", .to_host = copy_view, .to_console = copy_view};
    sl_memcard_desc desc = {SL_SIZE(sl_memcard_desc), .game_code = {'G', 'A', 'F', 'E'}, .maker_code = {'0', '1'},
                            .views = &view, .view_count = 1};
    if (sl_memcard_init(&desc) != SL_ERROR_ALREADY_INITIALIZED)
        return 4;
    desc.view_count = SL_MEMCARD_MAX_VIEWS + 1;
    if (sl_memcard_init(&desc) != SL_ERROR_INVALID_ARGUMENT)
        return 5;

    sl_memcard_file file = {.slot = 1, .file_no = 0, .length = SL_CARD_BLOCK_SIZE};
    unsigned char buffer[SL_MEMCARD_READ_SIZE];
    uint32_t mbits = 0;
    if (sl_memcard_probe(1, &mbits, NULL) != SL_MEMCARD_NO_CARD)
        return 1;
    if (sl_memcard_read(&file, buffer, sizeof buffer, 0, NULL, NULL) != SL_MEMCARD_NO_CARD)
        return 2;
    return sl_memcard_get_result(1) == SL_MEMCARD_NO_CARD ? 0 : 3;
}
