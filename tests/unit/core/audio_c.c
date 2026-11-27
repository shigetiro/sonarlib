// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the audio header is valid C, and a C caller can play a voice, capture the mix,
 * give an aux effect, and change a voice and a bus within a frame. */
#include <sonar/audio.h>

#include <string.h>

int sl_test_audio_c(void);

static float captured[320];

static void capture(void* user, const float* samples, uint32_t frames, uint32_t channels, uint32_t rate) {
    (void)user;
    if (frames * channels == 320 && rate == 32000)
        memcpy(captured, samples, sizeof captured);
}

static int effects;

static void effect(void* user, float* const* channels, uint32_t channel_count, uint32_t frames, uint32_t rate) {
    (void)user;
    (void)channels;
    if (channel_count == 3 && frames == 160 && rate == 32000)
        ++effects;
}

int sl_test_audio_c(void) {
    sl_init_desc init = {SL_SIZE(sl_init_desc), .app_name = "audio-c", .flags = SL_INIT_NO_LOG_FILE};
    if (sl_init(&init) != SL_OK)
        return 1;
    /* Values C can store in the enums, but C++ cannot. */
    sl_audio_desc unknown_tier = {SL_SIZE(sl_audio_desc), .pacing = SL_AUDIO_PACE_MANUAL, .tier = (sl_audio_tier)77};
    sl_audio_desc unknown_sink = {SL_SIZE(sl_audio_desc), .pacing = SL_AUDIO_PACE_MANUAL, .sink = (sl_audio_sink)9};
    sl_audio_desc desc = {SL_SIZE(sl_audio_desc), .pacing = SL_AUDIO_PACE_MANUAL, .capture_fn = capture,
                          .audio_device = "ignored without the device sink"};
    if (sl_audio_init(&unknown_tier) != SL_ERROR_INVALID_ARGUMENT ||
        sl_audio_init(&unknown_sink) != SL_ERROR_INVALID_ARGUMENT || sl_audio_init(&desc) != SL_OK) {
        sl_shutdown();
        return 2;
    }

    static const uint8_t bytes[4] = {0x40, 0x00, 0xc0, 0x00}; /* 0.5, then -0.5, big-endian */
    sl_voice_source source = {SL_SIZE(sl_voice_source),
                              .format = SL_VOICE_FORMAT_PCM16_BE,
                              .data = bytes,
                              .size = sizeof bytes,
                              .end = 1,
                              .looping = 1};
    sl_voice_params params = {SL_SIZE(sl_voice_params), .pitch = 1.0f, .interpolation = SL_VOICE_INTERPOLATION_NONE,
                              .volume = {.value = 1.0f}};
    params.sends[SL_VOICE_SEND_MAIN_R].value = 1.0f;
    const sl_voice voice = sl_voice_create();
    sl_voice_source unknown_format = source;
    unknown_format.format = (sl_voice_format)7;
    sl_voice_params unknown_interpolation = params;
    unknown_interpolation.interpolation = (sl_voice_interpolation)5;
    if (sl_voice_set_source(voice, &unknown_format) != SL_ERROR_INVALID_ARGUMENT ||
        sl_voice_set_params(voice, &unknown_interpolation) != SL_ERROR_INVALID_ARGUMENT) {
        sl_shutdown();
        return 5;
    }
    if (sl_audio_set_mode((sl_audio_mode)4) != SL_ERROR_INVALID_ARGUMENT ||
        sl_audio_set_aux((sl_audio_aux)2, effect, NULL) != SL_ERROR_INVALID_ARGUMENT ||
        sl_audio_set_mode(SL_AUDIO_MODE_SURROUND) != SL_OK || sl_audio_set_aux(SL_AUDIO_AUX_A, effect, NULL) != SL_OK) {
        sl_shutdown();
        return 6;
    }
    if (sl_voice_set_source(voice, &source) != SL_OK || sl_voice_set_params(voice, &params) != SL_OK ||
        sl_voice_start(voice) != SL_OK || sl_audio_step(1) != SL_OK || effects != 0) {
        sl_shutdown();
        return 3;
    }
    sl_voice_state state = {SL_SIZE(sl_voice_state)};
    const int read = sl_voice_get_state(voice, &state) == SL_OK && state.running && state.current == 0;
    const int mixed = captured[0] == 0.0f && captured[1] == 0.5f && captured[3] == -0.5f && captured[319] == -0.5f;
    /* Frame 2 runs the effect with frame 0's sends. */
    const int effected = sl_audio_step(2) == SL_OK && effects == 1;
    const int last = state.last[SL_VOICE_SEND_MAIN_R] == -0.5f && state.last[SL_VOICE_SEND_MAIN_L] == 0.0f;
    /* Frame 3: the same loop again, the same block at sample 80 with its ramps kept, a stop at 100, and the left
       bus started at 0.25. */
    const sl_voice_loop loop = {SL_SIZE(sl_voice_loop), .end = 1, .looping = 1};
    const sl_voice_ramp quarter = {0.25f, 0.0f};
    int changed =
        sl_voice_set_loop(voice, &loop) == SL_OK && sl_voice_set_loop(voice, NULL) == SL_ERROR_INVALID_ARGUMENT &&
        sl_voice_set_params_at(voice, 80, &params, SL_VOICE_KEEP_VOLUME | SL_VOICE_KEEP_SENDS) == SL_OK &&
        sl_voice_set_params_at(voice, 160, &params, 0) == SL_ERROR_INVALID_ARGUMENT &&
        sl_voice_set_params_at(voice, 0, &params, 0x4u) == SL_ERROR_INVALID_ARGUMENT &&
        sl_voice_stop_at(voice, 100) == SL_OK && sl_voice_start_at(voice, 160) == SL_ERROR_INVALID_ARGUMENT &&
        sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_L, quarter) == SL_OK &&
        sl_audio_set_bus_start((sl_voice_send)9, quarter) == SL_ERROR_INVALID_ARGUMENT && sl_audio_step(1) == SL_OK;
    changed = changed && captured[0] == 0.25f && captured[318] == 0.25f && captured[1] == 0.5f &&
              captured[199] == -0.5f && captured[201] == 0.0f && sl_voice_get_state(voice, &state) == SL_OK &&
              !state.running && state.last[SL_VOICE_SEND_MAIN_R] == -0.5f;
    sl_voice_destroy(voice);
    sl_shutdown();
    /* The SDK's delay, a frame long, runs as an aux effect: its first block is silent, and the next echoes it. */
    sl_audio_effect_desc echo_desc = {SL_SIZE(sl_audio_effect_desc), .type = SL_AUDIO_EFFECT_DELAY,
                                      .delay = {10, 10, 10}, .output = {100, 100, 100}};
    sl_audio_effect* echo = NULL;
    static float block[3][160];
    float* const channels[3] = {block[0], block[1], block[2]};
    const sl_audio_aux_fn run = sl_audio_effect_process;
    sl_audio_effect_desc unknown_effect = echo_desc;
    unknown_effect.type = (sl_audio_effect_type)7;
    int echoed = sl_audio_effect_create(&unknown_effect, &echo) == SL_ERROR_INVALID_ARGUMENT && !echo &&
                 sl_audio_effect_create(&echo_desc, &echo) == SL_OK;
    if (echoed) {
        block[0][0] = 0.5f;
        run(echo, channels, 3, 160, 32000);
        echoed = block[0][0] == 0.0f;
        run(echo, channels, 3, 160, 32000);
        echoed = echoed && block[0][0] == 0.5f && block[0][1] == 0.0f;
    }
    sl_audio_effect_destroy(echo);
    return read && mixed && effected && last && changed && echoed ? 0 : 4;
}
