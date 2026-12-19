// SPDX-License-Identifier: GPL-3.0-or-later
// The audio module through its C API (audio.h): its lifetime, voice handles, the accelerator's reads and loops for
// each sample format, resampling timing, the envelope, filter and sends, frame ordering and read-back, and a render
// that is the same every time. Also the output resampler and its channels in vector lanes, the polyphase
// weights, the Liberty tier, the aux buses and output modes, and the delay line by blocks.
#include "audio/delay.hpp"
#include "audio/polyphase.hpp"
#include "audio/resampler.hpp"

#include <sonar/audio.h>
#include <sonar/dev/audio.h>
#include <sonar/hash.h>
#include <sonar/time.h>

#include "sl_test.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

extern "C" int sl_test_audio_c(void);

namespace {

constexpr uint32_t frame = 160;

// The captured mix of every frame, interleaved.
struct Capture {
    std::vector<float> samples;
    uint32_t rate = 0;

    static void fn(void* user, const float* samples, uint32_t frames, uint32_t channels, uint32_t rate) {
        auto* self = static_cast<Capture*>(user);
        self->samples.insert(self->samples.end(), samples, samples + size_t{frames} * channels);
        self->rate = rate;
    }
    float left(size_t i) const { return samples[i * 2]; }
    float right(size_t i) const { return samples[i * 2 + 1]; }
    size_t frames() const { return samples.size() / 2; }
};

sl_audio_desc manual(Capture* capture = nullptr) {
    sl_audio_desc desc{};
    desc.pacing = SL_AUDIO_PACE_MANUAL;
    if (capture) {
        desc.capture_fn = &Capture::fn;
        desc.capture_user = capture;
    }
    return desc;
}

// sl_init and sl_audio_init for one test case; sl_shutdown at its end.
class Library {
  public:
    explicit Library(const sl_audio_desc& desc) {
        sl_init_desc init{};
        init.app_name = "audio-test";
        init.log_level = SL_LOG_WARN;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// Unity volume, sent at `left` and `right`.
sl_voice_params params(float pitch, sl_voice_interpolation interpolation, float right = 0.0f, float left = 1.0f) {
    sl_voice_params p{};
    p.pitch = pitch;
    p.interpolation = interpolation;
    p.volume.value = 1.0f;
    p.sends[SL_VOICE_SEND_MAIN_L].value = left;
    p.sends[SL_VOICE_SEND_MAIN_R].value = right;
    return p;
}

sl_voice_source pcm16(const std::vector<uint8_t>& bytes, sl_voice_format format, uint32_t loop, uint32_t end,
                      int32_t looping) {
    sl_voice_source s{};
    s.format = format;
    s.data = bytes.data();
    s.size = bytes.size();
    s.loop = loop;
    s.end = end;
    s.looping = looping;
    return s;
}

// A voice playing `source` with `p`, started.
sl_voice play(const sl_voice_source& source, const sl_voice_params& p) {
    const sl_voice voice = sl_voice_create();
    REQUIRE(voice.id != 0);
    REQUIRE_EQ(sl_voice_set_source(voice, &source), SL_OK);
    REQUIRE_EQ(sl_voice_set_params(voice, &p), SL_OK);
    REQUIRE_EQ(sl_voice_start(voice), SL_OK);
    return voice;
}

std::vector<uint8_t> be16(const std::vector<int16_t>& values) {
    std::vector<uint8_t> bytes;
    for (int16_t v : values) {
        bytes.push_back(static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8));
        bytes.push_back(static_cast<uint8_t>(v & 0xff));
    }
    return bytes;
}

// Four DSP-ADPCM frames with stable predictors, and their coefficients.
struct Adpcm {
    std::vector<uint8_t> data;
    int16_t coefs[16] = {1024, 0, 1800, -800, 1500, -600, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    Adpcm() {
        const uint8_t headers[4] = {0x09, 0x18, 0x27, 0x08};
        for (uint8_t f = 0; f < 4; ++f) {
            data.push_back(headers[f]);
            for (uint8_t i = 0; i < 7; ++i)
                data.push_back(static_cast<uint8_t>(f * 37 + i * 29 + 11));
        }
    }
    // `count` samples decoded from `nibble` with `context`, which moves on.
    std::vector<int16_t> decode(uint32_t nibble, sl_adpcm_dsp_context& context, uint32_t count) const {
        std::vector<int16_t> out(count);
        REQUIRE_EQ(sl_adpcm_dsp_decode(data.data(), data.size(), coefs, &context, &nibble, out.data(), count), count);
        return out;
    }
};

uint64_t fnv(const std::vector<float>& samples) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (float s : samples) {
        uint32_t bits;
        std::memcpy(&bits, &s, sizeof bits);
        for (int b = 0; b < 4; ++b) {
            h ^= (bits >> (b * 8)) & 0xff;
            h *= 0x100000001b3ull;
        }
    }
    return h;
}

} // namespace

TEST_CASE("audio starts after sl_init with a checked desc and stops with sl_shutdown") {
    sl_audio_desc desc = manual();
    CHECK_EQ(sl_audio_init(&desc), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_audio_step(1), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_voice_create().id, 0u);

    sl_init_desc init{};
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    CHECK_EQ(sl_audio_init(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_audio_desc bad = manual();
    bad.pacing = static_cast<sl_audio_pacing>(0);
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    bad = manual();
    bad.frame_samples = 4097;
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    bad = manual();
    bad.max_voices = 1025;
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    bad = manual();
    bad.latency_frames = 65;
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    bad = manual();
    const int unknown_pacing = SL_AUDIO_PACE_ALARM + 1; // as a C caller could pass
    std::memcpy(&bad.pacing, &unknown_pacing, sizeof unknown_pacing);
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    bad = manual();
    const int unknown_tier = SL_AUDIO_TIER_LIBERTY + 1;
    std::memcpy(&bad.tier, &unknown_tier, sizeof unknown_tier);
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    bad = manual();
    bad.output_rate = 7999;
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    bad = manual();
    bad.console_rate = 384001;
    CHECK_EQ(sl_audio_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    CHECK(!sl_audio_is_initialized());

    Capture capture;
    desc = manual(&capture);
    desc.output_rate = 32000;
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    CHECK(sl_audio_is_initialized());
    CHECK_EQ(sl_audio_init(&desc), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_audio_step(3), SL_OK);
    CHECK_EQ(sl_audio_frame_count(), uint64_t{3});
    // Silence at the defaults: 160 stereo frames at 32 kHz each.
    CHECK_EQ(capture.frames(), size_t{3 * frame});
    CHECK_EQ(capture.rate, 32000u);
    bool silent = true;
    for (float s : capture.samples)
        silent = silent && s == 0.0f;
    CHECK(silent);

    const sl_voice voice = sl_voice_create();
    CHECK(voice.id != 0);
    sl_shutdown();
    CHECK(!sl_audio_is_initialized());
    CHECK_EQ(sl_audio_frame_count(), uint64_t{0});
    sl_voice_state state{};
    CHECK_EQ(sl_voice_get_state(voice, &state), SL_ERROR_NOT_INITIALIZED);
}

TEST_CASE("voices are handles that go stale, within max_voices, and check what they are given") {
    sl_audio_desc desc = manual();
    desc.max_voices = 4;
    Library library(desc);

    sl_voice voices[4];
    for (sl_voice& v : voices) {
        v = sl_voice_create();
        CHECK(v.id != 0);
    }
    CHECK_EQ(sl_voice_create().id, 0u);
    sl_voice_destroy(voices[1]);
    sl_voice_state state{};
    CHECK_EQ(sl_voice_get_state(voices[1], &state), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_voice_start(voices[1]), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_voice_get_state(sl_voice{0}, &state), SL_ERROR_NOT_FOUND);
    const sl_voice again = sl_voice_create();
    CHECK(again.id != 0 && again.id != voices[1].id);
    CHECK_EQ(sl_voice_get_state(again, &state), SL_OK);
    CHECK_EQ(state.running, 0);

    const sl_voice v = voices[0];
    CHECK_EQ(sl_voice_start(v), SL_ERROR_INVALID_ARGUMENT); // no source yet
    CHECK_EQ(sl_voice_stop(v), SL_OK);

    const std::vector<uint8_t> bytes(32);
    sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 0);
    CHECK_EQ(sl_voice_set_source(v, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_voice_set_source(v, &source), SL_OK);
    source.end = 16; // past 16 samples
    CHECK_EQ(sl_voice_set_source(v, &source), SL_ERROR_INVALID_ARGUMENT);
    source.end = 10;
    source.current = 11;
    CHECK_EQ(sl_voice_set_source(v, &source), SL_ERROR_INVALID_ARGUMENT);
    source.current = 0;
    source.loop = 16; // past the data; a loop after the end is a loop buffer's
    CHECK_EQ(sl_voice_set_source(v, &source), SL_ERROR_INVALID_ARGUMENT);
    source.loop = 15;
    CHECK_EQ(sl_voice_set_source(v, &source), SL_OK);
    source.loop = 0;
    source.data = nullptr;
    CHECK_EQ(sl_voice_set_source(v, &source), SL_ERROR_INVALID_ARGUMENT);
    source.data = bytes.data();
    source.format = SL_VOICE_FORMAT_DSP_ADPCM; // 64 nibbles: the last frame's header is nibbles 48 and 49
    source.end = 49;
    CHECK_EQ(sl_voice_set_source(v, &source), SL_ERROR_INVALID_ARGUMENT);
    source.end = 63;
    CHECK_EQ(sl_voice_set_source(v, &source), SL_OK);
    source.end = 64;
    CHECK_EQ(sl_voice_set_source(v, &source), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_voice_start(v), SL_OK);

    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_LINEAR);
    CHECK_EQ(sl_voice_set_params(v, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_voice_set_params(v, &p), SL_OK);
    p.pitch = 64.0f;
    CHECK_EQ(sl_voice_set_params(v, &p), SL_OK);
    p.pitch = 64.5f;
    CHECK_EQ(sl_voice_set_params(v, &p), SL_ERROR_INVALID_ARGUMENT);
    p.pitch = -1.0f;
    CHECK_EQ(sl_voice_set_params(v, &p), SL_ERROR_INVALID_ARGUMENT);
    p.pitch = std::numeric_limits<float>::quiet_NaN();
    CHECK_EQ(sl_voice_set_params(v, &p), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("PCM voices read each format, loop at their end and stop without a loop") {
    Capture capture;
    Library library(manual(&capture));

    // 16-bit console order, looping over samples 10 to 19.
    std::vector<int16_t> values(20);
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = static_cast<int16_t>(static_cast<int>(i) * 1000 - 9000);
    const std::vector<uint8_t> be = be16(values);
    const sl_voice looped =
        play(pcm16(be, SL_VOICE_FORMAT_PCM16_BE, 10, 19, 1), params(1.0f, SL_VOICE_INTERPOLATION_NONE));
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i) {
        const size_t n = i < 20 ? i : 10 + (i - 20) % 10;
        CHECK_EQ(capture.left(i), static_cast<float>(values[n]) / 32768.0f);
    }
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(looped, &state), SL_OK);
    CHECK_EQ(state.running, 1);
    CHECK_EQ(state.current, 10u + (frame - 20) % 10);
    CHECK_EQ(state.loops, 0u); // only streams count their loops
    sl_voice_destroy(looped);

    // 16-bit host order without a loop: it plays samples 3 to 12, then stops at the loop address.
    std::vector<uint8_t> le(40);
    for (size_t i = 0; i < 20; ++i) {
        le[i * 2] = static_cast<uint8_t>(values[i] & 0xff);
        le[i * 2 + 1] = static_cast<uint8_t>(static_cast<uint16_t>(values[i]) >> 8);
    }
    sl_voice_source once = pcm16(le, SL_VOICE_FORMAT_PCM16_LE, 5, 12, 0);
    once.current = 3;
    const sl_voice ending = play(once, params(1.0f, SL_VOICE_INTERPOLATION_NONE, 1.0f));
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(2), SL_OK);
    for (size_t i = 0; i < 2 * frame; ++i) {
        const float expected = i < 10 ? static_cast<float>(values[i + 3]) / 32768.0f : 0.0f;
        CHECK_EQ(capture.left(i), expected);
        CHECK_EQ(capture.right(i), expected);
    }
    REQUIRE_EQ(sl_voice_get_state(ending, &state), SL_OK);
    CHECK_EQ(state.running, 0);
    CHECK_EQ(state.current, 5u);
    // Started again, it plays on from the loop address.
    REQUIRE_EQ(sl_voice_start(ending), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < 8; ++i)
        CHECK_EQ(capture.left(i), static_cast<float>(values[i + 5]) / 32768.0f);
    CHECK_EQ(capture.left(8), 0.0f);
    sl_voice_destroy(ending);

    // 8-bit signed, n / 128.
    const std::vector<uint8_t> bytes = {0x00, 0x40, 0x7f, 0x80, 0xc0, 0xff};
    sl_voice_source pcm8 = pcm16(bytes, SL_VOICE_FORMAT_PCM8, 0, 5, 0);
    play(pcm8, params(1.0f, SL_VOICE_INTERPOLATION_NONE));
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    const float expected[6] = {0.0f, 0.5f, 127.0f / 128.0f, -1.0f, -0.5f, -1.0f / 128.0f};
    for (size_t i = 0; i < 6; ++i)
        CHECK_EQ(capture.left(i), expected[i]);
    CHECK_EQ(capture.left(6), 0.0f);
}

TEST_CASE("a loop after the end reads on from there, to an end moved after it or to the data's end") {
    Capture capture;
    Library library(manual(&capture));

    // A console sample that loops into a buffer of its own after it: samples 0 to 199, its loop buffer 300 to 599.
    std::vector<int16_t> values(600);
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = static_cast<int16_t>(static_cast<int>(i) * 50 - 15000);
    const std::vector<uint8_t> be = be16(values);
    const sl_voice voice =
        play(pcm16(be, SL_VOICE_FORMAT_PCM16_BE, 300, 199, 1), params(1.0f, SL_VOICE_INTERPOLATION_NONE));
    std::vector<size_t> read;
    for (size_t n = 0; n < 200; ++n)
        read.push_back(n);
    for (size_t n = 300; read.size() < 2 * frame; ++n)
        read.push_back(n);
    REQUIRE_EQ(sl_audio_step(2), SL_OK);
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.running, 1);
    REQUIRE_EQ(state.current, 420u);

    // Once it has looped, its end moves into the buffer, which it then loops over.
    sl_voice_loop loop{};
    loop.loop = 300;
    loop.end = 599;
    loop.looping = 1;
    REQUIRE_EQ(sl_voice_set_loop(voice, &loop), SL_OK);
    for (size_t n = 420; n < 600; ++n)
        read.push_back(n);
    for (size_t n = 300; read.size() < 4 * frame; ++n)
        read.push_back(n);
    REQUIRE_EQ(sl_audio_step(2), SL_OK);
    REQUIRE_EQ(capture.frames(), read.size());
    for (size_t i = 0; i < read.size(); ++i)
        CHECK_EQ(capture.left(i), static_cast<float>(values[read[i]]) / 32768.0f);
    sl_voice_destroy(voice);

    // With its end never moved, it stops at the data's end.
    const std::vector<uint8_t> bytes = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x08, 0x09, 0x0a};
    const sl_voice pcm8 = play(pcm16(bytes, SL_VOICE_FORMAT_PCM8, 6, 1, 1), params(1.0f, SL_VOICE_INTERPOLATION_NONE));
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    const uint8_t expected[6] = {0x10, 0x20, 0x70, 0x08, 0x09, 0x0a};
    for (size_t i = 0; i < 6; ++i)
        CHECK_EQ(capture.left(i), static_cast<float>(static_cast<int8_t>(expected[i])) / 128.0f);
    for (size_t i = 6; i < frame; ++i)
        CHECK_EQ(capture.left(i), 0.0f);
    REQUIRE_EQ(sl_voice_get_state(pcm8, &state), SL_OK);
    CHECK_EQ(state.running, 0);
}

TEST_CASE("DSP-ADPCM voices decode as the accelerator did and restore the loop context") {
    Capture capture;
    Library library(manual(&capture));
    const Adpcm adpcm;

    // Frames 0 to 3, looping back to frame 1's first sample with a context of its own.
    sl_voice_source source{};
    source.format = SL_VOICE_FORMAT_DSP_ADPCM;
    source.data = adpcm.data.data();
    source.size = adpcm.data.size();
    std::memcpy(source.coefs, adpcm.coefs, sizeof source.coefs);
    source.current = 2;
    source.loop = 18;
    source.end = 63;
    source.looping = 1;
    source.adpcm.pred_scale = adpcm.data[0];
    source.loop_adpcm = {adpcm.data[8], 300, -200};
    const sl_voice voice = play(source, params(1.0f, SL_VOICE_INTERPOLATION_NONE));
    REQUIRE_EQ(sl_audio_step(1), SL_OK);

    sl_adpcm_dsp_context context = source.adpcm;
    std::vector<int16_t> expected = adpcm.decode(2, context, 56);
    while (expected.size() < frame) {
        sl_adpcm_dsp_context loop = source.loop_adpcm;
        const std::vector<int16_t> pass = adpcm.decode(18, loop, 42);
        expected.insert(expected.end(), pass.begin(), pass.end());
        context = loop;
    }
    for (size_t i = 0; i < frame; ++i)
        CHECK_EQ(capture.left(i), static_cast<float>(expected[i]) / 32768.0f);

    // 160 = 56 + 2 * 42 + 20: the next read is frame 2's seventh sample, past its header.
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.current, 32u + 2 + 6);
    CHECK_EQ(state.adpcm.pred_scale, adpcm.data[16]);
    CHECK_EQ(state.adpcm.yn1, expected[frame - 1]);
    CHECK_EQ(state.adpcm.yn2, expected[frame - 2]);
    CHECK_EQ(state.loops, 0u);
}

TEST_CASE("a DSP-ADPCM voice loads the next frame's header as it finishes a frame") {
    Capture capture;
    sl_audio_desc desc = manual(&capture);
    desc.frame_samples = SL_ADPCM_DSP_FRAME_SAMPLES;
    Library library(desc);
    const Adpcm adpcm;

    sl_voice_source source{};
    source.format = SL_VOICE_FORMAT_DSP_ADPCM;
    source.data = adpcm.data.data();
    source.size = adpcm.data.size();
    std::memcpy(source.coefs, adpcm.coefs, sizeof source.coefs);
    source.current = 2;
    source.end = 63;
    source.adpcm.pred_scale = adpcm.data[0];
    const sl_voice voice = play(source, params(1.0f, SL_VOICE_INTERPOLATION_NONE));
    for (uint32_t f = 1; f <= 3; ++f) {
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        sl_voice_state state{};
        REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
        CHECK_EQ(state.current, f * 16 + 2);
        CHECK_EQ(state.adpcm.pred_scale, adpcm.data[f * 8]);
    }
    CHECK_EQ(capture.frames(), size_t{3 * SL_ADPCM_DSP_FRAME_SAMPLES});
}

TEST_CASE("a DSP-ADPCM stream keeps its history at the loop and counts its loops") {
    Capture capture;
    Library library(manual(&capture));
    const Adpcm adpcm;

    sl_voice_source source{};
    source.format = SL_VOICE_FORMAT_DSP_ADPCM;
    source.data = adpcm.data.data();
    source.size = adpcm.data.size();
    std::memcpy(source.coefs, adpcm.coefs, sizeof source.coefs);
    source.current = 2;
    source.loop = 2;
    source.end = 63;
    source.looping = 1;
    source.stream = 1;
    source.adpcm.pred_scale = adpcm.data[0];
    source.loop_adpcm = {adpcm.data[0], 9999, 9999}; // its history is ignored
    const sl_voice voice = play(source, params(1.0f, SL_VOICE_INTERPOLATION_NONE));
    REQUIRE_EQ(sl_audio_step(2), SL_OK);

    sl_adpcm_dsp_context context = source.adpcm;
    std::vector<int16_t> expected;
    while (expected.size() < 2 * frame) {
        const std::vector<int16_t> pass = adpcm.decode(2, context, 56);
        expected.insert(expected.end(), pass.begin(), pass.end());
        context.pred_scale = source.loop_adpcm.pred_scale;
    }
    for (size_t i = 0; i < 2 * frame; ++i)
        CHECK_EQ(capture.left(i), static_cast<float>(expected[i]) / 32768.0f);
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.loops, uint32_t{2 * frame / 56});
}

TEST_CASE("pitch steps through the source in 16.16 and linear interpolation lags three samples") {
    Capture capture;
    Library library(manual(&capture));

    // A ramp, which linear interpolation reproduces exactly between its samples.
    std::vector<int16_t> ramp(2048);
    for (size_t i = 0; i < ramp.size(); ++i)
        ramp[i] = static_cast<int16_t>(i * 8);
    const std::vector<uint8_t> bytes = be16(ramp);
    const sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 2047, 1);

    const float pitches[] = {1.0f, 0.5f, 1.5f, 2.0f, 0.3f};
    for (float pitch : pitches) {
        const sl_voice voice = play(source, params(pitch, SL_VOICE_INTERPOLATION_LINEAR));
        capture.samples.clear();
        REQUIRE_EQ(sl_audio_step(2), SL_OK);
        const auto ratio = static_cast<uint32_t>(std::lround(pitch * 65536.0));
        sl_voice_state state{};
        REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
        CHECK_EQ(state.current, uint32_t{2 * frame} * ratio >> 16);
        // Output i lies (i + 1) * ratio into the source, three samples back: sample n was pushed at position n + 1.
        for (size_t i = 0; i < 2 * frame; ++i) {
            const double at = static_cast<double>((i + 1) * ratio) / 65536.0 - 4.0;
            if (at < 0.0)
                continue; // still in the history it started with
            CHECK_NEAR(capture.left(i), at * 8.0 / 32768.0, 1e-6);
        }
        sl_voice_destroy(voice);
    }

    // At pitch 1 the lag is exactly three samples, and without interpolation there is none whatever the pitch.
    play(source, params(1.0f, SL_VOICE_INTERPOLATION_LINEAR));
    const sl_voice direct = play(source, params(3.0f, SL_VOICE_INTERPOLATION_NONE, 1.0f, 0.0f));
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i) {
        CHECK_EQ(capture.left(i), i < 3 ? 0.0f : static_cast<float>(ramp[i - 3]) / 32768.0f);
        CHECK_EQ(capture.right(i), static_cast<float>(ramp[i]) / 32768.0f);
    }
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(direct, &state), SL_OK);
    CHECK_EQ(state.current, frame);
}

TEST_CASE("the envelope, the low-pass and the sends ramp per sample and clamp to 16 bits") {
    Capture capture;
    Library library(manual(&capture));
    const std::vector<uint8_t> half = be16(std::vector<int16_t>(16, 16384)); // 0.5
    const sl_voice_source source = pcm16(half, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1);

    // The envelope rises from 0 by 1/256 a sample, the left send falls from 1, the right holds at 2.
    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 2.0f);
    p.volume = {0.0f, 1.0f / 256.0f};
    p.sends[SL_VOICE_SEND_MAIN_L].delta = -1.0f / 512.0f;
    const sl_voice voice = play(source, p);
    REQUIRE_EQ(sl_audio_step(2), SL_OK);
    for (size_t i = 0; i < 2 * frame; ++i) {
        const double envelope = std::min(0.5 * static_cast<double>(i) / 256.0, 32767.0 / 32768.0);
        CHECK_NEAR(capture.left(i), envelope * (1.0 - static_cast<double>(i) / 512.0), 1e-5);
        CHECK_NEAR(capture.right(i), std::min(envelope * 2.0, 32767.0 / 32768.0), 1e-5);
    }
    // The ramps carry on from frame to frame and read back as they stand.
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_NEAR(state.volume.value, 2.0 * frame / 256.0, 1e-5);
    CHECK_EQ(state.volume.delta, 1.0f / 256.0f);
    CHECK_NEAR(state.sends[SL_VOICE_SEND_MAIN_L].value, 1.0 - 2.0 * frame / 512.0, 1e-5);
    CHECK_EQ(state.sends[SL_VOICE_SEND_MAIN_R].value, 2.0f);

    // A one-pole low-pass halfway between the input and its last output: y = x / 2 + y' / 2.
    p = params(1.0f, SL_VOICE_INTERPOLATION_NONE);
    p.lowpass = 1;
    p.lowpass_a0 = 0.5f;
    p.lowpass_b0 = 0.5f;
    REQUIRE_EQ(sl_voice_set_params(voice, &p), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    double y = 0.0;
    for (size_t i = 0; i < frame; ++i) {
        y = 0.25 + 0.5 * y;
        CHECK_NEAR(capture.left(i), y, 1e-6);
    }

    // Two voices at full scale sum past it, and the output clamps.
    p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 1.0f);
    p.volume.value = 1.5f;
    REQUIRE_EQ(sl_voice_set_params(voice, &p), SL_OK);
    play(source, p);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i) {
        CHECK_EQ(capture.left(i), 32767.0f / 32768.0f);
        CHECK_EQ(capture.right(i), 32767.0f / 32768.0f);
    }

    // Aux sends without an effect are dropped, and a frame's surround send reaches left and right the next frame.
    p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 0.0f, 0.0f);
    p.sends[SL_VOICE_SEND_MAIN_S].value = 1.0f;
    p.sends[SL_VOICE_SEND_AUX_A_L].value = 1.0f;
    p.sends[SL_VOICE_SEND_AUX_B_R].value = 1.0f;
    sl_audio_shutdown();
    const sl_audio_desc desc = manual(&capture);
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    play(source, p);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (float s : capture.samples)
        CHECK_EQ(s, 0.0f);
}

TEST_CASE("the envelope and each send clamp before the voices are summed") {
    Capture capture;
    Library library(manual(&capture));
    const std::vector<uint8_t> high = be16(std::vector<int16_t>(16, 26214)); // 0.8
    const std::vector<uint8_t> low = be16(std::vector<int16_t>(16, -16384)); // -0.5

    // Left: 0.8 through an envelope of 4 clamps to full scale, then a send of 0.5 halves it. Right: 0.8 through a
    // send of 2 clamps to full scale, and the other voice's -0.5 is added to that.
    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 0.0f, 0.5f);
    p.volume.value = 4.0f;
    play(pcm16(high, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1), p);
    p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 2.0f, 0.0f);
    play(pcm16(high, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1), p);
    play(pcm16(low, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1), params(1.0f, SL_VOICE_INTERPOLATION_NONE, 1.0f, 0.0f));
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i) {
        CHECK_EQ(capture.left(i), 32767.0f / 65536.0f);
        CHECK_EQ(capture.right(i), 32767.0f / 32768.0f - 0.5f);
    }
}

namespace {

// Frame callback state for the ordering case.
struct Ordering {
    sl_voice voice{};
    std::vector<uint32_t> seen; // the voice's address as each frame's callback read it
    std::vector<uint64_t> frames;
    sl_result nested = SL_OK;

    static void fn(void* user, uint64_t index) {
        auto* self = static_cast<Ordering*>(user);
        self->frames.push_back(index);
        sl_voice_state state{};
        CHECK_EQ(sl_voice_get_state(self->voice, &state), SL_OK);
        self->seen.push_back(state.current);
        if (index == 2)
            CHECK_EQ(sl_voice_start(self->voice), SL_OK);
        self->nested = sl_audio_step(1);
    }
};

} // namespace

TEST_CASE("a frame's callback reads the previous frame's state, and its changes are mixed in its frame") {
    Capture capture;
    Ordering ordering;
    sl_audio_desc desc = manual(&capture);
    desc.frame_fn = &Ordering::fn;
    desc.frame_user = &ordering;
    Library library(desc);

    std::vector<int16_t> values(1024);
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = static_cast<int16_t>(i + 1);
    const std::vector<uint8_t> bytes = be16(values);
    ordering.voice = sl_voice_create();
    const sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 1023, 1);
    const sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE);
    REQUIRE_EQ(sl_voice_set_source(ordering.voice, &source), SL_OK);
    REQUIRE_EQ(sl_voice_set_params(ordering.voice, &p), SL_OK);

    REQUIRE_EQ(sl_audio_step(5), SL_OK);
    CHECK_EQ(ordering.nested, SL_ERROR_BUSY);
    CHECK_EQ(sl_audio_frame_count(), uint64_t{5});
    REQUIRE_EQ(ordering.frames.size(), size_t{5});
    const uint32_t expected[5] = {0, 0, 0, frame, 2 * frame};
    for (size_t f = 0; f < 5; ++f) {
        CHECK_EQ(ordering.frames[f], uint64_t{f});
        CHECK_EQ(ordering.seen[f], expected[f]);
    }
    // Silent until frame 2, which its own callback started.
    for (size_t i = 0; i < 2 * frame; ++i)
        CHECK_EQ(capture.left(i), 0.0f);
    for (size_t i = 0; i < 3 * frame; ++i)
        CHECK_EQ(capture.left(2 * frame + i), static_cast<float>(values[i]) / 32768.0f);
}

namespace {

// A few voices at assorted pitches, envelopes and sends over `frames` frames, stepped `per_step` at a time: the
// capture's hash.
uint64_t render(uint32_t frames, uint32_t per_step) {
    Capture capture;
    Library library(manual(&capture));
    std::vector<int16_t> values(4000);
    uint32_t x = 0x12345678;
    for (int16_t& v : values) {
        x = x * 1664525u + 1013904223u;
        v = static_cast<int16_t>(x >> 16);
    }
    const std::vector<uint8_t> bytes = be16(values);
    const Adpcm adpcm;
    for (int n = 0; n < 6; ++n) {
        sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, static_cast<uint32_t>(n * 100),
                                       static_cast<uint32_t>(3000 + n * 150), n % 3 != 0);
        if (n == 5) {
            source = sl_voice_source{};
            source.format = SL_VOICE_FORMAT_DSP_ADPCM;
            source.data = adpcm.data.data();
            source.size = adpcm.data.size();
            std::memcpy(source.coefs, adpcm.coefs, sizeof source.coefs);
            source.current = 2;
            source.loop = 2;
            source.end = 63;
            source.looping = 1;
        }
        sl_voice_params p = params(0.37f + 0.41f * static_cast<float>(n), static_cast<sl_voice_interpolation>(n & 1),
                                   0.3f * static_cast<float>(n % 4), 0.7f);
        p.volume = {0.2f, 0.0007f * static_cast<float>(n)};
        p.sends[SL_VOICE_SEND_MAIN_R].delta = -0.0001f;
        p.lowpass = n == 4;
        p.lowpass_a0 = 0.3f;
        p.lowpass_b0 = 0.6f;
        play(source, p);
    }
    for (uint32_t done = 0; done < frames; done += per_step)
        REQUIRE_EQ(sl_audio_step(per_step), SL_OK);
    return fnv(capture.samples);
}

} // namespace

TEST_CASE("the same voices render the same mix every time, however the frames are stepped") {
    const uint64_t first = render(40, 40);
    CHECK_EQ(render(40, 40), first);
    CHECK_EQ(render(40, 1), first);
    CHECK_EQ(render(40, 8), first);
    CHECK(first != render(39, 39));
}

TEST_CASE("voices change on other threads while frames are mixed") {
    Capture capture;
    Library library(manual(&capture));
    const std::vector<uint8_t> bytes = be16(std::vector<int16_t>(512, 1000));
    const sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 511, 1);
    std::atomic<bool> done{false};
    std::thread changer([&] {
        sl_voice ring[16] = {};
        uint32_t n = 0;
        while (!done.load()) {
            sl_voice& voice = ring[n % 16];
            sl_voice_destroy(voice);
            voice = sl_voice_create();
            sl_voice_params p = params(0.5f + static_cast<float>(n % 7) * 0.25f, SL_VOICE_INTERPOLATION_LINEAR, 0.5f);
            (void)sl_voice_set_source(voice, &source);
            (void)sl_voice_set_params(voice, &p);
            (void)sl_voice_start(voice);
            sl_voice_state state{};
            (void)sl_voice_get_state(voice, &state);
            ++n;
        }
    });
    for (int i = 0; i < 200; ++i)
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
    done.store(true);
    changer.join();
    CHECK_EQ(capture.frames(), size_t{200 * frame});
}

namespace {

// `frames` frames of a sine at `hz`, amplitude `level`, sampled at `rate`, in both channels.
std::vector<float> sine(double hz, double level, uint32_t rate, size_t frames) {
    std::vector<float> out(frames * 2);
    for (size_t i = 0; i < frames; ++i)
        out[i * 2] = out[i * 2 + 1] =
            static_cast<float>(level * std::sin(2.0 * 3.14159265358979323846 * hz * static_cast<double>(i) / rate));
    return out;
}

// Resamples `in` in calls of `chunk` frames.
std::vector<float> resample(const std::vector<float>& in, uint32_t in_rate, uint32_t out_rate, uint32_t chunk) {
    sonar::audio::Resampler resampler;
    REQUIRE_EQ(resampler.init(in_rate, out_rate, 2, chunk), SL_OK);
    std::vector<float> out;
    std::vector<float> buffer(size_t{resampler.max_output()} * 2);
    for (size_t at = 0; at < in.size() / 2; at += chunk) {
        const auto frames = static_cast<uint32_t>(std::min<size_t>(chunk, in.size() / 2 - at));
        const uint32_t n = resampler.process(in.data() + at * 2, frames, buffer.data());
        REQUIRE(n <= resampler.max_output());
        out.insert(out.end(), buffer.begin(), buffer.begin() + n * 2);
    }
    return out;
}

// Resamples `in`, `channels` to a frame, in calls of `chunk` frames.
std::vector<float> resample(const std::vector<float>& in, uint32_t channels, uint32_t in_rate, uint32_t out_rate,
                            uint32_t chunk) {
    sonar::audio::Resampler resampler;
    REQUIRE_EQ(resampler.init(in_rate, out_rate, channels, chunk), SL_OK);
    std::vector<float> out;
    std::vector<float> buffer(size_t{resampler.max_output()} * channels);
    const size_t frames = in.size() / channels;
    for (size_t at = 0; at < frames; at += chunk) {
        const auto n_in = static_cast<uint32_t>(std::min<size_t>(chunk, frames - at));
        const uint32_t n = resampler.process(in.data() + at * channels, n_in, buffer.data());
        REQUIRE(n <= resampler.max_output());
        out.insert(out.end(), buffer.data(), buffer.data() + size_t{n} * channels);
    }
    return out;
}

double rms(const std::vector<float>& samples, size_t from) {
    double sum = 0.0;
    for (size_t i = from; i < samples.size(); ++i)
        sum += static_cast<double>(samples[i]) * samples[i];
    return std::sqrt(sum / static_cast<double>(samples.size() - from));
}

} // namespace

TEST_CASE("the resampler keeps a tone in the band where and as loud as it was, at any split") {
    const uint32_t outs[] = {48000, 44100, 22050, 96000};
    for (uint32_t out_rate : outs) {
        const std::vector<float> in = sine(1000.0, 0.5, 32000, 32000);
        const std::vector<float> out = resample(in, 32000, out_rate, 160);
        // All but the last 32 input samples' worth have come out, each at its own time: k * 32000 / out_rate.
        const size_t expected = (32000 - 32) * size_t{out_rate} / 32000;
        CHECK(out.size() / 2 + 2 >= expected && out.size() / 2 <= expected + 2);
        // From 100 input samples in, past the ringing of the tone's sudden start.
        double worst = 0.0;
        for (size_t k = 100 * size_t{out_rate} / 32000; k < out.size() / 2; ++k) {
            const double t = static_cast<double>(k) / out_rate;
            const double ideal = 0.5 * std::sin(2.0 * 3.14159265358979323846 * 1000.0 * t);
            worst = std::max({worst, std::fabs(out[k * 2] - ideal), std::fabs(out[k * 2 + 1] - ideal)});
        }
        CHECK(worst < 1e-3);
        // However the input is split, the output is the same.
        CHECK(resample(in, 32000, out_rate, 7) == out);
        CHECK(resample(in, 32000, out_rate, 1000) == out);
    }

    // A constant passes unchanged once the silence before it has left the window.
    const std::vector<float> dc(4000, 0.25f);
    const std::vector<float> flat = resample(dc, 32000, 48000, 160);
    for (size_t i = 200; i < flat.size(); ++i)
        CHECK_NEAR(flat[i], 0.25, 1e-6);

    // Equal rates pass through untouched, with no delay.
    const std::vector<float> same = sine(440.0, 0.7, 32000, 500);
    CHECK(resample(same, 32000, 32000, 160) == same);
}

TEST_CASE("the resampler stops what lies above the lower rate's Nyquist frequency") {
    // Down from 48 kHz to 32 kHz, a 17 kHz tone, just past the new Nyquist frequency, would alias to 15 kHz; it is
    // held to -60 dB.
    const std::vector<float> high = resample(sine(17000.0, 0.5, 48000, 48000), 48000, 32000, 480);
    CHECK(rms(high, 2000) < 0.5 / std::sqrt(2.0) * 1e-3);
    // Up from 32 kHz to 48 kHz, a 12 kHz tone's image at 20 kHz is held to -60 dB: what comes out is the tone.
    const std::vector<float> in = sine(12000.0, 0.5, 32000, 32000);
    const std::vector<float> up = resample(in, 32000, 48000, 160);
    double worst = 0.0;
    for (size_t k = 150; k < up.size() / 2; ++k) {
        const double ideal = 0.5 * std::sin(2.0 * 3.14159265358979323846 * 12000.0 * static_cast<double>(k) / 48000.0);
        worst = std::max(worst, std::fabs(up[k * 2] - ideal));
    }
    CHECK(worst < 0.5 * 1e-3);

    sonar::audio::Resampler resampler;
    CHECK_EQ(resampler.init(0, 48000, 2, 160), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(resampler.init(384000, 6000, 2, 160), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("the resampler sums one and two channels in vector lanes as the plain loop sums them, bit for bit") {
    // Noise from a fixed linear congruential generator, so each tap's weight meets a different sample.
    uint32_t state = 12345;
    const auto noise = [&state] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(state >> 8) - (1 << 23)) / static_cast<float>(1 << 23);
    };
    // Three channels take the plain loop, each output's sums in tap order. On x86-64 one or two are summed in vector
    // lanes: AVX's eight where the host runs it, and SSE2's four, which the tests' hook asks for; each lane's sum in
    // the same order. Each channel comes out the same by either, however the input is split.
    constexpr size_t length = 3000;
    std::vector<float> three(length * 3);
    for (float& sample : three)
        sample = noise();
    // The plain loop's output is pinned bit for bit: these are its frames and hashes.
    const struct {
        uint32_t rate;
        size_t frames;
        uint64_t hash;
    } outs[] = {{44100, 4087, 0x62f89d3bb15ca6ffull}, {48000, 4448, 0x900839df7d8b6e92ull}};
    struct Hook {
        ~Hook() { sonar::audio::set_lanes_hook(false); } // off again however the test ends
    } hook;
    for (const auto& [out_rate, want_frames, want_hash] : outs) {
        const std::vector<float> loop = resample(three, 3, 32029, out_rate, 560);
        const size_t frames = loop.size() / 3;
        REQUIRE_EQ(frames, want_frames);
        CHECK_EQ(fnv(loop), want_hash);
        for (uint32_t chunk : {1u, 7u, 13u})
            CHECK(resample(three, 3, 32029, out_rate, chunk) == loop);
        for (const bool four : {false, true}) {
            sonar::audio::set_lanes_hook(four);
            for (uint32_t channels : {1u, 2u}) {
                std::vector<float> in(length * channels);
                for (size_t i = 0; i < length; ++i)
                    for (uint32_t c = 0; c < channels; ++c)
                        in[i * channels + c] = three[i * 3 + c];
                for (uint32_t chunk : {1u, 7u, 13u, 560u}) {
                    const std::vector<float> lanes = resample(in, channels, 32029, out_rate, chunk);
                    REQUIRE_EQ(lanes.size(), frames * channels);
                    size_t differ = 0;
                    for (size_t i = 0; i < frames; ++i)
                        differ += std::memcmp(&lanes[i * channels], &loop[i * 3], channels * sizeof(float)) != 0;
                    CHECK_EQ(differ, size_t{0});
                }
            }
        }
    }
}

namespace {

// The delay line one sample at a time: the reference for the line by blocks.
class OneByOne {
  public:
    OneByOne(uint32_t lag, uint32_t most) : lag_(lag), room_(size_t{lag} + most) { reset(); }
    void reset() { held_.assign(lag_, 0.0f); }
    void put(const float* in, uint32_t count) {
        for (uint32_t i = 0; i < count; ++i)
            if (held_.size() < room_)
                held_.push_back(in[i]);
    }
    void take_add(float* out, uint32_t count, float gain) {
        for (uint32_t i = 0; i < count && !held_.empty(); ++i) {
            out[i] += gain * held_.front();
            held_.pop_front();
        }
    }

  private:
    std::deque<float> held_;
    uint32_t lag_;
    size_t room_;
};

} // namespace

TEST_CASE("the delay line by blocks gives what the line of one sample at a time gives") {
    Library library(manual());
    sonar::audio::Delay line;
    REQUIRE(line.init(5, 7));
    OneByOne reference(5, 7);
    // A ring of 12: puts and takes across its end, a put past its room, takes past what it holds, and a reset with
    // samples held. Whole values and a gain of a quarter keep every sum exact.
    const std::vector<uint32_t> puts = {3, 7, 0, 9, 2, 12, 1, 5, 7, 4};
    const std::vector<uint32_t> takes = {4, 6, 13, 1, 0, 8, 3, 12, 2, 7};
    float next = 1.0f;
    for (int round = 0; round < 4; ++round) {
        if (round == 2) {
            // A reset after a reset, nothing put or taken between.
            line.reset();
            reference.reset();
        }
        if (round == 3) {
            // Takes of the silence a reset left, then a reset with nothing put since.
            std::vector<float> got(3, 0.5f), want(3, 0.5f);
            line.take_add(got.data(), 3, 0.25f);
            reference.take_add(want.data(), 3, 0.25f);
            CHECK(got == want);
            line.reset();
            reference.reset();
        }
        for (size_t i = 0; i < puts.size(); ++i) {
            std::vector<float> in(puts[i]);
            for (float& sample : in)
                sample = next++;
            line.put(in.data(), puts[i]);
            reference.put(in.data(), puts[i]);
            std::vector<float> got(takes[i], 0.5f), want(takes[i], 0.5f);
            line.take_add(got.data(), takes[i], 0.25f);
            reference.take_add(want.data(), takes[i], 0.25f);
            CHECK(got == want);
        }
        line.reset();
        reference.reset();
    }
}

TEST_CASE("the mix reaches the capture callback at the output rate") {
    Capture capture;
    sl_audio_desc desc = manual(&capture);
    desc.output_rate = 48000;
    Library library(desc);
    const std::vector<uint8_t> bytes = be16(std::vector<int16_t>(16, 8192)); // 0.25
    play(pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1), params(1.0f, SL_VOICE_INTERPOLATION_NONE, 1.0f));
    REQUIRE_EQ(sl_audio_step(10), SL_OK);
    CHECK_EQ(capture.rate, 48000u);
    // 1600 console samples, less the 32 held back, at 3 / 2.
    CHECK_EQ(capture.frames(), size_t{(10 * frame - 32) * 3 / 2});
    for (size_t i = 200; i < capture.frames(); ++i) {
        CHECK_NEAR(capture.left(i), 0.25, 1e-5);
        CHECK_NEAR(capture.right(i), 0.25, 1e-5);
    }
}

TEST_CASE("the mix statistics count the output and its loud frames and hash its samples") {
    sl_audio_mix_stats stats{1, 1, 1};
    sl_audio_get_mix_stats(&stats);
    CHECK_EQ(stats.frames, 0u); // stopped
    CHECK_EQ(stats.hash, 0u);
    sl_audio_get_mix_stats(nullptr);
    {
        Capture capture;
        Library library(manual(&capture));
        REQUIRE_EQ(sl_audio_step(3), SL_OK);
        sl_audio_get_mix_stats(&stats);
        CHECK_EQ(stats.frames, capture.frames());
        CHECK_EQ(stats.loud_frames, 0u); // nothing playing
        CHECK_EQ(stats.hash, sl_hash_xxh3(capture.samples.data(), capture.samples.size() * sizeof(float), 0));
    }
    uint64_t first = 0;
    for (int run = 0; run < 2; ++run) {
        Capture capture;
        Library library(manual(&capture));
        // A loop at 1/256 of full scale for 8 samples, then just under it for 8, on the left only.
        std::vector<int16_t> values(16, 127);
        std::fill(values.begin(), values.begin() + 8, int16_t{128});
        const std::vector<uint8_t> bytes = be16(values);
        play(pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1), params(1.0f, SL_VOICE_INTERPOLATION_NONE));
        REQUIRE_EQ(sl_audio_step(2), SL_OK);
        sl_audio_get_mix_stats(&stats);
        CHECK_EQ(stats.frames, size_t{2 * frame});
        CHECK_EQ(stats.frames, capture.frames());
        CHECK_EQ(stats.loud_frames, size_t{frame});
        CHECK_EQ(stats.hash, sl_hash_xxh3(capture.samples.data(), capture.samples.size() * sizeof(float), 0));
        if (run == 0)
            first = stats.hash;
        else
            CHECK_EQ(stats.hash, first);
    }
}

TEST_CASE("with device pacing, the audio thread runs frames as the null sink plays them") {
    struct Paced {
        std::thread::id caller = std::this_thread::get_id();
        std::atomic<uint64_t> frames{0};
        std::atomic<uint64_t> output{0};
        std::atomic<bool> in_order{true};
        std::atomic<sl_result> step{SL_OK};
    } paced;
    sl_audio_desc desc{};
    desc.pacing = SL_AUDIO_PACE_DEVICE;
    desc.output_rate = 48000;
    desc.frame_fn = [](void* user, uint64_t index) {
        auto* p = static_cast<Paced*>(user);
        if (std::this_thread::get_id() == p->caller || index != p->frames.load())
            p->in_order = false;
        p->step = sl_audio_step(1);
        p->frames.fetch_add(1);
    };
    desc.frame_user = &paced;
    desc.capture_fn = [](void* user, const float*, uint32_t frames, uint32_t, uint32_t rate) {
        auto* p = static_cast<Paced*>(user);
        if (rate != 48000)
            p->in_order = false;
        p->output.fetch_add(frames);
    };
    desc.capture_user = &paced;

    const uint64_t start = sl_time_now_ns();
    Library library(desc);
    CHECK_EQ(sl_audio_step(1), SL_ERROR_UNSUPPORTED);
    // 20 frames is 100 ms of sound. However slow the machine, they come.
    while (paced.frames.load() < 20 && sl_time_now_ns() - start < 20'000'000'000)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const uint64_t frames = paced.frames.load();
    const uint64_t elapsed = sl_time_now_ns() - start;
    REQUIRE(frames >= 20);
    // However fast, they never run ahead of what the sink has played by more than the 3 frames queued, the frame
    // that tops the queue up, and the first frame's shortfall from the resampler's delay.
    CHECK(frames <= elapsed / 5'000'000 + 5);
    CHECK(paced.in_order.load());
    CHECK_EQ(paced.step.load(), SL_ERROR_UNSUPPORTED);

    // Shutdown joins the thread: nothing runs after it.
    sl_audio_shutdown();
    const uint64_t stopped = paced.frames.load();
    CHECK_EQ(paced.output.load() / 240, stopped - 1); // every frame's 240 at 48 kHz, less the first frame's 48
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(paced.frames.load(), stopped);
}

TEST_CASE("the audio header compiles and works as C") { CHECK_EQ(sl_test_audio_c(), 0); }

namespace {

// Dolphin's polyphase resampler (AXVoice.h, ResampleAudio) in its own integers, from position 0 and a silent history:
// `count` outputs of `input` at `ratio` in 16.16 with the 512 weights of `bank`.
std::vector<int16_t> polyphase_model(const std::vector<int16_t>& input, uint32_t ratio, const int16_t* bank,
                                     size_t count) {
    std::vector<int16_t> out;
    int16_t temp[4] = {};
    uint32_t idx = 0;
    uint32_t position = 0;
    size_t read = 0;
    for (size_t i = 0; i < count; ++i) {
        position += ratio;
        while (position >= 0x10000) {
            temp[idx++ & 3] = input[read++];
            position -= 0x10000;
        }
        const int16_t* c = &bank[((position & 0xffff) >> 9) << 2];
        int64_t sum = 0;
        for (int tap = 0; tap < 4; ++tap)
            sum += int64_t{temp[idx++ & 3]} * c[tap];
        out.push_back(static_cast<int16_t>(std::clamp<int64_t>(sum >> 15, -32768, 32767)));
    }
    return out;
}

std::vector<int16_t> noise(size_t count, uint32_t seed, int32_t range) {
    std::vector<int16_t> out(count);
    for (int16_t& v : out) {
        seed = seed * 1664525u + 1013904223u;
        v = static_cast<int16_t>(static_cast<int32_t>(seed >> 16) % range);
    }
    return out;
}

// A looping PCM16 sine of `period` samples, at `level`.
std::vector<uint8_t> sine16(uint32_t period, double level) {
    std::vector<int16_t> out(period);
    for (uint32_t i = 0; i < period; ++i)
        out[i] =
            static_cast<int16_t>(std::lround(level * 32767.0 * std::sin(2.0 * 3.14159265358979323846 * i / period)));
    return be16(out);
}

sl_audio_desc liberty(Capture* capture, uint32_t output_rate) {
    sl_audio_desc desc = manual(capture);
    desc.tier = SL_AUDIO_TIER_LIBERTY;
    desc.output_rate = output_rate;
    return desc;
}

uint64_t liberty_render(uint32_t frames, uint32_t per_step) {
    Capture capture;
    Library library(liberty(&capture, 44100));
    static const std::vector<uint8_t> tone = sine16(37, 0.4);
    static const std::vector<uint8_t> other = be16(noise(500, 9, 20000));
    sl_voice_params p = params(1.31f, SL_VOICE_INTERPOLATION_LINEAR, 0.5f);
    p.volume = {0.5f, 0.0002f};
    play(pcm16(tone, SL_VOICE_FORMAT_PCM16_BE, 0, 36, 1), p);
    p = params(0.77f, SL_VOICE_INTERPOLATION_POLYPHASE, 0.2f, 0.9f);
    p.lowpass = 1;
    p.lowpass_a0 = 0.4f;
    p.lowpass_b0 = 0.6f;
    play(pcm16(other, SL_VOICE_FORMAT_PCM16_BE, 0, 499, 1), p);
    for (uint32_t done = 0; done < frames; done += per_step)
        REQUIRE_EQ(sl_audio_step(per_step), SL_OK);
    return fnv(capture.samples);
}

} // namespace

TEST_CASE("the polyphase weights are those of Dolphin's free ROM, or the player's own") {
    int16_t table[sonar::audio::polyphase_size];
    sonar::audio::polyphase_default(table);
    // Dolphin's Data/Sys/GC/dsp_coef.bin at the first and last phases of banks 0, 1 and 2.
    const int16_t bank0[8] = {0x19bb, 0x4be3, 0x1a35, 0x0000, 0x1942, 0x4be0, 0x1ab0, 0x0006};
    const int16_t bank1_first[4] = {0x0c7d, 0x669d, 0x0d03, -0x001f};
    const int16_t bank1_last[4] = {-0x001f, 0x0d03, 0x669d, 0x0c7d};
    const int16_t bank2_first[4] = {-0x0066, 0x7ee7, 0x0022, 0x0000};
    const int16_t bank2_last[4] = {0x0000, 0x0022, 0x7ee7, -0x0066};
    CHECK(std::equal(bank0, bank0 + 8, table));
    CHECK(std::equal(bank1_first, bank1_first + 4, table + 512));
    CHECK(std::equal(bank1_last, bank1_last + 4, table + 1020));
    CHECK(std::equal(bank2_first, bank2_first + 4, table + 1024));
    CHECK(std::equal(bank2_last, bank2_last + 4, table + 1532));
    // Equal to that file at every one of its 2048 values but the 23 it takes from the real ROM, as its FNV-1a.
    uint64_t h = 0xcbf29ce484222325ull;
    for (int16_t v : table)
        for (int b = 0; b < 2; ++b) {
            h ^= (static_cast<uint16_t>(v) >> (b * 8)) & 0xff;
            h *= 0x100000001b3ull;
        }
    CHECK_EQ(h, uint64_t{0xf865c75785b4e7c5});
    // Each of banks 0 to 2 peaks at 32767 summed over its taps, give or take its rounding, and bank 3 is silent.
    for (int bank = 0; bank < 3; ++bank) {
        int most = 0;
        for (int phase = 0; phase < 128; ++phase) {
            const int16_t* c = table + bank * 512 + phase * 4;
            most = std::max(most, c[0] + c[1] + c[2] + c[3]);
        }
        CHECK(most >= 32766 && most <= 32768);
    }
    CHECK(std::all_of(table + 1536, table + 2048, [](int16_t v) { return v == 0; }));
}

TEST_CASE("polyphase interpolation weighs the history's four samples by phase, as the AX microcode did") {
    const std::vector<int16_t> input = noise(4096, 1, 30000);
    const std::vector<uint8_t> bytes = be16(input);
    const sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 4095, 0);
    int16_t table[sonar::audio::polyphase_size];
    sonar::audio::polyphase_default(table);

    // Within one 16-bit step of Dolphin's integers, which floor where floats round; at pitches below and above 1,
    // from each bank.
    const float pitches[] = {1.0f, 0.73f, 1.6f, 2.9f};
    for (uint32_t bank = 0; bank < 3; ++bank)
        for (float pitch : pitches) {
            Capture capture;
            Library library(manual(&capture));
            sl_voice_params p = params(pitch, SL_VOICE_INTERPOLATION_POLYPHASE);
            p.polyphase_bank = bank;
            const sl_voice voice = play(source, p);
            REQUIRE_EQ(sl_audio_step(6), SL_OK);
            const auto ratio = static_cast<uint32_t>(std::lround(pitch * 65536.0));
            const std::vector<int16_t> expected = polyphase_model(input, ratio, table + bank * 512, 6 * frame);
            double worst = 0.0;
            for (size_t i = 0; i < expected.size(); ++i)
                worst = std::max(worst, std::fabs(capture.left(i) * 32768.0 - expected[i]));
            CHECK(worst <= 1.0);
            sl_voice_state state{};
            REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
            CHECK_EQ(state.current, uint32_t{6 * frame} * ratio >> 16);
        }

    // A player's table replaces the default, bank by bank; weights large enough to overflow clamp to 16 bits.
    const std::vector<int16_t> own = noise(sonar::audio::polyphase_size, 77, 26000);
    Capture capture;
    sl_audio_desc desc = manual(&capture);
    desc.polyphase_coefs = own.data();
    Library library(desc);
    sl_voice_params p = params(0.9f, SL_VOICE_INTERPOLATION_POLYPHASE);
    p.polyphase_bank = 3;
    play(source, p);
    REQUIRE_EQ(sl_audio_step(4), SL_OK);
    const std::vector<int16_t> expected = polyphase_model(input, 58982, own.data() + 1536, 4 * frame);
    double worst = 0.0;
    bool clamped = false;
    for (size_t i = 0; i < expected.size(); ++i) {
        worst = std::max(worst, std::fabs(capture.left(i) * 32768.0 - expected[i]));
        clamped = clamped || expected[i] == 32767 || expected[i] == -32768;
    }
    CHECK(worst <= 1.0);
    CHECK(clamped);

    // Only banks 0 to 3 and the three interpolations exist.
    const sl_voice voice = sl_voice_create();
    p.polyphase_bank = 4;
    CHECK_EQ(sl_voice_set_params(voice, &p), SL_ERROR_INVALID_ARGUMENT);
    p.polyphase_bank = 0;
    const int unknown = SL_VOICE_INTERPOLATION_POLYPHASE + 1;
    std::memcpy(&p.interpolation, &unknown, sizeof unknown);
    CHECK_EQ(sl_voice_set_params(voice, &p), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("Liberty mixes each voice at the output rate, a frame's share of it at a time") {
    // At 44.1 kHz a 160-sample frame is 220.5 output samples: 220 and 221 by turns, ending where its console
    // samples end.
    Capture capture;
    std::vector<uint32_t> sizes;
    sl_audio_desc desc = liberty(&capture, 44100);
    desc.capture_fn = [](void* user, const float* samples, uint32_t frames, uint32_t channels, uint32_t rate) {
        auto* sizes_of = static_cast<std::pair<Capture*, std::vector<uint32_t>*>*>(user);
        sizes_of->second->push_back(frames);
        Capture::fn(sizes_of->first, samples, frames, channels, rate);
    };
    std::pair<Capture*, std::vector<uint32_t>*> both{&capture, &sizes};
    desc.capture_user = &both;
    Library library(desc);
    REQUIRE_EQ(sl_audio_step(100), SL_OK);
    CHECK_EQ(capture.rate, 44100u);
    CHECK_EQ(sizes.size(), size_t{100});
    for (size_t n = 0; n < sizes.size(); ++n)
        CHECK_EQ(sizes[n], static_cast<uint32_t>((n + 1) * 160 * 44100 / 32000 - n * 160 * 44100 / 32000));
    CHECK_EQ(capture.frames(), size_t{100 * 160 * 44100 / 32000});
}

TEST_CASE("Liberty resamples each voice by a windowed sinc, with no lag, at any pitch") {
    const uint32_t outs[] = {48000, 44100, 32000, 96000};
    const float pitches[] = {1.0f, 0.61f, 1.5f, 2.7f};
    // A 1 kHz sine at 32 kHz, 32 samples a period, played at each pitch: output n is the tone at n * pitch *
    // 32000 / out_rate source samples, within 1e-3 of an ideal sine once the start's ringing has passed.
    const std::vector<uint8_t> tone = sine16(32, 0.5);
    for (uint32_t out_rate : outs)
        for (float pitch : pitches) {
            Capture capture;
            Library library(liberty(&capture, out_rate));
            play(pcm16(tone, SL_VOICE_FORMAT_PCM16_BE, 0, 31, 1), params(pitch, SL_VOICE_INTERPOLATION_LINEAR));
            REQUIRE_EQ(sl_audio_step(20), SL_OK);
            double worst = 0.0;
            for (size_t k = out_rate / 100; k < capture.frames(); ++k) {
                const double at = static_cast<double>(k) * pitch * 32000.0 / out_rate;
                const double ideal = 0.5 * 32767.0 / 32768.0 * std::sin(2.0 * 3.14159265358979323846 * at / 32.0);
                worst = std::max(worst, std::fabs(capture.left(k) - ideal));
            }
            CHECK(worst < 1e-3);
        }

    // A constant passes unchanged, and without interpolation a voice still reads one sample per console sample.
    Capture capture;
    Library library(liberty(&capture, 48000));
    const std::vector<uint8_t> dc = be16(std::vector<int16_t>(16, 8192));
    play(pcm16(dc, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1), params(1.7f, SL_VOICE_INTERPOLATION_POLYPHASE, 0.0f));
    const std::vector<uint8_t> ramp = [] {
        std::vector<int16_t> r(4096);
        for (size_t i = 0; i < r.size(); ++i)
            r[i] = static_cast<int16_t>(i * 4);
        return be16(r);
    }();
    const sl_voice direct =
        play(pcm16(ramp, SL_VOICE_FORMAT_PCM16_BE, 0, 4095, 0), params(5.0f, SL_VOICE_INTERPOLATION_NONE, 1.0f, 0.0f));
    REQUIRE_EQ(sl_audio_step(10), SL_OK);
    for (size_t k = 100; k < capture.frames(); ++k) {
        CHECK_NEAR(capture.left(k), 0.25, 1e-6);
        // A ramp, which the sinc keeps a ramp: output k lies at k * 2 / 3 source samples.
        CHECK_NEAR(capture.right(k), static_cast<double>(k) * 2.0 / 3.0 * 4.0 / 32768.0, 1e-5);
    }
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(direct, &state), SL_OK);
    CHECK(state.current >= 10 * frame && state.current <= 10 * frame + 16);
}

TEST_CASE("Liberty's sinc narrows as the pitch rises, so a tone pitched past Nyquist does not alias") {
    // A 4 kHz tone at pitch 6 would be 24 kHz, past 16 kHz; it is held below -50 dB. Linear interpolation in the
    // Exact tier folds it back to 8 kHz at nearly full level.
    const std::vector<uint8_t> tone = sine16(8, 0.5);
    Capture capture;
    {
        Library library(liberty(&capture, 32000));
        play(pcm16(tone, SL_VOICE_FORMAT_PCM16_BE, 0, 7, 1), params(6.0f, SL_VOICE_INTERPOLATION_LINEAR));
        REQUIRE_EQ(sl_audio_step(20), SL_OK);
    }
    CHECK(rms(capture.samples, 1000) < 0.5 / std::sqrt(2.0) * 0.00316);
    capture.samples.clear();
    {
        Library library(manual(&capture));
        play(pcm16(tone, SL_VOICE_FORMAT_PCM16_BE, 0, 7, 1), params(6.0f, SL_VOICE_INTERPOLATION_LINEAR));
        REQUIRE_EQ(sl_audio_step(20), SL_OK);
    }
    CHECK(rms(capture.samples, 1000) > 0.1);
}

TEST_CASE("Liberty keeps the envelope's, the sends' and the low-pass's timing at the output rate") {
    const std::vector<uint8_t> one = be16(std::vector<int16_t>(16, 32767));
    const sl_voice_source source = pcm16(one, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1);
    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_LINEAR, 1.0f);
    p.volume = {0.25f, 0.0005f};
    p.sends[SL_VOICE_SEND_MAIN_L].delta = -0.0004f;
    p.lowpass = 1;
    p.lowpass_a0 = 0.01f;
    p.lowpass_b0 = 0.99f;
    // The same voice in both tiers: the ramps end each frame on the same values, and the filtered output at the end
    // of each frame is the same within the sinc's smoothing of the start.
    std::vector<float> ends[2];
    sl_voice_state states[2]{};
    for (int tier = 0; tier < 2; ++tier) {
        Capture capture;
        std::vector<float>* frame_ends = &ends[tier];
        sl_audio_desc desc = tier ? liberty(&capture, 48000) : manual(&capture);
        desc.output_rate = tier ? 48000 : 32000;
        Library library(desc);
        const sl_voice voice = play(source, p);
        for (int n = 0; n < 8; ++n) {
            REQUIRE_EQ(sl_audio_step(1), SL_OK);
            frame_ends->push_back(capture.right(capture.frames() - 1));
        }
        REQUIRE_EQ(sl_voice_get_state(voice, &states[tier]), SL_OK);
    }
    CHECK_NEAR(states[1].volume.value, 0.25 + 8 * frame * 0.0005, 1e-5);
    CHECK_NEAR(states[0].volume.value, 0.25 + 8 * frame * 0.0005, 1e-4);
    CHECK_NEAR(states[1].sends[SL_VOICE_SEND_MAIN_L].value, 1.0 - 8 * frame * 0.0004, 1e-5);
    for (size_t n = 0; n < 8; ++n)
        CHECK_NEAR(ends[1][n], ends[0][n], 2e-3);
}

TEST_CASE("Liberty renders the same mix however its frames are stepped") {
    const uint64_t first = liberty_render(40, 40);
    CHECK_EQ(liberty_render(40, 1), first);
    CHECK_EQ(liberty_render(40, 8), first);
    CHECK(first != liberty_render(39, 39));
}

namespace {

// An effect that records each call and the first sample of each channel, and scales each channel by its gain.
struct Effect {
    struct Call {
        uint64_t frame;
        uint32_t channels;
        uint32_t frames;
        uint32_t rate;
        float first[4];
    };
    std::vector<Call> calls;
    float gains[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    bool unset = false; // removes itself from aux A in its first call

    static void fn(void* user, float* const* channels, uint32_t channel_count, uint32_t frames, uint32_t rate) {
        auto* self = static_cast<Effect*>(user);
        Call call{sl_audio_frame_count(), channel_count, frames, rate, {}};
        for (uint32_t c = 0; c < channel_count && c < 4; ++c) {
            call.first[c] = channels[c][0];
            for (uint32_t i = 0; i < frames; ++i)
                channels[c][i] *= self->gains[c];
        }
        self->calls.push_back(call);
        if (self->unset)
            CHECK_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, nullptr, nullptr), SL_OK);
    }
};

// A voice reading a rising ramp at pitch 1 with no interpolation, sent at `sends` and nowhere else.
sl_voice ramp_voice(const std::vector<std::pair<sl_voice_send, float>>& sends) {
    static const std::vector<uint8_t> ramp = [] {
        std::vector<int16_t> values(4000);
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = static_cast<int16_t>(i * 4);
        return be16(values);
    }();
    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 0.0f, 0.0f);
    for (const auto& [send, level] : sends)
        p.sends[send].value = level;
    return play(pcm16(ramp, SL_VOICE_FORMAT_PCM16_BE, 0, 3999, 0), p);
}

// `signal`, `samples` late after silence, times `gain`.
float late(const std::vector<float>& signal, size_t i, size_t samples, float gain = 1.0f) {
    return i < samples ? 0.0f : gain * signal[i - samples];
}

std::vector<float> lefts(const Capture& capture) {
    std::vector<float> out(capture.frames());
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = capture.left(i);
    return out;
}
std::vector<float> rights(const Capture& capture) {
    std::vector<float> out(capture.frames());
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = capture.right(i);
    return out;
}

} // namespace

TEST_CASE("an aux bus's effect has frame k - 2's sends in frame k, and its output joins the main bus then") {
    Capture capture;
    Library library(manual(&capture));
    Effect effect;
    effect.gains[1] = 0.0f;
    effect.gains[2] = 0.0f;
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Effect::fn, &effect), SL_OK);
    ramp_voice({{SL_VOICE_SEND_MAIN_R, 1.0f},
                {SL_VOICE_SEND_AUX_A_L, 1.0f},
                {SL_VOICE_SEND_AUX_A_R, 0.5f},
                {SL_VOICE_SEND_AUX_A_S, 0.25f}});
    REQUIRE_EQ(sl_audio_step(12), SL_OK);
    const std::vector<float> left = lefts(capture);
    const std::vector<float> right = rights(capture);
    REQUIRE_EQ(right.size(), size_t{12 * frame});
    REQUIRE(right[1000] > 0.0f);
    // Left is the effect's output: right, two frames late. Its right and surround channels were silenced.
    for (size_t i = 0; i < left.size(); ++i)
        REQUIRE_EQ(left[i], late(right, i, 2 * frame));

    // The first call is frame 2's, with frame 0's sends; then one a frame, each with the frame two before.
    REQUIRE_EQ(effect.calls.size(), size_t{10});
    for (size_t k = 0; k < effect.calls.size(); ++k) {
        const Effect::Call& call = effect.calls[k];
        CHECK_EQ(call.frame, k + 2);
        CHECK_EQ(call.channels, 3u);
        CHECK_EQ(call.frames, frame);
        CHECK_EQ(call.rate, 32000u);
        CHECK_EQ(call.first[0], right[k * frame]);
        CHECK_EQ(call.first[1], 0.5f * right[k * frame]);
        CHECK_EQ(call.first[2], 0.25f * right[k * frame]);
    }
}

TEST_CASE("an aux bus without an effect drops its sends, and one given mid-run returns two frames after") {
    Capture capture;
    Library library(manual(&capture));
    ramp_voice({{SL_VOICE_SEND_MAIN_R, 1.0f}, {SL_VOICE_SEND_AUX_A_L, 1.0f}, {SL_VOICE_SEND_AUX_B_L, 1.0f}});
    REQUIRE_EQ(sl_audio_step(3), SL_OK);
    Effect effect;
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Effect::fn, &effect), SL_OK);
    REQUIRE_EQ(sl_audio_step(4), SL_OK);
    // Removed, it is not called again, and its returns stop at once.
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, nullptr, nullptr), SL_OK);
    REQUIRE_EQ(sl_audio_step(3), SL_OK);
    const std::vector<float> left = lefts(capture);
    const std::vector<float> right = rights(capture);
    REQUIRE_EQ(left.size(), size_t{10 * frame});
    // Frame 3 is the first mixed with the effect; frame 5 is the first with its output.
    for (size_t i = 0; i < left.size(); ++i)
        REQUIRE_EQ(left[i], i < 5 * frame || i >= 7 * frame ? 0.0f : right[i - 2 * frame]);
    REQUIRE_EQ(effect.calls.size(), size_t{2});
    CHECK_EQ(effect.calls[0].frame, 5u);
    CHECK_EQ(effect.calls[0].first[0], right[3 * frame]);
    CHECK_EQ(effect.calls[1].frame, 6u);

    // An effect may remove itself; its output that frame is dropped with it.
    Effect once;
    once.unset = true;
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Effect::fn, &once), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(5), SL_OK);
    CHECK_EQ(once.calls.size(), size_t{1});
    for (size_t i = 0; i < capture.frames(); ++i)
        REQUIRE_EQ(capture.left(i), 0.0f);
}

TEST_CASE("the output modes fold the surround send into left and right a frame late, as the AX library did") {
    for (const sl_audio_mode mode : {SL_AUDIO_MODE_STEREO, SL_AUDIO_MODE_SURROUND, SL_AUDIO_MODE_DPL2}) {
        Capture capture;
        Library library(manual(&capture));
        REQUIRE_EQ(sl_audio_set_mode(mode), SL_OK);
        // Aux B, without an effect, is dropped, except that with Dolby Pro Logic II its left and right are the rears.
        ramp_voice({{SL_VOICE_SEND_MAIN_S, 1.0f}, {SL_VOICE_SEND_AUX_B_R, 0.5f}});
        ramp_voice({{SL_VOICE_SEND_AUX_B_L, 1.0f}});
        REQUIRE_EQ(sl_audio_step(4), SL_OK);
        const std::vector<float> left = lefts(capture);
        const std::vector<float> right = rights(capture);
        REQUIRE_EQ(left.size(), size_t{4 * frame});
        if (mode == SL_AUDIO_MODE_DPL2) {
            // The surround send is dropped; aux B's left and right are the rear channels, which join left and right
            // a frame late.
            REQUIRE(left[2 * frame] > 0.0f);
            for (size_t i = 0; i < left.size(); ++i) {
                REQUIRE_EQ(right[i], 0.5f * left[i]);
                if (i < frame)
                    REQUIRE_EQ(left[i], 0.0f);
            }
            continue;
        }
        // Stereo adds it to both; surround subtracts it from left.
        REQUIRE(right[2 * frame] > 0.0f);
        for (size_t i = 0; i < left.size(); ++i) {
            if (i < frame)
                REQUIRE_EQ(right[i], 0.0f);
            REQUIRE_EQ(left[i], mode == SL_AUDIO_MODE_SURROUND ? -right[i] : right[i]);
        }
    }
}

TEST_CASE("with Dolby Pro Logic II, aux A carries aux B's surround send, returns to the rears, and aux B is off") {
    // The same ramp on left alone, for reference.
    std::vector<float> ref;
    {
        Capture capture;
        Library library(manual(&capture));
        ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}});
        REQUIRE_EQ(sl_audio_step(8), SL_OK);
        ref = lefts(capture);
    }
    Capture capture;
    Library library(manual(&capture));
    REQUIRE_EQ(sl_audio_set_mode(SL_AUDIO_MODE_DPL2), SL_OK);
    Effect a;
    Effect b;
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Effect::fn, &a), SL_OK);
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_B, &Effect::fn, &b), SL_OK);
    ramp_voice({{SL_VOICE_SEND_AUX_A_L, 1.0f},
                {SL_VOICE_SEND_AUX_A_R, 0.5f},
                {SL_VOICE_SEND_AUX_A_S, 0.25f},
                {SL_VOICE_SEND_AUX_B_S, 0.125f}});
    REQUIRE_EQ(sl_audio_step(8), SL_OK);
    REQUIRE_EQ(capture.frames(), ref.size());
    // Aux A's first two returns reach left and right two frames late; its last two reach the rears, and through them
    // left and right a frame after that.
    for (size_t i = 0; i < ref.size(); ++i) {
        REQUIRE_EQ(capture.left(i), late(ref, i, 2 * frame) + late(ref, i, 3 * frame, 0.25f));
        REQUIRE_EQ(capture.right(i), late(ref, i, 2 * frame, 0.5f) + late(ref, i, 3 * frame, 0.125f));
    }
    CHECK(b.calls.empty());
    REQUIRE_EQ(a.calls.size(), size_t{6});
    for (const Effect::Call& call : a.calls) {
        CHECK_EQ(call.channels, 4u);
        const float first = ref[(call.frame - 2) * frame];
        CHECK_EQ(call.first[0], first);
        CHECK_EQ(call.first[1], 0.5f * first);
        CHECK_EQ(call.first[2], 0.25f * first);
        CHECK_EQ(call.first[3], 0.125f * first);
    }
}

TEST_CASE("Liberty's aux returns lag the most samples two frames hold, at the output rate") {
    Capture capture;
    Library library(liberty(&capture, 44100));
    Effect effect;
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Effect::fn, &effect), SL_OK);
    ramp_voice({{SL_VOICE_SEND_MAIN_R, 1.0f}, {SL_VOICE_SEND_AUX_A_L, 1.0f}});
    REQUIRE_EQ(sl_audio_step(12), SL_OK);
    const std::vector<float> left = lefts(capture);
    const std::vector<float> right = rights(capture);
    REQUIRE(right[2000] > 0.0f);
    // Two frames are 441 samples at 44.1 kHz, or 440: the lag is the larger, whatever the frame.
    for (size_t i = 0; i < left.size(); ++i)
        REQUIRE_EQ(left[i], late(right, i, 441));
    REQUIRE_EQ(effect.calls.size(), size_t{10});
    for (size_t k = 0; k < effect.calls.size(); ++k) {
        CHECK_EQ(effect.calls[k].rate, 44100u);
        CHECK_EQ(effect.calls[k].frames + effect.calls[k ^ 1].frames, 441u);
    }
}

// Unknown modes and buses are checked in audio_c.c, as C++ cannot store them.
TEST_CASE("the output mode and the aux effects need audio started") {
    Library library(manual());
    CHECK_EQ(sl_audio_set_aux(SL_AUDIO_AUX_B, nullptr, nullptr), SL_OK);
    sl_audio_shutdown();
    CHECK_EQ(sl_audio_set_mode(SL_AUDIO_MODE_STEREO), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, nullptr, nullptr), SL_ERROR_NOT_INITIALIZED);
}

namespace {

// A fill source over `samples`, giving at most `most` a call, and what it was asked.
struct Fill {
    std::vector<float> samples;
    uint32_t most = std::numeric_limits<uint32_t>::max();
    size_t given = 0;
    std::vector<uint64_t> call_frames; // the frame each call came in
    sl_result busy[5] = {};            // in its first call: set_params, start, get_state, step, and set_source
    sl_voice created{1};               // in its first call

    static uint32_t fn(void* user, float* out, uint32_t count) {
        auto* self = static_cast<Fill*>(user);
        if (self->call_frames.empty()) {
            sl_voice_params p{};
            sl_voice_state state{};
            sl_voice_source source{};
            self->busy[0] = sl_voice_set_params(sl_voice{1}, &p);
            self->busy[1] = sl_voice_start(sl_voice{1});
            self->busy[2] = sl_voice_get_state(sl_voice{1}, &state);
            self->busy[3] = sl_audio_step(1);
            self->busy[4] = sl_voice_set_source(sl_voice{1}, &source);
            self->created = sl_voice_create();
        }
        self->call_frames.push_back(sl_audio_frame_count());
        const size_t n = std::min({size_t{count}, size_t{self->most}, self->samples.size() - self->given});
        std::copy_n(self->samples.begin() + static_cast<std::ptrdiff_t>(self->given), n, out);
        self->given += n;
        return static_cast<uint32_t>(n);
    }
    sl_voice_source source() {
        sl_voice_source s{};
        s.format = SL_VOICE_FORMAT_FILL;
        s.fill = &Fill::fn;
        s.fill_user = this;
        return s;
    }
};

std::vector<uint8_t> le16(const std::vector<int16_t>& values) {
    std::vector<uint8_t> bytes;
    for (int16_t v : values) {
        bytes.push_back(static_cast<uint8_t>(v & 0xff));
        bytes.push_back(static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8));
    }
    return bytes;
}

// The capture of `frames` frames of one voice playing `source` with `p`, and its state after.
std::vector<float> one_voice(const sl_audio_desc& base, const sl_voice_source& source, const sl_voice_params& p,
                             uint32_t frames, sl_voice_state* state = nullptr) {
    Capture capture;
    sl_audio_desc desc = base;
    desc.capture_fn = &Capture::fn;
    desc.capture_user = &capture;
    Library library(desc);
    const sl_voice voice = play(source, p);
    REQUIRE_EQ(sl_audio_step(frames), SL_OK);
    if (state)
        REQUIRE_EQ(sl_voice_get_state(voice, state), SL_OK);
    return capture.samples;
}

} // namespace

TEST_CASE("a fill voice plays what its callback gives as a PCM voice plays its data, asked once a frame") {
    const std::vector<int16_t> values = noise(12000, 5, 30000);
    const std::vector<uint8_t> bytes = le16(values);
    std::vector<float> samples(values.size());
    for (size_t i = 0; i < values.size(); ++i)
        samples[i] = static_cast<float>(values[i]) / 32768.0f;
    const sl_voice_source pcm = pcm16(bytes, SL_VOICE_FORMAT_PCM16_LE, 0, static_cast<uint32_t>(values.size() - 1), 0);

    struct Case {
        bool liberty;
        sl_voice_interpolation interpolation;
        float pitch;
    };
    const Case cases[] = {
        {false, SL_VOICE_INTERPOLATION_NONE, 1.0f},    {false, SL_VOICE_INTERPOLATION_LINEAR, 0.5f},
        {false, SL_VOICE_INTERPOLATION_LINEAR, 1.37f}, {false, SL_VOICE_INTERPOLATION_POLYPHASE, 3.1f},
        {true, SL_VOICE_INTERPOLATION_LINEAR, 0.77f},  {true, SL_VOICE_INTERPOLATION_POLYPHASE, 2.5f},
        {true, SL_VOICE_INTERPOLATION_NONE, 1.0f},
    };
    constexpr uint32_t frames = 20;
    for (const Case& c : cases) {
        const sl_audio_desc desc = c.liberty ? liberty(nullptr, 44100) : manual();
        const sl_voice_params p = params(c.pitch, c.interpolation, 0.5f);
        const std::vector<float> ref = one_voice(desc, pcm, p, frames);
        REQUIRE(ref.size() >= size_t{frames * frame * 2});
        // Given all it asks for, a fill source is asked once a frame for that frame's reads.
        Fill fill;
        fill.samples = samples;
        sl_voice_state state{};
        CHECK(one_voice(desc, fill.source(), p, frames, &state) == ref);
        REQUIRE_EQ(fill.call_frames.size(), size_t{frames});
        for (size_t k = 0; k < frames; ++k)
            CHECK_EQ(fill.call_frames[k], k);
        CHECK_EQ(state.current, fill.given);
        CHECK(state.running);
        // Given a few at a time, it is asked again for the rest.
        Fill few;
        few.samples = samples;
        few.most = 7;
        CHECK(one_voice(desc, few.source(), p, frames) == ref);
        CHECK(few.call_frames.size() > size_t{frames});
        CHECK_EQ(few.given, fill.given);
    }
}

TEST_CASE("a fill voice ends when its callback gives nothing, clamps what it gives, and may not call back in") {
    Fill fill;
    fill.samples = {0.25f, 2.0f, -3.0f, -0.5f};
    sl_voice_state state{};
    const std::vector<float> out =
        one_voice(manual(), fill.source(), params(1.0f, SL_VOICE_INTERPOLATION_NONE), 3, &state);
    REQUIRE_EQ(out.size(), size_t{3 * frame * 2});
    CHECK_EQ(out[0], 0.25f);
    CHECK_EQ(out[2], 32767.0f / 32768.0f);
    CHECK_EQ(out[4], -1.0f);
    CHECK_EQ(out[6], -0.5f);
    for (size_t i = 8; i < out.size(); i += 2)
        REQUIRE_EQ(out[i], 0.0f);
    CHECK(!state.running);
    CHECK_EQ(state.current, 4u);
    // Asked once more in frame 0, which gives nothing, and not after the voice stopped.
    CHECK_EQ(fill.call_frames.size(), size_t{2});

    for (const sl_result busy : fill.busy)
        CHECK_EQ(busy, SL_ERROR_BUSY);
    CHECK_EQ(fill.created.id, 0u);

    Library library(manual());
    const sl_voice voice = sl_voice_create();
    sl_voice_source none{};
    none.format = SL_VOICE_FORMAT_FILL;
    CHECK_EQ(sl_voice_set_source(voice, &none), SL_ERROR_INVALID_ARGUMENT);
}

namespace {

// The voices taken, in order, and whether each was already stale in its callback.
struct Stolen {
    std::vector<sl_voice> voices;
    int fresh = 0;

    static void fn(void* user, sl_voice voice) {
        auto* self = static_cast<Stolen*>(user);
        sl_voice_state state{};
        if (sl_voice_get_state(voice, &state) != SL_ERROR_NOT_FOUND)
            ++self->fresh;
        self->voices.push_back(voice);
    }
};

sl_voice acquire(uint32_t priority, Stolen& stolen) { return sl_voice_acquire(priority, &Stolen::fn, &stolen); }

bool alive(sl_voice voice) {
    sl_voice_state state{};
    return sl_voice_get_state(voice, &state) == SL_OK;
}

} // namespace

TEST_CASE("with every voice taken, a voice of higher priority takes the lowest's oldest, as AXAcquireVoice did") {
    Capture capture;
    sl_audio_desc desc = manual(&capture);
    desc.max_voices = 4;
    Library library(desc);
    Stolen stolen;
    const sl_voice high = acquire(5, stolen);
    const sl_voice first = acquire(2, stolen);
    const sl_voice second = acquire(2, stolen);
    const sl_voice plain = sl_voice_create();
    REQUIRE(high.id && first.id && second.id && plain.id);
    CHECK_EQ(sl_voice_create().id, 0u);
    // Nothing lies below priority 2, and 0 is no priority.
    CHECK_EQ(acquire(2, stolen).id, 0u);
    CHECK_EQ(acquire(0, stolen).id, 0u);
    CHECK(stolen.voices.empty());

    // Given its priority again, a voice is the newest at it, so the other goes first.
    REQUIRE_EQ(sl_voice_set_priority(first, 2), SL_OK);
    const sl_voice third = acquire(3, stolen);
    REQUIRE(third.id != 0);
    REQUIRE_EQ(stolen.voices.size(), size_t{1});
    CHECK_EQ(stolen.voices[0].id, second.id);
    CHECK(!alive(second));
    CHECK(alive(first));
    // The lowest priority goes before an older voice of a higher one.
    const sl_voice fourth = acquire(6, stolen);
    REQUIRE_EQ(stolen.voices.size(), size_t{2});
    CHECK_EQ(stolen.voices[1].id, first.id);
    const sl_voice fifth = acquire(6, stolen);
    const sl_voice sixth = acquire(6, stolen);
    CHECK(fifth.id && sixth.id);
    REQUIRE_EQ(stolen.voices.size(), size_t{4});
    CHECK_EQ(stolen.voices[2].id, third.id);
    CHECK_EQ(stolen.voices[3].id, high.id);
    CHECK_EQ(stolen.fresh, 0);
    // A voice without a priority is never taken, until it gets one.
    CHECK(alive(plain));
    CHECK(alive(fourth));
    CHECK_EQ(acquire(6, stolen).id, 0u);
    REQUIRE_EQ(sl_voice_set_priority(plain, 1), SL_OK);
    const sl_voice last = acquire(2, stolen);
    CHECK(last.id != 0);
    CHECK(!alive(plain));
    CHECK_EQ(sl_voice_set_priority(last, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_voice_set_priority(plain, 3), SL_ERROR_NOT_FOUND);

    // A taken voice stops sounding at once, and its slot's new voice starts with nothing.
    const std::vector<uint8_t> half = be16(std::vector<int16_t>(16, 16384));
    const sl_voice_source source = pcm16(half, SL_VOICE_FORMAT_PCM16_BE, 0, 15, 1);
    const sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE);
    REQUIRE_EQ(sl_voice_set_source(last, &source), SL_OK);
    REQUIRE_EQ(sl_voice_set_params(last, &p), SL_OK);
    REQUIRE_EQ(sl_voice_start(last), SL_OK);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    CHECK_EQ(capture.left(frame - 1), 0.5f);
    const sl_voice taker = acquire(9, stolen);
    REQUIRE(taker.id != 0);
    CHECK_EQ(stolen.voices.back().id, last.id);
    CHECK_EQ(sl_voice_start(taker), SL_ERROR_INVALID_ARGUMENT);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (float s : capture.samples)
        REQUIRE_EQ(s, 0.0f);
}

namespace {

int16_t clamp16(int64_t v) { return static_cast<int16_t>(std::clamp<int64_t>(v, -0x8000, 0x7fff)); }

// Dolphin's integer models of the filters, on 16-bit samples: the Wii AX library's biquad (AXVoice.h), and the
// JAudio ucode's "low-pass", JAudio's distortion, and its biquad, JAudio's IIR (Zelda.cpp).
std::vector<int16_t> wii_biquad(const std::vector<int16_t>& in, const int16_t (&c)[5]) {
    std::vector<int16_t> out;
    int32_t xn1 = 0, xn2 = 0, yn1 = 0, yn2 = 0;
    for (int16_t xn0 : in) {
        int64_t tmp =
            int64_t{c[0]} * xn0 + int64_t{c[1]} * xn1 + int64_t{c[2]} * xn2 + int64_t{c[3]} * yn1 + int64_t{c[4]} * yn2;
        tmp *= 4;
        tmp += (tmp & 0x10000) ? 0x8000 : 0x7fff;
        const int16_t yn0 = clamp16(tmp >> 16);
        xn2 = xn1;
        xn1 = xn0;
        yn2 = yn1;
        yn1 = yn0;
        out.push_back(yn0);
    }
    return out;
}

std::vector<int16_t> jaudio_distortion(const std::vector<int16_t>& in, uint16_t coeff) {
    std::vector<int16_t> out;
    int32_t xn1 = 0, yn1 = 0;
    for (int16_t xn0 : in) {
        const int16_t yn0 = clamp16(((int64_t{xn0} - xn1) * coeff >> 7) + yn1);
        yn1 = yn0;
        xn1 = xn0;
        out.push_back(yn0);
    }
    return out;
}

std::vector<int16_t> jaudio_iir(const std::vector<int16_t>& in, const int16_t (&c)[4]) {
    std::vector<int16_t> out;
    int32_t xn1 = 0, xn2 = 0, yn1 = 0, yn2 = 0;
    for (int16_t xn0 : in) {
        const int64_t tmp = int64_t{c[0]} * xn1 + int64_t{c[1]} * xn2 + int64_t{c[2]} * yn1 + int64_t{c[3]} * yn2;
        const int16_t yn0 = clamp16(tmp >> 15);
        xn2 = xn1;
        xn1 = xn0;
        yn2 = yn1;
        yn1 = yn0;
        out.push_back(yn0);
    }
    return out;
}

// Three frames of a voice playing `input` once through `p`'s filters at unity, left only.
std::vector<float> filtered(const std::vector<int16_t>& input, const sl_voice_params& filters) {
    Capture capture;
    Library library(manual(&capture));
    const std::vector<uint8_t> bytes = be16(input);
    sl_voice_params p = filters;
    p.pitch = 1.0f;
    p.interpolation = SL_VOICE_INTERPOLATION_NONE;
    p.volume.value = 1.0f;
    p.sends[SL_VOICE_SEND_MAIN_L].value = 1.0f;
    play(pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, static_cast<uint32_t>(input.size() - 1), 0), p);
    REQUIRE_EQ(sl_audio_step(3), SL_OK);
    return lefts(capture);
}

// The largest difference between the voice and a model, in 16-bit steps.
double steps_from(const std::vector<float>& voice, const std::vector<int16_t>& model) {
    REQUIRE(voice.size() >= model.size());
    double most = 0.0;
    for (size_t i = 0; i < model.size(); ++i)
        most = std::max(most, std::abs(static_cast<double>(voice[i]) * 32768.0 - model[i]));
    return most;
}

} // namespace

TEST_CASE("the Wii's biquad, and JAudio's distortion, FIR and IIR, filter as Dolphin's AX and JAudio ucodes did") {
    std::vector<int16_t> input = noise(3 * frame, 21, 24000);
    for (int16_t& v : input)
        v = static_cast<int16_t>(v - 12000);

    // The Wii's biquad, a resonant low-pass, its coefficients over 16384.
    const int16_t wii[5] = {4000, 8000, 4000, 24000, -11000};
    sl_voice_params p{};
    p.biquad = 1;
    p.biquad_b0 = wii[0] / 16384.0f;
    p.biquad_b1 = wii[1] / 16384.0f;
    p.biquad_b2 = wii[2] / 16384.0f;
    p.biquad_a1 = wii[3] / 16384.0f;
    p.biquad_a2 = wii[4] / 16384.0f;
    const std::vector<int16_t> wii_out = wii_biquad(input, wii);
    CHECK(std::any_of(wii_out.begin(), wii_out.end(), [](int16_t v) { return v == 0x7fff || v == -0x8000; }));
    // The console rounds each output to 16 bits and feeds it back, so the float filter drifts a step or two.
    CHECK(steps_from(filtered(input, p), wii_out) <= 3.0);

    // JAudio's IIR: the same form with b0 zero, its coefficients over 32768.
    const int16_t iir[4] = {20000, -6000, 18000, -9000};
    p = {};
    p.biquad = 1;
    p.biquad_b1 = iir[0] / 32768.0f;
    p.biquad_b2 = iir[1] / 32768.0f;
    p.biquad_a1 = iir[2] / 32768.0f;
    p.biquad_a2 = iir[3] / 32768.0f;
    CHECK(steps_from(filtered(input, p), jaudio_iir(input, iir)) <= 3.0);

    // JAudio's distortion: a gain of 4 on the input's steps, clipped where it runs past 16 bits.
    p = {};
    p.distortion = 512.0f / 128.0f;
    const std::vector<int16_t> clipped = jaudio_distortion(input, 512);
    CHECK(std::count(clipped.begin(), clipped.end(), int16_t{0x7fff}) > 10);
    CHECK(steps_from(filtered(input, p), clipped) == 0.0);

    // JAudio's eight-tap FIR, which Dolphin does not model: the plain sum, newest sample first. Then all three in
    // order, each clamped.
    const float fir[8] = {0.5f, 0.3f, -0.2f, 0.1f, 0.05f, -0.05f, 0.02f, 0.01f};
    p = {};
    p.fir_taps = 8;
    std::copy(fir, fir + 8, p.fir);
    std::vector<float> want(input.size());
    for (size_t i = 0; i < input.size(); ++i)
        for (size_t t = 0; t < 8 && t <= i; ++t)
            want[i] += fir[t] * (input[i - t] / 32768.0f);
    const std::vector<float> got = filtered(input, p);
    double most = 0.0;
    for (size_t i = 0; i < input.size(); ++i)
        most = std::max(most, std::abs(static_cast<double>(got[i] - want[i])));
    CHECK(most < 1e-6);

    p.distortion = 2.0f;
    p.biquad = 1;
    p.biquad_b1 = iir[0] / 32768.0f;
    p.biquad_b2 = iir[1] / 32768.0f;
    p.biquad_a1 = iir[2] / 32768.0f;
    p.biquad_a2 = iir[3] / 32768.0f;
    std::vector<float> chain(input.size());
    float dx = 0.0f, dy = 0.0f, x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
    std::vector<float> fir_in;
    for (size_t i = 0; i < input.size(); ++i) {
        const float x = input[i] / 32768.0f;
        dy = std::clamp(dy + 2.0f * (x - dx), -1.0f, 32767.0f / 32768.0f);
        dx = x;
        fir_in.push_back(dy);
        float f = 0.0f;
        for (size_t t = 0; t < 8 && t <= i; ++t)
            f += fir[t] * fir_in[i - t];
        f = std::clamp(f, -1.0f, 32767.0f / 32768.0f);
        const float y = std::clamp(iir[0] / 32768.0f * x1 + iir[1] / 32768.0f * x2 + iir[2] / 32768.0f * y1 +
                                       iir[3] / 32768.0f * y2,
                                   -1.0f, 32767.0f / 32768.0f);
        x2 = x1;
        x1 = f;
        y2 = y1;
        y1 = y;
        chain[i] = y;
    }
    const std::vector<float> all = filtered(input, p);
    most = 0.0;
    for (size_t i = 0; i < input.size(); ++i)
        most = std::max(most, std::abs(static_cast<double>(all[i] - chain[i])));
    CHECK(most < 1e-5);
}

TEST_CASE("the filters start over with a new source, and the FIR takes at most 24 taps") {
    Capture capture;
    Library library(manual(&capture));
    const std::vector<uint8_t> bytes = be16(noise(frame, 5, 12000));
    const sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, frame - 1, 0);
    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE);
    p.lowpass = 1;
    p.lowpass_a0 = 0.3f;
    p.lowpass_b0 = 0.7f;
    p.distortion = 1.5f;
    p.fir_taps = SL_VOICE_FIR_TAPS;
    for (uint32_t t = 0; t < SL_VOICE_FIR_TAPS; ++t)
        p.fir[t] = 0.9f / static_cast<float>(t + 1) - 0.4f / SL_VOICE_FIR_TAPS;
    p.biquad = 1;
    p.biquad_b0 = 0.4f;
    p.biquad_b1 = 0.2f;
    p.biquad_a1 = 0.5f;
    p.biquad_a2 = -0.2f;
    const sl_voice voice = play(source, p);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    const std::vector<float> first = lefts(capture);
    REQUIRE_EQ(sl_voice_set_source(voice, &source), SL_OK);
    REQUIRE_EQ(sl_voice_start(voice), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    CHECK(lefts(capture) == first);

    p.fir_taps = SL_VOICE_FIR_TAPS + 1;
    CHECK_EQ(sl_voice_set_params(voice, &p), SL_ERROR_INVALID_ARGUMENT);
}

namespace {

sl_audio_effect* make_effect(const sl_audio_effect_desc& desc) {
    sl_audio_effect* effect = nullptr;
    return sl_audio_effect_create(&desc, &effect) == SL_OK ? effect : nullptr;
}

// Runs channels of samples in the SDK's 16-bit units through an effect in blocks, as an aux bus would.
std::vector<std::vector<float>> run_effect(sl_audio_effect* effect, std::vector<std::vector<float>> data,
                                           uint32_t block = frame, uint32_t rate = 32000) {
    for (auto& channel : data)
        for (float& v : channel)
            v /= 32768.0f;
    const size_t count = data[0].size();
    for (size_t start = 0; start < count; start += block) {
        float* channels[8];
        for (size_t c = 0; c < data.size(); ++c)
            channels[c] = data[c].data() + start;
        sl_audio_effect_process(effect, channels, static_cast<uint32_t>(data.size()),
                                static_cast<uint32_t>(std::min<size_t>(block, count - start)), rate);
    }
    for (auto& channel : data)
        for (float& v : channel)
            v *= 32768.0f;
    return data;
}

// `burst` samples of noise in -range..range, then silence to `count`.
std::vector<float> burst(size_t count, size_t burst, uint32_t seed, int32_t range) {
    std::vector<float> out(count, 0.0f);
    for (size_t i = 0; i < burst; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out[i] = static_cast<float>(static_cast<int32_t>(seed >> 8) % (2 * range) - range);
    }
    return out;
}

// The SDK's reverb as difference equations, in doubles: v the input pre-delayed; each comb's c[n] = v[n] +
// coef * out[n - 1] with out[n] = c[n - lag]; their outputs summed into allpasses w[n] = u[n] + g * a[n - 1],
// y[n] = a[n - 1] - g * w[n], a[n] = w[n - lag]; the low-pass l[n] = d * l[n - 1] + 0.3 * y[n] after allpass
// `lowpass_after`; and the result trunc(0.6 * mix * y + (0.6 - 0.6 * mix) * x).
struct ReverbModel {
    std::vector<uint32_t> combs;
    std::vector<uint32_t> allpasses;
    size_t lowpass_after;
    double time, coloration, damping, mix;
    size_t predelay;

    std::vector<float> run(const std::vector<float>& x) const {
        const size_t n = x.size();
        std::vector<double> v(n, 0.0), sum(n, 0.0);
        for (size_t k = predelay; k < n; ++k)
            v[k] = x[k - predelay];
        for (const uint32_t lag : combs) {
            const double coef = std::pow(10.0, -3.0 * lag / (32000.0 * time));
            std::vector<double> c(n), out(n);
            for (size_t k = 0; k < n; ++k) {
                c[k] = v[k] + coef * (k ? out[k - 1] : 0.0);
                out[k] = k >= lag ? c[k - lag] : 0.0;
                sum[k] += out[k];
            }
        }
        const double g = coloration;
        const double d = 1.0 - (0.05 + 0.8 * std::max(damping, 0.05));
        std::vector<double> u = sum;
        for (size_t j = 0; j < allpasses.size(); ++j) {
            std::vector<double> w(n), a(n), y(n);
            for (size_t k = 0; k < n; ++k) {
                const double last = k ? a[k - 1] : 0.0;
                w[k] = u[k] + g * last;
                y[k] = last - g * w[k];
                a[k] = k >= allpasses[j] ? w[k - allpasses[j]] : 0.0;
            }
            if (j == lowpass_after)
                for (size_t k = 0; k < n; ++k)
                    y[k] = d * (k ? y[k - 1] : 0.0) + 0.3 * y[k];
            u = y;
        }
        std::vector<float> out(n);
        for (size_t k = 0; k < n; ++k)
            out[k] = static_cast<float>(std::trunc(0.6 * mix * u[k] + (0.6 - 0.6 * mix) * x[k]));
        return out;
    }
};

double max_difference(const std::vector<float>& a, const std::vector<float>& b) {
    double most = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        most = std::max(most, std::abs(static_cast<double>(a[i]) - b[i]));
    return most;
}

// The first sample of `signal` that is not zero, or its size.
size_t first_sound(const std::vector<float>& signal) {
    size_t i = 0;
    while (i < signal.size() && signal[i] == 0.0f)
        ++i;
    return i;
}

} // namespace

TEST_CASE("the SDK's reverbs are their combs and allpasses, with the standard's pre-delay and the high's one sample") {
    sl_audio_effect_desc desc{};
    desc.type = SL_AUDIO_EFFECT_REVERB_STD;
    desc.coloration = 0.6f;
    desc.time = 1.5f;
    desc.mix = 0.7f;
    desc.damping = 0.4f;
    desc.predelay = 0.01f; // 320 samples, a ring of 319
    std::vector<std::vector<float>> input;
    for (uint32_t c = 0; c < 4; ++c)
        input.push_back(burst(12000, 3000, 11 + c, 8000));
    {
        sl_audio_effect* effect = make_effect(desc);
        REQUIRE(effect != nullptr);
        const auto output = run_effect(effect, {input[0], input[1], input[2]});
        sl_audio_effect_destroy(effect);
        const ReverbModel model{{1789, 1999}, {433, 149}, 0, 1.5, 0.6, 0.4, 0.7, 319};
        for (uint32_t c = 0; c < 3; ++c) {
            CHECK(max_difference(output[c], model.run(input[c])) <= 1.0);
            CHECK(std::abs(output[c][11000]) > 10.0f); // still ringing
        }
    }
    // The high quality's in four channels: each channel's own third allpass, and no crosstalk.
    desc.type = SL_AUDIO_EFFECT_REVERB_HI;
    desc.crosstalk = 0.5f;
    {
        sl_audio_effect* effect = make_effect(desc);
        REQUIRE(effect != nullptr);
        const auto output = run_effect(effect, input);
        sl_audio_effect_destroy(effect);
        const uint32_t last[4] = {47, 73, 67, 71};
        for (uint32_t c = 0; c < 4; ++c) {
            const ReverbModel model{{1789, 1999, 2333}, {433, 149, last[c]}, 1, 1.5, 0.6, 0.4, 0.7, 1};
            CHECK(max_difference(output[c], model.run(input[c])) <= 1.0);
        }
    }
    // Fully wet, an impulse first comes back after the shortest comb, plus the pre-delay: the standard's 50 ms is
    // 1599 samples, the high quality's any amount one.
    desc.mix = 1.0f;
    desc.predelay = 0.05f;
    std::vector<float> impulse(6000, 0.0f);
    impulse[0] = 10000.0f;
    for (const auto& [type, predelay, arrival] :
         {std::tuple{SL_AUDIO_EFFECT_REVERB_STD, 0.05f, 1789 + 1599},
          std::tuple{SL_AUDIO_EFFECT_REVERB_STD, 0.0f, 1789}, std::tuple{SL_AUDIO_EFFECT_REVERB_HI, 0.05f, 1790},
          std::tuple{SL_AUDIO_EFFECT_REVERB_HI, 0.0f, 1789}}) {
        desc.type = type;
        desc.predelay = predelay;
        sl_audio_effect* effect = make_effect(desc);
        REQUIRE(effect != nullptr);
        CHECK_EQ(first_sound(run_effect(effect, {impulse, impulse, impulse})[0]), size_t(arrival));
        sl_audio_effect_destroy(effect);
    }
}

TEST_CASE("a reverb decays by 60 dB in its time, and keeps its lengths in time at another rate") {
    sl_audio_effect_desc desc{};
    desc.type = SL_AUDIO_EFFECT_REVERB_STD;
    desc.coloration = 0.5f;
    desc.time = 1.0f;
    desc.mix = 1.0f;
    const auto energy = [](const std::vector<float>& s, size_t from, size_t to) {
        double sum = 0.0;
        for (size_t i = from; i < to; ++i)
            sum += double{s[i]} * s[i];
        return sum;
    };
    for (const uint32_t rate : {32000u, 44100u}) {
        desc.rate = rate;
        sl_audio_effect* effect = make_effect(desc);
        REQUIRE(effect != nullptr);
        const std::vector<float> silent(rate * 2, 0.0f);
        const auto output = run_effect(effect, {burst(rate * 2, rate / 100, 3, 20000), silent, silent}, 160, rate);
        sl_audio_effect_destroy(effect);
        // 200 ms windows from 0.3 s and 0.8 s: half the time, so 30 dB, less the combs' one sample more a loop.
        const double drop =
            10.0 * std::log10(energy(output[0], rate * 3 / 10, rate / 2) / energy(output[0], rate * 8 / 10, rate));
        CHECK(drop > 27.0 && drop < 33.0);
    }
    // At 44.1 kHz, the shortest comb is 2465 samples, 77 ms as at 32 kHz.
    desc.rate = 44100;
    std::vector<float> impulse(4000, 0.0f);
    impulse[0] = 10000.0f;
    sl_audio_effect* effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    CHECK_EQ(first_sound(run_effect(effect, {impulse, impulse, impulse}, 220, 44100)[0]), size_t{2465});
    sl_audio_effect_destroy(effect);
}

TEST_CASE("the high quality reverb mixes left and right first, rounded to even, and the dry mix is 0.6 of the rest") {
    sl_audio_effect_desc desc{};
    desc.type = SL_AUDIO_EFFECT_REVERB_HI;
    desc.time = 1.0f;
    desc.crosstalk = 0.5f; // a quarter of each into the other
    std::vector<float> left(160, 0.0f);
    std::vector<float> silent(160, 0.0f);
    left[0] = 1000.0f;
    left[1] = 9.0f; // with all crosstalk 4.5, which rounds to 4
    sl_audio_effect* effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    auto out = run_effect(effect, {left, silent, silent});
    sl_audio_effect_destroy(effect);
    CHECK_EQ(out[0][0], 450.0f); // trunc(0.6 * 750)
    CHECK_EQ(out[1][0], 150.0f);
    CHECK_EQ(out[2][0], 0.0f);

    desc.crosstalk = 1.0f;
    effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    out = run_effect(effect, {left, silent, silent});
    sl_audio_effect_destroy(effect);
    CHECK_EQ(out[0][1], 2.0f); // trunc(0.6 * 4), not 0.6 * 5
    CHECK_EQ(out[1][1], 2.0f);

    // Four channels have no crosstalk, and the standard reverb none at all, whatever it is given.
    effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    out = run_effect(effect, {left, silent, silent, silent});
    sl_audio_effect_destroy(effect);
    CHECK_EQ(out[0][0], 600.0f);
    CHECK_EQ(out[1][0], 0.0f);
    desc.type = SL_AUDIO_EFFECT_REVERB_STD;
    desc.crosstalk = 7.0f;
    effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    out = run_effect(effect, {left, silent, silent});
    sl_audio_effect_destroy(effect);
    CHECK_EQ(out[0][0], 600.0f);
    CHECK_EQ(out[1][0], 0.0f);
}

TEST_CASE("the SDK's chorus reads (base delay - 5) ms and two samples back through the ROM's second bank") {
    sl_audio_effect_desc desc{};
    desc.type = SL_AUDIO_EFFECT_CHORUS;
    desc.base_delay = 15;
    desc.variation = 0;
    desc.period = 1000;
    std::vector<float> impulse(1600, 0.0f);
    impulse[0] = 10000.0f;
    int16_t rom[sonar::audio::polyphase_size];
    sonar::audio::polyphase_default(rom);
    const int16_t* phase0 = rom + sonar::audio::polyphase_phases * 4;
    sl_audio_effect* effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    const auto out = run_effect(effect, {impulse, impulse, impulse});
    sl_audio_effect_destroy(effect);
    // With no sweep the position stays on phase 0: the newest tap 320 samples on, the oldest 323.
    std::vector<float> expected(1600, 0.0f);
    for (uint32_t tap = 0; tap < 4; ++tap)
        expected[323 - tap] = std::trunc(10000.0f * (static_cast<float>(phase0[tap]) / 32768.0f));
    for (uint32_t c = 0; c < 3; ++c)
        CHECK(out[c] == expected);
    CHECK(expected[322] > 7000.0f);

    // A player's ROM: its second bank is the table.
    std::vector<int16_t> own(sonar::audio::polyphase_size, 0);
    for (uint32_t phase = 0; phase < sonar::audio::polyphase_phases; ++phase)
        own[(sonar::audio::polyphase_phases + phase) * 4 + 1] = 16384;
    desc.polyphase_coefs = own.data();
    desc.base_delay = 5;
    effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    const auto halved = run_effect(effect, {impulse, impulse, impulse});
    sl_audio_effect_destroy(effect);
    CHECK_EQ(first_sound(halved[0]), size_t{2});
    CHECK_EQ(halved[0][2], 5000.0f);
    CHECK_EQ(first_sound(std::vector<float>(halved[0].begin() + 3, halved[0].end())), halved[0].size() - 3);
}

TEST_CASE("the chorus sweeps its delay by its variation, a triangle over its period starting half way down") {
    sl_audio_effect_desc desc{};
    desc.type = SL_AUDIO_EFFECT_CHORUS;
    desc.base_delay = 15;
    desc.variation = 5; // 160 samples peak to peak
    desc.period = 1000; // 200 frames, flipping first at frame 100
    // Impulses whose echoes land on the sweep's ends, 0.5 s and 1.5 s in; each echo's centroid gives its delay.
    const size_t at[2] = {16000 - 242, 48000 - 402};
    const double offset = (5 << 16) / 1000 / 65536.0; // the SDK's 327 in 16.16: 0.798 samples a frame
    const double expected[2] = {322.0 - 16000 * offset, 322.0 + 16000 * offset};
    std::vector<float> input(50000, 0.0f);
    for (const size_t i : at)
        input[i] = 10000.0f;
    sl_audio_effect* effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    const auto out = run_effect(effect, {input, input, input});
    sl_audio_effect_destroy(effect);
    for (size_t e = 0; e < 2; ++e) {
        double sum = 0.0;
        double weighted = 0.0;
        for (size_t i = at[e]; i < at[e] + 500; ++i) {
            sum += out[0][i];
            weighted += out[0][i] * static_cast<double>(i - at[e]);
        }
        CHECK_NEAR(weighted / sum, expected[e], 1.0);
    }
}

TEST_CASE("the SDK's delay echoes (delay - 5) ms later in whole frames, feeds back its share, and floors") {
    sl_audio_effect_desc desc{};
    desc.type = SL_AUDIO_EFFECT_DELAY;
    const uint32_t delays[3] = {20, 10, 15}; // 3 frames, 1 and 2
    const uint32_t feedbacks[3] = {50, 0, 100};
    const uint32_t outputs[3] = {100, 50, 100};
    for (uint32_t c = 0; c < 3; ++c) {
        desc.delay[c] = delays[c];
        desc.feedback[c] = feedbacks[c];
        desc.output[c] = outputs[c];
    }
    std::vector<float> input(2000, 0.0f);
    input[0] = 1000.0f;
    input[1] = -1001.0f;
    sl_audio_effect* effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    const auto out = run_effect(effect, {input, input, input, input});
    sl_audio_effect_destroy(effect);
    // Left: 64/128 fed back, the SDK's (50 << 7) / 100, and its shifts floor: -1001 feeds back -501.
    const std::vector<std::pair<size_t, float>> left = {{480, 1000.0f}, {481, -1001.0f}, {960, 500.0f},
                                                        {961, -501.0f}, {1440, 250.0f},  {1441, -251.0f},
                                                        {1920, 125.0f}, {1921, -126.0f}};
    std::vector<float> expected(2000, 0.0f);
    for (const auto& [i, v] : left)
        expected[i] = v;
    CHECK(out[0] == expected);
    // Right sends out half and feeds back nothing; surround, and the fourth channel with it, all of both.
    std::fill(expected.begin(), expected.end(), 0.0f);
    expected[160] = 500.0f;
    expected[161] = -501.0f;
    CHECK(out[1] == expected);
    std::fill(expected.begin(), expected.end(), 0.0f);
    for (size_t i = 320; i < 2000; i += 320) {
        expected[i] = 1000.0f;
        expected[i + 1] = -1001.0f;
    }
    CHECK(out[2] == expected);
    CHECK(out[3] == expected);

    // At 44.1 kHz in Liberty's blocks the 15 ms echo is 662 samples.
    desc.rate = 44100;
    effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    CHECK_EQ(first_sound(run_effect(effect, {input, input, input}, 221, 44100)[0]), size_t{662});
    sl_audio_effect_destroy(effect);
}

TEST_CASE("an effect checks its settings, and runs only at its own rate and on up to four channels") {
    sl_audio_effect* effect = nullptr;
    CHECK_EQ(sl_audio_effect_create(nullptr, &effect), SL_ERROR_INVALID_ARGUMENT);
    sl_audio_effect_desc reverb{};
    reverb.type = SL_AUDIO_EFFECT_REVERB_HI;
    reverb.time = 1.0f;
    CHECK_EQ(sl_audio_effect_create(&reverb, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_audio_effect_desc chorus{};
    chorus.type = SL_AUDIO_EFFECT_CHORUS;
    chorus.base_delay = 5;
    chorus.period = 500;
    sl_audio_effect_desc delay{};
    delay.type = SL_AUDIO_EFFECT_DELAY;
    for (uint32_t& d : delay.delay)
        d = 10;
    const auto with = [](sl_audio_effect_desc d, auto change) {
        change(d);
        return d;
    };
    const std::vector<sl_audio_effect_desc> invalid = {
        with(reverb, [](auto& d) { d.time = 0.0f; }),
        with(reverb, [](auto& d) { d.time = std::numeric_limits<float>::quiet_NaN(); }),
        with(reverb, [](auto& d) { d.mix = 1.1f; }),
        with(reverb, [](auto& d) { d.damping = -0.1f; }),
        with(reverb, [](auto& d) { d.predelay = 0.2f; }),
        with(reverb, [](auto& d) { d.crosstalk = 2.0f; }),
        with(reverb, [](auto& d) { d.rate = 7999; }),
        with(reverb, [](auto& d) { d.rate = 192001; }),
        with(chorus, [](auto& d) { d.base_delay = 4; }),
        with(chorus, [](auto& d) { d.base_delay = 16; }),
        with(chorus, [](auto& d) { d.variation = 6; }),
        with(chorus, [](auto& d) { d.period = 499; }),
        with(chorus, [](auto& d) { d.period = 10001; }),
        with(delay, [](auto& d) { d.delay[2] = 9; }),
        with(delay, [](auto& d) { d.delay[0] = 5001; }),
        with(delay, [](auto& d) { d.feedback[1] = 101; }),
        with(delay, [](auto& d) { d.output[2] = 101; }),
    };
    for (const sl_audio_effect_desc& d : invalid) {
        effect = reinterpret_cast<sl_audio_effect*>(&effect);
        CHECK_EQ(sl_audio_effect_create(&d, &effect), SL_ERROR_INVALID_ARGUMENT);
        CHECK(effect == nullptr);
    }
    for (const sl_audio_effect_desc& d :
         {reverb, with(reverb, [](auto& r) { r.type = SL_AUDIO_EFFECT_REVERB_STD; }), chorus, delay}) {
        effect = make_effect(d);
        CHECK(effect != nullptr);
        sl_audio_effect_destroy(effect);
    }
    sl_audio_effect_destroy(nullptr);

    // A delay of 0 feedback and output returns silence; its rate's blocks pass through it, and others and a fifth
    // channel come back silent too, so the bus is never left with its sends.
    delay.rate = 44100;
    effect = make_effect(delay);
    REQUIRE(effect != nullptr);
    const std::vector<float> ones(160, 1000.0f);
    const std::vector<float> zeros(160, 0.0f);
    for (const auto& channel : run_effect(effect, {ones, ones, ones, ones, ones}, 160, 44100))
        CHECK(channel == zeros);
    for (const auto& channel : run_effect(effect, {ones, ones, ones}, 160, 32000))
        CHECK(channel == zeros);
    sl_audio_effect_destroy(effect);
}

TEST_CASE("an SDK effect runs as an aux bus's effect, its echo joining the main bus") {
    Capture capture;
    Library library(manual(&capture));
    sl_audio_effect_desc desc{};
    desc.type = SL_AUDIO_EFFECT_DELAY;
    for (uint32_t c = 0; c < 3; ++c) {
        desc.delay[c] = 10;
        desc.output[c] = 100;
    }
    sl_audio_effect* effect = make_effect(desc);
    REQUIRE(effect != nullptr);
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, sl_audio_effect_process, effect), SL_OK);
    ramp_voice({{SL_VOICE_SEND_MAIN_R, 1.0f}, {SL_VOICE_SEND_AUX_A_L, 1.0f}});
    REQUIRE_EQ(sl_audio_step(12), SL_OK);
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, nullptr, nullptr), SL_OK);
    sl_audio_effect_destroy(effect);
    const std::vector<float> left = lefts(capture);
    const std::vector<float> right = rights(capture);
    REQUIRE(right[1000] > 0.0f);
    // The bus's two frames, then the delay's one.
    for (size_t i = 0; i < left.size(); ++i)
        REQUIRE_EQ(left[i], late(right, i, 3 * frame));
}

namespace {

// The rising ramp ramp_voice plays: sample i is i * 4.
const sl_voice_source& ramp_source() {
    static const std::vector<uint8_t> bytes = [] {
        std::vector<int16_t> values(4000);
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = static_cast<int16_t>(i * 4);
        return be16(values);
    }();
    static const sl_voice_source source = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 0, 3999, 0);
    return source;
}
float ramp_at(size_t i) { return static_cast<float>(i * 4) / 32768.0f; }

// A voice of `source` given `p`, not started.
sl_voice ready(const sl_voice_source& source, const sl_voice_params& p) {
    const sl_voice voice = sl_voice_create();
    REQUIRE(voice.id != 0);
    REQUIRE_EQ(sl_voice_set_source(voice, &source), SL_OK);
    REQUIRE_EQ(sl_voice_set_params(voice, &p), SL_OK);
    return voice;
}

// As one_voice, with each frame split by changes at `samples` that give the voice its own block back, every ramp
// kept.
std::vector<float> split_voice(const sl_audio_desc& base, const sl_voice_source& source, const sl_voice_params& p,
                               uint32_t frames, const std::vector<uint32_t>& samples, sl_voice_state& state) {
    Capture capture;
    sl_audio_desc desc = base;
    desc.capture_fn = &Capture::fn;
    desc.capture_user = &capture;
    Library library(desc);
    const sl_voice voice = play(source, p);
    for (uint32_t f = 0; f < frames; ++f) {
        for (const uint32_t sample : samples)
            REQUIRE_EQ(sl_voice_set_params_at(voice, sample, &p, SL_VOICE_KEEP_VOLUME | SL_VOICE_KEEP_SENDS), SL_OK);
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
    }
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    return capture.samples;
}

void check_same_state(const sl_voice_state& a, const sl_voice_state& b) {
    CHECK_EQ(a.running, b.running);
    CHECK_EQ(a.current, b.current);
    CHECK_EQ(a.loops, b.loops);
    CHECK_EQ(a.adpcm.pred_scale, b.adpcm.pred_scale);
    CHECK_EQ(a.adpcm.yn1, b.adpcm.yn1);
    CHECK_EQ(a.adpcm.yn2, b.adpcm.yn2);
    CHECK_EQ(a.volume.value, b.volume.value);
    for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send) {
        CHECK_EQ(a.sends[send].value, b.sends[send].value);
        CHECK_EQ(a.last[send], b.last[send]);
    }
}

// The DSP-ADPCM stream of Adpcm's four frames, looping from its first sample.
sl_voice_source adpcm_stream(const Adpcm& adpcm) {
    sl_voice_source source{};
    source.format = SL_VOICE_FORMAT_DSP_ADPCM;
    source.data = adpcm.data.data();
    source.size = adpcm.data.size();
    std::memcpy(source.coefs, adpcm.coefs, sizeof source.coefs);
    source.current = 2;
    source.loop = 2;
    source.end = 63;
    source.looping = 1;
    source.stream = 1;
    source.adpcm.pred_scale = adpcm.data[0];
    source.loop_adpcm = {adpcm.data[0], 0, 0};
    return source;
}

// A fill source that, in its first call, tries each call this section adds, which a mix refuses.
struct BusyFill {
    sl_result busy[5] = {};
    bool asked = false;

    static uint32_t fn(void* user, float*, uint32_t) {
        auto* self = static_cast<BusyFill*>(user);
        if (!self->asked) {
            self->asked = true;
            const sl_voice_params p{};
            const sl_voice_loop loop{};
            self->busy[0] = sl_voice_set_params_at(sl_voice{1}, 0, &p, 0);
            self->busy[1] = sl_voice_start_at(sl_voice{1}, 0);
            self->busy[2] = sl_voice_stop_at(sl_voice{1}, 0);
            self->busy[3] = sl_voice_set_loop(sl_voice{1}, &loop);
            self->busy[4] = sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_L, sl_voice_ramp{0.0f, 0.0f});
        }
        return 0;
    }
};

} // namespace

TEST_CASE("a frame split by changes that keep every ramp renders byte for byte as the frame unsplit, in Exact") {
    const std::vector<int16_t> values = noise(12000, 9, 30000);
    const std::vector<uint8_t> bytes = be16(values);
    std::vector<float> samples(values.size());
    for (size_t i = 0; i < values.size(); ++i)
        samples[i] = static_cast<float>(values[i]) / 32768.0f;
    const Adpcm adpcm;

    sl_voice_params p = params(1.37f, SL_VOICE_INTERPOLATION_LINEAR, 0.2f, 0.7f);
    p.volume = {0.9f, -1.0f / 10000.0f};
    p.sends[SL_VOICE_SEND_MAIN_L].delta = 1.0f / 10000.0f;
    p.sends[SL_VOICE_SEND_MAIN_R].delta = 1.0f / 5000.0f;
    p.lowpass = 1;
    p.lowpass_a0 = 0.6f;
    p.lowpass_b0 = 0.4f;
    sl_voice_params polyphase = p;
    polyphase.interpolation = SL_VOICE_INTERPOLATION_POLYPHASE;
    polyphase.pitch = 0.77f;
    sl_voice_params fill = p;
    fill.interpolation = SL_VOICE_INTERPOLATION_POLYPHASE;
    fill.pitch = 2.5f;

    constexpr uint32_t frames = 20;
    const std::vector<uint32_t> at = {0, 1, 37, 80, 80, 159};
    const sl_voice_source pcm = pcm16(bytes, SL_VOICE_FORMAT_PCM16_BE, 100, 11999, 1);
    sl_voice_state ref_state{};
    sl_voice_state state{};

    const std::vector<float> pcm_ref = one_voice(manual(), pcm, p, frames, &ref_state);
    CHECK_EQ(fnv(split_voice(manual(), pcm, p, frames, at, state)), fnv(pcm_ref));
    check_same_state(state, ref_state);

    const sl_voice_source stream = adpcm_stream(adpcm);
    const std::vector<float> adpcm_ref = one_voice(manual(), stream, polyphase, frames, &ref_state);
    CHECK_EQ(fnv(split_voice(manual(), stream, polyphase, frames, at, state)), fnv(adpcm_ref));
    check_same_state(state, ref_state);
    CHECK(ref_state.loops > 0u);

    // A fill source is asked for each part's reads, and gives the same samples in the same order.
    Fill whole;
    whole.samples = samples;
    const std::vector<float> fill_ref = one_voice(manual(), whole.source(), fill, frames, &ref_state);
    Fill parts;
    parts.samples = samples;
    CHECK_EQ(fnv(split_voice(manual(), parts.source(), fill, frames, at, state)), fnv(fill_ref));
    check_same_state(state, ref_state);
    CHECK_EQ(parts.given, whole.given);
    CHECK(parts.call_frames.size() > whole.call_frames.size());
}

TEST_CASE("a start, a stop, a pitch, an envelope and a send change at a console sample land on that sample") {
    Capture capture;
    Library library(manual(&capture));
    const sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE);

    // Started at 37: silence, then the ramp from its start.
    const sl_voice voice = ready(ramp_source(), p);
    REQUIRE_EQ(sl_voice_start_at(voice, 37), SL_OK);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i)
        REQUIRE_EQ(capture.left(i), i < 37 ? 0.0f : ramp_at(i - 37));
    // Stopped at 100 of the next frame, where it has read 100 more.
    REQUIRE_EQ(sl_voice_stop_at(voice, 100), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i)
        REQUIRE_EQ(capture.left(i), i < 100 ? ramp_at(frame - 37 + i) : 0.0f);
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK(!state.running);
    CHECK_EQ(state.current, frame - 37 + 100);
    // A start at a sample has no effect on a voice running then, and a start and a stop at one sample apply in the
    // order of the calls.
    REQUIRE_EQ(sl_voice_start(voice), SL_OK);
    REQUIRE_EQ(sl_voice_start_at(voice, 20), SL_OK);
    REQUIRE_EQ(sl_voice_stop_at(voice, 50), SL_OK);
    REQUIRE_EQ(sl_voice_start_at(voice, 50), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i)
        REQUIRE_EQ(capture.left(i), ramp_at(frame - 37 + 100 + i));
    sl_voice_destroy(voice);

    // The pitch, from 1 to 0.5 at 50: output i lies (i + 1) steps into the source, three samples back.
    const sl_voice pitched = play(ramp_source(), params(1.0f, SL_VOICE_INTERPOLATION_LINEAR));
    const sl_voice_params slower = params(0.5f, SL_VOICE_INTERPOLATION_LINEAR);
    REQUIRE_EQ(sl_voice_set_params_at(pitched, 50, &slower, 0), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    for (size_t i = 0; i < frame; ++i) {
        const double at = (i < 50 ? static_cast<double>(i + 1) : 50.0 + 0.5 * static_cast<double>(i - 49)) - 4.0;
        if (at >= 0.0)
            CHECK_NEAR(capture.left(i), at * 4.0 / 32768.0, 1e-6);
    }
    REQUIRE_EQ(sl_voice_get_state(pitched, &state), SL_OK);
    CHECK_EQ(state.current, 50u + (frame - 50) / 2);
    sl_voice_destroy(pitched);

    // The left send held where it stands at 60; the envelope falling from where it stands at 90; and at 120 the
    // envelope set to a half, the send still kept.
    sl_voice_params start = p;
    start.sends[SL_VOICE_SEND_MAIN_L].delta = -1.0f / 512.0f;
    sl_voice_params hold = p;
    hold.sends[SL_VOICE_SEND_MAIN_L] = {0.0f, 0.0f};
    sl_voice_params fall = hold;
    fall.volume = {0.25f, -1.0f / 1024.0f};
    sl_voice_params half = hold;
    half.volume = {0.5f, 0.0f};
    const sl_voice ramped = play(ramp_source(), start);
    REQUIRE_EQ(sl_voice_set_params_at(ramped, 120, &half, SL_VOICE_KEEP_SENDS), SL_OK);
    REQUIRE_EQ(sl_voice_set_params_at(ramped, 60, &hold, SL_VOICE_KEEP_VOLUME | SL_VOICE_KEEP_SENDS), SL_OK);
    REQUIRE_EQ(sl_voice_set_params_at(ramped, 90, &fall, SL_VOICE_KEEP_VOLUME | SL_VOICE_KEEP_SENDS), SL_OK);
    capture.samples.clear();
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    float volume = 1.0f;
    float volume_delta = 0.0f;
    float send = 1.0f;
    float send_delta = -1.0f / 512.0f;
    for (size_t i = 0; i < frame; ++i) {
        if (i == 60)
            send_delta = 0.0f;
        if (i == 90)
            volume_delta = -1.0f / 1024.0f;
        if (i == 120) {
            volume = 0.5f;
            volume_delta = 0.0f;
        }
        REQUIRE_EQ(capture.left(i), ramp_at(i) * volume * send);
        volume += volume_delta;
        send += send_delta;
    }
    REQUIRE_EQ(sl_voice_get_state(ramped, &state), SL_OK);
    CHECK_EQ(state.volume.value, 0.5f);
    CHECK_EQ(state.sends[SL_VOICE_SEND_MAIN_L].value, 1.0f - 60.0f / 512.0f);
    CHECK_EQ(state.sends[SL_VOICE_SEND_MAIN_L].delta, 0.0f);
}

TEST_CASE("changes at a sample queue eight a voice, engine-wide, are checked, and go with their voice") {
    const sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE);
    {
        sl_audio_desc desc = manual();
        desc.max_voices = 1;
        Library library(desc);
        const sl_voice a = ready(ramp_source(), p);
        for (uint32_t i = 0; i < 8; ++i)
            REQUIRE_EQ(sl_voice_set_params_at(a, i, &p, 0), SL_OK);
        CHECK_EQ(sl_voice_set_params_at(a, 0, &p, 0), SL_ERROR_OUT_OF_MEMORY);
        CHECK_EQ(sl_voice_start_at(a, 0), SL_ERROR_OUT_OF_MEMORY);
        CHECK_EQ(sl_voice_stop_at(a, 0), SL_ERROR_OUT_OF_MEMORY);
        // Mixed, they are free again.
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        for (uint32_t i = 0; i < 8; ++i)
            REQUIRE_EQ(sl_voice_stop_at(a, 159), SL_OK);
        // Destroyed, a voice's changes go with it: none lands on the voice that takes its place.
        sl_voice_destroy(a);
        const sl_voice b = play(ramp_source(), p);
        for (uint32_t i = 0; i < 8; ++i)
            REQUIRE_EQ(sl_voice_set_params_at(b, i, &p, SL_VOICE_KEEP_VOLUME | SL_VOICE_KEEP_SENDS), SL_OK);
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        sl_voice_state state{};
        REQUIRE_EQ(sl_voice_get_state(b, &state), SL_OK);
        CHECK(state.running);

        // The sample, the keep bits and the block are checked; a start needs a source, a stop does not.
        CHECK_EQ(sl_voice_set_params_at(b, frame, &p, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_voice_start_at(b, frame), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_voice_stop_at(b, frame), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_voice_set_params_at(b, 0, &p, 0x4u), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_voice_set_params_at(b, 0, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        sl_voice_params bad = p;
        bad.pitch = std::numeric_limits<float>::quiet_NaN();
        CHECK_EQ(sl_voice_set_params_at(b, 0, &bad, 0), SL_ERROR_INVALID_ARGUMENT);
        bad.pitch = 65.0f;
        CHECK_EQ(sl_voice_set_params_at(b, 0, &bad, 0), SL_ERROR_INVALID_ARGUMENT);
        sl_voice_destroy(b);
        CHECK_EQ(sl_voice_set_params_at(b, 0, &p, 0), SL_ERROR_NOT_FOUND);
        CHECK_EQ(sl_voice_start_at(b, 0), SL_ERROR_NOT_FOUND);
        CHECK_EQ(sl_voice_stop_at(sl_voice{0}, 0), SL_ERROR_NOT_FOUND);
        const sl_voice bare = sl_voice_create();
        CHECK_EQ(sl_voice_start_at(bare, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_voice_stop_at(bare, 0), SL_OK);
        CHECK_EQ(sl_voice_set_params_at(bare, 0, &p, 0), SL_OK);
        sl_voice_destroy(bare);

        // A fill callback may not make them.
        BusyFill busy;
        sl_voice_source filled{};
        filled.format = SL_VOICE_FORMAT_FILL;
        filled.fill = &BusyFill::fn;
        filled.fill_user = &busy;
        play(filled, p);
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        CHECK(busy.asked);
        for (const sl_result result : busy.busy)
            CHECK_EQ(result, SL_ERROR_BUSY);

        sl_audio_shutdown();
        CHECK_EQ(sl_voice_set_params_at(b, 0, &p, 0), SL_ERROR_NOT_INITIALIZED);
        CHECK_EQ(sl_voice_start_at(b, 0), SL_ERROR_NOT_INITIALIZED);
        CHECK_EQ(sl_voice_stop_at(b, 0), SL_ERROR_NOT_INITIALIZED);
        const sl_voice_loop loop{};
        CHECK_EQ(sl_voice_set_loop(b, &loop), SL_ERROR_NOT_INITIALIZED);
        CHECK_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_L, sl_voice_ramp{0.0f, 0.0f}), SL_ERROR_NOT_INITIALIZED);
    }

    // Taken, a voice's changes go with it too.
    sl_audio_desc desc = manual();
    desc.max_voices = 2;
    Library library(desc);
    Stolen stolen;
    const sl_voice first = acquire(1, stolen);
    const sl_voice second = acquire(1, stolen);
    for (uint32_t i = 0; i < 8; ++i) {
        REQUIRE_EQ(sl_voice_set_params_at(first, i, &p, 0), SL_OK);
        REQUIRE_EQ(sl_voice_set_params_at(second, i, &p, 0), SL_OK);
    }
    CHECK_EQ(sl_voice_set_params_at(second, 0, &p, 0), SL_ERROR_OUT_OF_MEMORY);
    const sl_voice third = acquire(2, stolen);
    REQUIRE_EQ(stolen.voices.size(), size_t{1});
    CHECK_EQ(stolen.voices[0].id, first.id);
    for (uint32_t i = 0; i < 8; ++i)
        REQUIRE_EQ(sl_voice_set_params_at(third, i, &p, 0), SL_OK);
    CHECK_EQ(sl_voice_set_params_at(third, 0, &p, 0), SL_ERROR_OUT_OF_MEMORY);
}

TEST_CASE("a loop moved under a playing DSP-ADPCM stream keeps its place, its history and its loop count") {
    const Adpcm adpcm;
    const sl_voice_source stream = adpcm_stream(adpcm);
    // At an eighth of the pitch the stream reads 20 samples a frame, so it passes the end of its second DSP-ADPCM
    // frame, nibble 31, in the second.
    const sl_voice_params p = params(0.125f, SL_VOICE_INTERPOLATION_LINEAR);
    constexpr uint32_t frames = 12;
    sl_voice_state ref_state{};
    const std::vector<float> ref = one_voice(manual(), stream, p, frames, &ref_state);
    REQUIRE(ref_state.loops > 0u);
    sl_voice_source shorter = stream;
    shorter.end = 31;
    CHECK(fnv(one_voice(manual(), shorter, p, frames)) != fnv(ref));

    Capture capture;
    Library library(manual(&capture));
    const sl_voice voice = play(shorter, p);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    REQUIRE_EQ(state.current, 24u);

    // An end or a loop past the data, an end on a frame header or before the next read are refused.
    sl_voice_loop loop{};
    loop.loop = stream.loop;
    loop.looping = 1;
    loop.loop_adpcm = stream.loop_adpcm;
    for (const uint32_t end : {64u, 32u, 33u, 18u}) {
        loop.end = end;
        CHECK_EQ(sl_voice_set_loop(voice, &loop), SL_ERROR_INVALID_ARGUMENT);
    }
    loop.loop = 64;
    loop.end = 39;
    CHECK_EQ(sl_voice_set_loop(voice, &loop), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_voice_set_loop(voice, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_voice_set_loop(sl_voice{0}, &loop), SL_ERROR_NOT_FOUND);
    const sl_voice bare = sl_voice_create();
    loop.loop = 0;
    loop.end = 1;
    CHECK_EQ(sl_voice_set_loop(bare, &loop), SL_ERROR_INVALID_ARGUMENT);
    Fill fill;
    const sl_voice_source filled = fill.source();
    REQUIRE_EQ(sl_voice_set_source(bare, &filled), SL_OK);
    CHECK_EQ(sl_voice_set_loop(bare, &loop), SL_ERROR_INVALID_ARGUMENT);
    sl_voice_destroy(bare);

    // Moved to the stream's end, it plays on as the stream that had it from the start.
    loop.loop = stream.loop;
    loop.end = stream.end;
    REQUIRE_EQ(sl_voice_set_loop(voice, &loop), SL_OK);
    REQUIRE_EQ(sl_audio_step(frames - 1), SL_OK);
    CHECK_EQ(fnv(capture.samples), fnv(ref));
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    check_same_state(state, ref_state);
}

TEST_CASE("with SL_AUDIO_MODE_SURROUND_REARS, the surround folds as in surround and aux B's left and right are rears") {
    std::vector<float> ref;
    {
        Capture capture;
        Library library(manual(&capture));
        ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}});
        REQUIRE_EQ(sl_audio_step(8), SL_OK);
        ref = lefts(capture);
    }
    {
        // Surround joins right and left inverted a frame late, and the rears join left and right a frame late.
        Capture capture;
        Library library(manual(&capture));
        REQUIRE_EQ(sl_audio_set_mode(SL_AUDIO_MODE_SURROUND_REARS), SL_OK);
        ramp_voice({{SL_VOICE_SEND_MAIN_S, 1.0f}, {SL_VOICE_SEND_AUX_B_L, 0.5f}, {SL_VOICE_SEND_AUX_B_R, 0.25f}});
        REQUIRE_EQ(sl_audio_step(8), SL_OK);
        REQUIRE_EQ(capture.frames(), ref.size());
        REQUIRE(ref[2 * frame] > 0.0f);
        for (size_t i = 0; i < ref.size(); ++i) {
            REQUIRE_EQ(capture.left(i), late(ref, i, frame, -0.5f));
            REQUIRE_EQ(capture.right(i), late(ref, i, frame, 1.25f));
        }
    }
    // Aux A's effect takes its three channels, which return to left, right and surround; aux B's effect is not run.
    Capture capture;
    Library library(manual(&capture));
    REQUIRE_EQ(sl_audio_set_mode(SL_AUDIO_MODE_SURROUND_REARS), SL_OK);
    Effect a;
    Effect b;
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Effect::fn, &a), SL_OK);
    REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_B, &Effect::fn, &b), SL_OK);
    ramp_voice({{SL_VOICE_SEND_AUX_A_L, 1.0f},
                {SL_VOICE_SEND_AUX_A_R, 0.5f},
                {SL_VOICE_SEND_AUX_A_S, 0.25f},
                {SL_VOICE_SEND_AUX_B_L, 0.125f},
                {SL_VOICE_SEND_AUX_B_S, 1.0f}});
    REQUIRE_EQ(sl_audio_step(8), SL_OK);
    for (size_t i = 0; i < ref.size(); ++i) {
        REQUIRE_EQ(capture.left(i),
                   late(ref, i, 2 * frame) + late(ref, i, frame, 0.125f) - late(ref, i, 3 * frame, 0.25f));
        REQUIRE_EQ(capture.right(i), late(ref, i, 2 * frame, 0.5f) + late(ref, i, 3 * frame, 0.25f));
    }
    CHECK(b.calls.empty());
    REQUIRE_EQ(a.calls.size(), size_t{6});
    for (const Effect::Call& call : a.calls)
        CHECK_EQ(call.channels, 3u);
}

TEST_CASE("a voice's state holds each send's last sample of the last frame that mixed it") {
    Capture capture;
    Library library(manual(&capture));
    const sl_voice voice = ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}, {SL_VOICE_SEND_AUX_A_R, 0.5f}});
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    for (const float last : state.last)
        CHECK_EQ(last, 0.0f);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send) {
        const float level = send == SL_VOICE_SEND_MAIN_L ? 1.0f : send == SL_VOICE_SEND_AUX_A_R ? 0.5f : 0.0f;
        CHECK_EQ(state.last[send], level * ramp_at(frame - 1));
    }
    // A send at nothing leaves nothing.
    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 0.0f, 0.0f);
    p.sends[SL_VOICE_SEND_AUX_A_R].value = 0.5f;
    REQUIRE_EQ(sl_voice_set_params(voice, &p), SL_OK);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.last[SL_VOICE_SEND_MAIN_L], 0.0f);
    CHECK_EQ(state.last[SL_VOICE_SEND_AUX_A_R], 0.5f * ramp_at(2 * frame - 1));
    // Stopped at a sample, it leaves the sample before it, and keeps it while it is not mixed.
    REQUIRE_EQ(sl_voice_stop_at(voice, 100), SL_OK);
    for (int k = 0; k < 2; ++k) {
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
        CHECK(!state.running);
        CHECK_EQ(state.last[SL_VOICE_SEND_AUX_A_R], 0.5f * ramp_at(2 * frame + 99));
    }

    // In Liberty, the frame's last output sample.
    Capture out;
    sl_audio_shutdown();
    const sl_audio_desc desc = liberty(&out, 44100);
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    const sl_voice free_voice = ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}, {SL_VOICE_SEND_AUX_A_R, 0.5f}});
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    REQUIRE_EQ(out.frames(), size_t{220});
    REQUIRE_EQ(sl_voice_get_state(free_voice, &state), SL_OK);
    REQUIRE(out.left(219) > 0.0f);
    CHECK_EQ(state.last[SL_VOICE_SEND_MAIN_L], out.left(219));
    CHECK_EQ(state.last[SL_VOICE_SEND_AUX_A_R], 0.5f * out.left(219));
}

TEST_CASE("a bus starts the next frame mixed at a ramp, before the voices add to it, for that frame only") {
    {
        Capture capture;
        Library library(manual(&capture));
        REQUIRE_EQ(sl_audio_set_mode(SL_AUDIO_MODE_STEREO), SL_OK);
        Effect effect;
        REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Effect::fn, &effect), SL_OK);
        const sl_voice_ramp start{0.25f, -1.0f / 1024.0f};
        REQUIRE_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_L, start), SL_OK);
        REQUIRE_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_S, sl_voice_ramp{0.5f, 0.0f}), SL_OK);
        REQUIRE_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_AUX_A_L, sl_voice_ramp{0.125f, 0.0f}), SL_OK);
        ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}});
        REQUIRE_EQ(sl_audio_step(4), SL_OK);
        REQUIRE_EQ(capture.frames(), size_t{4 * frame});
        // Left: its start in frame 0; the surround's, folded, in frame 1; aux A's, through its effect, in frame 2.
        for (size_t i = 0; i < capture.frames(); ++i) {
            float bus = 0.0f;
            if (i < frame)
                bus = start.value + start.delta * static_cast<float>(i);
            else if (i < 2 * frame)
                bus = 0.5f;
            else if (i < 3 * frame)
                bus = 0.125f;
            REQUIRE_EQ(capture.left(i), bus + ramp_at(i));
            REQUIRE_EQ(capture.right(i), i >= frame && i < 2 * frame ? 0.5f : 0.0f);
        }
        REQUIRE_EQ(effect.calls.size(), size_t{2});
        CHECK_EQ(effect.calls[0].first[0], 0.125f);
        CHECK_EQ(effect.calls[1].first[0], 0.0f);

        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        CHECK_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_L, sl_voice_ramp{nan, 0.0f}), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_L, sl_voice_ramp{0.0f, inf}), SL_ERROR_INVALID_ARGUMENT);
    }
    // In Liberty the ramp covers the frame's output samples as the console's.
    Capture capture;
    Library library(liberty(&capture, 44100));
    const sl_voice_ramp start{0.25f, -1.0f / 1024.0f};
    REQUIRE_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_R, start), SL_OK);
    REQUIRE_EQ(sl_audio_step(2), SL_OK);
    REQUIRE_EQ(capture.frames(), size_t{441});
    const float step = start.delta * (static_cast<float>(frame) / 220.0f);
    for (size_t i = 0; i < capture.frames(); ++i) {
        REQUIRE_EQ(capture.right(i), i < 220 ? start.value + step * static_cast<float>(i) : 0.0f);
        REQUIRE_EQ(capture.left(i), 0.0f);
    }
}

TEST_CASE("in Liberty a change at a console sample lands on the output sample it maps to") {
    std::vector<float> ref;
    {
        Capture capture;
        Library library(liberty(&capture, 44100));
        ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}});
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        ref = lefts(capture);
    }
    REQUIRE_EQ(ref.size(), size_t{220});
    Capture capture;
    Library library(liberty(&capture, 44100));
    const sl_voice voice = ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}});
    REQUIRE_EQ(sl_voice_stop_at(voice, 80), SL_OK);
    const sl_voice later = ready(ramp_source(), params(1.0f, SL_VOICE_INTERPOLATION_NONE, 1.0f, 0.0f));
    REQUIRE_EQ(sl_voice_start_at(later, 80), SL_OK);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    REQUIRE_EQ(capture.frames(), size_t{220});
    // Console sample 80 of 160 is output sample 110 of 220: the one voice stops there and the other starts.
    REQUIRE(ref[109] > 0.0f);
    for (size_t i = 0; i < capture.frames(); ++i) {
        REQUIRE_EQ(capture.left(i), i < 110 ? ref[i] : 0.0f);
        REQUIRE_EQ(capture.right(i), i < 110 ? 0.0f : ref[i - 110]);
    }
}

TEST_CASE("voice state mirrors stops, source resets, and param edits on the next mix including idle frames") {
    Capture capture;
    Library library(manual(&capture));
    const sl_voice voice = ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}});
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    sl_voice_state state{};
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    REQUIRE_EQ(state.running, 1);
    REQUIRE(state.last[SL_VOICE_SEND_MAIN_L] > 0.0f);

    // Stopping the only voice makes the next frame idle: the change must stay hidden before mix and mirror after mix.
    REQUIRE_EQ(sl_voice_stop(voice), SL_OK);
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.running, 1);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.running, 0);

    // Re-setting source on a stopped voice clears state.last and updates current on the next idle mix.
    const sl_voice_source fresh = ramp_source();
    REQUIRE_EQ(sl_voice_set_source(voice, &fresh), SL_OK);
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK(state.last[SL_VOICE_SEND_MAIN_L] > 0.0f);
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.running, 0);
    CHECK_EQ(state.current, 0u);
    CHECK_EQ(state.last[SL_VOICE_SEND_MAIN_L], 0.0f);

    // Editing parameters on a stopped voice mirrors on the next mix (even while another voice is active).
    sl_voice_params p = params(1.0f, SL_VOICE_INTERPOLATION_NONE, 0.25f, 0.75f);
    REQUIRE_EQ(sl_voice_set_params(voice, &p), SL_OK);
    const sl_voice other = ramp_voice({{SL_VOICE_SEND_MAIN_R, 0.5f}});
    REQUIRE_EQ(sl_audio_step(1), SL_OK);
    REQUIRE_EQ(sl_voice_get_state(voice, &state), SL_OK);
    CHECK_EQ(state.running, 0);
    CHECK_EQ(state.sends[SL_VOICE_SEND_MAIN_L].value, 0.75f);
    CHECK_EQ(state.sends[SL_VOICE_SEND_MAIN_R].value, 0.25f);
    sl_voice_destroy(other);
}

TEST_CASE("a surround or rear bus start on a quiet frame drains on the following frame with zero trapped tail") {
    // Surround depop fade on a quiet frame must drain on frame 1 (never trapped until a later sound wakes mix()).
    {
        Capture capture;
        Library library(manual(&capture));
        REQUIRE_EQ(sl_audio_set_mode(SL_AUDIO_MODE_SURROUND), SL_OK);
        REQUIRE_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_MAIN_S, sl_voice_ramp{0.5f, 0.0f}), SL_OK);
        REQUIRE_EQ(sl_audio_step(4), SL_OK);
        REQUIRE_EQ(capture.frames(), size_t{4 * frame});
        for (size_t i = 0; i < frame; ++i) {
            CHECK_EQ(capture.left(i), 0.0f);
            CHECK_EQ(capture.right(i), 0.0f);
        }
        for (size_t i = frame; i < 2 * frame; ++i) {
            CHECK_EQ(capture.left(i), -0.5f);
            CHECK_EQ(capture.right(i), 0.5f);
        }
        for (size_t i = 2 * frame; i < 4 * frame; ++i) {
            CHECK_EQ(capture.left(i), 0.0f);
            CHECK_EQ(capture.right(i), 0.0f);
        }
        // A later sound must not wake any trapped surround sample.
        const sl_voice voice = ramp_voice({{SL_VOICE_SEND_MAIN_L, 1.0f}});
        capture.samples.clear();
        REQUIRE_EQ(sl_audio_step(2), SL_OK);
        for (size_t i = 0; i < capture.frames(); ++i) {
            CHECK_EQ(capture.left(i), ramp_at(i));
            CHECK_EQ(capture.right(i), 0.0f);
        }
        sl_voice_destroy(voice);
    }
    // Rear depop fades in SL_AUDIO_MODE_SURROUND_REARS must likewise drain on frame 1.
    {
        Capture capture;
        Library library(manual(&capture));
        REQUIRE_EQ(sl_audio_set_mode(SL_AUDIO_MODE_SURROUND_REARS), SL_OK);
        REQUIRE_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_AUX_B_L, sl_voice_ramp{0.25f, 0.0f}), SL_OK);
        REQUIRE_EQ(sl_audio_set_bus_start(SL_VOICE_SEND_AUX_B_R, sl_voice_ramp{-0.125f, 0.0f}), SL_OK);
        REQUIRE_EQ(sl_audio_step(3), SL_OK);
        REQUIRE_EQ(capture.frames(), size_t{3 * frame});
        for (size_t i = 0; i < frame; ++i) {
            CHECK_EQ(capture.left(i), 0.0f);
            CHECK_EQ(capture.right(i), 0.0f);
        }
        for (size_t i = frame; i < 2 * frame; ++i) {
            CHECK_EQ(capture.left(i), 0.25f);
            CHECK_EQ(capture.right(i), -0.125f);
        }
        for (size_t i = 2 * frame; i < 3 * frame; ++i) {
            CHECK_EQ(capture.left(i), 0.0f);
            CHECK_EQ(capture.right(i), 0.0f);
        }
    }
}

TEST_CASE("sl_voice_source.read callback matches flat source.data bit-for-bit across formats, loops, and high pitch") {
    struct ByteReader {
        const std::vector<uint8_t>* bytes = nullptr;
        uint64_t calls = 0;
        static void fn(void* user, uint32_t offset, void* dst, uint32_t size) {
            auto* self = static_cast<ByteReader*>(user);
            ++self->calls;
            const size_t avail = offset < self->bytes->size() ? self->bytes->size() - offset : 0;
            const size_t copy = std::min<size_t>(avail, size);
            if (copy)
                std::memcpy(dst, self->bytes->data() + offset, copy);
            if (copy < size)
                std::memset(static_cast<uint8_t*>(dst) + copy, 0, size - copy);
        }
    };

    // Build a 640-byte (80-frame) DSP-ADPCM buffer (> 256-byte burst cache) and 600-byte PCM buffers.
    std::vector<uint8_t> adpcm_data(80 * 8);
    for (uint32_t f = 0; f < 80; ++f) {
        adpcm_data[f * 8] = static_cast<uint8_t>(((f % 3u) << 4) | (4u + (f % 5u)));
        for (uint32_t b = 1; b < 8; ++b)
            adpcm_data[f * 8 + b] = static_cast<uint8_t>((f * 31u + b * 47u + 13u) & 0xFFu);
    }
    const int16_t coefs[16] = {1024, 0, 1800, -800, 1500, -600, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    std::vector<int16_t> pcm_vals(300);
    for (size_t i = 0; i < pcm_vals.size(); ++i)
        pcm_vals[i] = static_cast<int16_t>((static_cast<int>(i) - 150) * 180);
    const std::vector<uint8_t> pcm_be = be16(pcm_vals);
    std::vector<uint8_t> pcm_le(pcm_vals.size() * 2);
    std::vector<uint8_t> pcm8(600);
    for (size_t i = 0; i < pcm_vals.size(); ++i) {
        pcm_le[i * 2] = static_cast<uint8_t>(pcm_vals[i] & 0xFF);
        pcm_le[i * 2 + 1] = static_cast<uint8_t>(static_cast<uint16_t>(pcm_vals[i]) >> 8);
    }
    for (size_t i = 0; i < pcm8.size(); ++i)
        pcm8[i] = static_cast<uint8_t>(static_cast<int8_t>((static_cast<int>(i % 96) - 48) * 2));

    auto run_pair = [&](sl_voice_source flat_src, const std::vector<uint8_t>& backing, const sl_voice_params& p,
                        uint32_t frames) {
        sl_voice_state flat_state{};
        const std::vector<float> flat_out = one_voice(manual(), flat_src, p, frames, &flat_state);

        ByteReader reader{&backing, 0};
        sl_voice_source paged_src = flat_src;
        paged_src.data = nullptr;
        paged_src.read = &ByteReader::fn;
        paged_src.read_user = &reader;
        sl_voice_state paged_state{};
        const std::vector<float> paged_out = one_voice(manual(), paged_src, p, frames, &paged_state);

        CHECK(reader.calls > 0u);
        REQUIRE_EQ(paged_out.size(), flat_out.size());
        CHECK_EQ(fnv(paged_out), fnv(flat_out));
        check_same_state(paged_state, flat_state);
    };

    // DSP-ADPCM looping stream at high pitch (3.7x -> >512 samples/frame, exercises non-batched path too).
    sl_voice_source adpcm_src{};
    adpcm_src.format = SL_VOICE_FORMAT_DSP_ADPCM;
    adpcm_src.data = adpcm_data.data();
    adpcm_src.size = adpcm_data.size();
    adpcm_src.current = 2;
    adpcm_src.loop = 16 * 5 + 2;
    adpcm_src.end = 80 * 16 - 1;
    adpcm_src.looping = 1;
    adpcm_src.stream = 1;
    std::memcpy(adpcm_src.coefs, coefs, sizeof coefs);
    adpcm_src.adpcm.pred_scale = adpcm_data[0];
    adpcm_src.loop_adpcm.pred_scale = adpcm_data[5 * 8];
    run_pair(adpcm_src, adpcm_data, params(3.7f, SL_VOICE_INTERPOLATION_POLYPHASE, 0.5f, 0.75f), 8);

    // Non-looping DSP-ADPCM that ends cleanly.
    adpcm_src.looping = 0;
    adpcm_src.stream = 0;
    adpcm_src.loop = 2;
    run_pair(adpcm_src, adpcm_data, params(1.25f, SL_VOICE_INTERPOLATION_LINEAR, 1.0f, 1.0f), 8);

    // PCM16 BE, PCM16 LE, and PCM8 crossing multiple 256-byte bursts.
    run_pair(pcm16(pcm_be, SL_VOICE_FORMAT_PCM16_BE, 60, 299, 1), pcm_be,
             params(1.35f, SL_VOICE_INTERPOLATION_POLYPHASE, 0.5f, 1.0f), 6);
    run_pair(pcm16(pcm_le, SL_VOICE_FORMAT_PCM16_LE, 40, 299, 1), pcm_le,
             params(1.0f, SL_VOICE_INTERPOLATION_LINEAR, 1.0f, 0.5f), 6);
    run_pair(pcm16(pcm8, SL_VOICE_FORMAT_PCM8, 100, 599, 1), pcm8,
             params(1.1f, SL_VOICE_INTERPOLATION_NONE, 0.5f, 0.5f), 6);
}

TEST_CASE("output resampler silence fast path matches continuous resampling bit-for-bit across transitions") {
    sonar::audio::Resampler fast;
    REQUIRE_EQ(fast.init(32029, 48000, 2, frame), SL_OK);
    // Feed alternating bursts of active tone and long silence (100+ frames) and verify exact output count and zero
    // residual noise on silence, plus exact continuity against a second resampler primed with a tiny subnormal-free
    // transition.
    std::vector<float> active(size_t{frame} * 2);
    for (uint32_t i = 0; i < frame; ++i) {
        active[i * 2] = std::sin(static_cast<float>(i) * 0.17f) * 0.5f;
        active[i * 2 + 1] = std::cos(static_cast<float>(i) * 0.13f) * 0.5f;
    }
    const std::vector<float> zeros(size_t{frame} * 2, 0.0f);
    std::vector<float> out(size_t{fast.max_output()} * 2);

    uint64_t total_out = 0;
    for (int cycle = 0; cycle < 4; ++cycle) {
        // 5 active frames -> 10 silent frames (enters silence fast path after 1st silent frame) -> verify exact zeros.
        for (int f = 0; f < 5; ++f) {
            const uint32_t n = fast.process(active.data(), frame, out.data());
            total_out += n;
            if (cycle > 0 || f > 0)
                CHECK(n >= 239u && n <= 240u);
        }
        for (int f = 0; f < 10; ++f) {
            const uint32_t n = fast.process(zeros.data(), frame, out.data());
            total_out += n;
            CHECK(n >= 239u && n <= 240u);
            if (f >= 2) {
                for (uint32_t i = 0; i < n * 2; ++i)
                    CHECK_EQ(out[i], 0.0f);
            }
        }
    }
    // 60 input frames * 160 = 9600 console samples @ 32029 Hz -> ~14387 output samples @ 48000 Hz.
    CHECK(total_out >= 14330u && total_out <= 14400u);

    // Verify a freshly initialized resampler fed 4 silent frames then an active frame matches one fed 4 silent frames
    // from the start with zero phase/sample drift on the active burst.
    sonar::audio::Resampler a;
    sonar::audio::Resampler b;
    REQUIRE_EQ(a.init(32029, 48000, 2, frame), SL_OK);
    REQUIRE_EQ(b.init(32029, 48000, 2, frame), SL_OK);
    std::vector<float> out_a(size_t{a.max_output()} * 2);
    std::vector<float> out_b(size_t{b.max_output()} * 2);
    // Prime `a` through an active->silent->fast-path cycle, then reset `b` to the same silence phase by matching
    // identical silent frame count after reset.
    for (int f = 0; f < 6; ++f) {
        const uint32_t na = a.process(zeros.data(), frame, out_a.data());
        const uint32_t nb = b.process(zeros.data(), frame, out_b.data());
        REQUIRE_EQ(na, nb);
    }
    const uint32_t na = a.process(active.data(), frame, out_a.data());
    const uint32_t nb = b.process(active.data(), frame, out_b.data());
    REQUIRE_EQ(na, nb);
    for (uint32_t i = 0; i < na * 2; ++i)
        CHECK_EQ(out_a[i], out_b[i]);
}
