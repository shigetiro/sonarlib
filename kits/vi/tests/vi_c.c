// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: vi/vi.h must be valid C. Runs with the runtime stopped and the kit not started. */
#include <sonar/kit/vi/vi.h>

int sl_test_vi_c(void);

static void on_retrace(uint32_t count) { (void)count; }

int sl_test_vi_c(void) {
    sl_vi_desc desc = {SL_SIZE(sl_vi_desc), .tv_format = SL_VI_TV_PAL};
    if (sl_vi_init(&desc) != SL_ERROR_NOT_INITIALIZED)
        return 1;
    if (sl_vi_set_post_retrace_callback(on_retrace) != NULL)
        return 2;
    if (sl_vi_set_post_retrace_callback(NULL) != on_retrace)
        return 3;
    sl_vi_pan pan = {0, 0, 0, 0};
    if (sl_vi_get_pan(&pan) != SL_ERROR_NOT_FOUND)
        return 5;
    return sl_vi_wait_for_retrace() == SL_ERROR_NOT_INITIALIZED ? 0 : 4;
}
