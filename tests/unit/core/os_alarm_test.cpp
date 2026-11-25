// SPDX-License-Identifier: GPL-3.0-or-later
// Alarms and sleeps under virtual time: order by due time then creation, periodic alarms without drift, catch-up,
// alarms that re-arm or cancel themselves, the clock offset, and one alarm on the host clock.
#include "os/hold.h"
#include "os/time_source.hpp"
#include "os_test_util.hpp"

#include <sonar/alloc.h>
#include <sonar/dev/alloc.h>

#include <atomic>
#include <chrono>
#include <thread>

using namespace os_test;

namespace {

// The CPU model in deterministic mode on a ManualTime, with the time base starting at 0 (2000-01-01).
struct VirtualOs {
    explicit VirtualOs(uint32_t hz = 0) {
        sonar::TimeSource source = time.source();
        sl_os_desc desc{};
        desc.deterministic = 1;
        desc.time_base_hz = hz;
        desc.time_fn = source.now_ns;
        desc.time_user = source.user;
        sl_os_calendar start{};
        start.year = 2000;
        start.month = 1;
        start.day = 1;
        desc.start_calendar = &start;
        started = sl_os_start(&desc) == SL_OK;
    }
    ~VirtualOs() { sl_os_stop(); }

    // Moves time to the start of time base tick `tick` with no game thread running, and delivers what is due.
    void run_to(uint64_t tick) {
        sl_os_hold_begin();
        time.set(sl_os_ticks_to_ns(tick));
        sl_os_irq_dispatch();
        sl_os_hold_end();
    }

    sonar::ManualTime time;
    bool started = false;
};

struct Fired {
    Log* log;
    int id;
};

void log_alarm(sl_os_alarm, void* user) {
    auto* f = static_cast<Fired*>(user);
    f->log->add(f->id);
}

sl_os_alarm make_alarm(sl_os_alarm_fn fn, void* user) {
    sl_os_alarm_desc desc{};
    desc.fn = fn;
    desc.user = user;
    return sl_os_alarm_create(&desc);
}

} // namespace

TEST_CASE("alarms fire in order of due time, then creation order, never early") {
    VirtualOs os;
    REQUIRE(os.started);
    Log log;
    Fired a{&log, 1}, b{&log, 2}, c{&log, 3}, d{&log, 4}, e{&log, 5};
    const sl_os_alarm alarm_a = make_alarm(log_alarm, &a);
    const sl_os_alarm alarm_b = make_alarm(log_alarm, &b);
    const sl_os_alarm alarm_c = make_alarm(log_alarm, &c);
    const sl_os_alarm alarm_d = make_alarm(log_alarm, &d);
    const sl_os_alarm alarm_e = make_alarm(log_alarm, &e);
    sl_os_alarm_set(alarm_c, 100, 0);
    sl_os_alarm_set(alarm_a, 100, 0);
    sl_os_alarm_set(alarm_d, 50, 0);
    sl_os_alarm_set(alarm_b, 50, 0);
    sl_os_alarm_set(alarm_e, 101, 0);
    CHECK_EQ(sl_os_alarm_due(alarm_a), uint64_t{100});
    os.run_to(49);
    CHECK_EQ(log.count, 0);
    os.run_to(100);
    CHECK(log.equals({2, 4, 1, 3}));
    CHECK_EQ(sl_os_alarm_due(alarm_a), uint64_t{0});
    CHECK_EQ(sl_os_alarm_due(alarm_e), uint64_t{101});
    CHECK_EQ(sl_os_alarm_cancel(alarm_e), SL_OK);
    os.run_to(1000);
    CHECK(log.equals({2, 4, 1, 3}));
    for (sl_os_alarm alarm : {alarm_a, alarm_b, alarm_c, alarm_d, alarm_e})
        sl_os_alarm_destroy(alarm);
    CHECK_EQ(sl_os_alarm_set(alarm_a, 1, 0), SL_ERROR_NOT_FOUND);
}

namespace {

struct Periodic {
    uint64_t start;
    uint64_t period;
    uint64_t fires = 0;
    uint64_t wrong_due = 0;
    int not_in_interrupt = 0;
};

void periodic_fired(sl_os_alarm alarm, void* user) {
    auto* p = static_cast<Periodic*>(user);
    ++p->fires;
    // Re-armed before the callback, from the occurrence count: never from "now", so it never drifts.
    if (sl_os_alarm_due(alarm) != p->start + p->fires * p->period)
        ++p->wrong_due;
    if (!sl_os_is_irq_active())
        ++p->not_in_interrupt;
}

} // namespace

TEST_CASE("a periodic alarm fires at start + n * period for every n, without drift") {
    for (uint32_t hz : {SL_OS_TIME_BASE_GAMECUBE, SL_OS_TIME_BASE_WII}) {
        VirtualOs os(hz);
        REQUIRE(os.started);
        Periodic p{1234, hz / 1000 * 1000 / 5994 * 100 + 7}; // about 59.94 Hz, deliberately not a divisor
        const sl_os_alarm alarm = make_alarm(periodic_fired, &p);
        sl_os_alarm_set(alarm, p.start, p.period);
        uint64_t ns = 0;
        const uint64_t before = sl_mem_stats().allocations;
        for (int frame = 0; frame < 3000; ++frame) {
            ns += 16'683'333; // a 59.94 Hz host frame in whole nanoseconds
            sl_os_hold_begin();
            os.time.set(ns);
            sl_os_irq_dispatch();
            sl_os_hold_end();
        }
        CHECK_EQ(sl_mem_stats().allocations - before, uint64_t{0});
        const uint64_t now = sl_os_ns_to_ticks(ns);
        CHECK_EQ(p.fires, (now - p.start) / p.period + 1);
        CHECK_EQ(p.wrong_due, uint64_t{0});
        CHECK_EQ(p.not_in_interrupt, 0);
        CHECK_EQ(sl_os_alarm_due(alarm), p.start + p.fires * p.period);
        sl_os_alarm_destroy(alarm);
    }
}

TEST_CASE("a late periodic alarm catches up on every missed occurrence") {
    VirtualOs os;
    Periodic p{10, 10};
    const sl_os_alarm alarm = make_alarm(periodic_fired, &p);
    sl_os_alarm_set(alarm, 10, 10);
    os.run_to(55);
    CHECK_EQ(p.fires, uint64_t{5});
    CHECK_EQ(sl_os_alarm_due(alarm), uint64_t{60});
    os.run_to(60);
    CHECK_EQ(p.fires, uint64_t{6});
    CHECK_EQ(p.wrong_due, uint64_t{0});
    sl_os_alarm_destroy(alarm);
}

namespace {

struct SelfArm {
    Log* log;
    int remaining;
};

void rearm_self(sl_os_alarm alarm, void* user) {
    auto* s = static_cast<SelfArm*>(user);
    s->log->add(static_cast<int>(sl_os_get_ticks()));
    if (--s->remaining > 0)
        sl_os_alarm_set_in(alarm, 5, 0);
}

void cancel_self(sl_os_alarm alarm, void* user) {
    static_cast<Log*>(user)->add(-1);
    sl_os_alarm_cancel(alarm);
}

} // namespace

TEST_CASE("an alarm may set or cancel itself from its own callback") {
    VirtualOs os;
    Log log;
    SelfArm s{&log, 3};
    const sl_os_alarm one_shot = make_alarm(rearm_self, &s);
    sl_os_alarm_set(one_shot, 10, 0);
    const sl_os_alarm periodic = make_alarm(cancel_self, &log);
    sl_os_alarm_set(periodic, 12, 1);
    for (uint64_t tick = 0; tick <= 40; ++tick)
        os.run_to(tick);
    CHECK(log.equals({10, -1, 15, 20}));
    sl_os_alarm_destroy(one_shot);
    sl_os_alarm_destroy(periodic);
}

namespace {

struct Sleeper {
    Log* log;
    uint64_t ticks;
};

void* sleep_then_log(void* arg) {
    auto* s = static_cast<Sleeper*>(arg);
    sl_os_thread_sleep(s->ticks);
    s->log->add(static_cast<int>(sl_os_get_ticks()));
    return nullptr;
}

} // namespace

TEST_CASE("a sleeping thread wakes at the first delivery at or after its time") {
    VirtualOs os;
    Log log;
    Sleeper s{&log, 1000};
    Sleeper s2{&log, 999};
    const sl_os_thread t = make_thread(sleep_then_log, &s, 1);
    const sl_os_thread t2 = make_thread(sleep_then_log, &s2, 2);
    sl_os_thread_start(t); // the token is free: it runs at once and sleeps
    sl_os_thread_start(t2);
    os.run_to(998);
    sl_os_thread_info info{};
    sl_os_thread_get_info(t, &info);
    CHECK_EQ(info.state, SL_OS_THREAD_WAITING);
    os.run_to(1003);
    finish(t);
    finish(t2);
    CHECK(log.equals({1003, 1003}));
}

TEST_CASE("setting the clock moves the time base but not pending alarms") {
    VirtualOs os;
    Log log;
    Fired f{&log, 1};
    const sl_os_alarm alarm = make_alarm(log_alarm, &f);
    sl_os_alarm_set(alarm, 100, 0);
    CHECK_EQ(sl_os_set_ticks(1'000'000), SL_OK);
    CHECK_EQ(sl_os_get_ticks(), uint64_t{1'000'000});
    CHECK_EQ(sl_os_alarm_due(alarm), uint64_t{1'000'100});
    sl_os_settings settings{};
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.clock_offset_ticks, int64_t{1'000'000});
    os.run_to(100); // system ticks
    CHECK(log.equals({1}));
    CHECK_EQ(sl_os_get_ticks(), uint64_t{1'000'100});
    sl_os_set_ticks(5); // backward
    CHECK_EQ(sl_os_get_ticks(), uint64_t{5});
    sl_os_alarm_set(alarm, 10, 0); // public time: five ticks from now
    os.run_to(104);
    CHECK_EQ(log.count, 1);
    os.run_to(105);
    CHECK(log.equals({1, 1}));
    settings.clock_offset_ticks = 0;
    sl_os_settings_set(&settings);
    sl_os_alarm_destroy(alarm);
}

TEST_CASE("deterministic mode delivers nothing between fixed points") {
    VirtualOs os;
    Log log;
    Fired f{&log, 1};
    const sl_os_alarm alarm = make_alarm(log_alarm, &f);
    sl_os_alarm_set(alarm, 10, 0);
    os.time.set(sl_os_ticks_to_ns(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK_EQ(log.count, 0);
    CHECK_EQ(sl_os_irq_dispatch(), SL_OK);
    CHECK(log.equals({1}));
    sl_os_alarm_destroy(alarm);
}

namespace {

void flag_alarm(sl_os_alarm, void* user) { static_cast<std::atomic<int>*>(user)->fetch_add(1); }

} // namespace

TEST_CASE("normal mode: os's service thread fires alarms on the host clock") {
    Os os;
    std::atomic<int> fired{0};
    const sl_os_alarm alarm = make_alarm(flag_alarm, &fired);
    const uint64_t start = sl_os_get_ticks();
    sl_os_alarm_set_in(alarm, sl_os_ns_to_ticks(2'000'000), 0);
    for (int i = 0; i < 5000 && fired.load() == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK_EQ(fired.load(), 1);
    CHECK(sl_os_get_ticks() - start >= sl_os_ns_to_ticks(2'000'000));
    sl_os_alarm_destroy(alarm);
}
