// The runtime with os started: retraces as an interrupt, game threads waiting on it, and deterministic mode's
// fixed points, where virtual time moves with the CPU held.
#include "os/time_source.hpp"
#include "os_test_util.hpp"

#include <sonar/runtime.h>

#include <atomic>
#include <cstring>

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
    if (!sl_os_irq_active())
        ++s->wrong_context;
    if (sl_os_ticks() - s->start_ticks != sl_os_ns_to_ticks(sl_rate_time_ns(ntsc, retrace)))
        ++s->wrong_time;
    s->log.add(1000 + static_cast<int>(retrace));
}

void on_alarm(sl_os_alarm, void* user) { static_cast<Scene*>(user)->log.add(500); }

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
        s->start_ticks = sl_os_ticks();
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
    if (!sl_os_irq_active() || retrace != c->runs.load())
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
