// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: copy.h must be valid C, because C tools decode register state. Decodes a copy through the C API. */
#include <sonar/fmt/gx/copy.h>

int sl_test_gx_copy_c(void);

int sl_test_gx_copy_c(void) {
    sl_gx_register_state state;
    sl_gx_register_state_init(&state);
    sl_gx_register_bp_write(&state, 0x4A077E7Fu); /* 640 x 480 */
    sl_gx_register_bp_write(&state, 0x4D0000A0u);
    sl_gx_register_bp_write(&state, 0x52000040u); /* RGB565 */
    sl_gx_copy copy = {SL_SIZE(sl_gx_copy)};
    if (sl_gx_copy_decode(&state, 640, 480, &copy) != SL_GX_COPY_TEXTURE)
        return 1;
    if (copy.width != 640 || copy.height != 480 || copy.desc.format != SL_COPY_RGB565)
        return 2;
    sl_gx_register_bp_write(&state, 0x52004040u); /* to the XFB */
    if (sl_gx_copy_decode(&state, 640, 480, &copy) != SL_GX_COPY_DISPLAY)
        return 3;
    return 0;
}
