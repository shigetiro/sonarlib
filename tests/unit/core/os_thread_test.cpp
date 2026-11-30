// SPDX-License-Identifier: GPL-3.0-or-later
// The CPU token: handoff order, preemption at handoff points, yield, suspend, exit, join, cancel, priority
// inheritance, blocking host calls, and debug builds' report of a thread that never reaches a handoff point.
#include "os/cpu.hpp"
#include "os/hold.h"
#include "os_test_util.hpp"

#include <sonar/log.h>
#include <sonar/base/config.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

using namespace os_test;

namespace {

struct Step {
    Log* log;
    int id;
};

void* log_once(void* arg) {
    auto* step = static_cast<Step*>(arg);
    step->log->add(step->id);
    return nullptr;
}

} // namespace

TEST_CASE("a higher-priority thread takes the token when started; ready threads run highest first, then FIFO") {
    Os os;
    REQUIRE(os.started);
    Log log;
    Step s1{&log, 1}, s2{&log, 2}, s3{&log, 3}, s4{&log, 4};
    {
        Attach main_thread(0);
        CHECK(main_thread.attached);
        const sl_os_thread t1 = make_thread(log_once, &s1, 5, "t1");
        log.add(100);
        CHECK_EQ(sl_os_thread_start(t1), SL_OK); // outranks the caller: runs here
        log.add(101);

        set_priority(10);
        const sl_os_thread t2 = make_thread(log_once, &s2, 3);
        const sl_os_thread t3 = make_thread(log_once, &s3, 3);
        const sl_os_thread t4 = make_thread(log_once, &s4, 5);
        sl_os_thread_start(t2);
        sl_os_thread_start(t3);
        sl_os_thread_start(t4);
        log.add(102);
        set_priority(0); // every ready thread now outranks the caller
        log.add(103);
        CHECK(log.equals({100, 1, 101, 102, 4, 2, 3, 103}));
        CHECK_EQ(sl_os_thread_start(t1), SL_ERROR_BUSY);
        for (sl_os_thread t : {t1, t2, t3, t4})
            finish(t);
    }
}

namespace {

struct Receiver {
    Log* log;
    sl_os_queue queue;
};

void* receive_until_zero(void* arg) {
    auto* r = static_cast<Receiver*>(arg);
    for (;;) {
        void* message = nullptr;
        if (sl_os_queue_receive(r->queue, &message, SL_OS_BLOCK) != SL_OK)
            return nullptr;
        const int value = static_cast<int>(reinterpret_cast<intptr_t>(message));
        r->log->add(value);
        if (value == 0)
            return nullptr;
    }
}

void* as_message(int value) { return reinterpret_cast<void*>(static_cast<intptr_t>(value)); }

} // namespace

TEST_CASE("a message readies a higher-priority receiver, which runs at the next handoff point") {
    Os os;
    REQUIRE(os.started);
    Log log;
    {
        Attach main_thread(0);
        sl_os_queue_desc qd{};
        qd.capacity = 4;
        Receiver r{&log, sl_os_queue_create(&qd)};
        const sl_os_thread receiver = make_thread(receive_until_zero, &r, 5, "receiver");
        sl_os_thread_start(receiver); // runs and blocks
        log.add(100);
        CHECK_EQ(sl_os_queue_send(r.queue, as_message(1), SL_OS_BLOCK), SL_OK); // receiver runs inside the send
        log.add(101);

        // From outside the model the receiver becomes ready, but runs only at this thread's next handoff point.
        std::thread outside([&] { sl_os_queue_send(r.queue, as_message(2), SL_OS_NOBLOCK); });
        outside.join();
        log.add(102);
        (void)sl_os_get_ticks(); // a handoff point
        log.add(103);
        sl_os_queue_send(r.queue, as_message(0), SL_OS_BLOCK);
        CHECK(log.equals({100, 1, 101, 102, 2, 103, 0}));
        finish(receiver);
        sl_os_queue_destroy(r.queue);
    }
}

namespace {

struct IrqSend {
    Log* log;
    sl_os_queue queue;
};

void irq_send(void* user) {
    auto* s = static_cast<IrqSend*>(user);
    s->log->add(50);
    s->log->add(sl_os_is_irq_active());
    s->log->add(sl_os_queue_send(s->queue, as_message(7), SL_OS_NOBLOCK) == SL_OK ? 1 : -1);
}

} // namespace

TEST_CASE("deterministic mode: an interrupt's message preempts the interrupted thread when the interrupt returns") {
    sl_os_desc desc{};
    desc.deterministic = 1;
    Os os(&desc);
    REQUIRE(os.started);
    Log log;
    {
        Attach main_thread(0);
        Receiver r{&log, sl_os_queue_create(nullptr)};
        IrqSend s{&log, r.queue};
        sl_os_irq_desc id{};
        id.fn = irq_send;
        id.user = &s;
        const sl_os_irq irq = sl_os_irq_create(&id);
        const sl_os_thread receiver = make_thread(receive_until_zero, &r, 5);
        sl_os_thread_start(receiver);
        log.add(100);
        CHECK_EQ(sl_os_irq_raise(irq), SL_OK); // deterministic: not delivered until the fixed point
        (void)sl_os_get_ticks();
        log.add(101);
        CHECK_EQ(sl_os_irq_dispatch(), SL_OK);
        log.add(102);
        CHECK_EQ(sl_os_is_irq_active(), 0);
        sl_os_queue_send(r.queue, as_message(0), SL_OS_BLOCK);
        CHECK(log.equals({100, 101, 50, 1, 1, 7, 102, 0}));
        finish(receiver);
        sl_os_irq_destroy(irq);
        sl_os_queue_destroy(r.queue);
    }
}

TEST_CASE("disabled interrupts stay pending until restored") {
    sl_os_desc desc{};
    desc.deterministic = 1;
    Os os(&desc);
    Log log;
    {
        Attach main_thread(0);
        Receiver r{&log, sl_os_queue_create(nullptr)};
        IrqSend s{&log, r.queue};
        sl_os_irq_desc id{};
        id.fn = irq_send;
        id.user = &s;
        const sl_os_irq irq = sl_os_irq_create(&id);
        const int previous = sl_os_irq_disable();
        CHECK_EQ(previous, 0);
        sl_os_irq_raise(irq);
        CHECK_EQ(sl_os_irq_dispatch(), SL_ERROR_BUSY);
        log.add(100);
        sl_os_irq_restore(previous);
        CHECK_EQ(sl_os_irq_dispatch(), SL_OK);
        void* message = nullptr;
        CHECK_EQ(sl_os_queue_receive(r.queue, &message, SL_OS_NOBLOCK), SL_OK);
        CHECK(message == as_message(7));
        CHECK(log.equals({100, 50, 1, 1}));
        sl_os_irq_destroy(irq);
        sl_os_queue_destroy(r.queue);
    }
}

namespace {

void* yield_three_times(void* arg) {
    auto* step = static_cast<Step*>(arg);
    for (int i = 0; i < 3; ++i) {
        step->log->add(step->id);
        sl_os_thread_yield();
    }
    return nullptr;
}

} // namespace

TEST_CASE("yield passes the token round-robin among equal priorities") {
    Os os;
    Log log;
    Step x{&log, 1}, y{&log, 2}, z{&log, 3};
    {
        Attach main_thread(10);
        const sl_os_thread tx = make_thread(yield_three_times, &x, 2);
        const sl_os_thread ty = make_thread(yield_three_times, &y, 2);
        const sl_os_thread tz = make_thread(yield_three_times, &z, 1); // lower: runs after both finish
        sl_os_thread_start(tz);
        sl_os_thread_start(tx);
        sl_os_thread_start(ty);
        sl_os_thread_yield(); // nothing of equal or higher priority: keeps the token
        log.add(100);
        set_priority(0);
        CHECK(log.equals({100, 1, 2, 1, 2, 1, 2, 3, 3, 3}));
        for (sl_os_thread t : {tx, ty, tz})
            finish(t);
    }
}

TEST_CASE("a suspended thread does not run until resumed, then preempts at once") {
    Os os;
    Log log;
    Step s{&log, 1};
    {
        Attach main_thread(10);
        const sl_os_thread t = make_thread(log_once, &s, 5);
        sl_os_thread_start(t);
        CHECK_EQ(sl_os_thread_suspend(t), 0u);
        CHECK_EQ(sl_os_thread_suspend(t), 1u);
        set_priority(0);
        log.add(100);
        sl_os_thread_info info{};
        CHECK_EQ(sl_os_thread_get_info(t, &info), SL_OK);
        CHECK_EQ(info.state, SL_OS_THREAD_READY);
        CHECK_EQ(info.suspend_count, 2u);
        CHECK_EQ(sl_os_thread_resume(t), 2u);
        log.add(101);
        CHECK_EQ(sl_os_thread_resume(t), 1u); // reaches 0: runs here
        log.add(102);
        CHECK_EQ(sl_os_thread_resume(t), 0u);
        CHECK(log.equals({100, 101, 1, 102}));
        finish(t);
    }
}

namespace {

void deep_exit(int depth) {
    if (depth == 0)
        sl_os_thread_exit(reinterpret_cast<void*>(static_cast<intptr_t>(42)));
    else
        deep_exit(depth - 1);
}

void* exit_from_inside(void*) {
    deep_exit(3);
    return nullptr; // not reached
}

void* block_forever(void* arg) {
    sl_os_queue_receive(*static_cast<sl_os_queue*>(arg), nullptr, SL_OS_BLOCK);
    return as_message(1); // not reached once cancelled
}

} // namespace

TEST_CASE("exit, join, cancel and destroy") {
    Os os;
    {
        Attach main_thread(0);
        const sl_os_thread exiter = make_thread(exit_from_inside, nullptr, 1);
        sl_os_thread_start(exiter);
        CHECK(finish(exiter) == as_message(42));

        sl_os_queue queue = sl_os_queue_create(nullptr);
        const sl_os_thread blocked = make_thread(block_forever, &queue, 1);
        sl_os_thread_start(blocked);
        CHECK_EQ(sl_os_thread_destroy(blocked), SL_ERROR_BUSY);
        CHECK_EQ(sl_os_thread_cancel(blocked), SL_OK);
        CHECK(finish(blocked) == nullptr);

        const sl_os_thread never = make_thread(block_forever, &queue, 1);
        CHECK_EQ(sl_os_thread_destroy(never), SL_OK);
        CHECK_EQ(sl_os_thread_destroy(never), SL_ERROR_NOT_FOUND);
        CHECK_EQ(sl_os_thread_join(main_thread.self, nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_os_thread_cancel(main_thread.self), SL_ERROR_INVALID_ARGUMENT);
        sl_os_queue_destroy(queue);
    }
}

TEST_CASE("join from outside the model waits for the thread") {
    Os os;
    sl_os_queue queue = sl_os_queue_create(nullptr);
    const sl_os_thread t = make_thread(block_forever, &queue, 1);
    sl_os_thread_start(t); // the token is free: it runs at once and blocks
    std::thread sender([&] { sl_os_queue_send(queue, nullptr, SL_OS_NOBLOCK); });
    sender.join();
    void* value = nullptr;
    CHECK_EQ(sl_os_thread_join(t, &value), SL_OK);
    CHECK(value == as_message(1));
    CHECK_EQ(sl_os_thread_destroy(t), SL_OK);
    sl_os_queue_destroy(queue);
}

namespace {

struct Inherit {
    Log* log;
    sl_os_mutex mutex;
    sl_os_queue queue;
};

void* low_owner(void* arg) {
    auto* s = static_cast<Inherit*>(arg);
    sl_os_mutex_lock(s->mutex);
    sl_os_mutex_lock(s->mutex); // recursive
    s->log->add(1);
    sl_os_queue_receive(s->queue, nullptr, SL_OS_BLOCK);
    sl_os_mutex_unlock(s->mutex);
    s->log->add(2);
    sl_os_mutex_unlock(s->mutex); // the high thread takes it here
    s->log->add(3);
    return nullptr;
}

void* high_waiter(void* arg) {
    auto* s = static_cast<Inherit*>(arg);
    s->log->add(sl_os_mutex_try_lock(s->mutex) == SL_ERROR_BUSY ? 10 : -10);
    sl_os_mutex_lock(s->mutex);
    s->log->add(11);
    sl_os_mutex_unlock(s->mutex);
    return nullptr;
}

} // namespace

TEST_CASE("a mutex owner inherits the priority of its waiters until it unlocks") {
    Os os;
    Log log;
    {
        Attach main_thread(0);
        Inherit s{&log, sl_os_mutex_create(nullptr), sl_os_queue_create(nullptr)};
        const sl_os_thread low = make_thread(low_owner, &s, 1);
        const sl_os_thread high = make_thread(high_waiter, &s, 5);
        sl_os_thread_start(low); // locks, then blocks on the queue
        sl_os_thread_start(high);
        sl_os_thread_info info{};
        sl_os_thread_get_info(low, &info);
        CHECK_EQ(info.priority, 5);
        CHECK_EQ(info.base_priority, 1);
        log.add(100);
        sl_os_queue_send(s.queue, nullptr, SL_OS_BLOCK);
        log.add(101);
        CHECK(log.equals({1, 10, 100, 2, 11, 3, 101}));
        sl_os_thread_get_info(low, &info);
        CHECK_EQ(info.state, SL_OS_THREAD_EXITED);
        CHECK_EQ(info.priority, 1);
        CHECK_EQ(sl_os_mutex_unlock(s.mutex), SL_ERROR_INVALID_ARGUMENT);
        finish(low);
        finish(high);
        sl_os_mutex_destroy(s.mutex);
        sl_os_queue_destroy(s.queue);
    }
}

namespace {

struct CondWait {
    Log* log;
    int id;
    sl_os_cond cond;
    sl_os_mutex mutex;
};

void* wait_on_cond(void* arg) {
    auto* w = static_cast<CondWait*>(arg);
    sl_os_mutex_lock(w->mutex);
    sl_os_cond_wait(w->cond, w->mutex);
    w->log->add(w->id);
    sl_os_mutex_unlock(w->mutex);
    return nullptr;
}

} // namespace

TEST_CASE("a condition broadcast wakes every waiter, highest priority first") {
    Os os;
    Log log;
    {
        Attach main_thread(0);
        const sl_os_cond cond = sl_os_cond_create(nullptr);
        const sl_os_mutex mutex = sl_os_mutex_create(nullptr);
        CondWait a{&log, 1, cond, mutex}, b{&log, 2, cond, mutex};
        const sl_os_thread ta = make_thread(wait_on_cond, &a, 2);
        const sl_os_thread tb = make_thread(wait_on_cond, &b, 3);
        sl_os_thread_start(ta);
        sl_os_thread_start(tb);
        sl_os_mutex_lock(mutex);
        sl_os_cond_broadcast(cond); // both ready, but the mutex is ours
        log.add(100);
        sl_os_mutex_unlock(mutex);
        log.add(101);
        CHECK(log.equals({100, 2, 1, 101}));
        finish(ta);
        finish(tb);
        sl_os_cond_destroy(cond);
        sl_os_mutex_destroy(mutex);
    }
}

namespace {

struct HostCall {
    Log* log;
    std::atomic<bool>* go;
};

void* host_call(void* arg) {
    auto* h = static_cast<HostCall*>(arg);
    h->log->add(1);
    sl_os_token_release();
    while (!h->go->load()) // stands for a blocking host call
        std::this_thread::yield();
    sl_os_token_acquire();
    h->log->add(2);
    return nullptr;
}

} // namespace

TEST_CASE("a thread in a blocking host call gives the token up until it acquires it again") {
    Os os;
    Log log;
    std::atomic<bool> go{false};
    HostCall h{&log, &go};
    {
        Attach main_thread(0);
        const sl_os_thread t = make_thread(host_call, &h, 5);
        sl_os_thread_start(t);
        log.add(100); // runs while t is in its host call
        sl_os_thread_info info{};
        sl_os_thread_get_info(t, &info);
        CHECK_EQ(info.state, SL_OS_THREAD_HOST);
        go.store(true);
        finish(t);
        log.add(101);
        CHECK(log.equals({1, 100, 2, 101}));
    }
}

namespace {

struct Raised {
    std::atomic<int> runs{0};
    std::atomic<bool> on_service{false};
    std::thread::id main_id;
};

void count_raise(void* user) {
    auto* r = static_cast<Raised*>(user);
    if (std::this_thread::get_id() != r->main_id)
        r->on_service.store(true);
    r->runs.fetch_add(1);
}

} // namespace

namespace {

struct Waiter {
    Log* log;
    sl_os_queue queue;
    int before; // 0: nothing
    int after;
};

void* wait_for_message(void* arg) {
    auto* w = static_cast<Waiter*>(arg);
    if (w->before)
        w->log->add(w->before);
    void* message = nullptr;
    sl_os_queue_receive(w->queue, &message, SL_OS_BLOCK);
    w->log->add(w->after);
    return nullptr;
}

struct WakeBoth {
    Log* log;
    sl_os_queue low;
    sl_os_queue high;
};

void wake_both(void* user) {
    auto* w = static_cast<WakeBoth*>(user);
    w->log->add(30);
    sl_os_queue_send(w->low, as_message(1), SL_OS_NOBLOCK);
    sl_os_queue_send(w->high, as_message(1), SL_OS_NOBLOCK);
}

} // namespace

TEST_CASE("deterministic mode: a game thread holds the CPU at a fixed point and is ready before the token passes") {
    sl_os_desc desc{};
    desc.deterministic = 1;
    Os os(&desc);
    REQUIRE(os.started);
    Log log;
    {
        Attach main_thread(5);
        Waiter low{&log, sl_os_queue_create(nullptr), 10, 11};
        Waiter high{&log, sl_os_queue_create(nullptr), 0, 20};
        WakeBoth wake{&log, low.queue, high.queue};
        sl_os_irq_desc id{};
        id.fn = wake_both;
        id.user = &wake;
        const sl_os_irq irq = sl_os_irq_create(&id);
        const sl_os_thread low_thread = make_thread(wait_for_message, &low, 1);
        const sl_os_thread high_thread = make_thread(wait_for_message, &high, 9);
        sl_os_thread_start(low_thread);
        sl_os_thread_start(high_thread); // runs now and blocks
        log.add(100);
        // The lower-priority thread runs until it blocks; then nothing is ready and the CPU is held.
        sl_os_hold_begin();
        log.add(101);
        CHECK_EQ(sl_os_irq_raise(irq), SL_OK);
        CHECK_EQ(sl_os_irq_dispatch(), SL_OK);
        log.add(102);
        // Both woken threads and this one are ready together, so they run by priority alone.
        sl_os_hold_end();
        log.add(103);
        finish(low_thread);
        finish(high_thread);
        CHECK(log.equals({100, 10, 101, 30, 102, 20, 103, 11}));
        sl_os_irq_destroy(irq);
        sl_os_queue_destroy(low.queue);
        sl_os_queue_destroy(high.queue);
    }
}

TEST_CASE("normal mode: os delivers a raise when idle, or at the holder's next handoff point") {
    Os os;
    Raised raised;
    raised.main_id = std::this_thread::get_id();
    sl_os_irq_desc id{};
    id.fn = count_raise;
    id.user = &raised;
    const sl_os_irq irq = sl_os_irq_create(&id);

    // Idle CPU: the service thread delivers.
    sl_os_irq_raise(irq);
    for (int i = 0; i < 5000 && raised.runs.load() < 1; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK_EQ(raised.runs.load(), 1);
    CHECK(raised.on_service.load());

    // A thread holds the token: it is interrupted at its next handoff point.
    raised.on_service.store(false);
    {
        Attach main_thread(0);
        std::thread outside([&] { sl_os_irq_raise(irq); });
        outside.join();
        (void)sl_os_get_ticks();
        CHECK_EQ(raised.runs.load(), 2);
        CHECK(!raised.on_service.load());
    }
    sl_os_irq_destroy(irq);
}

TEST_CASE("stop abandons blocked threads, and the model starts again") {
    for (int round = 0; round < 3; ++round) {
        Os os;
        REQUIRE(os.started);
        sl_os_queue queue = sl_os_queue_create(nullptr);
        const sl_os_thread blocked = make_thread(block_forever, &queue, 1);
        sl_os_thread_start(blocked);
        (void)make_thread(block_forever, &queue, 1); // never started
        Attach main_thread(0);
        sl_os_thread_info info{};
        CHECK_EQ(sl_os_thread_get_info(blocked, &info), SL_OK);
        CHECK_EQ(info.state, SL_OS_THREAD_WAITING);
    }
    CHECK_EQ(sl_os_is_started(), 0);
}

#if SL_DEBUG_BUILD
namespace {

struct Spin {
    std::atomic<bool> running{false};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> turns{0};
    bool handoffs = false; // reaches a handoff point on each turn
};

void* spin(void* arg) {
    auto* s = static_cast<Spin*>(arg);
    s->running.store(true);
    while (!s->stop.load()) {
        if (s->handoffs)
            (void)sl_os_get_ticks();
        s->turns.fetch_add(1);
    }
    return nullptr;
}

void count_holds(void* user, const sl_log_record* record) {
    if (std::strcmp(record->module, "os") == 0 && std::strstr(record->message, "held the CPU token"))
        ++*static_cast<int*>(user);
}

// The two retraces' checks around a hold, from the thread that drives retraces. Between two checks the spinner has
// made a whole turn, however long the host kept it off a core: a check is about what the thread did, not when.
int holds_reported(bool handoffs) {
    int reports = 0;
    sl_log_sink sink{};
    REQUIRE_EQ(sl_log_add_sink(count_holds, &reports, &sink), SL_OK);
    sl_log_set_console(0);
    Spin s;
    s.handoffs = handoffs;
    const sl_os_thread t = make_thread(spin, &s, 1, "spinner");
    sl_os_thread_start(t); // the token is free: it runs at once
    while (!s.running.load())
        std::this_thread::yield();
    for (int retrace = 0; retrace < 4; ++retrace) {
        sonar::os::check_token_hold();
        const uint64_t turns = s.turns.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        while (s.turns.load() < turns + 2)
            std::this_thread::yield();
    }
    s.stop.store(true);
    finish(t);
    sonar::os::check_token_hold(); // the token is free
    sl_log_set_console(1);
    sl_log_remove_sink(sink);
    return reports;
}

} // namespace

TEST_CASE("debug builds report a thread that holds the token across a retrace without a handoff point, once") {
    Os os;
    CHECK_EQ(holds_reported(false), 1);
    CHECK_EQ(holds_reported(true), 0);
}
#endif
