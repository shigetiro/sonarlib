// SPDX-License-Identifier: GPL-3.0-or-later
// The device sink (audio.h, Sinks) on SDL's dummy audio driver, which plays nothing but takes audio in real time
// like a device: no sound card or sound server needed, and nothing is heard. The output gain is read back from the
// device's stream through the platform layer.
#include "platform/platform.hpp"

#include <sonar/audio.h>
#include <sonar/dev/audio.h>
#include <sonar/time.h>
#include <sonar/settings.h>

#include "sl_test.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <thread>

namespace {

// What reached the capture callback.
struct Played {
    std::atomic<uint64_t> frames{0}; // audio frames run
    std::atomic<uint64_t> output{0}; // output frames captured
    std::atomic<uint32_t> rate{0};
    std::atomic<bool> steady{true}; // every capture at one rate

    static void frame(void* user, uint64_t) { static_cast<Played*>(user)->frames.fetch_add(1); }
    static void capture(void* user, const float*, uint32_t frames, uint32_t, uint32_t rate) {
        auto* self = static_cast<Played*>(user);
        uint32_t expected = 0;
        if (!self->rate.compare_exchange_strong(expected, rate) && expected != rate)
            self->steady = false;
        self->output.fetch_add(frames);
    }
};

sl_audio_desc device(Played& played, sl_audio_pacing pacing) {
    sl_audio_desc desc{};
    desc.sink = SL_AUDIO_SINK_DEVICE;
    desc.pacing = pacing;
    desc.audio_driver = "dummy";
    desc.frame_fn = &Played::frame;
    desc.frame_user = &played;
    desc.capture_fn = &Played::capture;
    desc.capture_user = &played;
    return desc;
}

// sl_init for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "audio-device-test";
        init.log_level = SL_LOG_WARN;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// Ten frames of a looping square wave at half of full scale, both sides, on a device stepped by hand at 48 kHz,
// with the output gain set to `gain` before the device opens; returns the mix's statistics.
sl_audio_mix_stats render_square(float gain) {
    static uint8_t square[64]; // 32 samples, big-endian PCM16
    for (uint32_t i = 0; i < 32; ++i) {
        square[i * 2] = static_cast<uint8_t>(i < 16 ? 0x40 : 0xc0); // +16384, then -16384
        square[i * 2 + 1] = 0;
    }
    REQUIRE_EQ(sl_audio_set_output_gain(gain), SL_OK);
    Played played;
    sl_audio_desc desc = device(played, SL_AUDIO_PACE_MANUAL);
    desc.output_rate = 48000;
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    CHECK_EQ(sonar::platform::audio_gain(), gain);

    sl_voice_source source{};
    source.format = SL_VOICE_FORMAT_PCM16_BE;
    source.data = square;
    source.size = sizeof square;
    source.loop = 0;
    source.end = 31;
    source.looping = 1;
    sl_voice_params params{};
    params.pitch = 1.0f;
    params.interpolation = SL_VOICE_INTERPOLATION_NONE;
    params.volume.value = 1.0f;
    params.sends[SL_VOICE_SEND_MAIN_L].value = 1.0f;
    params.sends[SL_VOICE_SEND_MAIN_R].value = 1.0f;
    const sl_voice voice = sl_voice_create();
    REQUIRE(voice.id != 0);
    REQUIRE_EQ(sl_voice_set_source(voice, &source), SL_OK);
    REQUIRE_EQ(sl_voice_set_params(voice, &params), SL_OK);
    REQUIRE_EQ(sl_voice_start(voice), SL_OK);
    CHECK_EQ(sl_audio_step(10), SL_OK);
    sl_audio_mix_stats stats{};
    sl_audio_get_mix_stats(&stats);
    sl_voice_destroy(voice);
    sl_audio_shutdown();
    return stats;
}

} // namespace

TEST_CASE("the device sink plays at the device's rate, paced by the device") {
    Library library;
    Played played;
    const sl_audio_desc desc = device(played, SL_AUDIO_PACE_DEVICE);
    const uint64_t start = sl_time_now_ns();
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    // 40 frames is 200 ms of sound. However slow the machine, they come.
    while (played.frames.load() < 40 && sl_time_now_ns() - start < 20'000'000'000)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const uint64_t frames = played.frames.load();
    const uint64_t elapsed = sl_time_now_ns() - start;
    REQUIRE(frames >= 40);
    // However fast, they never run far ahead of real time. The dummy device takes 1024 frames at 48 kHz at a time,
    // about 4.3 audio frames, so the queue is kept at that, and as much again is in the device: with the frame that
    // tops the queue up and the resampler's delay, 12 frames ahead at most.
    CHECK(frames <= elapsed / 5'000'000 + 12);
    CHECK(played.rate.load() >= 8000);
    CHECK(played.steady.load());

    sl_audio_shutdown();
    const uint64_t stopped = played.frames.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(played.frames.load(), stopped);
    // The device opens again once closed.
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    sl_audio_shutdown();
}

TEST_CASE("the device sink takes frames stepped by hand, at a rate of the caller's choice") {
    Library library;
    Played played;
    sl_audio_desc desc = device(played, SL_AUDIO_PACE_MANUAL);
    desc.output_rate = 44100;
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    CHECK_EQ(sl_audio_step(10), SL_OK);
    CHECK_EQ(played.frames.load(), uint64_t{10});
    CHECK_EQ(played.rate.load(), 44100u);
    // An output frame for every point at 32000 / 44100 apart before the last 1568 console samples: 1600, less
    // the 32 held back.
    CHECK_EQ(played.output.load(), uint64_t{(1568 * 44100 + 31999) / 32000});
}

TEST_CASE("the device sink lists the driver's devices and plays on one chosen by name") {
    Library library;
    char name[256];
    size_t length = 0;
    CHECK_EQ(sl_audio_get_device_name(0, name, sizeof name, &length), SL_ERROR_NOT_INITIALIZED);
    sl_audio_desc manual{};
    manual.pacing = SL_AUDIO_PACE_MANUAL;
    REQUIRE_EQ(sl_audio_init(&manual), SL_OK);
    CHECK_EQ(sl_audio_get_device_name(0, name, sizeof name, &length), SL_ERROR_UNSUPPORTED);
    sl_audio_shutdown();

    Played played;
    sl_audio_desc desc = device(played, SL_AUDIO_PACE_DEVICE);
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    REQUIRE_EQ(sl_audio_get_device_name(0, name, sizeof name, &length), SL_OK);
    REQUIRE(length > 0);
    CHECK_EQ(length, std::strlen(name));
    const std::string first = name;
    char small[1];
    size_t needed = 0;
    CHECK_EQ(sl_audio_get_device_name(0, small, sizeof small, &needed), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(needed, length);
    CHECK_EQ(sl_audio_get_device_name(0, nullptr, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    uint32_t count = 1;
    while (count < 64 && sl_audio_get_device_name(count, name, sizeof name, nullptr) == SL_OK)
        ++count;
    CHECK_EQ(sl_audio_get_device_name(count, name, sizeof name, nullptr), SL_ERROR_NOT_FOUND);
    sl_audio_shutdown();

    // Chosen by name, it plays.
    desc.audio_device = first.c_str();
    const uint64_t start = sl_time_now_ns();
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    while (played.frames.load() < 4 && sl_time_now_ns() - start < 20'000'000'000)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(played.frames.load() >= 4);
    sl_audio_shutdown();

    // A name no device has plays the default, and says so.
    struct Warned {
        static void count(void* user, const sl_log_record* record) {
            if (record->level == SL_LOG_WARN && std::strstr(record->message, "no audio device is named"))
                ++*static_cast<int*>(user);
        }
    };
    int warned = 0;
    sl_log_sink sink{};
    REQUIRE_EQ(sl_log_add_sink(&Warned::count, &warned, &sink), SL_OK);
    desc.audio_device = "no such device";
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    sl_log_remove_sink(sink);
    CHECK_EQ(warned, 1);
    sl_audio_shutdown();
}

TEST_CASE("a driver that does not exist fails cleanly") {
    Library library;
    Played played;
    sl_audio_desc desc = device(played, SL_AUDIO_PACE_DEVICE);
    desc.audio_driver = "no-such-driver";
    CHECK_EQ(sl_audio_init(&desc), SL_ERROR_UNSUPPORTED);
    CHECK(!sl_audio_is_initialized());
    // Nothing was left behind: the dummy driver opens after it.
    desc.audio_driver = "dummy";
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    sl_audio_shutdown();
}

TEST_CASE("the output gain reaches the device and not the mix") {
    Library library;
    CHECK_EQ(sl_audio_get_output_gain(), 1.0f);
    // Set before init, it reaches the stream as the device opens; the mix is the same at any gain.
    const sl_audio_mix_stats quiet = render_square(0.25f);
    CHECK_EQ(sl_audio_get_output_gain(), 0.25f); // kept across shutdown
    const sl_audio_mix_stats full = render_square(1.0f);
    CHECK(quiet.loud_frames > 0);
    CHECK_EQ(quiet.frames, full.frames);
    CHECK_EQ(quiet.loud_frames, full.loud_frames);
    CHECK_EQ(quiet.hash, full.hash);

    // Set while the device is open, it reaches the stream at once. NaN is refused; the rest is clamped to 0 to 1.
    Played played;
    const sl_audio_desc desc = device(played, SL_AUDIO_PACE_MANUAL);
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    CHECK_EQ(sonar::platform::audio_gain(), 1.0f);
    CHECK_EQ(sl_audio_set_output_gain(0.5f), SL_OK);
    CHECK_EQ(sonar::platform::audio_gain(), 0.5f);
    CHECK_EQ(sl_audio_set_output_gain(std::nanf("")), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_audio_get_output_gain(), 0.5f);
    CHECK_EQ(sl_audio_set_output_gain(2.0f), SL_OK);
    CHECK_EQ(sl_audio_get_output_gain(), 1.0f);
    CHECK_EQ(sl_audio_set_output_gain(-1.0f), SL_OK);
    CHECK_EQ(sl_audio_get_output_gain(), 0.0f);
    CHECK_EQ(sonar::platform::audio_gain(), 0.0f);
    sl_audio_shutdown();
    REQUIRE_EQ(sl_audio_set_output_gain(1.0f), SL_OK);
}

TEST_CASE("the volume setting's curve") {
    CHECK_EQ(sl_audio_settings_bind(), SL_ERROR_NOT_INITIALIZED);
    Library library;
    CHECK_EQ(sl_settings_find("sonar.audio.volume").id, 0u);
    // Audio need not run.
    REQUIRE_EQ(sl_audio_settings_bind(), SL_OK);
    const sl_setting volume = sl_settings_find("sonar.audio.volume");
    REQUIRE(volume.id != 0);
    CHECK_EQ(sl_settings_get_int(volume), int64_t{100});
    CHECK_EQ(sl_audio_get_output_gain(), 1.0f);
    // The gain is the volume's square.
    REQUIRE_EQ(sl_settings_set_int(volume, 50), SL_OK);
    CHECK_EQ(sl_audio_get_output_gain(), 0.25f);
    REQUIRE_EQ(sl_settings_set_int(volume, 0), SL_OK);
    CHECK_EQ(sl_audio_get_output_gain(), 0.0f);
    REQUIRE_EQ(sl_settings_set_int(volume, 100), SL_OK);
    CHECK_EQ(sl_audio_get_output_gain(), 1.0f);
    CHECK_EQ(sl_settings_set_int(volume, 101), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_int(volume, -1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_audio_get_output_gain(), 1.0f);

    // Binding again sets the gain from the setting again, over one set by hand.
    REQUIRE_EQ(sl_settings_set_int(volume, 50), SL_OK);
    REQUIRE_EQ(sl_audio_set_output_gain(1.0f), SL_OK);
    REQUIRE_EQ(sl_audio_settings_bind(), SL_OK);
    CHECK_EQ(sl_audio_get_output_gain(), 0.25f);
    REQUIRE_EQ(sl_audio_set_output_gain(1.0f), SL_OK);
}
