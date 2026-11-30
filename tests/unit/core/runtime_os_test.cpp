// SPDX-License-Identifier: GPL-3.0-or-later
// The runtime with os started: retraces as an interrupt, game threads waiting on it, and deterministic mode's
// fixed points, where virtual time moves with the CPU held, also while every game thread waits.
#include "os/time_source.hpp"
#include "os_test_util.hpp"

#include <sonar/time.h>
#include <sonar/runtime.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

using namespace os_test;

namespace {

constexpr sl_rate ntsc = {60000, 1001};

struct Scene {
    Log log;
    uint64_t start_ticks = 0;
    int wrong_context = 0;
    int wrong_time = 0;
};

void on_retrace(void* user, uint64_t retrace) {
    auto* s = static_cast<Scene*>(user);
    if (!sl_os_is_irq_active())
        ++s->wrong_context;
    if (sl_os_get_ticks() - s->start_ticks != sl_os_ns_to_ticks(sl_rate_time_ns(ntsc, retrace)))
        ++s->wrong_time;
    s->log.add(1000 + static_cast<int>(retrace));
}

void on_alarm(void* user, sl_os_alarm) { static_cast<Scene*>(user)->log.add(500); }

void* pad_loop(void* arg) {
    auto* s = static_cast<Scene*>(arg);
    for (int i = 0; i < 4; ++i) {
        uint64_t count = 0;
        if (sl_retrace_wait(&count) == SL_OK)
            s->log.add(2000 + static_cast<int>(count));
    }
    return nullptr;
}

void* background(void* arg) {
    auto* s = static_cast<Scene*>(arg);
    s->log.add(300);
    (void)sl_retrace_wait(nullptr);
    s->log.add(301);
    return nullptr;
}

// One deterministic run: a main thread ticking at 20 Hz, a higher-priority pad thread and a lower-priority
// background thread waiting for retraces, a retrace callback and an alarm.
void run_scene(Scene* s) {
    sonar::deterministic_time().set(0);
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_os_desc od{};
    od.deterministic = 1;
    Os os(&od);
    REQUIRE(os.started);
    {
        Attach main_thread(5);
        s->start_ticks = sl_os_get_ticks();
        sl_runtime_desc rd{};
        rd.deterministic = 0;
        CHECK_EQ(sl_runtime_start(&rd), SL_ERROR_INVALID_ARGUMENT); // os's mode and the runtime's must match
        rd.deterministic = 1;
        rd.tick_rate = sl_rate_divide(ntsc, 3);
        REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
        REQUIRE_EQ(sl_retrace_add_callback(on_retrace, s), SL_OK);
        sl_os_alarm_desc ad{};
        ad.fn = on_alarm;
        ad.user = s;
        const sl_os_alarm alarm = sl_os_alarm_create(&ad);
        // Due just before retrace 4: it fires at that retrace's fixed point, ahead of the retrace's interrupt.
        sl_os_alarm_set(alarm, s->start_ticks + sl_os_ns_to_ticks(sl_rate_time_ns(ntsc, 4)) - 1, 0);
        const sl_os_thread pad = make_thread(pad_loop, s, 8, "pad");
        const sl_os_thread low = make_thread(background, s, 1, "background");
        sl_os_thread_start(pad);
        sl_os_thread_start(low);
        for (int i = 0; i < 3; ++i) {
            sl_tick_info info{};
            CHECK_EQ(sl_tick_wait(&info), SL_OK);
            s->log.add(100 + static_cast<int>(info.index));
        }
        sl_runtime_stop();
        finish(pad);
        finish(low);
        sl_os_alarm_destroy(alarm);
    }
    sl_shutdown();
}

} // namespace

TEST_CASE("deterministic mode: retraces and alarms reach game threads at fixed points, in one order") {
    Scene first;
    run_scene(&first);
    CHECK_EQ(first.wrong_context, 0);
    CHECK_EQ(first.wrong_time, 0);
    // The pad thread outranks the main thread, so it runs as soon as each retrace's interrupt wakes it; the
    // background thread runs only while the main thread holds the CPU for a fixed point. Retrace 0 fell in
    // sl_runtime_start, before the callback was added.
    CHECK(first.log.equals(
        {300, 1001, 2002, 301, 1002, 2003, 1003, 2004, 101, 500, 1004, 2005, 1005, 1006, 102, 1007, 1008, 1009, 103}));
    for (int run = 0; run < 10; ++run) {
        Scene again;
        run_scene(&again);
        CHECK_EQ(again.log.count, first.log.count);
        CHECK(std::memcmp(again.log.entries, first.log.entries, sizeof first.log.entries) == 0);
    }
}

namespace {

struct Counted {
    std::atomic<uint64_t> runs{0};
    std::atomic<int> wrong_context{0};
};

void count_retrace(void* user, uint64_t retrace) {
    auto* c = static_cast<Counted*>(user);
    if (!sl_os_is_irq_active() || retrace != c->runs.load())
        c->wrong_context.fetch_add(1);
    c->runs.fetch_add(1);
}

} // namespace

TEST_CASE("normal mode: a retrace's interrupt has run by the time the game thread's wait returns") {
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    {
        Os os;
        REQUIRE(os.started);
        Attach main_thread(5);
        sl_runtime_desc rd{};
        rd.deterministic = 1;
        CHECK_EQ(sl_runtime_start(&rd), SL_ERROR_INVALID_ARGUMENT);
        REQUIRE_EQ(sl_runtime_start(nullptr), SL_OK);
        Counted counted;
        counted.runs.store(sl_retrace_count());
        REQUIRE_EQ(sl_retrace_add_callback(count_retrace, &counted), SL_OK);
        for (int i = 0; i < 3; ++i) {
            CHECK_EQ(sl_tick_wait(nullptr), SL_OK);
            CHECK_EQ(counted.runs.load(), sl_retrace_count());
            uint64_t count = 0;
            CHECK_EQ(sl_retrace_wait(&count), SL_OK);
            CHECK_EQ(counted.runs.load(), count);
        }
        CHECK(sl_retrace_count() >= 6);
        CHECK_EQ(counted.wrong_context.load(), 0);
        CHECK_EQ(sl_retrace_remove_callback(count_retrace, &counted), SL_OK);
        CHECK_EQ(sl_retrace_remove_callback(count_retrace, &counted), SL_ERROR_NOT_FOUND);
        sl_runtime_stop();
    }
    sl_shutdown();
}

// A game that counts retraces with interrupts off, as a console's frame end may, reads each one after the wait that
// fired it, at the host's clock as in virtual time.
TEST_CASE("both modes: a retrace's interrupt has run when the wait of a thread with interrupts disabled returns") {
    for (int deterministic = 0; deterministic < 2; ++deterministic) {
        sonar::deterministic_time().set(0);
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        {
            sl_os_desc od{};
            od.deterministic = deterministic;
            Os os(&od);
            REQUIRE(os.started);
            {
                Attach main_thread(5);
                sl_runtime_desc rd{};
                rd.deterministic = deterministic;
                rd.tick_rate = sl_rate_divide(ntsc, 2);
                REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
                Counted counted;
                counted.runs.store(sl_retrace_count());
                REQUIRE_EQ(sl_retrace_add_callback(count_retrace, &counted), SL_OK);
                const int previous = sl_os_irq_disable();
                const uint64_t first = sl_retrace_count();
                for (uint64_t i = 1; i <= 5; ++i) {
                    uint64_t count = 0;
                    CHECK_EQ(sl_retrace_wait(&count), SL_OK);
                    CHECK_EQ(count, first + i);
                    CHECK_EQ(sl_retrace_count(), first + i);
                    CHECK_EQ(counted.runs.load(), first + i);
                }
                const uint64_t ticks = sl_tick_count();
                CHECK_EQ(sl_tick_wait(nullptr), SL_OK);
                CHECK_EQ(sl_tick_count(), ticks + 1);
                CHECK_EQ(counted.runs.load(), sl_retrace_count());
                sl_os_irq_restore(previous);
                CHECK_EQ(counted.runs.load(), sl_retrace_count());
                CHECK_EQ(counted.wrong_context.load(), 0);
                CHECK_EQ(sl_retrace_remove_callback(count_retrace, &counted), SL_OK);
                sl_runtime_stop();
            }
        }
        sl_shutdown();
    }
}

// ---- Time while every game thread waits ----------------------------------------------------------------------
//
// Each case runs os and the runtime in deterministic mode, at 20 Hz ticks over NTSC retraces (3 per tick).

namespace {

// sl_init and sl_shutdown around a case; declared before the case's Os, so os stops first.
struct Library {
    Library() {
        sonar::deterministic_time().set(0);
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        ready = sl_init(&init) == SL_OK;
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    bool ready = false;
};

sl_os_desc deterministic_os() {
    sl_os_desc od{};
    od.deterministic = 1;
    return od;
}

sl_result start_runtime() {
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    rd.tick_rate = sl_rate_divide(ntsc, 3);
    return sl_runtime_start(&rd);
}

// Console ticks from the run's start to retrace `retrace`.
uint64_t retrace_ticks(uint64_t retrace) { return sl_os_ns_to_ticks(sl_rate_time_ns(ntsc, retrace)); }

void sleep_real_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Polls `done` from a host thread for up to 10 seconds of real time.
template <class Done>
bool wait_real(Done done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        sleep_real_ms(1);
    }
    return true;
}

bool thread_waiting(sl_os_thread thread) {
    sl_os_thread_info info{};
    return sl_os_thread_get_info(thread, &info) == SL_OK && info.state == SL_OS_THREAD_WAITING;
}

struct Sleeper {
    Log log;
    uint64_t start_ticks = 0;
    uint64_t ticks_seen = 1; // sl_tick_count after sl_runtime_start: tick 0
    int wrong_context = 0;
    int wrong_time = 0;
    uint64_t slept_ticks = 0;
    uint64_t slept_count = 0;
    uint64_t tick_ticks = 0;
    uint64_t tick_count = 0;
};

// Logs each retrace, after the index of a tick begun since the last one.
void sleeper_retrace(void* user, uint64_t retrace) {
    auto* s = static_cast<Sleeper*>(user);
    if (!sl_os_is_irq_active())
        ++s->wrong_context;
    if (sl_os_get_ticks() - s->start_ticks != retrace_ticks(retrace))
        ++s->wrong_time;
    const uint64_t ticks = sl_tick_count();
    if (ticks != s->ticks_seen)
        s->log.add(100 + static_cast<int>(ticks - 1));
    s->ticks_seen = ticks;
    s->log.add(1000 + static_cast<int>(retrace));
}

void* sleeper_pad(void* arg) {
    auto* s = static_cast<Sleeper*>(arg);
    for (int i = 0; i < 12; ++i) {
        uint64_t count = 0;
        if (sl_retrace_wait(&count) == SL_OK)
            s->log.add(2000 + static_cast<int>(count));
    }
    return nullptr;
}

// The attached main thread, the tick thread, sleeps 10 retraces' worth of console time, then waits for a tick.
void run_sleeper(Sleeper* s) {
    Library library;
    REQUIRE(library.ready);
    const sl_os_desc od = deterministic_os();
    Os os(&od);
    REQUIRE(os.started);
    Attach main_thread(5);
    s->start_ticks = sl_os_get_ticks();
    REQUIRE_EQ(start_runtime(), SL_OK);
    REQUIRE_EQ(sl_retrace_add_callback(sleeper_retrace, s), SL_OK);
    const sl_os_thread pad = make_thread(sleeper_pad, s, 8, "pad");
    sl_os_thread_start(pad);
    sl_os_thread_sleep(retrace_ticks(10));
    s->log.add(3000);
    s->slept_ticks = sl_os_get_ticks() - s->start_ticks;
    s->slept_count = sl_retrace_count();
    sl_tick_info info{};
    CHECK_EQ(sl_tick_wait(&info), SL_OK);
    s->log.add(400 + static_cast<int>(info.index));
    s->tick_ticks = sl_os_get_ticks() - s->start_ticks;
    s->tick_count = sl_retrace_count();
    sl_runtime_stop();
    finish(pad);
}

} // namespace

TEST_CASE("deterministic mode: a sleeping tick thread wakes on time, retraces and ticks going on meanwhile") {
    Sleeper first;
    run_sleeper(&first);
    CHECK_EQ(first.wrong_context, 0);
    CHECK_EQ(first.wrong_time, 0);
    // While main sleeps, the driver moves time retrace by retrace: each retrace's interrupt runs the callback, then
    // the pad thread's wait returns; ticks 1 to 3 begin at retraces 3, 6 and 9, before their retrace's interrupt.
    // The sleep's alarm falls on retrace 10 and wakes main, which the pad thread outranks. Main then drives itself:
    // retrace 11, then tick 4 at retrace 12.
    CHECK(first.log.equals({1001, 2002, 1002, 2003, 101,  1003, 2004, 1004, 2005, 1005, 2006, 102, 1006, 2007, 1007,
                            2008, 1008, 2009, 103,  1009, 2010, 1010, 2011, 3000, 1011, 2012, 104, 1012, 2013, 404}));
    CHECK_EQ(first.slept_ticks, retrace_ticks(10));
    CHECK_EQ(first.slept_count, 11u);
    CHECK_EQ(first.tick_ticks, retrace_ticks(12));
    CHECK_EQ(first.tick_count, 13u);
    for (int run = 0; run < 10; ++run) {
        Sleeper again;
        run_sleeper(&again);
        CHECK_EQ(again.log.count, first.log.count);
        CHECK(std::memcmp(again.log.entries, first.log.entries, sizeof first.log.entries) == 0);
    }
}

namespace {

int sent_message = 0;

void send_from_alarm(void* user, sl_os_alarm) {
    (void)sl_os_queue_send(*static_cast<sl_os_queue*>(user), &sent_message, SL_OS_NOBLOCK);
}

} // namespace

TEST_CASE("deterministic mode: a tick thread waiting on a queue an alarm fills wakes at the alarm's retrace") {
    Library library;
    REQUIRE(library.ready);
    const sl_os_desc od = deterministic_os();
    Os os(&od);
    REQUIRE(os.started);
    Attach main_thread(5);
    const uint64_t start = sl_os_get_ticks();
    REQUIRE_EQ(start_runtime(), SL_OK);
    sl_os_queue queue = sl_os_queue_create(nullptr);
    sl_os_alarm_desc ad{};
    ad.fn = send_from_alarm;
    ad.user = &queue;
    const sl_os_alarm alarm = sl_os_alarm_create(&ad);
    REQUIRE_EQ(sl_os_alarm_set(alarm, start + retrace_ticks(4), 0), SL_OK);
    void* message = nullptr;
    CHECK_EQ(sl_os_queue_receive(queue, &message, SL_OS_BLOCK), SL_OK);
    CHECK_EQ(message, static_cast<void*>(&sent_message));
    // Retrace 4's fixed point: retraces 0 to 4 delivered, tick 1 begun at retrace 3.
    CHECK_EQ(sl_os_get_ticks() - start, retrace_ticks(4));
    CHECK_EQ(sl_retrace_count(), 5u);
    CHECK_EQ(sl_tick_count(), 2u);
    sl_runtime_stop();
    sl_os_alarm_destroy(alarm);
    sl_os_queue_destroy(queue);
}

namespace {

struct HostCall {
    sl_os_queue queue{};
    uint64_t before = 0; // sl_retrace_count as the token is given up
    uint64_t after = 0;  // and once it is back
};

// Gives the token up for 50 ms of real time, as a blocking host call does, then wakes the tick thread.
void* host_caller(void* arg) {
    auto* h = static_cast<HostCall*>(arg);
    h->before = sl_retrace_count();
    sl_os_token_release();
    sleep_real_ms(50);
    sl_os_token_acquire();
    h->after = sl_retrace_count();
    (void)sl_os_queue_send(h->queue, h, SL_OS_BLOCK);
    return nullptr;
}

} // namespace

TEST_CASE("deterministic mode: a game thread in a host call holds time") {
    Library library;
    REQUIRE(library.ready);
    const sl_os_desc od = deterministic_os();
    Os os(&od);
    REQUIRE(os.started);
    Attach main_thread(5);
    REQUIRE_EQ(start_runtime(), SL_OK);
    HostCall h;
    h.queue = sl_os_queue_create(nullptr);
    const sl_os_thread caller = make_thread(host_caller, &h, 1, "host-call");
    sl_os_thread_start(caller); // lower priority: runs once main waits
    void* message = nullptr;
    CHECK_EQ(sl_os_queue_receive(h.queue, &message, SL_OS_BLOCK), SL_OK);
    CHECK_EQ(message, static_cast<void*>(&h));
    // Only retrace 0, delivered in sl_runtime_start, ever fired.
    CHECK_EQ(h.before, 1u);
    CHECK_EQ(h.after, 1u);
    CHECK_EQ(sl_retrace_count(), 1u);
    sl_runtime_stop();
    finish(caller);
    sl_os_queue_destroy(h.queue);
}

namespace {

struct Napper {
    uint64_t start_ticks = 0;
    uint64_t woke_ticks = 0;
};

void* napper(void* arg) {
    auto* n = static_cast<Napper*>(arg);
    sl_os_thread_sleep(retrace_ticks(1));
    n->woke_ticks = sl_os_get_ticks() - n->start_ticks;
    return nullptr;
}

} // namespace

TEST_CASE("deterministic mode: a tick thread outside os holds time until it waits for it") {
    Library library;
    REQUIRE(library.ready);
    const sl_os_desc od = deterministic_os();
    Os os(&od);
    REQUIRE(os.started);
    Napper n;
    n.start_ticks = sl_os_get_ticks();
    REQUIRE_EQ(start_runtime(), SL_OK); // this host thread, not a game thread, is the tick thread
    const sl_os_thread nap = make_thread(napper, &n, 5, "napper");
    sl_os_thread_start(nap);
    REQUIRE(wait_real([&] { return thread_waiting(nap); }));
    sleep_real_ms(50);
    CHECK_EQ(sl_retrace_count(), 1u);
    sl_tick_info info{};
    CHECK_EQ(sl_tick_wait(&info), SL_OK);
    CHECK_EQ(info.index, 1u);
    CHECK_EQ(sl_retrace_count(), 4u);
    finish(nap);
    CHECK_EQ(n.woke_ticks, retrace_ticks(1));
    sl_runtime_stop();
}

namespace {

// Becomes the tick thread, then sleeps a minute of console time; sl_os_stop abandons it.
void* long_sleeper(void*) {
    (void)sl_tick_wait(nullptr);
    sl_os_thread_sleep(sl_os_ns_to_ticks(60'000'000'000ull));
    return nullptr;
}

} // namespace

TEST_CASE("deterministic mode: sl_runtime_stop joins the driver, after which time stays put") {
    Library library;
    REQUIRE(library.ready);
    const sl_os_desc od = deterministic_os();
    Os os(&od);
    REQUIRE(os.started);
    REQUIRE_EQ(start_runtime(), SL_OK);
    sl_os_thread_start(make_thread(long_sleeper, nullptr, 5, "sleeper"));
    CHECK(wait_real([] { return sl_retrace_count() > 10; }));
    sl_runtime_stop();
    const uint64_t retraces = sl_retrace_count();
    const uint64_t ticks = sl_tick_count();
    sleep_real_ms(50);
    CHECK_EQ(sl_retrace_count(), retraces);
    CHECK_EQ(sl_tick_count(), ticks);
}

namespace {

struct Deadlock {
    sl_os_queue a{};
    sl_os_queue b{};
};

// Each waits on a queue only the other fills; sl_os_stop abandons both.
void* deadlock_a(void* arg) {
    auto* d = static_cast<Deadlock*>(arg);
    (void)sl_tick_wait(nullptr);
    (void)sl_os_queue_receive(d->a, nullptr, SL_OS_BLOCK);
    (void)sl_os_queue_send(d->b, d, SL_OS_BLOCK);
    return nullptr;
}

void* deadlock_b(void* arg) {
    auto* d = static_cast<Deadlock*>(arg);
    (void)sl_os_queue_receive(d->b, nullptr, SL_OS_BLOCK);
    (void)sl_os_queue_send(d->a, d, SL_OS_BLOCK);
    return nullptr;
}

} // namespace

TEST_CASE("deterministic mode: time runs on through a deadlock the game made") {
    Library library;
    REQUIRE(library.ready);
    const sl_os_desc od = deterministic_os();
    Os os(&od);
    REQUIRE(os.started);
    REQUIRE_EQ(start_runtime(), SL_OK);
    Deadlock d;
    d.a = sl_os_queue_create(nullptr);
    d.b = sl_os_queue_create(nullptr);
    sl_os_thread_start(make_thread(deadlock_a, &d, 5, "deadlock-a"));
    sl_os_thread_start(make_thread(deadlock_b, &d, 4, "deadlock-b"));
    CHECK(wait_real([] { return sl_retrace_count() > 1000; }));
    sl_runtime_stop();
}

// ---- Normal mode: retraces on time while the tick thread waits in os --------------------------------------------
//
// Each case runs os and the runtime in normal mode, at 20 Hz ticks over NTSC retraces (3 per tick), on the host's
// clock, so its bounds are generous.

namespace {

sl_result start_normal_runtime() {
    sl_runtime_desc rd{};
    rd.tick_rate = sl_rate_divide(ntsc, 3);
    return sl_runtime_start(&rd);
}

std::chrono::milliseconds real_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
}

struct OnTime {
    uint64_t start_ns = 0; // the host clock before sl_runtime_start: every deadline is at least this far past it
    std::atomic<int> early{0};
    std::atomic<int> wrong_context{0};
    std::atomic<uint64_t> runs{0};
};

void on_time_retrace(void* user, uint64_t retrace) {
    auto* t = static_cast<OnTime*>(user);
    if (!sl_os_is_irq_active())
        t->wrong_context.fetch_add(1);
    if (sl_runtime_time_ns() < t->start_ns + sl_rate_time_ns(ntsc, retrace))
        t->early.fetch_add(1);
    t->runs.fetch_add(1);
}

struct Pad {
    sl_os_queue queue{};
    int stalled = 0; // waits whose count did not rise
};

// Waits for 30 retraces, as a pad manager's loop does, then wakes the tick thread.
void* pad_retraces(void* arg) {
    auto* p = static_cast<Pad*>(arg);
    uint64_t last = sl_retrace_count();
    for (int i = 0; i < 30; ++i) {
        uint64_t count = 0;
        if (sl_retrace_wait(&count) != SL_OK || count <= last)
            ++p->stalled;
        last = count;
    }
    (void)sl_os_queue_send(p->queue, p, SL_OS_BLOCK);
    return nullptr;
}

} // namespace

TEST_CASE("normal mode: retraces come on time while the tick thread waits on a queue, and it takes the ticks back") {
    Library library;
    REQUIRE(library.ready);
    Os os;
    REQUIRE(os.started);
    Attach main_thread(5);
    OnTime on_time;
    on_time.start_ns = sl_time_now_ns();
    REQUIRE_EQ(start_normal_runtime(), SL_OK);
    REQUIRE_EQ(sl_retrace_add_callback(on_time_retrace, &on_time), SL_OK);
    const uint64_t ticks = sl_tick_count();
    Pad pad;
    pad.queue = sl_os_queue_create(nullptr);
    const sl_os_thread pad_thread = make_thread(pad_retraces, &pad, 10, "pad");
    sl_os_thread_start(pad_thread);
    const auto start = std::chrono::steady_clock::now();
    void* message = nullptr;
    CHECK_EQ(sl_os_queue_receive(pad.queue, &message, SL_OS_BLOCK), SL_OK);
    CHECK_EQ(message, static_cast<void*>(&pad));
    CHECK(real_since(start) < std::chrono::seconds(2));
    CHECK_EQ(pad.stalled, 0);
    CHECK(sl_tick_count() >= ticks + 9);
    CHECK(on_time.runs.load() >= 30);
    CHECK_EQ(on_time.early.load(), 0);
    CHECK_EQ(on_time.wrong_context.load(), 0);
    finish(pad_thread);

    // The tick thread's own waits drive again, the driver never in their way.
    sl_tick_info previous{};
    REQUIRE_EQ(sl_tick_wait(&previous), SL_OK);
    for (int i = 0; i < 4; ++i) {
        sl_tick_info info{};
        CHECK_EQ(sl_tick_wait(&info), SL_OK);
        CHECK_EQ(info.index, previous.index + 1);
        previous = info;
    }
    CHECK_EQ(on_time.early.load(), 0);
    CHECK_EQ(sl_retrace_remove_callback(on_time_retrace, &on_time), SL_OK);
    sl_runtime_stop();
    sl_os_queue_destroy(pad.queue);
}

TEST_CASE("normal mode: a game thread waits on the retraces the tick thread's own waits fire") {
    Library library;
    REQUIRE(library.ready);
    Os os;
    REQUIRE(os.started);
    Attach main_thread(5);
    OnTime on_time;
    on_time.start_ns = sl_time_now_ns();
    REQUIRE_EQ(start_normal_runtime(), SL_OK);
    REQUIRE_EQ(sl_retrace_add_callback(on_time_retrace, &on_time), SL_OK);
    REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK); // this thread is the tick thread from here on
    Pad pad;
    pad.queue = sl_os_queue_create(nullptr);
    // Above the tick thread, as a game's retrace thread is: each retrace readies it while the tick thread drives.
    const sl_os_thread pad_thread = make_thread(pad_retraces, &pad, 10, "pad");
    sl_os_thread_start(pad_thread);
    const auto start = std::chrono::steady_clock::now();
    void* message = nullptr;
    for (int i = 0; i < 300 && sl_os_queue_receive(pad.queue, &message, SL_OS_NOBLOCK) != SL_OK; ++i)
        CHECK_EQ(sl_retrace_wait(nullptr), SL_OK);
    CHECK_EQ(message, static_cast<void*>(&pad));
    CHECK(real_since(start) < std::chrono::seconds(2));
    CHECK_EQ(pad.stalled, 0);
    CHECK(on_time.runs.load() >= 30);
    CHECK_EQ(on_time.early.load(), 0);
    CHECK_EQ(on_time.wrong_context.load(), 0);
    finish(pad_thread);
    CHECK_EQ(sl_retrace_remove_callback(on_time_retrace, &on_time), SL_OK);
    sl_runtime_stop();
    sl_os_queue_destroy(pad.queue);
}

TEST_CASE("normal mode: a sleeping tick thread wakes on time, retraces going on meanwhile") {
    Library library;
    REQUIRE(library.ready);
    Os os;
    REQUIRE(os.started);
    Attach main_thread(5);
    REQUIRE_EQ(start_normal_runtime(), SL_OK);
    const uint64_t retraces = sl_retrace_count();
    const auto start = std::chrono::steady_clock::now();
    sl_os_thread_sleep(retrace_ticks(10));
    CHECK(real_since(start) < std::chrono::seconds(2));
    CHECK(sl_retrace_count() >= retraces + 5);
    sl_runtime_stop();
}

TEST_CASE("normal mode: a tick thread outside os gets no retraces from the driver") {
    Library library;
    REQUIRE(library.ready);
    Os os;
    REQUIRE(os.started);
    REQUIRE_EQ(start_normal_runtime(), SL_OK); // this host thread, not a game thread, is the tick thread
    Scene scene;
    const sl_os_thread wait_thread = make_thread(background, &scene, 5, "waiter");
    sl_os_thread_start(wait_thread);
    REQUIRE(wait_real([&] { return thread_waiting(wait_thread); }));
    sleep_real_ms(50);
    CHECK_EQ(sl_retrace_count(), 1u);
    // The tick thread's own wait fires the next tick's retraces, which wake it.
    CHECK_EQ(sl_tick_wait(nullptr), SL_OK);
    finish(wait_thread);
    sl_runtime_stop();
}

namespace {

// Becomes the tick thread, then waits on a queue nothing fills; sl_os_stop abandons it.
void* forever_waiter(void* arg) {
    (void)sl_tick_wait(nullptr);
    void* message = nullptr;
    (void)sl_os_queue_receive(*static_cast<sl_os_queue*>(arg), &message, SL_OS_BLOCK);
    return nullptr;
}

} // namespace

TEST_CASE("normal mode: sl_runtime_stop joins the driver, after which no retrace fires") {
    Library library;
    REQUIRE(library.ready);
    Os os;
    REQUIRE(os.started);
    REQUIRE_EQ(start_normal_runtime(), SL_OK);
    sl_os_queue queue = sl_os_queue_create(nullptr);
    sl_os_thread_start(make_thread(forever_waiter, &queue, 5, "waiter"));
    CHECK(wait_real([] { return sl_retrace_count() > 10; }));
    sl_runtime_stop();
    const uint64_t retraces = sl_retrace_count();
    const uint64_t ticks = sl_tick_count();
    sleep_real_ms(50);
    CHECK_EQ(sl_retrace_count(), retraces);
    CHECK_EQ(sl_tick_count(), ticks);
}
