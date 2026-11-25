// SPDX-License-Identifier: GPL-3.0-or-later
// The audio module's CPU budget: an audio frame, all that runs in the audio
// callback, within a quarter of its period. Each frame runs both aux effects, a frame callback that gives every voice
// new parameters as middleware did each frame, and the mix of a full pool of looping DSP-ADPCM voices, each at its
// own pitch, filtered and sent to every bus, then resampled to the output rate. Measured in the Exact tier in
// surround with a high-quality reverb and a chorus, in Dolby Pro Logic II with the four-channel reverb, and in the
// Liberty tier at 48 kHz with a reverb and a delay. Every build measures and prints the medians; only a build
// configured with SONAR_PERF_BUDGETS, the reference machine profile, fails when one is exceeded.
#include <sonar/audio.h>

#include "sl_test.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

#ifndef SL_TEST_ENFORCE_BUDGETS
#define SL_TEST_ENFORCE_BUDGETS 0
#endif

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t voices = 64;
constexpr uint32_t adpcm_frames = 256;
constexpr uint32_t warm_up = 64;
constexpr uint32_t samples = 2001;
constexpr double period_ms = 5.0; // 160 samples at 32 kHz
constexpr double budget_ms = period_ms / 4.0;

double median(std::vector<double> values) {
    std::nth_element(values.begin(), values.begin() + static_cast<long>(values.size() / 2), values.end());
    return values[values.size() / 2];
}

double percentile_99(std::vector<double> values) {
    const auto at = values.begin() + static_cast<long>(values.size() * 99 / 100);
    std::nth_element(values.begin(), at, values.end());
    return *at;
}

// Noise in DSP-ADPCM: each 8-byte frame a header of a stable predictor and a small scale, then 14 nibbles.
struct Adpcm {
    std::vector<uint8_t> data;
    int16_t coefs[16] = {1024, 0, 1800, -800, 1500, -600, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    Adpcm() {
        uint32_t state = 12345;
        for (uint32_t f = 0; f < adpcm_frames; ++f) {
            data.push_back(static_cast<uint8_t>((f % 3) << 4 | (5 + f % 4)));
            for (uint32_t i = 0; i < 7; ++i) {
                state = state * 1664525u + 1013904223u;
                data.push_back(static_cast<uint8_t>(state >> 24));
            }
        }
    }
};

struct Run {
    sl_voice handles[voices] = {};
    uint64_t frames = 0;
};

// The voice parameters for frame `frame`: a pitch and a send pattern of each voice's own, ramping a little.
sl_voice_params params_for(uint32_t voice, uint64_t frame) {
    sl_voice_params p{};
    p.pitch = 0.5f + 0.023f * static_cast<float>(voice) + 0.0001f * static_cast<float>(frame % 64);
    p.interpolation = SL_VOICE_INTERPOLATION_POLYPHASE;
    p.polyphase_bank = voice % 3;
    p.volume = {0.25f, voice & 1 ? -1e-6f : 1e-6f};
    if (voice % 2) {
        p.lowpass = 1;
        p.lowpass_a0 = 0.4f;
        p.lowpass_b0 = 0.6f;
    }
    if (voice % 4 == 3) {
        p.biquad = 1;
        p.biquad_b0 = 0.5f;
        p.biquad_b1 = 0.25f;
        p.biquad_b2 = 0.125f;
        p.biquad_a1 = 0.25f;
        p.biquad_a2 = -0.125f;
    }
    for (uint32_t s = 0; s < SL_VOICE_SEND_COUNT; ++s)
        p.sends[s].value = 0.1f + 0.05f * static_cast<float>((voice + s) % 8);
    return p;
}

void frame_fn(void* user, uint64_t frame) {
    auto* run = static_cast<Run*>(user);
    for (uint32_t v = 0; v < voices; ++v) {
        const sl_voice_params p = params_for(v, frame);
        sl_voice_set_params(run->handles[v], &p);
    }
    ++run->frames;
}

sl_audio_effect* effect(const sl_audio_effect_desc& desc) {
    sl_audio_effect* made = nullptr;
    REQUIRE_EQ(sl_audio_effect_create(&desc, &made), SL_OK);
    return made;
}

sl_audio_effect_desc reverb_hi(uint32_t rate) {
    sl_audio_effect_desc d{};
    d.type = SL_AUDIO_EFFECT_REVERB_HI;
    d.rate = rate;
    d.coloration = 0.6f;
    d.time = 2.0f;
    d.mix = 0.5f;
    d.damping = 0.4f;
    d.predelay = 0.02f;
    d.crosstalk = 0.3f;
    return d;
}

// Frames of one setup, each timed alone after a warm-up.
void measure(const char* name, sl_audio_tier tier, uint32_t output_rate, sl_audio_mode mode,
             const sl_audio_effect_desc& aux_a, const sl_audio_effect_desc* aux_b) {
    Run run;
    sl_init_desc init{};
    init.api_version = SL_API_VERSION;
    init.app_name = "audio-budget";
    init.log_level = SL_LOG_WARN;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_audio_desc desc{};
    desc.pacing = SL_AUDIO_PACE_MANUAL;
    desc.tier = tier;
    desc.output_rate = output_rate;
    desc.max_voices = voices;
    desc.frame_fn = frame_fn;
    desc.frame_user = &run;
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);

    const Adpcm adpcm;
    sl_voice_source source{};
    source.format = SL_SAMPLE_DSP_ADPCM;
    source.data = adpcm.data.data();
    source.size = adpcm.data.size();
    std::memcpy(source.coefs, adpcm.coefs, sizeof source.coefs);
    source.loop = 2;
    source.end = adpcm_frames * 16 - 1;
    source.looping = 1;
    source.adpcm.pred_scale = adpcm.data[0];
    source.loop_adpcm.pred_scale = adpcm.data[0];
    for (uint32_t v = 0; v < voices; ++v) {
        run.handles[v] = sl_voice_create();
        source.current = 2 + 16 * (v * 37 % adpcm_frames);
        source.adpcm.pred_scale = adpcm.data[(source.current / 16) * 8];
        const sl_voice_params p = params_for(v, 0);
        REQUIRE_EQ(sl_voice_set_source(run.handles[v], &source), SL_OK);
        REQUIRE_EQ(sl_voice_set_params(run.handles[v], &p), SL_OK);
        REQUIRE_EQ(sl_voice_start(run.handles[v]), SL_OK);
    }
    REQUIRE_EQ(sl_audio_set_mode(mode), SL_OK);
    sl_audio_effect* a = effect(aux_a);
    sl_audio_effect* b = aux_b ? effect(*aux_b) : nullptr;
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, sl_audio_effect_process, a), SL_OK);
    if (b)
        REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_B, sl_audio_effect_process, b), SL_OK);

    REQUIRE_EQ(sl_audio_step(warm_up), SL_OK);
    std::vector<double> ms(samples);
    for (double& m : ms) {
        const auto start = Clock::now();
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        m = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    sl_voice_state state{};
    CHECK_EQ(sl_voice_get_state(run.handles[0], &state), SL_OK);
    CHECK(state.running);
    CHECK_EQ(run.frames, uint64_t{warm_up + samples});
    sl_shutdown();
    sl_audio_effect_destroy(a);
    sl_audio_effect_destroy(b);

    const double frame = median(ms);
    std::printf("  %s, %u voices: %.3f ms median a frame, %.3f ms at the 99th percentile (budget %.2f ms, a "
                "quarter of %.0f ms)\n",
                name, voices, frame, percentile_99(ms), budget_ms, period_ms);
    if (SL_TEST_ENFORCE_BUDGETS)
        CHECK(frame < budget_ms);
}

} // namespace

TEST_CASE("an audio frame of a full voice pool and two effects stays within a quarter of its period") {
    sl_audio_effect_desc chorus{};
    chorus.type = SL_AUDIO_EFFECT_CHORUS;
    chorus.base_delay = 10;
    chorus.variation = 4;
    chorus.period = 1000;
    measure("Exact, surround, reverb and chorus, output at 48 kHz", SL_AUDIO_TIER_EXACT, 48000, SL_AUDIO_MODE_SURROUND,
            reverb_hi(0), &chorus);
    measure("Exact, Dolby Pro Logic II, four-channel reverb, output at 48 kHz", SL_AUDIO_TIER_EXACT, 48000,
            SL_AUDIO_MODE_DPL2, reverb_hi(0), nullptr);

    sl_audio_effect_desc delay{};
    delay.type = SL_AUDIO_EFFECT_DELAY;
    delay.rate = 48000;
    for (uint32_t c = 0; c < 3; ++c) {
        delay.delay[c] = 200 + 50 * c;
        delay.feedback[c] = 40;
        delay.output[c] = 60;
    }
    measure("Liberty at 48 kHz, surround, reverb and delay", SL_AUDIO_TIER_LIBERTY, 48000, SL_AUDIO_MODE_SURROUND,
            reverb_hi(48000), &delay);
}
