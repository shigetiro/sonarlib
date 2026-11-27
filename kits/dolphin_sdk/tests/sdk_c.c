// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the kit's headers must be valid C. */
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>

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
    sl_dolphin_sdk_shutdown();
    return sl_dolphin_sdk_set_dsp(NULL) == SL_OK ? 0 : 4;
}
