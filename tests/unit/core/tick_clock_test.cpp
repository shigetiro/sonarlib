// SPDX-License-Identifier: GPL-3.0-or-later
#include "os/time_source.hpp"
#include "runtime/tick_clock.hpp"

#include "sl_test.hpp"

using sonar::ManualTime;
using sonar::TickClock;
using sonar::TimeSource;

namespace {

constexpr sl_rate ntsc{60000, 1001};
constexpr sl_rate sixty{60, 1};
constexpr uint64_t ms = 1'000'000;
constexpr uint64_t second = 1'000'000'000;

uint64_t at(sl_rate rate, uint64_t index) { return sl_rate_time_ns(rate, index); }

TickClock::Desc fixed(sl_rate rate) {
    TickClock::Desc desc;
    desc.rate = rate;
    return desc;
}

// Begins every tick on time up to (not including) tick `end`, at its exact deadline.
void run_on_time(TickClock& clock, ManualTime& time, uint64_t end) {
    while (clock.tick_count() < end) {
        time.set(clock.next_deadline());
        REQUIRE(clock.begin_tick(time.now()));
    }
}

} // namespace

TEST_CASE("59.94 Hz runs 10^7 ticks with no drift") {
    const uint64_t start = 123'456'789;
    ManualTime time(start);
    const TimeSource source = time.source();
    TickClock clock(fixed(ntsc), source.now());

    constexpr uint64_t count = 10'000'000;
    uint64_t first_bad = UINT64_MAX;
    TickClock::Tick tick;
    uint64_t exact = 0;
    for (uint64_t k = 0; k < count; ++k) {
        // A sample of ticks is probed a nanosecond early too, which keeps sanitizer builds quick.
        bool ok = true;
        if (k % 64 == 1) {
            time.set(start + exact - 1);
            ok = clock.due(source.now()) == 0;
        }
        time.set(start + exact);
        const uint64_t end = at(ntsc, k + 1);
        ok = ok && clock.due(source.now()) == 1 && clock.begin_tick(source.now(), &tick) && tick.index == k &&
             tick.sim_ns == exact && tick.wall_ns == start + exact && tick.sim_end_ns == end &&
             clock.next_deadline() == start + end;
        exact = end;
        if (!ok && first_bad == UINT64_MAX)
            first_bad = k;
    }
    CHECK_EQ(first_bad, UINT64_MAX);
    CHECK_EQ(clock.tick_count(), count);
    // 10^7 ticks of 1001/60000 s: 166833.333... s, to the nanosecond.
    CHECK_EQ(clock.sim_time_ns(), at(ntsc, count - 1));
    CHECK_EQ(clock.next_deadline() - start, uint64_t{166'833'333'333'333});
    CHECK_EQ(clock.dropped_ticks(), uint64_t{0});
    CHECK_EQ(clock.dropped_ns(), uint64_t{0});
}

TEST_CASE("a rate change mid-tick takes effect exactly at the next boundary") {
    // 60 to 20 Hz, both as whole numbers and as NTSC retraces per tick.
    const sl_rate videos[] = {sixty, ntsc};
    for (const sl_rate video : videos) {
        const sl_rate third = sl_rate_divide(video, 3);
        REQUIRE(sl_rate_is_valid(third));
        const uint64_t start = 1'000;
        ManualTime time(start);
        TickClock clock(fixed(video), start);
        run_on_time(clock, time, 11); // tick 10 is in progress
        const uint64_t boundary = at(video, 11);

        time.advance(5 * ms);
        CHECK(clock.set_rate(third));
        CHECK(!clock.set_rate({0, 1}));                    // invalid: refused, nothing changes
        CHECK_EQ(clock.next_deadline(), start + boundary); // the tick in progress keeps its end
        CHECK_EQ(clock.current().sim_end_ns, boundary);    //
        CHECK(clock.current().rate.num == video.num);      // and its rate
        CHECK_EQ(clock.alpha(start + boundary), 1.0);      // and its alpha
        CHECK_EQ(clock.rate().num, third.num);             // the next tick has the new rate
        time.set(start + boundary - 1);
        CHECK_EQ(clock.due(time.now()), uint32_t{0});

        TickClock::Tick tick;
        for (uint64_t j = 0; j < 30; ++j) {
            time.set(clock.next_deadline());
            REQUIRE(clock.begin_tick(time.now(), &tick));
            CHECK_EQ(tick.index, 11 + j);
            CHECK_EQ(tick.sim_ns, boundary + at(third, j));
            CHECK_EQ(tick.sim_ns, boundary + at(video, 3 * j)); // three video periods per tick, exactly
            CHECK_EQ(tick.wall_ns, start + tick.sim_ns);
            CHECK_EQ(tick.rate_epoch_sim_ns, boundary);
            CHECK_EQ(tick.elapsed_ns, j == 0 ? at(video, 11) - at(video, 10) : at(third, j) - at(third, j - 1));
        }

        // And back to 60 Hz at the next boundary.
        const uint64_t back = boundary + at(third, 30);
        CHECK(clock.set_rate(video));
        for (uint64_t j = 0; j < 5; ++j) {
            time.set(clock.next_deadline());
            REQUIRE(clock.begin_tick(time.now(), &tick));
            CHECK_EQ(tick.sim_ns, back + at(video, j));
        }
    }
}

TEST_CASE("setting the rate a clock runs at keeps its exact grid") {
    // A game sets its frame rate again at the rate already running, as at 1 retrace per tick. Tick 492's deadline
    // stays 492 NTSC periods from the start, not 490's rounded time plus 2 periods, a nanosecond short.
    const uint64_t start = 1'000;
    ManualTime time(start);
    TickClock clock(fixed(ntsc), start);
    run_on_time(clock, time, 490);
    CHECK(clock.set_rate(ntsc));
    CHECK(clock.set_rate({120000, 2002})); // the same rate, written another way
    TickClock::Tick tick;
    for (uint64_t k = 490; k < 1000; ++k) {
        time.set(clock.next_deadline());
        REQUIRE(clock.begin_tick(time.now(), &tick));
        CHECK_EQ(tick.index, k);
        CHECK_EQ(tick.wall_ns, start + at(ntsc, k));
        CHECK_EQ(tick.sim_ns, at(ntsc, k));
    }
}

TEST_CASE("a 2 second stall runs at most 4 ticks back to back and drops the rest") {
    const uint64_t start = 0;
    ManualTime time(start);
    TickClock clock(fixed(sixty), start);
    CHECK_EQ(clock.catch_up_limit(), uint32_t{4});
    run_on_time(clock, time, 10); // ticks 0..9 ran; tick 9 began at W(9)

    time.set(at(sixty, 9) + 2 * second); // the game thread stalls for 2 s inside tick 9
    // Ticks 10..129 are due: 120 of them. Four run, 116 drop.
    CHECK_EQ(clock.due(time.now()), uint32_t{4});
    CHECK_EQ(clock.alpha(time.now()), 1.0);
    TickClock::Tick tick;
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.index, uint64_t{10});
    CHECK_EQ(tick.dropped, uint32_t{116});
    CHECK_EQ(tick.sim_ns, at(sixty, 10)); // simulation time slows instead: no gap
    CHECK_EQ(tick.wall_ns, at(sixty, 126));
    CHECK_EQ(clock.dropped_ticks(), uint64_t{116});
    CHECK_EQ(clock.dropped_ns(), at(sixty, 126) - at(sixty, 10));
    for (uint64_t k = 11; k < 14; ++k) {
        CHECK_EQ(clock.due(time.now()), static_cast<uint32_t>(14 - k));
        REQUIRE(clock.begin_tick(time.now(), &tick));
        CHECK_EQ(tick.dropped, uint32_t{0});
        CHECK_EQ(tick.sim_ns, at(sixty, k));
        CHECK_EQ(tick.wall_ns, at(sixty, k + 116)); // still on the original wall grid
    }
    CHECK_EQ(clock.due(time.now()), uint32_t{0});
    CHECK(!clock.begin_tick(time.now()));
    CHECK_EQ(clock.next_deadline(), at(sixty, 130));
    CHECK(clock.next_deadline() > time.now());

    // Back on time from there.
    run_on_time(clock, time, 20);
    CHECK_EQ(clock.current().sim_ns, at(sixty, 19));
    CHECK_EQ(clock.current().wall_ns, at(sixty, 135));
    CHECK_EQ(clock.dropped_ticks(), uint64_t{116});

    // A limit of one: a stall runs a single tick.
    clock.set_catch_up_limit(1);
    time.advance(second);
    CHECK_EQ(clock.due(time.now()), uint32_t{1});
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(clock.due(time.now()), uint32_t{0});
    clock.set_catch_up_limit(0);
    CHECK_EQ(clock.catch_up_limit(), uint32_t{4});
}

TEST_CASE("paused time is excluded from simulation time") {
    const uint64_t start = 500;
    ManualTime time(start);
    TickClock clock(fixed(ntsc), start);
    run_on_time(clock, time, 5); // tick 4 in progress

    time.set(start + at(ntsc, 4) + 3 * ms);
    const double frozen = clock.alpha(time.now());
    CHECK(frozen > 0.0 && frozen < 1.0);
    clock.pause(time.now());
    clock.pause(time.now() + ms); // a second pause is the same pause
    CHECK(clock.paused());

    time.advance(10 * second);
    CHECK_EQ(clock.due(time.now()), uint32_t{0});
    CHECK(!clock.begin_tick(time.now()));
    CHECK_EQ(clock.next_deadline(), UINT64_MAX);
    CHECK_EQ(clock.alpha(time.now()), frozen);

    clock.resume(time.now());
    clock.resume(time.now() + ms); // and resuming twice changes nothing
    CHECK(!clock.paused());
    CHECK_EQ(clock.paused_ns(), 10 * second);
    CHECK_EQ(clock.alpha(time.now()), frozen); // carries on from where it stopped
    CHECK_EQ(clock.next_deadline(), start + at(ntsc, 5) + 10 * second);
    CHECK_EQ(clock.due(time.now()), uint32_t{0});

    TickClock::Tick tick;
    time.set(clock.next_deadline());
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.index, uint64_t{5});
    CHECK_EQ(tick.sim_ns, at(ntsc, 5));
    CHECK_EQ(tick.elapsed_ns, at(ntsc, 5) - at(ntsc, 4));
    CHECK_EQ(clock.previous().wall_ns, start + at(ntsc, 4) + 10 * second);
    CHECK_EQ(clock.dropped_ticks(), uint64_t{0});

    // A pause while ticks are overdue keeps them due afterward, without dropping any.
    time.advance(at(ntsc, 2) + ms); // ticks 6 and 7 are due
    CHECK_EQ(clock.due(time.now()), uint32_t{2});
    clock.pause(time.now());
    time.advance(5 * second);
    clock.resume(time.now());
    CHECK_EQ(clock.due(time.now()), uint32_t{2});
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.dropped, uint32_t{0});
    CHECK_EQ(tick.sim_ns, at(ntsc, 6));
}

TEST_CASE("alpha runs from 0 at a tick's start to 1 at its end") {
    ManualTime time(0);
    TickClock clock(fixed(ntsc), 0);
    CHECK_EQ(clock.alpha(0), 1.0); // no tick yet: nothing to blend
    TickClock::Tick tick;
    for (uint64_t k = 0; k < 6; ++k) {
        time.set(clock.next_deadline());
        REQUIRE(clock.begin_tick(time.now(), &tick));
        const uint64_t begin = tick.wall_ns;
        const uint64_t end = clock.next_deadline();
        CHECK_EQ(clock.alpha(begin), 0.0);
        CHECK_EQ(clock.alpha(end), 1.0);
        CHECK_EQ(clock.alpha(end + 7 * ms), 1.0); // never extrapolates
        if (begin > 0)
            CHECK_EQ(clock.alpha(begin - 1), 0.0);
        double last = 0.0;
        bool monotonic = true, inside = true;
        for (uint64_t t = begin + 1; t < end; t += 997) {
            const double a = clock.alpha(t);
            monotonic = monotonic && a >= last;
            inside = inside && a > 0.0 && a < 1.0;
            last = a;
        }
        CHECK(monotonic);
        CHECK(inside);
        CHECK_NEAR(clock.alpha(begin + (end - begin) / 2), 0.5, 1e-6);
    }
}

TEST_CASE("shown less a delay is in the current tick, or in the previous one a tick on") {
    ManualTime time(0);
    TickClock clock(fixed(ntsc), 0);
    // No tick yet: 1 and no tick, delayed or not.
    CHECK_EQ(clock.shown(0, 0.25).alpha, 1.0);
    CHECK_EQ(clock.shown(0, 0.25).sim_ns, UINT64_MAX);
    TickClock::Tick tick;
    time.set(clock.next_deadline());
    REQUIRE(clock.begin_tick(time.now(), &tick));
    // The first tick has no tick before it: never below 0.
    CHECK_EQ(clock.shown(tick.wall_ns, 0.25).alpha, 0.0);
    CHECK_EQ(clock.shown(tick.wall_ns, 0.25).sim_ns, tick.sim_ns);
    for (uint64_t k = 1; k < 4; ++k) {
        const uint64_t before = tick.sim_ns;
        time.set(clock.next_deadline());
        REQUIRE(clock.begin_tick(time.now(), &tick));
        const uint64_t begin = tick.wall_ns;
        const uint64_t end = clock.next_deadline();
        for (uint64_t t = begin; t <= end; t += (end - begin) / 16) {
            const double a = clock.alpha(t);
            // No delay: the clock's alpha, in the current tick.
            CHECK_EQ(clock.shown(t, 0.0).alpha, a);
            CHECK_EQ(clock.shown(t, 0.0).sim_ns, tick.sim_ns);
            const TickClock::Shown shown = clock.shown(t, 0.25);
            if (a >= 0.25) {
                CHECK_EQ(shown.alpha, a - 0.25);
                CHECK_EQ(shown.sim_ns, tick.sim_ns);
            } else {
                CHECK_EQ(shown.alpha, 1.0 + a - 0.25);
                CHECK_EQ(shown.sim_ns, before);
            }
        }
        // At the tick's start, three quarters of the way through the tick before; a quarter in, the current tick's
        // start.
        CHECK_EQ(clock.shown(begin, 0.25).alpha, 0.75);
        CHECK_EQ(clock.shown(begin, 0.25).sim_ns, before);
        CHECK_EQ(clock.shown(begin + (end - begin) / 4 + 1, 0.25).sim_ns, tick.sim_ns);
    }
}

TEST_CASE("variable mode reports real elapsed time, clamped") {
    TickClock::Desc desc;
    desc.rate = sixty;
    desc.mode = TickClock::Mode::variable;
    desc.max_elapsed_ns = 50 * ms;
    ManualTime time(1'000);
    TickClock clock(desc, time.now());
    CHECK(clock.mode() == TickClock::Mode::variable);
    CHECK_EQ(clock.max_elapsed_ns(), 50 * ms);

    TickClock::Tick tick;
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.elapsed_ns, uint64_t{0});
    CHECK_EQ(tick.sim_ns, uint64_t{0});
    CHECK_EQ(tick.sim_end_ns, sl_rate_period_ns(sixty));

    time.advance(10 * ms); // the rate paces ticks: none before a period has passed
    CHECK_EQ(clock.due(time.now()), uint32_t{0});
    time.advance(10 * ms);
    CHECK_EQ(clock.due(time.now()), uint32_t{1});
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.elapsed_ns, 20 * ms);
    CHECK_EQ(tick.sim_ns, 20 * ms);

    time.advance(second); // a stall: one tick, with its elapsed time clamped
    CHECK_EQ(clock.due(time.now()), uint32_t{1});
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.elapsed_ns, 50 * ms);
    CHECK_EQ(tick.sim_ns, 70 * ms);
    CHECK_EQ(tick.dropped, uint32_t{0});
    CHECK_EQ(clock.dropped_ticks(), uint64_t{0});
    CHECK_EQ(clock.dropped_ns(), second - 50 * ms);
    CHECK_EQ(clock.due(time.now()), uint32_t{0}); // pacing resumes from here, with no burst
    CHECK(clock.next_deadline() > time.now());
    CHECK(clock.next_deadline() - time.now() <= sl_rate_period_ns(sixty));

    // Paused time is not elapsed time.
    time.advance(5 * ms);
    clock.pause(time.now());
    time.advance(3 * second);
    clock.resume(time.now());
    time.set(clock.next_deadline() > time.now() ? clock.next_deadline() : time.now());
    const uint64_t expected = time.now() - 3 * second - (1'000 + 20 * ms + second);
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.elapsed_ns, expected);
    CHECK_EQ(clock.paused_ns(), 3 * second);

    // The default clamp is catch_up_limit periods.
    desc.max_elapsed_ns = 0;
    const TickClock defaults(desc, 0);
    CHECK_EQ(defaults.max_elapsed_ns(), at(sixty, 4));
}

TEST_CASE("reset starts over and the defaults apply") {
    const TickClock defaults;
    CHECK_EQ(defaults.rate().num, uint32_t{60000});
    CHECK_EQ(defaults.rate().den, uint32_t{1001});
    CHECK(defaults.mode() == TickClock::Mode::fixed);
    CHECK_EQ(defaults.due(0), uint32_t{1});

    ManualTime time(0);
    TickClock clock(fixed(sixty), 0);
    run_on_time(clock, time, 3);
    time.advance(second);
    REQUIRE(clock.begin_tick(time.now()));
    CHECK(clock.dropped_ticks() > 0);
    clock.reset(time.now());
    CHECK_EQ(clock.tick_count(), uint64_t{0});
    CHECK_EQ(clock.dropped_ticks(), uint64_t{0});
    CHECK_EQ(clock.next_deadline(), time.now());
    CHECK_EQ(clock.rate().num, uint32_t{60});
    TickClock::Tick tick;
    REQUIRE(clock.begin_tick(time.now(), &tick));
    CHECK_EQ(tick.index, uint64_t{0});
    CHECK_EQ(tick.sim_ns, uint64_t{0});
}
