// SPDX-License-Identifier: GPL-3.0-or-later
// Message queues: wake order, jam, blocking on full and empty queues, destruction, and no allocation in steady
// state.
#include "os_test_util.hpp"

#include <sonar/alloc.h>
#include <sonar/dev/alloc.h>

using namespace os_test;

namespace {

void* as_message(int value) { return reinterpret_cast<void*>(static_cast<intptr_t>(value)); }
int as_int(void* message) { return static_cast<int>(reinterpret_cast<intptr_t>(message)); }

struct Receiver {
    Log* log;
    int id;
    sl_os_queue queue;
};

void* receive_one(void* arg) {
    auto* r = static_cast<Receiver*>(arg);
    void* message = nullptr;
    const sl_result result = sl_os_queue_receive(r->queue, &message, SL_OS_BLOCK);
    r->log->add(result == SL_OK ? r->id * 10 + as_int(message) : -r->id);
    return nullptr;
}

} // namespace

TEST_CASE("blocked receivers get messages highest priority first, then in the order they blocked") {
    Os os;
    Log log;
    {
        Attach main_thread(10);
        sl_os_queue_desc qd{};
        qd.capacity = 4;
        const sl_os_queue queue = sl_os_queue_create(&qd);
        Receiver r1{&log, 1, queue}, r2{&log, 2, queue}, r3{&log, 3, queue}, r4{&log, 4, queue};
        const sl_os_thread t1 = make_thread(receive_one, &r1, 1);
        const sl_os_thread t2 = make_thread(receive_one, &r2, 3);
        const sl_os_thread t3 = make_thread(receive_one, &r3, 2);
        const sl_os_thread t4 = make_thread(receive_one, &r4, 3);
        for (sl_os_thread t : {t1, t2, t3, t4})
            sl_os_thread_start(t);
        set_priority(0); // all four run and block
        log.add(100);
        set_priority(10);
        for (int i = 1; i <= 4; ++i)
            CHECK_EQ(sl_os_queue_send(queue, as_message(i), SL_OS_NOBLOCK), SL_OK);
        CHECK_EQ(sl_os_queue_count(queue), 4u);
        set_priority(0);
        CHECK(log.equals({100, 21, 42, 33, 14}));
        for (sl_os_thread t : {t1, t2, t3, t4})
            finish(t);
        sl_os_queue_destroy(queue);
    }
}

TEST_CASE("jam puts a message at the front; full and empty queues fail without blocking") {
    Os os;
    Attach main_thread(0);
    void* storage[3] = {};
    sl_os_queue_desc qd{};
    qd.capacity = 3;
    qd.storage = storage;
    qd.name = "jam";
    const sl_os_queue queue = sl_os_queue_create(&qd);
    CHECK_EQ(sl_os_queue_capacity(queue), 3u);
    CHECK_EQ(sl_os_queue_send(queue, as_message(1), SL_OS_NOBLOCK), SL_OK);
    CHECK_EQ(sl_os_queue_send(queue, as_message(2), SL_OS_BLOCK), SL_OK);
    CHECK_EQ(sl_os_queue_jam(queue, as_message(0), SL_OS_NOBLOCK), SL_OK);
    CHECK_EQ(sl_os_queue_send(queue, as_message(9), SL_OS_NOBLOCK), SL_ERROR_BUSY);
    CHECK_EQ(sl_os_queue_jam(queue, as_message(9), SL_OS_NOBLOCK), SL_ERROR_BUSY);
    // The messages sit in the caller's storage, where a state dump finds them.
    CHECK(storage[0] == as_message(1));
    CHECK(storage[1] == as_message(2));
    CHECK(storage[2] == as_message(0));
    for (int expected = 0; expected < 3; ++expected) {
        void* message = nullptr;
        CHECK_EQ(sl_os_queue_receive(queue, &message, SL_OS_NOBLOCK), SL_OK);
        CHECK_EQ(as_int(message), expected);
    }
    CHECK_EQ(sl_os_queue_receive(queue, nullptr, SL_OS_NOBLOCK), SL_ERROR_BUSY);
    // Wrapping around the end of the storage.
    for (int i = 0; i < 7; ++i) {
        sl_os_queue_send(queue, as_message(i), SL_OS_NOBLOCK);
        sl_os_queue_jam(queue, as_message(100 + i), SL_OS_NOBLOCK);
        void* first = nullptr;
        void* second = nullptr;
        sl_os_queue_receive(queue, &first, SL_OS_NOBLOCK);
        sl_os_queue_receive(queue, &second, SL_OS_NOBLOCK);
        CHECK_EQ(as_int(first), 100 + i);
        CHECK_EQ(as_int(second), i);
    }
    sl_os_queue_destroy(queue);
    CHECK_EQ(sl_os_queue_send(queue, nullptr, SL_OS_NOBLOCK), SL_ERROR_NOT_FOUND);
}

namespace {

struct Sender {
    Log* log;
    sl_os_queue queue;
};

void* send_two(void* arg) {
    auto* s = static_cast<Sender*>(arg);
    sl_os_queue_send(s->queue, as_message(1), SL_OS_BLOCK);
    s->log->add(1);
    sl_os_queue_send(s->queue, as_message(2), SL_OS_BLOCK); // full: waits for room
    s->log->add(2);
    return nullptr;
}

} // namespace

TEST_CASE("a sender blocks on a full queue until a receive makes room") {
    Os os;
    Log log;
    {
        Attach main_thread(0);
        Sender s{&log, sl_os_queue_create(nullptr)};
        const sl_os_thread t = make_thread(send_two, &s, 5);
        sl_os_thread_start(t);
        log.add(100);
        void* message = nullptr;
        sl_os_queue_receive(s.queue, &message, SL_OS_BLOCK); // the sender runs here
        log.add(as_int(message) + 200);
        sl_os_queue_receive(s.queue, &message, SL_OS_BLOCK);
        log.add(as_int(message) + 200);
        CHECK(log.equals({1, 100, 2, 201, 202}));
        finish(t);
        sl_os_queue_destroy(s.queue);
    }
}

TEST_CASE("destroying a queue wakes its blocked threads with not found") {
    Os os;
    Log log;
    {
        Attach main_thread(0);
        const sl_os_queue queue = sl_os_queue_create(nullptr);
        Receiver r{&log, 3, queue};
        const sl_os_thread t = make_thread(receive_one, &r, 5);
        sl_os_thread_start(t);
        log.add(100);
        sl_os_queue_destroy(queue);
        log.add(101);
        CHECK(log.equals({100, -3, 101}));
        finish(t);
    }
}

namespace {

struct PingPong {
    sl_os_queue ping;
    sl_os_queue pong;
};

void* echo(void* arg) {
    auto* p = static_cast<PingPong*>(arg);
    for (;;) {
        void* message = nullptr;
        if (sl_os_queue_receive(p->ping, &message, SL_OS_BLOCK) != SL_OK || !message)
            return nullptr;
        sl_os_queue_send(p->pong, message, SL_OS_BLOCK);
    }
}

} // namespace

TEST_CASE("message passing between threads does not allocate") {
    Os os;
    {
        Attach main_thread(0);
        PingPong p{sl_os_queue_create(nullptr), sl_os_queue_create(nullptr)};
        const sl_os_thread t = make_thread(echo, &p, 1);
        sl_os_thread_start(t);
        sl_mem_thread_reset();
        const uint64_t before = sl_mem_stats().allocations; // every thread, the echo thread's too
        int round_trips = 0;
        for (int i = 1; i <= 1000; ++i) {
            sl_os_queue_send(p.ping, as_message(i), SL_OS_BLOCK);
            void* message = nullptr;
            sl_os_queue_receive(p.pong, &message, SL_OS_BLOCK);
            round_trips += as_int(message) == i ? 1 : 0;
        }
        CHECK_EQ(sl_mem_thread_allocations(), uint64_t{0});
        CHECK_EQ(sl_mem_stats().allocations - before, uint64_t{0});
        CHECK_EQ(round_trips, 1000);
        sl_os_queue_send(p.ping, nullptr, SL_OS_BLOCK);
        finish(t);
        sl_os_queue_destroy(p.ping);
        sl_os_queue_destroy(p.pong);
    }
}
