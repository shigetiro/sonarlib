// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the kit's headers must be valid C. */
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>
#include <sonar/kit/dolphin_sdk/render_mode.h>

int sl_test_dolphin_sdk_c(void);

int sl_test_dolphin_sdk_c(void) {
    sl_dolphin_sdk_desc desc = {SL_SIZE(sl_dolphin_sdk_desc), .main_memory_size = 1u << 20};
    if (sl_dolphin_sdk_init(&desc) != SL_ERROR_INVALID_ARGUMENT)
        return 1;
    if (sl_dolphin_sdk_init(NULL) != SL_OK)
        return 2;
    if (sl_dolphin_sdk_init(NULL) != SL_ERROR_ALREADY_INITIALIZED)
        return 3;
    {
        void* aram = NULL;
        uint32_t size = 0;
        if (sl_dolphin_sdk_get_aram(&aram, &size) != SL_OK || aram == NULL || size != 16u << 20)
            return 5;
        if (sl_dolphin_sdk_get_aram(NULL, &size) != SL_ERROR_INVALID_ARGUMENT)
            return 6;
    }
    {
        const uint32_t adapter = 0x04020200u;
        if (sl_dolphin_sdk_set_exi_type(0, 2, &adapter) != SL_OK || sl_dolphin_sdk_set_exi_type(0, 2, NULL) != SL_OK)
            return 7;
    }
    {
        sl_dolphin_sdk_gx_render_mode_obj mode = *sl_dolphin_sdk_render_mode(SL_DOLPHIN_SDK_RENDER_MODE_PAL_528_INT_DF);
        sl_dolphin_sdk_adjust_for_overscan(&mode, &mode, 8, 4);
        if (mode.fb_width != 624 || mode.efb_height != 520 || mode.vi_y_origin != 27)
            return 8;
    }
    sl_dolphin_sdk_shutdown();
    return sl_dolphin_sdk_set_dsp(NULL) == SL_OK ? 0 : 4;
}
