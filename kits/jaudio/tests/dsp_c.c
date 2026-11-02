/* Compiled as C11: jaudio/dsp.h must be valid C. Runs with the kit started and not yet set up. */
#include <sonar/jaudio/dsp.h>

int sl_test_jaudio_dsp_c(void);

int sl_test_jaudio_dsp_c(void) {
    int16_t left[SL_JAUDIO_DSP_FRAME_SAMPLES], right[SL_JAUDIO_DSP_FRAME_SAMPLES];
    sl_jaudio_dsp_setup setup = {.voices = NULL, .voice_count = 1};
    if (sizeof(sl_jaudio_dsp_voice) != 0x180)
        return 1;
    if (sl_jaudio_dsp_set_up(&setup) != SL_ERROR_INVALID_ARGUMENT)
        return 2;
    left[0] = right[SL_JAUDIO_DSP_FRAME_SAMPLES - 1] = 1;
    sl_jaudio_dsp_render(left, right, 0x1000);
    return left[0] == 0 && right[SL_JAUDIO_DSP_FRAME_SAMPLES - 1] == 0 ? 0 : 3;
}
