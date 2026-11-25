// SPDX-License-Identifier: GPL-3.0-or-later
// Callback mode (sl_runtime_run) in virtual time: the order of pumps, ticks and images, image times and alpha, and
// how the loop ends.
#include <sonar/runtime.h>

#include "sl_test.hpp"

#include <cstdint>

namespace {

constexpr sl_rate ntsc = {60000, 1001};

struct Trace {
    enum Kind : uint8_t { pump, tick, present };
    struct Entry {
        Kind kind;
        uint64_t time; // pump: now_ns; tick: the tick's deadline; present: present_ns
        float alpha;
    };
    Entry entries[256] = {};
    uint32_t count = 0;
    uint32_t ticks_to_run = 3;
    sl_result nested = SL_OK;
    sl_result tick_wait = SL_OK;
    bool stop_in_tick = false;

    void add(Kind kind, uint64_t time, float alpha = 0.0f) {
        if (count < 256)
            entries[count++] = {kind, time, alpha};
    }
};

void on_pump(void* user, uint64_t now) { static_cast<Trace*>(user)->add(Trace::pump, now); }

void on_tick(void* user, const sl_tick_info* info) {
    auto* t = static_cast<Trace*>(user);
    t->add(Trace::tick, info->deadline_ns);
    sl_loop_desc again{};
    again.tick = on_tick;
    t->nested = sl_runtime_run(&again);
    t->tick_wait = sl_tick_wait(nullptr);
    if (info->index >= t->ticks_to_run) {
        if (t->stop_in_tick)
            sl_runtime_stop();
        else
            sl_runtime_quit();
    }
}

void on_present(void* user, float alpha, uint64_t present_ns) {
    static_cast<Trace*>(user)->add(Trace::present, present_ns, alpha);
}

struct Library {
    Library() {
        sl_init_desc init{};
        init.log_level = SL_LOG_WARN;
        REQUIRE_EQ(sl_init(&init), SL_OK);
    }
    ~Library() { sl_shutdown(); }
};

void start(sl_rate tick_rate) {
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    rd.tick_rate = tick_rate;
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
}

} // namespace

TEST_CASE("the loop pumps before anything due, then ticks and presents in time order") {
    Library library;
    const sl_rate tick_rate = sl_rate_divide(ntsc, 2);
    start(tick_rate);
    Trace t;
    sl_loop_desc loop{};
    loop.tick = on_tick;
    loop.present = on_present;
    loop.pump = on_pump;
    loop.present_rate = {90, 1};
    loop.user = &t;
    REQUIRE_EQ(sl_runtime_run(&loop), SL_OK);
    CHECK_EQ(t.nested, SL_ERROR_UNSUPPORTED);
    CHECK_EQ(t.tick_wait, SL_ERROR_UNSUPPORTED);

    // Every tick and image comes after a pump at its time; images fall on 90 Hz's event times and ticks on theirs.
    uint64_t pumped = 0;
    uint64_t last = 0;
    uint64_t tick_index = 1;
    uint64_t present_index = 0;
    uint32_t presents = 0;
    for (uint32_t i = 0; i < t.count; ++i) {
        const Trace::Entry& e = t.entries[i];
        CHECK(e.time >= last);
        last = e.time;
        if (e.kind == Trace::pump) {
            pumped = e.time;
            continue;
        }
        CHECK_EQ(pumped, e.time);
        if (e.kind == Trace::tick) {
            CHECK_EQ(e.time, sl_rate_time_ns(tick_rate, tick_index++));
            continue;
        }
        CHECK_EQ(e.time, sl_rate_time_ns(loop.present_rate, present_index++));
        // alpha is the image's place between the previous tick's deadline and the current one's end.
        const uint64_t begun = tick_index - 1;
        const double expected =
            static_cast<double>(e.time - sl_rate_time_ns(tick_rate, begun)) /
            static_cast<double>(sl_rate_time_ns(tick_rate, begun + 1) - sl_rate_time_ns(tick_rate, begun));
        CHECK_NEAR(e.alpha, expected, 1e-6); // alpha is a float
        ++presents;
    }
    CHECK_EQ(tick_index, uint64_t{4});
    // Ticks 1 to 3 end at 100.1 ms; the images at 0, 11.1, ... 88.9 and 100 ms come first.
    CHECK_EQ(presents, 10u);
    CHECK_EQ(sl_tick_next_deadline_ns(), sl_rate_time_ns(tick_rate, 4));
    sl_runtime_stop();
    CHECK_EQ(sl_tick_next_deadline_ns(), UINT64_MAX);
    CHECK_EQ(sl_clock_alpha(0), 1.0f);
}

TEST_CASE("with interpolation off, each tick is followed by one image at alpha 1") {
    Library library;
    start(ntsc);
    Trace t;
    sl_loop_desc loop{};
    loop.tick = on_tick;
    loop.present = on_present;
    loop.user = &t;
    REQUIRE_EQ(sl_runtime_run(&loop), SL_OK);
    REQUIRE_EQ(t.count, 6u);
    for (uint32_t i = 0; i < t.count; i += 2) {
        CHECK_EQ(t.entries[i].kind, Trace::tick);
        CHECK_EQ(t.entries[i + 1].kind, Trace::present);
        CHECK_EQ(t.entries[i + 1].alpha, 1.0f);
    }
    sl_runtime_stop();
}

TEST_CASE("the loop's arguments, and stopping the runtime from a callback") {
    Library library;
    sl_loop_desc loop{};
    loop.tick = on_tick;
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_NOT_INITIALIZED);
    start(ntsc);
    CHECK_EQ(sl_runtime_run(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_loop_desc no_tick{};
    CHECK_EQ(sl_runtime_run(&no_tick), SL_ERROR_INVALID_ARGUMENT);
    loop.present = on_present;
    loop.present_rate = {60, 0};
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT);
    loop.present_rate = {0, 0};
    loop.uncapped = 1;
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT); // virtual time
    loop.uncapped = 0;
    loop.window = {1}; // no window system, and virtual time
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT);
    loop.window = {0};

    Trace t;
    t.stop_in_tick = true;
    t.ticks_to_run = 2;
    loop.user = &t;
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_NOT_INITIALIZED);
    CHECK(!sl_runtime_is_running());
    // The image after the stopping tick still ran; nothing after it did.
    REQUIRE(t.count >= 1);
    CHECK_EQ(t.entries[t.count - 1].kind, Trace::present);
}
