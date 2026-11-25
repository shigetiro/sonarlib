// SPDX-License-Identifier: GPL-3.0-or-later
// The Dolphin SDK's threads, mutexes, conditions, thread queues and alarms on core os: threads start suspended and
// run at the SDK's priorities, end their bindings at a join or when detached, mutexes keep the SDK's owner and
// count, and alarms keep the SDK's fields as they fire.
#include <sonar/kit/dolphin_os/dolphin_os.h>

#include "boot.hpp"
#include "sl_test.hpp"

#include <cstdint>
#include <initializer_list>

using dolphin_os_test::Boot;

namespace {

// Stands in for a game's OSThread, which the kit knows only by its address.
struct GameThread {
    unsigned char context[64];
};

void* as_value(int value) { return reinterpret_cast<void*>(static_cast<intptr_t>(value)); }

// Written by game threads and interrupt context, read by the test once it holds the token again.
struct Log {
    int entries[32] = {};
    int count = 0;
    void add(int value) {
        if (count < 32)
            entries[count++] = value;
    }
    bool is(std::initializer_list<int> expected) const {
        if (static_cast<int>(expected.size()) != count)
            return false;
        int i = 0;
        for (int value : expected)
            if (entries[i++] != value)
                return false;
        return true;
    }
};

struct Job {
    Log* log;
    int id;
    void* self = nullptr;
    int32_t state = 0;
};

void* run_job(void* arg) {
    auto* job = static_cast<Job*>(arg);
    job->self = sl_dolphin_os_thread_current();
    job->state = sl_dolphin_os_thread_state(job->self);
    job->log->add(job->id);
    return as_value(job->id * 10);
}

struct Sleeper {
    sl_dolphin_os_thread_queue* queue;
    Log* log;
    int id;
};

void* sleep_then_log(void* arg) {
    auto* s = static_cast<Sleeper*>(arg);
    sl_dolphin_os_thread_sleep(s->queue);
    s->log->add(s->id);
    return nullptr;
}

struct Contender {
    sl_dolphin_os_mutex* mutex;
    Log* log;
    int tried = -1;
    void* owner = nullptr;
    int32_t count = 0;
};

void* contend(void* arg) {
    auto* c = static_cast<Contender*>(arg);
    c->tried = sl_dolphin_os_mutex_try_lock(c->mutex);
    sl_dolphin_os_mutex_lock(c->mutex);
    c->owner = c->mutex->thread;
    c->count = c->mutex->count;
    c->log->add(1);
    sl_dolphin_os_mutex_unlock(c->mutex);
    return nullptr;
}

struct Waiter {
    sl_dolphin_os_mutex* mutex;
    sl_dolphin_os_cond* cond;
    Log* log;
    void* owner = nullptr;
    int32_t count = 0;
};

void* wait_on_cond(void* arg) {
    auto* w = static_cast<Waiter*>(arg);
    sl_dolphin_os_mutex_lock(w->mutex);
    sl_dolphin_os_mutex_lock(w->mutex);
    w->log->add(1);
    sl_dolphin_os_cond_wait(w->cond, w->mutex);
    w->owner = w->mutex->thread;
    w->count = w->mutex->count;
    w->log->add(3);
    sl_dolphin_os_mutex_unlock(w->mutex);
    sl_dolphin_os_mutex_unlock(w->mutex);
    return nullptr;
}

// A game's alarm with its own state after it, as Animal Crossing's timers embed an OSAlarm first.
struct Timer {
    sl_dolphin_os_alarm alarm;
    Log* log;
    int id;
    int rearm = 0;
    void* context = as_value(-1);
    int64_t fire = -1;
    sl_dolphin_os_alarm_handler handler = nullptr;
};

void on_timer(void* alarm, void* context) {
    auto* t = static_cast<Timer*>(alarm);
    t->log->add(t->id);
    t->context = context;
    t->fire = t->alarm.fire;
    t->handler = t->alarm.handler;
    if (t->rearm > 0) {
        --t->rearm;
        sl_dolphin_os_alarm_set(&t->alarm, 10, on_timer);
    }
}

} // namespace

TEST_CASE("a created thread starts suspended and runs at the SDK's priority") {
    Boot boot;
    REQUIRE(boot.attached);
    GameThread main_thread{}, urgent{}, idle{};
    REQUIRE(sl_dolphin_os_thread_bind_current(&main_thread, 16));
    CHECK(sl_dolphin_os_thread_current() == &main_thread);
    CHECK_EQ(sl_dolphin_os_thread_state(&main_thread), SL_DOLPHIN_OS_THREAD_RUNNING);
    CHECK_EQ(sl_dolphin_os_thread_priority(&main_thread), 16);

    Log log;
    Job a{&log, 1}, b{&log, 2};
    REQUIRE(sl_dolphin_os_thread_create(&urgent, run_job, &a, 10));
    REQUIRE(sl_dolphin_os_thread_create(&idle, run_job, &b, 20));
    CHECK_EQ(sl_dolphin_os_thread_state(&urgent), SL_DOLPHIN_OS_THREAD_READY);
    CHECK_EQ(sl_dolphin_os_thread_is_terminated(&urgent), 0);
    CHECK_EQ(sl_dolphin_os_thread_priority(&urgent), 10);
    CHECK_EQ(sl_dolphin_os_thread_count(), 3);

    CHECK_EQ(sl_dolphin_os_thread_suspend(&urgent), 1);
    CHECK_EQ(sl_dolphin_os_thread_resume(&urgent), 2);
    CHECK_EQ(log.count, 0);
    // Less urgent than the caller, so it waits.
    CHECK_EQ(sl_dolphin_os_thread_resume(&idle), 1);
    CHECK_EQ(log.count, 0);
    // More urgent, so it runs before the resume returns.
    CHECK_EQ(sl_dolphin_os_thread_resume(&urgent), 1);
    CHECK(log.is({1}));
    CHECK(a.self == &urgent);
    CHECK_EQ(a.state, SL_DOLPHIN_OS_THREAD_RUNNING);
    CHECK_EQ(sl_dolphin_os_thread_state(&urgent), SL_DOLPHIN_OS_THREAD_MORIBUND);
    CHECK_EQ(sl_dolphin_os_thread_is_terminated(&urgent), 1);

    void* value = nullptr;
    CHECK_EQ(sl_dolphin_os_thread_join(&urgent, &value), 1);
    CHECK(value == as_value(10));
    CHECK_EQ(sl_dolphin_os_thread_state(&urgent), 0);
    CHECK_EQ(sl_dolphin_os_thread_is_terminated(&urgent), 1);
    CHECK_EQ(sl_dolphin_os_thread_join(&urgent, &value), 0);
    CHECK_EQ(sl_dolphin_os_thread_resume(&urgent), -1);

    // Joining waits for the less urgent thread to run.
    CHECK_EQ(sl_dolphin_os_thread_join(&idle, &value), 1);
    CHECK(log.is({1, 2}));
    CHECK(value == as_value(20));
    CHECK_EQ(sl_dolphin_os_thread_count(), 1);
}

TEST_CASE("threads sleep on a thread queue until a wakeup, and a suspended one waits for its resume") {
    Boot boot;
    REQUIRE(boot.attached);
    GameThread main_thread{}, first{}, second{};
    REQUIRE(sl_dolphin_os_thread_bind_current(&main_thread, 16));
    sl_dolphin_os_thread_queue queue{};  // never initialized, as a zeroed one works on the console
    sl_dolphin_os_thread_wakeup(&queue); // nobody sleeps yet
    Log log;
    Sleeper a{&queue, &log, 1}, b{&queue, &log, 2};
    REQUIRE(sl_dolphin_os_thread_create(&first, sleep_then_log, &a, 10));
    REQUIRE(sl_dolphin_os_thread_create(&second, sleep_then_log, &b, 11));
    CHECK_EQ(sl_dolphin_os_thread_resume(&second), 1);
    CHECK_EQ(sl_dolphin_os_thread_resume(&first), 1);
    CHECK_EQ(sl_dolphin_os_thread_state(&first), SL_DOLPHIN_OS_THREAD_WAITING);
    CHECK_EQ(sl_dolphin_os_thread_state(&second), SL_DOLPHIN_OS_THREAD_WAITING);
    CHECK_EQ(log.count, 0);

    CHECK_EQ(sl_dolphin_os_thread_suspend(&first), 0);
    sl_dolphin_os_thread_wakeup(&queue);
    CHECK(log.is({2}));
    CHECK_EQ(sl_dolphin_os_thread_resume(&first), 1);
    CHECK(log.is({2, 1}));
    CHECK_EQ(sl_dolphin_os_thread_join(&first, nullptr), 1);
    CHECK_EQ(sl_dolphin_os_thread_join(&second, nullptr), 1);
}

TEST_CASE("cancelled and detached threads end as the SDK's did") {
    Boot boot;
    REQUIRE(boot.attached);
    GameThread main_thread{}, ready{}, unstarted{}, detached{}, ended{}, reused{};
    REQUIRE(sl_dolphin_os_thread_bind_current(&main_thread, 16));
    Log log;
    Job a{&log, 1}, b{&log, 2}, c{&log, 3}, d{&log, 4};

    // Cancelled while ready: it never runs, and its join reads NULL.
    REQUIRE(sl_dolphin_os_thread_create(&ready, run_job, &a, 20));
    CHECK_EQ(sl_dolphin_os_thread_resume(&ready), 1);
    sl_dolphin_os_thread_cancel(&ready);
    CHECK_EQ(sl_dolphin_os_thread_is_terminated(&ready), 1);
    CHECK_EQ(sl_dolphin_os_thread_state(&ready), SL_DOLPHIN_OS_THREAD_MORIBUND);
    void* value = as_value(-1);
    CHECK_EQ(sl_dolphin_os_thread_join(&ready, &value), 1);
    CHECK(value == nullptr);

    // Cancelled before it started: a later resume does not start it.
    REQUIRE(sl_dolphin_os_thread_create(&unstarted, run_job, &a, 10));
    sl_dolphin_os_thread_cancel(&unstarted);
    CHECK_EQ(sl_dolphin_os_thread_is_terminated(&unstarted), 1);
    sl_dolphin_os_thread_resume(&unstarted);
    CHECK_EQ(sl_dolphin_os_thread_join(&unstarted, nullptr), 1);
    CHECK_EQ(log.count, 0);

    // Detached: its binding ends when it does, and nobody can join it.
    REQUIRE(sl_dolphin_os_thread_create(&detached, run_job, &b, 10));
    sl_dolphin_os_thread_detach(&detached);
    CHECK_EQ(sl_dolphin_os_thread_count(), 2);
    CHECK_EQ(sl_dolphin_os_thread_resume(&detached), 1);
    CHECK(log.is({2}));
    CHECK_EQ(sl_dolphin_os_thread_count(), 1);
    CHECK_EQ(sl_dolphin_os_thread_state(&detached), 0);
    CHECK_EQ(sl_dolphin_os_thread_join(&detached, nullptr), 0);

    // Detached after it ended: the binding ends at once.
    REQUIRE(sl_dolphin_os_thread_create(&ended, run_job, &c, 10));
    CHECK_EQ(sl_dolphin_os_thread_resume(&ended), 1);
    CHECK_EQ(sl_dolphin_os_thread_state(&ended), SL_DOLPHIN_OS_THREAD_MORIBUND);
    sl_dolphin_os_thread_detach(&ended);
    CHECK_EQ(sl_dolphin_os_thread_state(&ended), 0);

    // A detached thread that is cancelled ends at once.
    REQUIRE(sl_dolphin_os_thread_create(&ready, run_job, &a, 20));
    sl_dolphin_os_thread_detach(&ready);
    CHECK_EQ(sl_dolphin_os_thread_resume(&ready), 1);
    sl_dolphin_os_thread_cancel(&ready);
    CHECK_EQ(sl_dolphin_os_thread_state(&ready), 0);

    // Creating at the address of a thread that could still run fails; at one that has ended, it binds anew.
    REQUIRE(sl_dolphin_os_thread_create(&reused, run_job, &d, 20));
    CHECK_EQ(sl_dolphin_os_thread_create(&reused, run_job, &d, 20), 0);
    CHECK_EQ(sl_dolphin_os_thread_set_priority(&reused, 10), 1);
    CHECK_EQ(sl_dolphin_os_thread_resume(&reused), 1);
    CHECK(log.is({2, 3, 4}));
    REQUIRE(sl_dolphin_os_thread_create(&reused, run_job, &d, 10));
    CHECK_EQ(sl_dolphin_os_thread_resume(&reused), 1);
    CHECK(log.is({2, 3, 4, 4}));
    CHECK_EQ(sl_dolphin_os_thread_join(&reused, &value), 1);
    CHECK(value == as_value(40));
    CHECK_EQ(sl_dolphin_os_thread_count(), 1);
}

TEST_CASE("thread priorities are on the SDK's scale") {
    Boot boot;
    REQUIRE(boot.attached);
    GameThread main_thread{}, other{}, unbound{};
    REQUIRE(sl_dolphin_os_thread_bind_current(&main_thread, 16));
    CHECK_EQ(sl_dolphin_os_thread_bind_current(&main_thread, 12), 1);
    CHECK_EQ(sl_dolphin_os_thread_priority(&main_thread), 12);
    CHECK_EQ(sl_dolphin_os_thread_set_priority(&main_thread, 32), 0);
    CHECK_EQ(sl_dolphin_os_thread_set_priority(&main_thread, -1), 0);
    CHECK_EQ(sl_dolphin_os_thread_priority(&main_thread), 12);
    CHECK_EQ(sl_dolphin_os_thread_create(&other, run_job, nullptr, 32), 0);
    Log log;
    Job job{&log, 1};
    REQUIRE(sl_dolphin_os_thread_create(&other, run_job, &job, 31));
    CHECK_EQ(sl_dolphin_os_thread_set_priority(&other, 0), 1);
    CHECK_EQ(sl_dolphin_os_thread_priority(&other), 0);
    sl_os_thread_info info{};
    CHECK_EQ(sl_os_thread_get_info(boot.self, &info), SL_OK);
    CHECK_EQ(info.base_priority, -12);
    CHECK_EQ(sl_dolphin_os_thread_priority(&unbound), -1);
    CHECK_EQ(sl_dolphin_os_thread_set_priority(&unbound, 1), 0);
    sl_dolphin_os_thread_cancel(&other);
    CHECK_EQ(sl_dolphin_os_thread_join(&other, nullptr), 1);
}

TEST_CASE("a mutex keeps the SDK's owner and count") {
    Boot boot;
    REQUIRE(boot.attached);
    GameThread main_thread{}, contender{};
    REQUIRE(sl_dolphin_os_thread_bind_current(&main_thread, 16));
    sl_dolphin_os_mutex mutex{}; // never initialized
    sl_dolphin_os_mutex_lock(&mutex);
    CHECK_EQ(sl_dolphin_os_mutex_try_lock(&mutex), 1);
    CHECK(mutex.thread == &main_thread);
    CHECK_EQ(mutex.count, 2);

    Log log;
    Contender c{&mutex, &log};
    REQUIRE(sl_dolphin_os_thread_create(&contender, contend, &c, 10));
    CHECK_EQ(sl_dolphin_os_thread_resume(&contender), 1);
    CHECK_EQ(c.tried, 0);
    CHECK_EQ(log.count, 0);
    CHECK_EQ(sl_dolphin_os_thread_state(&contender), SL_DOLPHIN_OS_THREAD_WAITING);
    sl_dolphin_os_mutex_unlock(&mutex);
    CHECK(mutex.thread == &main_thread);
    CHECK_EQ(mutex.count, 1);
    CHECK_EQ(log.count, 0);
    // The last unlock hands the mutex to the more urgent waiter, which runs at once.
    sl_dolphin_os_mutex_unlock(&mutex);
    CHECK(log.is({1}));
    CHECK(c.owner == &contender);
    CHECK_EQ(c.count, 1);
    CHECK(mutex.thread == nullptr);
    CHECK_EQ(mutex.count, 0);
    // Unlocking a mutex the caller does not own does nothing.
    sl_dolphin_os_mutex_unlock(&mutex);
    CHECK_EQ(mutex.count, 0);
    CHECK_EQ(sl_dolphin_os_thread_join(&contender, nullptr), 1);

    // OSInitMutex starts the mutex over.
    sl_dolphin_os_mutex_lock(&mutex);
    sl_dolphin_os_mutex_init(&mutex);
    CHECK(mutex.thread == nullptr);
    CHECK_EQ(mutex.count, 0);
    CHECK_EQ(sl_dolphin_os_mutex_try_lock(&mutex), 1);
    sl_dolphin_os_mutex_unlock(&mutex);
}

TEST_CASE("waiting on a condition releases the mutex and takes it back as many times") {
    Boot boot;
    REQUIRE(boot.attached);
    GameThread main_thread{}, waiter{};
    REQUIRE(sl_dolphin_os_thread_bind_current(&main_thread, 16));
    sl_dolphin_os_mutex mutex{};
    sl_dolphin_os_cond cond{};
    sl_dolphin_os_cond_init(&cond);
    Log log;
    Waiter w{&mutex, &cond, &log};
    REQUIRE(sl_dolphin_os_thread_create(&waiter, wait_on_cond, &w, 10));
    CHECK_EQ(sl_dolphin_os_thread_resume(&waiter), 1);
    CHECK(log.is({1}));
    CHECK(mutex.thread == nullptr);
    CHECK_EQ(mutex.count, 0);

    sl_dolphin_os_mutex_lock(&mutex);
    CHECK(mutex.thread == &main_thread);
    log.add(2);
    // The waiter wakes, but needs the mutex back first.
    sl_dolphin_os_cond_signal(&cond);
    CHECK(log.is({1, 2}));
    sl_dolphin_os_mutex_unlock(&mutex);
    CHECK(log.is({1, 2, 3}));
    CHECK(w.owner == &waiter);
    CHECK_EQ(w.count, 2);
    CHECK_EQ(mutex.count, 0);
    CHECK_EQ(sl_dolphin_os_thread_join(&waiter, nullptr), 1);

    // Waiting without the mutex returns at once, as the SDK's did.
    sl_dolphin_os_cond_wait(&cond, &mutex);
    CHECK(log.is({1, 2, 3}));
}

TEST_CASE("alarms keep the SDK's fields as they fire") {
    Boot boot(true);
    REQUIRE(boot.attached);
    Log log;
    Timer once{{}, &log, 1}, absolute{{}, &log, 2}, periodic{{}, &log, 3};

    sl_dolphin_os_alarm_create(&once.alarm);
    sl_dolphin_os_alarm_set(&once.alarm, 100, on_timer);
    CHECK_EQ(once.alarm.fire, 100);
    CHECK(once.alarm.handler == on_timer);
    sl_dolphin_os_alarm_set_abs(&absolute.alarm, 250, on_timer); // never created
    boot.run_to(99);
    CHECK_EQ(log.count, 0);
    // A one-shot alarm is disarmed before its handler runs.
    boot.run_to(100);
    CHECK(log.is({1}));
    CHECK(once.alarm.handler == nullptr);
    CHECK(once.handler == nullptr);
    CHECK(once.context == nullptr);
    boot.run_to(300);
    CHECK(log.is({1, 2}));

    // Started in the past, so the first occurrence is the first one after now: 50 + 3 * 100.
    sl_dolphin_os_alarm_set_periodic(&periodic.alarm, 50, 100, on_timer);
    CHECK_EQ(periodic.alarm.fire, 350);
    CHECK_EQ(periodic.alarm.start, 50);
    CHECK_EQ(periodic.alarm.period, 100);
    boot.run_to(349);
    CHECK(log.is({1, 2}));
    boot.run_to(350);
    CHECK(log.is({1, 2, 3}));
    CHECK_EQ(periodic.fire, 450);
    CHECK(periodic.handler == on_timer);
    boot.run_to(450);
    CHECK(log.is({1, 2, 3, 3}));
    sl_dolphin_os_alarm_cancel(&periodic.alarm);
    CHECK(periodic.alarm.handler == nullptr);
    boot.run_to(1000);
    CHECK(log.is({1, 2, 3, 3}));

    // OSCreateAlarm disarms an armed alarm.
    sl_dolphin_os_alarm_set(&once.alarm, 10, on_timer);
    sl_dolphin_os_alarm_create(&once.alarm);
    CHECK(once.alarm.handler == nullptr);
    boot.run_to(1100);
    CHECK(log.is({1, 2, 3, 3}));

    // A handler sets its own alarm again.
    once.rearm = 2;
    sl_dolphin_os_alarm_set(&once.alarm, 10, on_timer);
    boot.run_to(1110);
    boot.run_to(1120);
    boot.run_to(1130);
    boot.run_to(1140);
    CHECK(log.is({1, 2, 3, 3, 1, 1, 1}));
    CHECK(once.alarm.handler == nullptr);
}
