// SPDX-License-Identifier: GPL-3.0-or-later
// The JAudio DSP renderer: each source's samples, resampled with and without the coefficient table, looped and
// ended; the filters; the volume ramps to the microcode's buffers and the end ramp; and the output volume. Every
// expected value is worked out here from the microcode's arithmetic.
#include <sonar/kit/jaudio/dsp.h>

#include "sl_test.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int sl_test_jaudio_dsp_c(void);

namespace {

constexpr int frame = SL_JAUDIO_DSP_FRAME_SAMPLES;
constexpr uint16_t unity = 0x1000; // output volume 1.0, 4.12
constexpr uint16_t ratio_1 = 0x1000;
constexpr uint16_t ratio_4 = 0x4000; // past 4:1 the microcode picks samples without interpolating

// The kit started on an ARAM of the test's, with one channel and tables the case sets.
struct Dsp {
    Dsp() {
        aram.assign(0x10000, 0);
        mem = aram.data();
        sl_jaudio_dsp_desc desc{.aram = aram.data(), .aram_size = static_cast<uint32_t>(aram.size())};
        ok = sl_jaudio_dsp_init(&desc) == SL_OK;
        std::memset(&voice, 0, sizeof voice);
        voice.enabled = 1;
        voice.reset = 1;
    }
    ~Dsp() { sl_jaudio_dsp_shutdown(); }
    Dsp(const Dsp&) = delete;
    Dsp& operator=(const Dsp&) = delete;

    bool set_up() {
        sl_jaudio_dsp_setup setup{
            .voices = &voice, .voice_count = 1, .resample_coeffs = resample, .patterns = patterns, .afc_coeffs = afc};
        return sl_jaudio_dsp_set_up(&setup) == SL_OK;
    }
    // Mixes the channel to the left buffer at a steady volume: each sample times volume / 65536.
    void mix_left(int16_t volume) {
        voice.mix[0].bus = SL_JAUDIO_DSP_BUS_LEFT;
        voice.mix[0].target_volume = volume;
        voice.mix[0].current_volume = volume;
    }
    void render(uint16_t output_volume = unity) { sl_jaudio_dsp_render(left, right, output_volume); }
    void put16(int at, int16_t v) {
        mem[at] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8);
        mem[at + 1] = static_cast<uint8_t>(v);
    }

    std::vector<uint8_t> aram;
    bool ok = false;
    sl_jaudio_dsp_voice voice;
    uint8_t* mem = nullptr; // aram's bytes
    int16_t resample[256]{};
    int16_t patterns[256]{};
    int16_t afc[32]{};
    int16_t left[frame]{};
    int16_t right[frame]{};
};

// A PCM16 sample whose quarter is exact.
int16_t pcm(int i) { return static_cast<int16_t>((i * 4 - 3000) * 4); }

TEST_CASE("jaudio dsp: start and setup") {
    sl_jaudio_dsp_desc none{.aram = nullptr, .aram_size = 0};
    CHECK_EQ(sl_jaudio_dsp_init(nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jaudio_dsp_init(&none), SL_ERROR_INVALID_ARGUMENT);
    sl_jaudio_dsp_setup setup{};
    CHECK_EQ(sl_jaudio_dsp_set_up(&setup), SL_ERROR_NOT_INITIALIZED);

    Dsp dsp;
    REQUIRE(dsp.ok);
    sl_jaudio_dsp_desc again{.aram = dsp.aram.data(), .aram_size = 16};
    CHECK_EQ(sl_jaudio_dsp_init(&again), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_jaudio_dsp_set_up(&setup), SL_ERROR_INVALID_ARGUMENT);
    setup.resample_coeffs = dsp.resample;
    setup.patterns = dsp.patterns;
    setup.afc_coeffs = dsp.afc;
    setup.voice_count = 1;
    CHECK_EQ(sl_jaudio_dsp_set_up(&setup), SL_ERROR_INVALID_ARGUMENT);

    // Silence before setup, whatever was in the buffers.
    std::fill_n(dsp.left, frame, int16_t{0x1234});
    std::fill_n(dsp.right, frame, int16_t{0x1234});
    dsp.render();
    for (int i = 0; i < frame; ++i)
        CHECK(dsp.left[i] == 0 && dsp.right[i] == 0);
    CHECK_EQ(sl_test_jaudio_dsp_c(), 0);
}

TEST_CASE("jaudio dsp: PCM16 picked past 4:1, then its end") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    for (int i = 0; i < 400; ++i)
        dsp.put16(0x100 + 2 * i, pcm(i));
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_PCM16;
    dsp.voice.resampling_ratio = ratio_4;
    dsp.voice.base_address = 0x100;
    dsp.voice.end_position = 400;
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    // Every fourth sample, a quarter of it.
    dsp.render();
    for (int n = 0; n < frame; ++n) {
        CHECK_EQ(dsp.left[n], pcm(4 * n) / 4);
        CHECK_EQ(dsp.right[n], 0);
    }
    CHECK_EQ(dsp.voice.reset, 0u);
    CHECK_EQ(dsp.voice.done, 0u);
    CHECK_EQ(dsp.voice.remaining, 400u - 320u);
    CHECK_EQ(dsp.voice.aram_address, 0x100u + 640u);
    CHECK_EQ(dsp.voice.position_frac, 0u);
    CHECK_EQ(dsp.voice.constant_sample, pcm(316));
    CHECK_EQ(dsp.voice.resample_history[0], pcm(316));
    CHECK_EQ(dsp.voice.resample_history[3], pcm(319));
    CHECK_EQ(dsp.voice.mix[0].current_volume, 0x4000);

    // 80 samples left: 20 of them, then silence, and the channel is done.
    dsp.render();
    for (int n = 0; n < 20; ++n)
        CHECK_EQ(dsp.left[n], pcm(320 + 4 * n) / 4);
    for (int n = 20; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 0);
    CHECK_EQ(dsp.voice.done, 1u);

    // A done channel is skipped.
    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 0);
}

TEST_CASE("jaudio dsp: samples past ARAM's end are silent") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    dsp.put16(0xFFFE, 0x4000);
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_PCM16;
    dsp.voice.resampling_ratio = ratio_4;
    dsp.voice.base_address = 0xFFFE;
    dsp.voice.end_position = 0x1000;
    dsp.voice.position = 0;
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    // ARAM's last sample, then silence.
    dsp.render();
    CHECK_EQ(dsp.left[0], 0x1000);
    for (int n = 1; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 0);
    CHECK_EQ(dsp.voice.aram_address, 0xFFFEu + 640u);
    CHECK_EQ(dsp.voice.done, 0u);
}

TEST_CASE("jaudio dsp: PCM16 interpolated through the coefficient table") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    for (int i = 0; i < 400; ++i)
        dsp.put16(2 * i, pcm(i));
    // Every phase's taps take half the second sample: 2 * 0x4000 * s >> 16.
    for (int phase = 0; phase < 64; ++phase)
        dsp.resample[phase * 4 + 1] = 0x4000;
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_PCM16;
    dsp.voice.resampling_ratio = ratio_1;
    dsp.voice.end_position = 400;
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    // The taps start on the four samples of history, all 0 at the start.
    dsp.render();
    for (int n = 0; n < 3; ++n)
        CHECK_EQ(dsp.left[n], 0);
    for (int n = 3; n < frame; ++n)
        CHECK_EQ(dsp.left[n], pcm(n - 3) / 2 / 4);
    CHECK_EQ(dsp.voice.resample_history[0], pcm(76));
    CHECK_EQ(dsp.voice.resample_history[3], pcm(79));

    // The history carries the stream across frames.
    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], pcm(n + 77) / 2 / 4);
}

TEST_CASE("jaudio dsp: PCM8 loops") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    for (int i = 0; i < 48; ++i)
        dsp.mem[0x40 + i] = static_cast<uint8_t>(i * 2 - 40);
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_PCM8;
    dsp.voice.resampling_ratio = ratio_4;
    dsp.voice.base_address = 0x40;
    dsp.voice.end_position = 48;
    dsp.voice.loop_position = 16;
    dsp.voice.looping = 1;
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    // Samples 0 to 47, then 16 to 47 over and over.
    auto stream = [](int k) {
        const int i = k < 48 ? k : 16 + (k - 48) % 32;
        return static_cast<int16_t>(static_cast<int8_t>(static_cast<uint8_t>(i * 2 - 40)) * 256);
    };
    for (int f = 0; f < 3; ++f) {
        dsp.render();
        for (int n = 0; n < frame; ++n)
            CHECK_EQ(dsp.left[n], stream(f * 320 + 4 * n) / 4);
    }
    CHECK_EQ(dsp.voice.done, 0u);
}

// An AFC block: its header byte, then 16 samples of 4 bits (HQ) or 2 (LQ).
void put_afc(Dsp& dsp, int at, uint8_t header, bool hq, const int* codes) {
    dsp.mem[at] = header;
    if (hq) {
        for (int i = 0; i < 16; i += 2)
            dsp.mem[at + 1 + i / 2] = static_cast<uint8_t>((codes[i] << 4) | codes[i + 1]);
    } else {
        for (int i = 0; i < 16; i += 4)
            dsp.mem[at + 1 + i / 4] =
                static_cast<uint8_t>((codes[i] << 6) | (codes[i + 1] << 4) | (codes[i + 2] << 2) | codes[i + 3]);
    }
}

TEST_CASE("jaudio dsp: AFC HQ with the decoder's history") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    // Pair 1 adds the last sample: each sample is the last plus 16 times its code.
    dsp.afc[2] = 0x0800;
    const int ones[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    for (int b = 0; b < 40; ++b)
        put_afc(dsp, 0x200 + 9 * b, 0x41, true, ones);
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_AFC_HQ;
    dsp.voice.resampling_ratio = ratio_4;
    dsp.voice.base_address = 0x200;
    dsp.voice.end_position = 640;
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 16 * (4 * n + 1) / 4);
    CHECK_EQ(dsp.voice.aram_address, 0x200u + 20u * 9u);
    CHECK_EQ(dsp.voice.remaining, 320u);
    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 16 * (320 + 4 * n + 1) / 4);
    CHECK_EQ(dsp.voice.done, 0u);
}

TEST_CASE("jaudio dsp: AFC LQ codes and an end") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    // With pair 0 all zero, a sample is its code times the header's scale: codes 0 to 3 are 0, 1, -2 and -1, each
    // 0x2000 a step, over 2048.
    const int codes[16] = {0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3};
    put_afc(dsp, 0x300, 0x50, false, codes); // scale 32
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_AFC_LQ;
    dsp.voice.resampling_ratio = ratio_1;
    for (int phase = 0; phase < 64; ++phase)
        dsp.resample[phase * 4] = 0x7FFF;
    dsp.voice.base_address = 0x300;
    dsp.voice.end_position = 16;
    dsp.mix_left(0x7FFF);
    REQUIRE(dsp.set_up());

    // Each tap: 2 * 0x7FFF * s >> 16 is s less one where s is odd or negative; then the mix's 0x7FFF / 65536.
    auto tap = [](int s) { return static_cast<int>((int64_t{2} * 0x7FFF * s) >> 16); };
    auto mixed = [](int s) { return static_cast<int>((int64_t{0x7FFF} * s) >> 16); };
    const int scaled[4] = {0, 32 * 0x2000 / 2048, -32 * 0x4000 / 2048, -32 * 0x2000 / 2048};
    dsp.render();
    // The first tap is history for four samples, then the block's 16 samples, then silence and done.
    for (int n = 0; n < 4; ++n)
        CHECK_EQ(dsp.left[n], 0);
    for (int n = 4; n < 20; ++n)
        CHECK_EQ(dsp.left[n], mixed(tap(scaled[(n - 4) & 3])));
    for (int n = 20; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 0);
    CHECK_EQ(dsp.voice.done, 1u);
}

TEST_CASE("jaudio dsp: AFC loops to its loop start") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    // Three blocks, each sample (b + 1) * 16 in block b; play to 48, then loop from 16.
    for (int b = 0; b < 3; ++b) {
        int codes[16];
        for (int& c : codes)
            c = b + 1;
        put_afc(dsp, 0x400 + 9 * b, 0x40, true, codes);
    }
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_AFC_HQ;
    dsp.voice.resampling_ratio = ratio_4;
    dsp.voice.base_address = 0x400;
    dsp.voice.end_position = 48;
    dsp.voice.loop_position = 16;
    dsp.voice.looping = 1;
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    auto stream = [](int k) {
        const int b = k < 48 ? k / 16 : 1 + ((k - 48) / 16) % 2;
        return (b + 1) * 16;
    };
    for (int f = 0; f < 3; ++f) {
        dsp.render();
        for (int n = 0; n < frame; ++n)
            CHECK_EQ(dsp.left[n], stream(f * 320 + 4 * n) / 4);
    }
    CHECK_EQ(dsp.voice.done, 0u);
}

TEST_CASE("jaudio dsp: oscillators and patterns") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    for (int i = 0; i < 64; ++i)
        dsp.patterns[64 + i] = static_cast<int16_t>(i * 400);
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_SQUARE;
    dsp.voice.resampling_ratio = ratio_1;
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    // Half scale, its sign changing every 16 samples at a ratio of 1.
    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], ((n / 16) & 1) ? -0x1000 : 0x1000);
    CHECK_EQ(dsp.voice.position_frac, 0x8000u);

    // Pattern 1, two of its 64 samples a step at a ratio of 1.
    dsp.voice.source = SL_JAUDIO_DSP_SOURCE_PATTERN_1;
    dsp.voice.position_frac = 0;
    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], (2 * n) % 64 * 400 / 4);

    // A source the microcode has no samples for is silent.
    dsp.voice.source = 2;
    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 0);
}

TEST_CASE("jaudio dsp: the low-pass and biquad filters") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    dsp.voice.use_constant_sample = 1;
    dsp.voice.constant_sample = 0x4000;
    dsp.voice.low_pass_coeff = 0x40; // y = y[n-1] + (x - x[n-1]) / 2
    dsp.mix_left(0x4000);
    REQUIRE(dsp.set_up());

    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 0x2000 / 4);
    CHECK_EQ(dsp.voice.low_pass_history[0], 0x2000);
    CHECK_EQ(dsp.voice.low_pass_history[1], 0x4000);
    // A constant sample keeps the reset pending.
    CHECK_EQ(dsp.voice.reset, 1u);

    // The biquad: y = x[n-1] / 2, only when its bit is set.
    dsp.voice.low_pass_coeff = 0;
    dsp.voice.biquad_coeffs[0] = 0x4000;
    dsp.render();
    CHECK_EQ(dsp.left[0], 0x4000 / 4);
    dsp.voice.filter_mode = 0x20;
    dsp.render();
    CHECK_EQ(dsp.left[0], 0);
    for (int n = 1; n < frame; ++n)
        CHECK_EQ(dsp.left[n], 0x2000 / 4);
    CHECK_EQ(dsp.voice.biquad_history[0], 0x4000);
    CHECK_EQ(dsp.voice.biquad_history[2], 0x2000);
}

TEST_CASE("jaudio dsp: volume ramps, buses, the end ramp and the output volume") {
    Dsp dsp;
    REQUIRE(dsp.ok);
    dsp.voice.use_constant_sample = 1;
    dsp.voice.constant_sample = 0x4000;
    // Left ramps from 0 to 0x5000, 0x1000000 a sample in 1.31; right holds 0x2000; an unheard buffer ramps, its step
    // rounded toward 0 and so ending one short; an unknown one does not.
    dsp.voice.mix[0] = {SL_JAUDIO_DSP_BUS_LEFT, 0x5000, 0, 0};
    dsp.voice.mix[1] = {SL_JAUDIO_DSP_BUS_RIGHT, 0x2000, 0x2000, 0};
    dsp.voice.mix[2] = {0x0E80, 0x3000, 0x1000, 0};
    dsp.voice.mix[3] = {0x1234, 0x3000, 0x1000, 0};
    REQUIRE(dsp.set_up());

    dsp.render();
    for (int n = 0; n < frame; ++n) {
        CHECK_EQ(dsp.left[n], n * 256 * 0x4000 >> 16);
        CHECK_EQ(dsp.right[n], 0x2000 * 0x4000 >> 16);
    }
    CHECK_EQ(dsp.voice.mix[0].current_volume, 0x5000);
    CHECK_EQ(dsp.voice.mix[2].current_volume, 0x2FFF);
    CHECK_EQ(dsp.voice.mix[3].current_volume, 0x1000);

    // The output volume, 4.12: twice, then four times, saturating.
    dsp.voice.mix[1].target_volume = dsp.voice.mix[1].current_volume = 0x7FFF;
    dsp.voice.constant_sample = 0x7FFF;
    dsp.render(0x2000);
    CHECK_EQ(dsp.left[0], 2 * (0x5000 * 0x7FFF >> 16));
    CHECK_EQ(dsp.right[0], 2 * (0x7FFF * 0x7FFF >> 16));
    dsp.render(0x4000);
    CHECK_EQ(dsp.left[0], 0x7FFF);
    CHECK_EQ(dsp.right[0], 0x7FFF);

    // The end ramp halves every volume each frame, and the channel is done once all of them reach 0. A volume to an
    // unknown buffer never moves, so it would never end; every mix counts, whatever its buffer.
    dsp.voice.mix[3] = {};
    dsp.voice.end_requested = 1;
    int frames = 0;
    while (!dsp.voice.done && frames < 32) {
        dsp.render();
        ++frames;
    }
    CHECK_EQ(dsp.voice.done, 1u);
    CHECK_EQ(frames, 15); // 0x7FFF and 0x5000 halve to 0 in 15 frames
    CHECK_EQ(dsp.voice.mix[1].current_volume, 0);
    dsp.render();
    for (int n = 0; n < frame; ++n)
        CHECK(dsp.left[n] == 0 && dsp.right[n] == 0);
}

} // namespace
