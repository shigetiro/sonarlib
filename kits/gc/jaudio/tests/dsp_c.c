// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: jaudio/dsp.h, jaudio/nas_rom.h and jaudio/jaudio1.h must be valid C. sl_test_jaudio_dsp_c runs with
   the kit started and not yet set up. */
#include <sonar/kit/jaudio/dsp.h>
#include <sonar/kit/jaudio/jaudio1.h>
#include <sonar/kit/jaudio/nas_rom.h>

int sl_test_jaudio_dsp_c(void);

int sl_test_jaudio_dsp_c(void) {
    int16_t left[SL_JAUDIO_DSP_FRAME_SAMPLES], right[SL_JAUDIO_DSP_FRAME_SAMPLES];
    sl_jaudio_dsp_setup setup = {SL_SIZE(sl_jaudio_dsp_setup), .voices = NULL, .voice_count = 1};
    _Static_assert(sizeof(sl_jaudio_dsp_voice) == 0x180, "sl_jaudio_dsp_voice size");
    if (sl_jaudio_dsp_set_up(&setup) != SL_ERROR_INVALID_ARGUMENT)
        return 2;
    left[0] = right[SL_JAUDIO_DSP_FRAME_SAMPLES - 1] = 1;
    sl_jaudio_dsp_render(left, right, 0x1000);
    return left[0] == 0 && right[SL_JAUDIO_DSP_FRAME_SAMPLES - 1] == 0 ? 0 : 3;
}

int sl_test_jaudio_nas_rom_c(void);

int sl_test_jaudio_nas_rom_c(void) {
    sl_jaudio_nas_rom_desc desc = {SL_SIZE(sl_jaudio_nas_rom_desc), .rom = NULL};
    size_t size = 0;
    _Static_assert(sizeof(sl_jaudio_nas_entry) == 0x10 && sizeof(sl_jaudio_nas_loop) == 0x30, "nas_rom struct sizes");
    return sl_jaudio_nas_rom_layout(&desc, &size) == SL_ERROR_INVALID_ARGUMENT ? 0 : 2;
}

int sl_test_jaudio_jaudio1_c(void);

int sl_test_jaudio_jaudio1_c(void) {
    sl_jaudio_file_desc desc = {SL_SIZE(sl_jaudio_file_desc), .data = NULL};
    size_t size = 0;
    _Static_assert(sizeof(sl_jaudio_ibnk_vmap) == 0x10 &&
                       sizeof(sl_jaudio_ibnk_bank) == sizeof(uintptr_t) * (1 + SL_JAUDIO_IBNK_SLOTS),
                   "jaudio1 struct sizes");
    return sl_jaudio_ibnk_layout(&desc, &size) == SL_ERROR_INVALID_ARGUMENT &&
                   sl_jaudio_wsys_layout(&desc, &size) == SL_ERROR_INVALID_ARGUMENT
               ? 0
               : 2;
}
