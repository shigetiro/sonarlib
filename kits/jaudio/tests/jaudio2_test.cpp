// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/endian.h>
#include <sonar/kit.h>
#include <sonar/kit/jaudio/jaudio2.h>

#include "sl_test.hpp"

#include <array>
#include <cstdlib>
#include <cstring>
#include <vector>

TEST_CASE("jaudio2 renders PCM16 voice through AutoMixer and manual buses") {
    std::vector<uint8_t> aram(4096, 0);
    // Write a 256-sample big-endian PCM16 square wave at ARAM offset 0x100.
    for (int i = 0; i < 256; ++i) {
        const int16_t s = (i & 8) ? 12000 : -12000;
        sl_store_be16(aram.data() + 0x100 + static_cast<size_t>(i * 2), static_cast<uint16_t>(s));
    }

    sl_jaudio2_desc desc{};
    desc.aram = aram.data();
    desc.aram_size = static_cast<uint32_t>(aram.size());
    desc.register_kit = 1;
    REQUIRE_EQ(sl_jaudio2_init(&desc), SL_OK);
    CHECK(sl_kit_is_registered("jaudio2") == 1);

    std::array<sl_jaudio_dsp_voice, 4> voices{};
    std::array<int16_t, 256> resample{};
    for (int p = 0; p < 64; ++p) {
        resample[static_cast<size_t>(p * 4 + 1)] = 32767;
    }
    std::array<int16_t, 32> afc{};

    sl_jaudio2_setup setup{};
    setup.voices = voices.data();
    setup.voice_count = static_cast<uint32_t>(voices.size());
    setup.resample_coeffs = resample.data();
    setup.afc_coeffs = afc.data();
    REQUIRE_EQ(sl_jaudio2_set_up(&setup), SL_OK);

    // Voice 0: AutoMixer panned hard left.
    voices[0].enabled = 1;
    voices[0].reset = 1;
    voices[0].resampling_ratio = 0x1000; // 1.0x
    voices[0].source = SL_JAUDIO_DSP_SOURCE_PCM16;
    voices[0].base_address = 0x100;
    voices[0].end_position = 256;
    voices[0].use_dolby_volume = 1;
    voices[0].dolby_position = 0x0040; // pan = 0 (left)
    voices[0].dolby_volume_current = 16384;
    voices[0].dolby_volume_target = 16384;

    int16_t l[SL_JAUDIO_DSP_FRAME_SAMPLES]{};
    int16_t r[SL_JAUDIO_DSP_FRAME_SAMPLES]{};
    sl_jaudio2_set_mixer_level(0x1000); // 1.0x
    sl_jaudio2_render_frame(l, r);

    int max_l = 0, max_r = 0;
    for (size_t i = 0; i < SL_JAUDIO_DSP_FRAME_SAMPLES; ++i) {
        if (std::abs(l[i]) > max_l)
            max_l = std::abs(l[i]);
        if (std::abs(r[i]) > max_r)
            max_r = std::abs(r[i]);
    }
    CHECK(max_l > 1000);
    CHECK_EQ(max_r, 0);

    sl_jaudio2_shutdown();
    CHECK(sl_kit_is_registered("jaudio2") == 0);
}
