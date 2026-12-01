// SPDX-License-Identifier: GPL-3.0-or-later
// The presenter's pacing on manual time: plans and their fallbacks, the limiter's schedule, frame records, and the
// presentation delay.
#include "runtime/pacer.hpp"
#include "runtime/present_delay.hpp"

#include "sl_test.hpp"

#include <cstdint>

using namespace sonar;

namespace {

constexpr uint32_t all = Pacer::swap_fifo | Pacer::swap_mailbox | Pacer::swap_immediate;
constexpr sl_rate hz60 = {60, 1};
constexpr sl_rate hz144 = {144, 1};
constexpr sl_rate none = {0, 0};
constexpr uint64_t ms = 1'000'000;

// Manual time whose sleeps jump to their deadlines and count themselves.
struct FakeClock {
    ManualTime time{1'000 * ms};
    uint32_t sleeps = 0;
    uint64_t last_deadline = 0;

    static void sleep_until(void* self, uint64_t deadline_ns) {
        auto* c = static_cast<FakeClock*>(self);
        ++c->sleeps;
        c->last_deadline = deadline_ns;
        if (deadline_ns > c->time.now())
            c->time.set(deadline_ns);
    }
    Clock clock() { return {time.source(), sleep_until, this, true}; }
};

bool same(sl_rate a, sl_rate b) { return a.num == b.num && a.den == b.den; }

} // namespace

TEST_CASE("pacer: each mode's plan, and its fallbacks") {
    using P = Pacer;
    auto plan = [](sl_window_pacing mode, uint32_t swaps, sl_rate limit = none, sl_rate refresh = hz144) {
        return P::plan(mode, swaps, limit, refresh);
    };

    P::Plan p = plan(SL_WINDOW_PACING_VSYNC, all);
    CHECK_EQ(p.swap, P::swap_fifo);
    CHECK(same(p.limit, none));
    p = plan(SL_WINDOW_PACING_VSYNC, P::swap_immediate);
    CHECK_EQ(p.swap, P::swap_immediate);
    CHECK(same(p.limit, hz144));
    p = plan(SL_WINDOW_PACING_VSYNC, P::swap_mailbox | P::swap_immediate);
    CHECK_EQ(p.swap, P::swap_mailbox);
    CHECK(same(p.limit, hz144));

    p = plan(SL_WINDOW_PACING_MAILBOX, all);
    CHECK_EQ(p.swap, P::swap_mailbox);
    CHECK(same(p.limit, none));
    // Without mailbox: FIFO, with the limiter so it never queues images ahead.
    p = plan(SL_WINDOW_PACING_MAILBOX, P::swap_fifo | P::swap_immediate);
    CHECK_EQ(p.swap, P::swap_fifo);
    CHECK(same(p.limit, hz144));
    p = plan(SL_WINDOW_PACING_MAILBOX, P::swap_immediate);
    CHECK_EQ(p.swap, P::swap_immediate);
    CHECK(same(p.limit, hz144));

    p = plan(SL_WINDOW_PACING_IMMEDIATE, all);
    CHECK_EQ(p.swap, P::swap_immediate);
    CHECK(same(p.limit, none));
    CHECK_EQ(plan(SL_WINDOW_PACING_IMMEDIATE, P::swap_fifo | P::swap_mailbox).swap, P::swap_mailbox);
    CHECK_EQ(plan(SL_WINDOW_PACING_IMMEDIATE, P::swap_fifo).swap, P::swap_fifo);

    p = plan(SL_WINDOW_PACING_LIMITER, all, {100, 1});
    CHECK_EQ(p.swap, P::swap_immediate);
    CHECK(same(p.limit, {100, 1}));
    // No rate given: the display's.
    CHECK(same(plan(SL_WINDOW_PACING_LIMITER, all).limit, hz144));
    CHECK_EQ(plan(SL_WINDOW_PACING_LIMITER, P::swap_fifo, {100, 1}).swap, P::swap_fifo);

    // An unknown refresh rate counts as 60 Hz; a target with no swap modes presents at once.
    p = P::plan(SL_WINDOW_PACING_VSYNC, 0, none, none);
    CHECK_EQ(p.swap, P::swap_immediate);
    CHECK(same(p.limit, hz60));
}

TEST_CASE("pacer: a frame's period, dynamic resolution's target") {
    using P = Pacer;
    constexpr sl_rate hz30 = {30, 1};
    // A 144 Hz limiter, whatever the refresh.
    CHECK_EQ(P::frame_ns(P::plan(SL_WINDOW_PACING_LIMITER, all, hz144, hz60), hz60, none), uint64_t{6944444});
    // FIFO at a 60 Hz refresh, and at an unknown one, taken as 60 Hz.
    CHECK_EQ(P::frame_ns(P::plan(SL_WINDOW_PACING_VSYNC, all, none, hz60), hz60, none), uint64_t{16666666});
    CHECK_EQ(P::frame_ns(P::plan(SL_WINDOW_PACING_VSYNC, all, none, none), none, none), uint64_t{16666666});
    // Interpolation off, 30 Hz ticks at a 60 Hz refresh: a frame a tick.
    CHECK_EQ(P::frame_ns(P::plan(SL_WINDOW_PACING_VSYNC, all, none, hz60), hz60, hz30), uint64_t{33333333});
    // Ticks faster than the display leave the display's period.
    CHECK_EQ(P::frame_ns(P::plan(SL_WINDOW_PACING_VSYNC, all, none, hz60), hz60, hz144), uint64_t{16666666});
}

TEST_CASE("pacer: without a limiter frames begin at once") {
    FakeClock fake;
    Pacer pacer(fake.clock());
    pacer.set_plan({Pacer::swap_fifo, none});
    for (int i = 0; i < 4; ++i) {
        const uint64_t now = fake.time.now();
        CHECK_EQ(pacer.wait_for_present(), now);
        fake.time.advance(3 * ms);
        pacer.presented(fake.time.now(), fake.time.now(), 1.0f);
    }
    CHECK_EQ(fake.sleeps, 0u);
}

TEST_CASE("pacer: a frame that showed nothing holds the next to the refresh rate") {
    FakeClock fake;
    Pacer pacer(fake.clock());
    pacer.set_plan(Pacer::plan(SL_WINDOW_PACING_VSYNC, all, none, {100, 1})); // 10 ms
    REQUIRE(same(pacer.plan().refresh, {100, 1}));
    // Shown: the swap paced it, so the next frame begins at once.
    pacer.wait_for_present();
    fake.time.advance(1 * ms);
    pacer.presented(fake.time.now(), fake.time.now(), 1.0f, true);
    uint64_t begin = fake.time.now();
    CHECK_EQ(pacer.wait_for_present(), begin);
    CHECK_EQ(fake.sleeps, 0u);
    // Nothing shown, a minimized window's or a failed present: the next frame begins a refresh period after it.
    fake.time.advance(1 * ms);
    pacer.presented(fake.time.now(), fake.time.now(), 1.0f, false);
    CHECK_EQ(pacer.wait_for_present(), begin + 10 * ms);
    CHECK_EQ(fake.sleeps, 1u);
    begin += 10 * ms;
    // Later than that: at once.
    fake.time.advance(12 * ms);
    pacer.presented(fake.time.now(), fake.time.now(), 1.0f, false);
    CHECK_EQ(pacer.wait_for_present(), begin + 12 * ms);
    CHECK_EQ(fake.sleeps, 1u);
    sl_window_frame_record r[1];
    REQUIRE_EQ(pacer.records(r, 1), 3u); // three held, the latest written
    CHECK_EQ(r[0].wait_ns, 9 * ms);      // the frame that waited
    // Shown again: no wait.
    fake.time.advance(1 * ms);
    pacer.presented(fake.time.now(), fake.time.now(), 1.0f, true);
    CHECK_EQ(pacer.wait_for_present(), fake.time.now());
    CHECK_EQ(fake.sleeps, 1u);
    // An unknown refresh rate counts as 60 Hz.
    pacer.set_plan({Pacer::swap_fifo, none});
    begin = fake.time.now();
    pacer.presented(fake.time.now(), fake.time.now(), 1.0f, false);
    CHECK_EQ(pacer.wait_for_present(), begin + 16666666);
    // A limiter slower than the display keeps its schedule.
    FakeClock limited;
    Pacer paced(limited.clock());
    paced.set_plan(Pacer::plan(SL_WINDOW_PACING_LIMITER, all, {50, 1}, {100, 1})); // 20 ms
    const uint64_t start = paced.wait_for_present();
    limited.time.advance(1 * ms);
    paced.presented(limited.time.now(), limited.time.now(), 1.0f, false);
    CHECK_EQ(paced.wait_for_present(), start + 20 * ms);
    // A faster one waits for the refresh too, and once a frame shows its schedule starts again from there.
    FakeClock fast;
    Pacer quick(fast.clock());
    quick.set_plan(Pacer::plan(SL_WINDOW_PACING_LIMITER, all, {1000, 1}, {100, 1})); // 1 ms
    const uint64_t first = quick.wait_for_present();
    fast.time.advance(1 * ms);
    quick.presented(fast.time.now(), fast.time.now(), 1.0f, false);
    CHECK_EQ(quick.wait_for_present(), first + 10 * ms);
    quick.presented(fast.time.now(), fast.time.now(), 1.0f, true);
    CHECK_EQ(quick.wait_for_present(), first + 10 * ms);
    fast.time.advance(1 * ms / 2);
    quick.presented(fast.time.now(), fast.time.now(), 1.0f, true);
    CHECK_EQ(quick.wait_for_present(), first + 11 * ms);
    CHECK_EQ(fast.sleeps, 2u);
}

TEST_CASE("pacer: the limiter holds an exact cadence") {
    FakeClock fake;
    Pacer pacer(fake.clock());
    const sl_rate ntsc = {60000, 1001};
    pacer.set_plan({Pacer::swap_immediate, ntsc});
    const uint64_t start = fake.time.now();
    for (uint64_t n = 0; n < 600; ++n) {
        const uint64_t begin = pacer.wait_for_present();
        // Every frame begins on the schedule, whatever the work before it took: no drift over ten seconds.
        CHECK_EQ(begin, start + sl_rate_time_ns(ntsc, n));
        fake.time.advance(2 * ms + n % 5 * ms);
        pacer.presented(fake.time.now(), fake.time.now(), 0.5f);
    }
    CHECK_EQ(fake.sleeps, 599u);
}

TEST_CASE("pacer: a late frame begins at once, a stall restarts the schedule") {
    FakeClock fake;
    Pacer pacer(fake.clock());
    pacer.set_plan({Pacer::swap_immediate, {100, 1}}); // 10 ms
    const uint64_t start = fake.time.now();
    CHECK_EQ(pacer.wait_for_present(), start);

    // 15 ms of work: frame 1 was due at 10 ms, so it begins late and frame 2 keeps its time.
    fake.time.advance(15 * ms);
    CHECK_EQ(pacer.wait_for_present(), start + 15 * ms);
    fake.time.advance(1 * ms);
    CHECK_EQ(pacer.wait_for_present(), start + 20 * ms);

    // A 50 ms stall: more than a period late, so the schedule restarts where the stall ended.
    fake.time.advance(50 * ms);
    const uint64_t resumed = fake.time.now();
    CHECK_EQ(pacer.wait_for_present(), resumed);
    CHECK_EQ(pacer.wait_for_present(), resumed + 10 * ms);
    CHECK_EQ(pacer.wait_for_present(), resumed + 20 * ms);

    // A new rate restarts it too.
    fake.time.advance(3 * ms);
    pacer.set_plan({Pacer::swap_immediate, {50, 1}});
    const uint64_t replanned = fake.time.now();
    CHECK_EQ(pacer.wait_for_present(), replanned);
    CHECK_EQ(pacer.wait_for_present(), replanned + 20 * ms);
}

TEST_CASE("pacer: records hold each frame's times and alpha") {
    FakeClock fake;
    Pacer pacer(fake.clock());
    pacer.set_plan({Pacer::swap_immediate, {100, 1}});
    sl_window_frame_record r[8];
    CHECK_EQ(pacer.records(r, 8), 0u);

    for (int i = 0; i < 3; ++i) {
        fake.time.advance(4 * ms); // work before the frame
        pacer.wait_for_present();
        fake.time.advance(3 * ms); // building the frame
        const uint64_t submit = fake.time.now();
        fake.time.advance(1 * ms); // the present call
        pacer.presented(submit, fake.time.now(), 0.25f * static_cast<float>(i));
    }
    REQUIRE_EQ(pacer.records(r, 8), 3u);
    for (uint32_t i = 0; i < 3; ++i) {
        CHECK_EQ(r[i].index, uint64_t{i});
        CHECK_EQ(r[i].cpu_ns, 3 * ms);
        CHECK_EQ(r[i].gpu_ns, 0u);
        CHECK_EQ(r[i].present_ns, r[i].start_ns + 4 * ms);
        CHECK_EQ(r[i].alpha, 0.25f * static_cast<float>(i));
    }
    // The first frame began at once; the others waited 2 ms for the limiter, so presents are 10 ms apart.
    CHECK_EQ(r[0].wait_ns, 0u);
    CHECK_EQ(r[0].interval_ns, 0u);
    CHECK_EQ(r[1].wait_ns, 2 * ms);
    CHECK_EQ(r[1].interval_ns, 10 * ms);
    CHECK_EQ(r[2].interval_ns, 10 * ms);

    // A smaller buffer gets the newest; the count is still every one held.
    REQUIRE_EQ(pacer.records(r, 2), 3u);
    CHECK_EQ(r[0].index, 1u);
    CHECK_EQ(r[1].index, 2u);
}

TEST_CASE("pacer: a frame presented without a begin begins at its submit") {
    FakeClock fake;
    Pacer pacer(fake.clock());
    pacer.set_plan({Pacer::swap_immediate, {100, 1}});
    pacer.wait_for_present();
    fake.time.advance(3 * ms);
    pacer.presented(fake.time.now(), fake.time.now(), 1.0f);
    // The next frame skips wait_for_present: nothing of the last frame's begin carries over.
    fake.time.advance(20 * ms);
    const uint64_t submit = fake.time.now();
    fake.time.advance(1 * ms);
    pacer.presented(submit, fake.time.now(), 0.5f);
    sl_window_frame_record r[2];
    REQUIRE_EQ(pacer.records(r, 2), 2u);
    CHECK_EQ(r[1].start_ns, submit);
    CHECK_EQ(r[1].cpu_ns, 0u);
    CHECK_EQ(r[1].wait_ns, 0u);
    CHECK_EQ(r[1].present_ns, submit + 1 * ms);
    CHECK_EQ(r[1].interval_ns, 21 * ms);
}

TEST_CASE("pacer: the records ring keeps the latest frames") {
    FakeClock fake;
    Pacer pacer(fake.clock());
    const uint32_t frames = SL_WINDOW_FRAME_RECORDS * 2 + 10;
    for (uint32_t i = 0; i < frames; ++i) {
        pacer.wait_for_present();
        fake.time.advance(1 * ms);
        pacer.presented(fake.time.now(), fake.time.now(), 1.0f);
    }
    CHECK_EQ(pacer.frame_count(), uint64_t{frames});
    static sl_window_frame_record r[SL_WINDOW_FRAME_RECORDS + 4];
    REQUIRE_EQ(pacer.records(r, SL_WINDOW_FRAME_RECORDS + 4), uint32_t{SL_WINDOW_FRAME_RECORDS});
    for (uint32_t i = 0; i < SL_WINDOW_FRAME_RECORDS; ++i) {
        CHECK_EQ(r[i].index, uint64_t{frames - SL_WINDOW_FRAME_RECORDS + i});
        CHECK_EQ(r[i].interval_ns, 1 * ms);
    }
    CHECK_EQ(pacer.records(nullptr, 4), uint32_t{SL_WINDOW_FRAME_RECORDS}); // the count alone
}

TEST_CASE("pacer: the presentation delay follows the frames' times, inside its cap") {
    PresentDelay delay;
    CHECK_EQ(delay.target(), 0.0); // none measured: no delay
    // The longest of the kept times, not their latest.
    delay.submitted(0.05);
    delay.submitted(0.12);
    delay.submitted(0.03);
    CHECK_EQ(delay.target(), 0.12);
    // At most a quarter of a tick, and never below 0.
    delay.submitted(0.9);
    CHECK_EQ(delay.target(), PresentDelay::most);
    delay.clear();
    delay.submitted(-0.5);
    CHECK_EQ(delay.target(), 0.0);
    // A long time leaves after the kept count of others.
    delay.submitted(0.2);
    for (uint32_t i = 0; i + 1 < PresentDelay::kept; ++i)
        delay.submitted(0.04);
    CHECK_EQ(delay.target(), 0.2);
    delay.submitted(0.04);
    CHECK_EQ(delay.target(), 0.04);

    // Eased: up by at most an eighth of the ticks between presents, down by a thirty-second, never past the target.
    CHECK_EQ(PresentDelay::ease(0.0, 0.2, 0.25), 0.25 * PresentDelay::rise);
    CHECK_EQ(PresentDelay::ease(0.0, 0.2, 4.0), 0.2);
    CHECK_EQ(PresentDelay::ease(0.2, 0.0, 0.25), 0.2 - 0.25 * PresentDelay::fall);
    CHECK_EQ(PresentDelay::ease(0.2, 0.1, 8.0), 0.1);
    CHECK_EQ(PresentDelay::ease(0.1, 0.1, 1.0), 0.1);
    // Over a run of presents a quarter tick apart, the shown time (the present's less the delay) never runs back.
    double d = 0.0, last = -1.0;
    bool forward = true;
    for (uint32_t i = 0; i < 400; ++i) {
        const double target = (i / 50) % 2 ? 0.0 : PresentDelay::most;
        d = PresentDelay::ease(d, target, 0.25);
        const double shown = i * 0.25 - d;
        forward = forward && shown > last;
        last = shown;
        CHECK(d >= 0.0);
        CHECK(d <= PresentDelay::most);
    }
    CHECK(forward);
}
