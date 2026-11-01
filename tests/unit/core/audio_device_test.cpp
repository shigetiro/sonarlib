// The device sink (audio.h, Sinks) on SDL's dummy audio driver, which plays nothing but takes audio in real time
// like a device: no sound card or sound server needed, and nothing is heard.
#include <sonar/audio.h>
#include <sonar/base/time.h>

#include "sl_test.hpp"

#include <atomic>
#include <chrono>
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
        init.api_version = SL_API_VERSION;
        init.app_name = "audio-device-test";
        init.log_level = SL_LOG_WARN;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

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
