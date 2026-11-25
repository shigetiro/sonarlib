// SPDX-License-Identifier: GPL-3.0-or-later
#include "os/retrace_clock.hpp"
#include "os/time_source.hpp"
#include "runtime/tick_clock.hpp"

#include "sl_test.hpp"

using sonar::ManualTime;
using sonar::RetraceClock;
using sonar::TickClock;

namespace {

constexpr sl_rate ntsc{60000, 1001};
constexpr sl_rate pal{50, 1};
constexpr uint64_t ms = 1'000'000;
constexpr uint64_t second = 1'000'000'000;

TickClock::Desc fixed(sl_rate rate) {
    TickClock::Desc desc;
    desc.rate = rate;
    return desc;
}

// Retraces i >= 0 of a grid at `rate` from 0 that fall strictly before t.
uint64_t count_before(sl_rate rate, uint64_t t) { return t == 0 ? 0 : sl_rate_count_at_ns(rate, t - 1) + 1; }

struct Log {
    uint64_t retraces[64] = {};
    int who[64] = {};
    uint64_t count_seen[64] = {};
    int size = 0;
    const RetraceClock* clock = nullptr;
};

template <int Who>
void record(void* user, uint64_t retrace) {
    Log& log = *static_cast<Log*>(user);
    if (log.size == 64)
        return;
    log.retraces[log.size] = retrace;
    log.who[log.size] = Who;
    log.count_seen[log.size] = log.clock ? log.clock->count() : 0;
    ++log.size;
}

void count_calls(void* user, uint64_t) { ++*static_cast<uint64_t*>(user); }

} // namespace

TEST_CASE("deterministic mode runs exactly the divisor's retraces per tick, across rate changes") {
    const sl_rate videos[] = {ntsc, pal};
    for (const sl_rate video : videos) {
        ManualTime time(77);
        TickClock ticks(fixed(video), time.now());
        RetraceClock retraces(video, RetraceClock::Mode::virtual_time);
        uint64_t calls = 0;
        REQUIRE(retraces.add_callback(count_calls, &calls));

        // Retraces per tick, as the game sets them, and how many ticks each lasts.
        const uint32_t divisors[] = {1, 3, 2, 1, 3, 4, 1, 3};
        const uint64_t lengths[] = {50, 50, 10, 20, 7, 5, 30, 40};
        uint64_t expected = 0, k = 0;
        uint64_t bad_tick = UINT64_MAX;
        for (size_t phase = 0; phase < sizeof divisors / sizeof divisors[0]; ++phase) {
            const uint32_t d = divisors[phase];
            REQUIRE(ticks.set_rate(sl_rate_divide(video, d)));
            for (uint64_t n = 0; n < lengths[phase]; ++n, ++k) {
                // Wall time misbehaves: stalls that drop ticks, a pause, and late starts. None of it may show.
                if (k % 17 == 5)
                    time.advance(2 * second);
                if (k % 23 == 7) {
                    ticks.pause(time.now());
                    time.advance(3 * second);
                    ticks.resume(time.now());
                }
                if (ticks.due(time.now()) == 0)
                    time.set(ticks.next_deadline() + (k % 3) * ms);
                TickClock::Tick tick;
                REQUIRE(ticks.begin_tick(time.now(), &tick));
                // Beginning the tick fires what the previous one left pending, then schedules this one's.
                const uint32_t scheduled = retraces.begin_tick(sonar::retrace_span(tick));
                const uint64_t first = retraces.count();
                bool good = first == expected && scheduled == d && retraces.pending() == d;
                // The tick starts on its first retrace, in simulation and in wall time.
                good = good && retraces.sim_time(first) == tick.sim_ns && retraces.deadline(first) == tick.wall_ns;
                good = good && retraces.sim_time(first + d) == UINT64_MAX; // nothing past the tick is scheduled
                // Virtual time at the tick's start releases exactly the first retrace.
                const uint32_t released = retraces.poll(tick.sim_ns);
                good = good && released == 1 && retraces.count() == first + 1;
                if (!good && bad_tick == UINT64_MAX)
                    bad_tick = k;
                expected += d;
            }
        }
        CHECK_EQ(bad_tick, UINT64_MAX);
        CHECK(ticks.dropped_ticks() > 0);
        CHECK(ticks.paused_ns() > 0);
        // The last tick's retraces fire when the next tick begins, or at a fixed point.
        while (retraces.fire_next()) {}
        CHECK_EQ(retraces.count(), expected);
        CHECK_EQ(calls, expected);
        CHECK(!retraces.fire_next());
    }
}

TEST_CASE("real-time retraces fall at their wall deadlines within the tick") {
    ManualTime time(1'000);
    const sl_rate gameplay = sl_rate_divide(ntsc, 3); // 20 Hz
    TickClock ticks(fixed(gameplay), time.now());
    RetraceClock retraces(ntsc);
    CHECK(retraces.mode() == RetraceClock::Mode::real_time);

    for (uint64_t k = 0; k < 5; ++k) {
        time.set(ticks.next_deadline());
        TickClock::Tick tick;
        REQUIRE(ticks.begin_tick(time.now(), &tick));
        REQUIRE_EQ(retraces.begin_tick(sonar::retrace_span(tick)), uint32_t{3});
        const uint64_t first = 3 * k;
        CHECK_EQ(retraces.count(), first);
        for (uint64_t j = 0; j < 3; ++j) {
            const uint64_t deadline = retraces.deadline(first + j);
            // Spaced by exact video periods from the start of the rate segment.
            CHECK_EQ(deadline, 1'000 + sl_rate_time_ns(ntsc, first + j));
            CHECK_EQ(retraces.next_deadline(), deadline);
            CHECK_EQ(retraces.poll(deadline - 1), uint32_t{0});
            CHECK_EQ(retraces.poll(deadline), uint32_t{1});
        }
        // The game thread is late for the next tick: no retrace runs ahead of it.
        CHECK_EQ(retraces.next_deadline(), UINT64_MAX);
        CHECK_EQ(retraces.poll(time.now() + 10 * second), uint32_t{0});
        CHECK_EQ(retraces.count(), first + 3);
    }

    // Nobody polled: the next tick flushes the previous tick's retraces before scheduling its own.
    time.set(ticks.next_deadline());
    TickClock::Tick tick;
    REQUIRE(ticks.begin_tick(time.now(), &tick));
    retraces.begin_tick(sonar::retrace_span(tick));
    time.set(ticks.next_deadline());
    REQUIRE(ticks.begin_tick(time.now(), &tick));
    CHECK_EQ(retraces.count(), uint64_t{15});
    retraces.begin_tick(sonar::retrace_span(tick));
    CHECK_EQ(retraces.count(), uint64_t{18});
    CHECK_EQ(retraces.pending(), uint64_t{3});
}

TEST_CASE("a tick rate that is no whole number of retraces still schedules every retrace once") {
    // 60 Hz ticks on a 59.94 Hz console: 0 or 1 retrace per tick, and over 1000 s exactly the retraces in it.
    ManualTime time(0);
    TickClock ticks(fixed({60, 1}), 0);
    RetraceClock retraces(ntsc, RetraceClock::Mode::virtual_time);
    uint64_t total = 0;
    bool ok = true;
    for (uint64_t k = 0; k < 60'000; ++k) {
        time.set(ticks.next_deadline());
        TickClock::Tick tick;
        REQUIRE(ticks.begin_tick(time.now(), &tick));
        const uint32_t n = retraces.begin_tick(sonar::retrace_span(tick));
        ok = ok && n <= 1;
        total += n;
    }
    CHECK(ok);
    CHECK_EQ(total, count_before(ntsc, 1000 * second));
    CHECK_EQ(total, uint64_t{59'941}); // retrace 59940 falls at 999.999 s
}

TEST_CASE("variable-mode ticks schedule the retraces their simulation time covers") {
    TickClock::Desc desc;
    desc.rate = {60, 1};
    desc.mode = TickClock::Mode::variable;
    ManualTime time(0);
    TickClock ticks(desc, 0);
    RetraceClock retraces(ntsc, RetraceClock::Mode::virtual_time);
    const uint64_t steps[] = {0, 20 * ms, 16 * ms, 45 * ms, 17 * ms, 30 * ms, 16 * ms};
    for (const uint64_t step : steps) {
        time.advance(step);
        TickClock::Tick tick;
        REQUIRE(ticks.begin_tick(time.now(), &tick));
        retraces.begin_tick(sonar::retrace_span(tick));
        // Every retrace before the tick's nominal end has been scheduled, and none after it.
        CHECK_EQ(retraces.count() + retraces.pending(), count_before(ntsc, tick.sim_end_ns));
        // Virtual time at the tick's start releases every retrace at or before it, including any backlog from
        // a previous tick that ran long.
        retraces.poll(tick.sim_ns);
        CHECK(retraces.count() >= count_before(ntsc, tick.sim_ns + 1));
        CHECK(retraces.pending() == 0 || retraces.sim_time(retraces.count()) > tick.sim_ns);
    }
    CHECK(ticks.dropped_ns() == 0);
}

TEST_CASE("retrace callbacks run in order on every retrace") {
    ManualTime time(0);
    TickClock ticks(fixed(sl_rate_divide(ntsc, 3)), 0);
    RetraceClock retraces(ntsc, RetraceClock::Mode::virtual_time);
    Log log;
    log.clock = &retraces;
    CHECK(!retraces.add_callback(nullptr, &log));
    REQUIRE(retraces.add_callback(record<1>, &log));
    REQUIRE(retraces.add_callback(record<2>, &log));
    CHECK_EQ(retraces.callback_count(), uint32_t{2});

    TickClock::Tick tick;
    REQUIRE(ticks.begin_tick(0, &tick));
    retraces.begin_tick(sonar::retrace_span(tick));
    CHECK_EQ(retraces.poll(tick.sim_end_ns), uint32_t{3});
    REQUIRE_EQ(log.size, 6);
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ(log.who[i], 1 + i % 2);
        CHECK_EQ(log.retraces[i], static_cast<uint64_t>(i / 2));
        CHECK_EQ(log.count_seen[i], static_cast<uint64_t>(i / 2 + 1)); // the counter already includes it
    }

    CHECK(retraces.remove_callback(record<1>, &log));
    CHECK(!retraces.remove_callback(record<1>, &log));
    CHECK(!retraces.remove_callback(record<2>, nullptr));
    time.set(ticks.next_deadline());
    REQUIRE(ticks.begin_tick(time.now(), &tick));
    retraces.begin_tick(sonar::retrace_span(tick));
    CHECK(retraces.fire_next());
    REQUIRE_EQ(log.size, 7);
    CHECK_EQ(log.who[6], 2);
    CHECK_EQ(log.retraces[6], uint64_t{3});

    // Fixed capacity: no allocation, and a full list refuses more.
    uint64_t calls = 0;
    while (retraces.callback_count() < RetraceClock::max_callbacks)
        REQUIRE(retraces.add_callback(count_calls, &calls));
    CHECK(!retraces.add_callback(count_calls, &calls));
    CHECK(retraces.fire_next());
    CHECK_EQ(calls, uint64_t{RetraceClock::max_callbacks - 1});

    retraces.reset();
    CHECK_EQ(retraces.count(), uint64_t{0});
    CHECK_EQ(retraces.pending(), uint64_t{0});
    CHECK_EQ(retraces.callback_count(), RetraceClock::max_callbacks);
}
