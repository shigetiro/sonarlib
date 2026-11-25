// SPDX-License-Identifier: GPL-3.0-or-later
// Audio with os started (audio.h, Interrupt context): the frame callback and the aux effects in interrupt context
// behind the audio thread, alarm pacing on host time, and alarm pacing on virtual time in deterministic mode, where a
// game's clock change never moves the frames.
#include "os/time_source.hpp"
#include "os_test_util.hpp"

#include <sonar/audio.h>
#include <sonar/base/rate.h>
#include <sonar/base/time.h>

#include <atomic>
#include <chrono>
#include <thread>

using namespace os_test;

namespace {

// sl_init for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "audio-os-test";
        init.log_level = SL_LOG_WARN;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// Waits up to 20 s for `done`, however slow the machine.
template <typename Done>
bool wait_for(Done done) {
    const uint64_t start = sl_time_now_ns();
    while (!done()) {
        if (sl_time_now_ns() - start > 20'000'000'000)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// What the callbacks saw. `wrong` counts a frame callback outside interrupt context or out of order, or one that
// starts before the previous frame's capture.
struct Frames {
    std::atomic<uint64_t> frames{0};
    std::atomic<uint64_t> captures{0};
    std::atomic<int> wrong{0};
    bool capture_in_interrupt = false; // where the capture callback should run
    int sleep_ms = 0;                  // per frame callback

    static void frame(void* user, uint64_t index) {
        auto* f = static_cast<Frames*>(user);
        if (!sl_os_irq_active() || index != f->frames.load() || f->captures.load() != index)
            f->wrong.fetch_add(1);
        if (f->sleep_ms)
            std::this_thread::sleep_for(std::chrono::milliseconds(f->sleep_ms));
        f->frames.fetch_add(1);
    }
    static void capture(void* user, const float*, uint32_t, uint32_t, uint32_t) {
        auto* f = static_cast<Frames*>(user);
        if ((sl_os_irq_active() != 0) != f->capture_in_interrupt)
            f->wrong.fetch_add(1);
        f->captures.fetch_add(1);
    }
    sl_audio_desc desc(sl_audio_pacing pacing) {
        sl_audio_desc d{};
        d.pacing = pacing;
        d.frame_fn = frame;
        d.frame_user = this;
        d.capture_fn = capture;
        d.capture_user = this;
        return d;
    }
};

} // namespace

TEST_CASE("with os and device pacing, the frame callback runs in interrupt context and its frame waits for it") {
    Library library;
    Os os;
    REQUIRE(os.started);
    Frames f;
    const sl_audio_desc desc = f.desc(SL_AUDIO_PACE_DEVICE);
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    REQUIRE(wait_for([&] { return f.frames.load() >= 5; }));

    // Held, the CPU takes no interrupt, so the audio thread mixes the frame whose callback ran and then waits.
    sl_os_hold_begin();
    const uint64_t held = f.frames.load();
    CHECK(wait_for([&] { return sl_audio_frame_count() == held; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(f.frames.load(), held);
    CHECK_EQ(sl_audio_frame_count(), held);
    sl_os_hold_end();
    CHECK(wait_for([&] { return f.frames.load() >= held + 5; }));

    sl_audio_shutdown();
    const uint64_t stopped = f.frames.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(f.frames.load(), stopped);
    CHECK_EQ(f.wrong.load(), 0);
}

TEST_CASE("with os and device pacing, an aux effect runs in interrupt context, with or without a frame callback") {
    Library library;
    Os os;
    REQUIRE(os.started);
    struct Aux {
        std::atomic<uint64_t> calls{0};
        std::atomic<int> wrong{0};
        static void fn(void* user, float* const*, uint32_t, uint32_t, uint32_t) {
            auto* a = static_cast<Aux*>(user);
            if (!sl_os_irq_active())
                a->wrong.fetch_add(1);
            a->calls.fetch_add(1);
        }
    };
    for (const bool with_frame_fn : {false, true}) {
        Frames f;
        Aux aux;
        sl_audio_desc desc = f.desc(SL_AUDIO_PACE_DEVICE);
        if (!with_frame_fn)
            desc.frame_fn = nullptr;
        REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
        REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, &Aux::fn, &aux), SL_OK);
        // Each frame mixed with the effect sends it a block, though no voice plays.
        CHECK(wait_for([&] { return aux.calls.load() >= 5; }));
        REQUIRE_EQ(sl_audio_set_aux(SL_AUDIO_AUX_A, nullptr, nullptr), SL_OK);
        const uint64_t calls = aux.calls.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK_EQ(aux.calls.load(), calls);
        sl_audio_shutdown();
        CHECK_EQ(aux.wrong.load(), 0);
        CHECK_EQ(f.wrong.load(), 0);
    }
}

TEST_CASE("audio stops cleanly while its frame interrupt is pending or running") {
    Library library;
    Os os;
    REQUIRE(os.started);
    for (int run = 0; run < 10; ++run) {
        Frames f;
        f.sleep_ms = run % 3;
        const sl_audio_desc desc = f.desc(SL_AUDIO_PACE_DEVICE);
        REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
        REQUIRE(wait_for([&] { return f.frames.load() >= 2; }));
        sl_audio_shutdown();
        const uint64_t stopped = f.frames.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK_EQ(f.frames.load(), stopped);
        CHECK_EQ(f.wrong.load(), 0);
    }
}

TEST_CASE("alarm pacing needs os, and runs whole frames in interrupt context on the time base") {
    Library library;
    Frames f;
    f.capture_in_interrupt = true;
    const sl_audio_desc desc = f.desc(SL_AUDIO_PACE_ALARM);
    CHECK_EQ(sl_audio_init(&desc), SL_ERROR_UNSUPPORTED);
    Os os;
    REQUIRE(os.started);
    const uint64_t start = sl_time_now_ns();
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);
    CHECK_EQ(sl_audio_step(1), SL_ERROR_UNSUPPORTED);
    REQUIRE(wait_for([&] { return f.frames.load() >= 20; }));
    // Frame n ends n * 5 ms after init, so no more have run than that much time allows.
    const uint64_t frames = f.frames.load();
    CHECK(frames <= (sl_time_now_ns() - start) / 5'000'000 + 1);
    sl_audio_shutdown();
    const uint64_t stopped = f.frames.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(f.frames.load(), stopped);
    CHECK_EQ(f.captures.load(), stopped);
    CHECK_EQ(f.wrong.load(), 0);
}

namespace {

// The frames that end by system tick `ticks` after init: the n with floor(n * samples * hz / rate) <= ticks.
uint64_t frames_by(uint64_t ticks, uint64_t samples, uint64_t hz, uint64_t rate) {
    return ((ticks + 1) * rate - 1) / (samples * hz);
}

struct ClockReset {
    ~ClockReset() {
        sl_os_settings settings{};
        sl_os_settings_get(&settings);
        settings.clock_offset_ticks = 0;
        (void)sl_os_settings_set(&settings);
    }
};

} // namespace

TEST_CASE("in deterministic mode, alarm pacing runs the frames due at each fixed point, whatever the game's clock") {
    sonar::deterministic_time().set(0);
    Library library;
    ClockReset reset;
    sl_os_desc od{};
    od.deterministic = 1;
    Os os(&od);
    REQUIRE(os.started);

    struct Clocked : Frames {
        static void frame(void* user, uint64_t index) {
            Frames::frame(user, index);
            if (index == 7) // a game setting its clock a minute ahead
                (void)sl_os_set_ticks(sl_os_ticks() + 60 * sl_os_ns_to_ticks(SL_NS_PER_SECOND));
        }
    } f;
    f.capture_in_interrupt = true;
    sl_audio_desc desc = f.desc(SL_AUDIO_PACE_ALARM);
    desc.frame_fn = Clocked::frame;
    desc.console_rate = 44100; // a frame is 146938.775... ticks: not a whole number
    sl_audio_desc device = desc;
    device.pacing = SL_AUDIO_PACE_DEVICE;
    CHECK_EQ(sl_audio_init(&device), SL_ERROR_UNSUPPORTED); // the device's timing would reach the game
    REQUIRE_EQ(sl_audio_init(&desc), SL_OK);

    const uint64_t hz = sl_os_ns_to_ticks(SL_NS_PER_SECOND);
    // Retraces at 60000 / 1001 Hz, with uneven steps between some of them.
    uint64_t ns = 0;
    for (uint64_t k = 1; k <= 40; ++k) {
        ns = k * SL_NS_PER_SECOND * 1001 / 60000 + (k % 7 == 0 ? 3'000'000 : 0);
        sonar::deterministic_time().set(ns);
        const uint64_t before = f.frames.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        CHECK_EQ(f.frames.load(), before); // time alone delivers nothing
        REQUIRE_EQ(sl_os_irq_dispatch(), SL_OK);
        CHECK_EQ(f.frames.load(), frames_by(sl_os_ns_to_ticks(ns), 160, hz, 44100));
    }
    // Frame 1000 ends at floor(1000 * 160 * hz / 44100) ticks, a tick before which 999 have run: the fraction of a
    // tick each frame carries never drifts.
    const uint64_t end = 1000 * 160 * hz / 44100;
    sonar::deterministic_time().set(sl_os_ticks_to_ns(end - 1));
    REQUIRE_EQ(sl_os_irq_dispatch(), SL_OK);
    CHECK_EQ(f.frames.load(), uint64_t{999});
    ns = sl_os_ticks_to_ns(end);
    sonar::deterministic_time().set(ns);
    REQUIRE_EQ(sl_os_irq_dispatch(), SL_OK);
    CHECK_EQ(f.frames.load(), uint64_t{1000});
    CHECK_EQ(sl_audio_frame_count(), f.frames.load());
    CHECK_EQ(f.captures.load(), f.frames.load());
    CHECK_EQ(f.wrong.load(), 0);

    sl_audio_shutdown();
    const uint64_t stopped = f.frames.load();
    sonar::deterministic_time().set(ns + SL_NS_PER_SECOND);
    REQUIRE_EQ(sl_os_irq_dispatch(), SL_OK);
    CHECK_EQ(f.frames.load(), stopped);
}
