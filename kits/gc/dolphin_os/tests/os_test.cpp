// SPDX-License-Identifier: GPL-3.0-or-later
// The Dolphin SDK's OS objects on core os: queues keep the SDK's fields and order, wake blocked threads and rebind
// in place; a queue and a mutex initialized write every byte; interrupt state and time read as the SDK's.
#include <sonar/kit/dolphin_os/dolphin_os.h>

#include "boot.hpp"
#include "sl_test.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

extern "C" int sl_test_dolphin_os_c(void);

using dolphin_os_test::Boot;

namespace {

void* as_message(int value) { return reinterpret_cast<void*>(static_cast<intptr_t>(value)); }
int as_int(void* message) { return static_cast<int>(reinterpret_cast<intptr_t>(message)); }

struct Receiver {
    sl_dolphin_os_message_queue* queue;
    int received = -1;
    int used_after = -1;
};

void* receive_blocking(void* arg) {
    auto* r = static_cast<Receiver*>(arg);
    void* message = nullptr;
    if (sl_dolphin_os_queue_receive(r->queue, &message, SL_DOLPHIN_OS_MESSAGE_BLOCK))
        r->received = as_int(message);
    r->used_after = r->queue->used_count;
    return nullptr;
}

// A field of a struct: where it starts and how long it is, on this host.
struct Field {
    size_t offset;
    size_t size;
};
#define FIELD(type, member) (Field{offsetof(type, member), sizeof(type::member)})

// The bytes of `object` that none of `fields` covers, and how many of them are not zero.
struct Uncovered {
    size_t bytes = 0;
    size_t nonzero = 0;
};

template <class T>
Uncovered uncovered(const T& object, std::initializer_list<Field> fields) {
    unsigned char bytes[sizeof(T)];
    std::memcpy(bytes, &object, sizeof bytes);
    bool covered[sizeof(T)] = {};
    for (const Field& f : fields)
        for (size_t i = f.offset; i < f.offset + f.size; ++i)
            covered[i] = true;
    Uncovered u;
    for (size_t i = 0; i < sizeof(T); ++i)
        if (!covered[i]) {
            ++u.bytes;
            if (bytes[i] != 0)
                ++u.nonzero;
        }
    return u;
}

Uncovered uncovered(const sl_dolphin_os_message_queue& queue) {
    using Q = sl_dolphin_os_message_queue;
    return uncovered(queue, {FIELD(Q, queue_send), FIELD(Q, queue_receive), FIELD(Q, msg_array), FIELD(Q, msg_count),
                             FIELD(Q, first_index), FIELD(Q, used_count)});
}

Uncovered uncovered(const sl_dolphin_os_mutex& mutex) {
    using M = sl_dolphin_os_mutex;
    return uncovered(mutex, {FIELD(M, queue), FIELD(M, thread), FIELD(M, count), FIELD(M, link)});
}

} // namespace

TEST_CASE("a queue keeps its messages in the game's array, in the SDK's order and fields") {
    Boot boot;
    REQUIRE(boot.attached);
    void* messages[3] = {};
    sl_dolphin_os_message_queue queue;
    sl_dolphin_os_queue_init(&queue, messages, 3);
    CHECK(sl_dolphin_os_queue_handle(&queue).id != 0);
    CHECK(queue.msg_array == messages);
    CHECK_EQ(queue.msg_count, 3);
    CHECK_EQ(queue.used_count, 0);
    CHECK(queue.queue_send.head == nullptr);
    CHECK(queue.queue_receive.tail == nullptr);

    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(1), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(2), SL_DOLPHIN_OS_MESSAGE_BLOCK), 1);
    CHECK_EQ(queue.first_index, 0);
    CHECK_EQ(queue.used_count, 2);
    // The SDK's jam writes before the oldest message, wrapping.
    CHECK_EQ(sl_dolphin_os_queue_jam(&queue, as_message(0), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    CHECK_EQ(queue.first_index, 2);
    CHECK_EQ(queue.used_count, 3);
    CHECK(messages[0] == as_message(1));
    CHECK(messages[1] == as_message(2));
    CHECK(messages[2] == as_message(0));
    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(9), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 0);
    CHECK_EQ(sl_dolphin_os_queue_jam(&queue, as_message(9), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 0);
    CHECK_EQ(queue.used_count, 3);

    const int first[] = {2, 0, 1};
    for (int expected = 0; expected < 3; ++expected) {
        CHECK_EQ(queue.first_index, first[expected]);
        void* message = nullptr;
        CHECK_EQ(sl_dolphin_os_queue_receive(&queue, &message, SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
        CHECK_EQ(as_int(message), expected);
        CHECK_EQ(queue.used_count, 2 - expected);
    }
    CHECK_EQ(queue.first_index, 2);
    // OSReceiveMessage takes a NULL message pointer, and fails on an empty queue without blocking.
    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(5), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    CHECK_EQ(sl_dolphin_os_queue_receive(&queue, nullptr, SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    CHECK_EQ(sl_dolphin_os_queue_receive(&queue, nullptr, SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 0);
    CHECK_EQ(queue.first_index, 0);
    CHECK_EQ(queue.used_count, 0);
    sl_dolphin_os_queue_release(&queue);
    CHECK_EQ(sl_dolphin_os_queue_handle(&queue).id, 0u);
}

TEST_CASE("a receiver blocked on a queue wakes when a message is sent") {
    Boot boot;
    REQUIRE(boot.attached);
    void* messages[1] = {};
    sl_dolphin_os_message_queue queue;
    sl_dolphin_os_queue_init(&queue, messages, 1);
    Receiver receiver{&queue};
    sl_os_thread_desc desc{};
    desc.entry = receive_blocking;
    desc.arg = &receiver;
    desc.priority = 1; // above the test's thread, so it runs at once and blocks
    const sl_os_thread thread = sl_os_thread_create(&desc);
    REQUIRE(thread.id != 0);
    CHECK_EQ(sl_os_thread_start(thread), SL_OK);
    CHECK_EQ(receiver.received, -1);
    // The receiver outranks the sender, so it takes the message before the send returns.
    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(7), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    CHECK_EQ(receiver.received, 7);
    CHECK_EQ(receiver.used_after, 0);
    CHECK_EQ(queue.used_count, 0);
    CHECK_EQ(queue.first_index, 0);
    CHECK_EQ(sl_os_thread_join(thread, nullptr), SL_OK);
    CHECK_EQ(sl_os_thread_destroy(thread), SL_OK);
}

TEST_CASE("initializing a queue again at the same address replaces its binding") {
    Boot boot;
    REQUIRE(boot.attached);
    void* small[1] = {};
    void* large[4] = {};
    sl_dolphin_os_message_queue queue;
    sl_dolphin_os_queue_init(&queue, small, 1);
    const sl_os_queue first = sl_dolphin_os_queue_handle(&queue);
    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(1), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    sl_dolphin_os_queue_init(&queue, large, 4);
    const sl_os_queue second = sl_dolphin_os_queue_handle(&queue);
    CHECK(second.id != 0);
    CHECK(second.id != first.id);
    CHECK_EQ(sl_os_queue_capacity(first), 0u);
    CHECK_EQ(sl_os_queue_capacity(second), 4u);
    CHECK_EQ(queue.used_count, 0);
    CHECK_EQ(sl_dolphin_os_queue_receive(&queue, nullptr, SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 0);
    for (int i = 0; i < 4; ++i)
        CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(i), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    CHECK(large[3] == as_message(3));
    CHECK(small[0] == as_message(1));

    // A queue with no room for messages stays unbound.
    sl_dolphin_os_queue_init(&queue, small, 0);
    CHECK_EQ(sl_dolphin_os_queue_handle(&queue).id, 0u);
    CHECK_EQ(sl_os_queue_capacity(second), 0u);
    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(1), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 0);
}

TEST_CASE("a queue and a mutex initialized over used memory hold zero in every byte their fields do not") {
    Boot boot;
    REQUIRE(boot.attached);
    // The host's layout pads both after a 32-bit field where the console's had none.
    if constexpr (sizeof(void*) == 8) {
        CHECK(uncovered(sl_dolphin_os_message_queue{}).bytes > 0);
        CHECK(uncovered(sl_dolphin_os_mutex{}).bytes > 0);
    }

    void* messages[2] = {};
    sl_dolphin_os_message_queue queue;
    std::memset(&queue, 0xff, sizeof queue);
    sl_dolphin_os_queue_init(&queue, messages, 2);
    CHECK(sl_dolphin_os_queue_handle(&queue).id != 0);
    CHECK(queue.queue_send.head == nullptr);
    CHECK(queue.queue_send.tail == nullptr);
    CHECK(queue.queue_receive.head == nullptr);
    CHECK(queue.queue_receive.tail == nullptr);
    CHECK(queue.msg_array == messages);
    CHECK_EQ(queue.msg_count, 2);
    CHECK_EQ(queue.first_index, 0);
    CHECK_EQ(queue.used_count, 0);
    CHECK_EQ(uncovered(queue).nonzero, 0u);
    CHECK_EQ(sl_dolphin_os_queue_send(&queue, as_message(1), SL_DOLPHIN_OS_MESSAGE_NOBLOCK), 1);
    CHECK_EQ(queue.used_count, 1);

    // A queue with no room for messages is set the same, and stays unbound.
    std::memset(&queue, 0xff, sizeof queue);
    sl_dolphin_os_queue_init(&queue, messages, 0);
    CHECK_EQ(sl_dolphin_os_queue_handle(&queue).id, 0u);
    CHECK(queue.queue_send.head == nullptr);
    CHECK(queue.queue_receive.tail == nullptr);
    CHECK(queue.msg_array == messages);
    CHECK_EQ(queue.msg_count, 0);
    CHECK_EQ(queue.first_index, 0);
    CHECK_EQ(queue.used_count, 0);
    CHECK_EQ(uncovered(queue).nonzero, 0u);

    sl_dolphin_os_mutex mutex;
    std::memset(&mutex, 0xff, sizeof mutex);
    sl_dolphin_os_mutex_init(&mutex);
    CHECK(mutex.queue.head == nullptr);
    CHECK(mutex.queue.tail == nullptr);
    CHECK(mutex.thread == nullptr);
    CHECK_EQ(mutex.count, 0);
    CHECK(mutex.link.next == nullptr);
    CHECK(mutex.link.prev == nullptr);
    CHECK_EQ(uncovered(mutex).nonzero, 0u);
    CHECK_EQ(sl_dolphin_os_mutex_try_lock(&mutex), 1);
    CHECK_EQ(mutex.count, 1);
    sl_dolphin_os_mutex_unlock(&mutex);
}

TEST_CASE("interrupt state reads as the SDK's: nonzero when enabled") {
    Boot boot;
    REQUIRE(boot.attached);
    CHECK_EQ(sl_dolphin_os_disable_interrupts(), 1);
    CHECK_EQ(sl_dolphin_os_disable_interrupts(), 0);
    CHECK_EQ(sl_dolphin_os_restore_interrupts(0), 0);
    CHECK_EQ(sl_dolphin_os_restore_interrupts(1), 0);
    CHECK_EQ(sl_dolphin_os_enable_interrupts(), 1);
    CHECK_EQ(sl_dolphin_os_restore_interrupts(0), 1);
    CHECK_EQ(sl_dolphin_os_enable_interrupts(), 0);
    sl_os_thread_info info{};
    CHECK_EQ(sl_os_thread_get_info(boot.self, &info), SL_OK);
    CHECK_EQ(info.interrupts_disabled, 0);
}

TEST_CASE("the time base and bus clock are the GameCube's") {
    Boot boot;
    REQUIRE(boot.attached);
    CHECK_EQ(sl_dolphin_os_bus_clock(), 162000000u);
    const int64_t time = sl_dolphin_os_get_time();
    const uint32_t tick = sl_dolphin_os_get_tick();
    CHECK(time >= 0);
    CHECK(static_cast<uint32_t>(sl_dolphin_os_get_time()) - tick < SL_OS_TIME_BASE_GAMECUBE);
    CHECK(sl_dolphin_os_get_time() >= time);
}

TEST_CASE("dolphin_os.h compiles as C") { CHECK_EQ(sl_test_dolphin_os_c(), 0); }
