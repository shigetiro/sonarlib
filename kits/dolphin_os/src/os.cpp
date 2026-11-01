// The Dolphin SDK's OS objects on core os. Each bound object's address maps to its core handle in a table under its
// own lock, which is never held across a core call: a call that blocks gives up the token, and another thread's
// call on the table must still go through.
#include <sonar/base/hash_map.hpp>
#include <sonar/base/log.h>
#include <sonar/dolphin_os/os.h>

#include <cstdint>
#include <mutex>

namespace {

struct Queues {
    std::mutex m;
    sonar::HashMap<uintptr_t, sl_os_queue> bound;
};

Queues& queues() {
    static Queues q;
    return q;
}

uintptr_t key(const sl_dolphin_os_message_queue* queue) { return reinterpret_cast<uintptr_t>(queue); }

sl_os_queue find(const sl_dolphin_os_message_queue* queue) {
    Queues& q = queues();
    std::lock_guard lock(q.m);
    const sl_os_queue* handle = q.bound.find(key(queue));
    return handle ? *handle : sl_os_queue{};
}

// Removes the binding and returns its handle, for the caller to destroy outside the lock.
sl_os_queue unbind(const sl_dolphin_os_message_queue* queue) {
    Queues& q = queues();
    std::lock_guard lock(q.m);
    sl_os_queue handle{};
    if (const sl_os_queue* found = q.bound.find(key(queue))) {
        handle = *found;
        q.bound.erase(key(queue));
    }
    return handle;
}

sl_os_block block_of(int32_t flags) { return flags == SL_DOLPHIN_OS_MESSAGE_BLOCK ? SL_OS_BLOCK : SL_OS_NOBLOCK; }

// Moves the oldest message's index as core's ring moved its head, then reads the count. No os call comes between
// the read and the write of first_index, so an interrupt delivered in sl_os_queue_count sees it current.
void step(sl_dolphin_os_message_queue* queue, sl_os_queue handle, int delta) {
    const int32_t count = queue->msg_count;
    queue->first_index = (queue->first_index + delta + count) % count;
    queue->used_count = static_cast<int32_t>(sl_os_queue_count(handle));
}

int put(sl_dolphin_os_message_queue* queue, void* message, int32_t flags, bool front) {
    const sl_os_queue handle = find(queue);
    if (!handle.id) {
        SL_ERROR("dolphin_os", "%s on a queue that was never initialized", front ? "OSJamMessage" : "OSSendMessage");
        return 0;
    }
    const sl_result result =
        front ? sl_os_queue_jam(handle, message, block_of(flags)) : sl_os_queue_send(handle, message, block_of(flags));
    if (result != SL_OK)
        return 0;
    step(queue, handle, front ? -1 : 0);
    return 1;
}

} // namespace

extern "C" void sl_dolphin_os_reset(void) {
    Queues& q = queues();
    std::lock_guard lock(q.m);
    q.bound.clear();
}

extern "C" void sl_dolphin_os_queue_init(sl_dolphin_os_message_queue* queue, void** messages, int32_t count) {
    if (const sl_os_queue old = unbind(queue); old.id)
        sl_os_queue_destroy(old);
    queue->queue_send = {};
    queue->queue_receive = {};
    queue->msg_array = messages;
    queue->msg_count = count;
    queue->first_index = 0;
    queue->used_count = 0;
    if (count < 1 || !messages) {
        SL_ERROR("dolphin_os", "OSInitMessageQueue with %d messages at %p", static_cast<int>(count),
                 static_cast<void*>(messages));
        return;
    }
    sl_os_queue_desc desc{};
    desc.capacity = static_cast<uint32_t>(count);
    desc.storage = messages;
    desc.name = "OSMessageQueue";
    const sl_os_queue handle = sl_os_queue_create(&desc);
    if (!handle.id) {
        SL_ERROR("dolphin_os", "OSInitMessageQueue: core os made no queue");
        return;
    }
    Queues& q = queues();
    std::lock_guard lock(q.m);
    if (!q.bound.insert(key(queue), handle).value)
        SL_ERROR("dolphin_os", "OSInitMessageQueue: out of memory binding the queue");
}

extern "C" int sl_dolphin_os_queue_send(sl_dolphin_os_message_queue* queue, void* message, int32_t flags) {
    return put(queue, message, flags, false);
}

extern "C" int sl_dolphin_os_queue_jam(sl_dolphin_os_message_queue* queue, void* message, int32_t flags) {
    return put(queue, message, flags, true);
}

extern "C" int sl_dolphin_os_queue_receive(sl_dolphin_os_message_queue* queue, void** message, int32_t flags) {
    const sl_os_queue handle = find(queue);
    if (!handle.id) {
        SL_ERROR("dolphin_os", "OSReceiveMessage on a queue that was never initialized");
        return 0;
    }
    if (sl_os_queue_receive(handle, message, block_of(flags)) != SL_OK)
        return 0;
    step(queue, handle, 1);
    return 1;
}

extern "C" void sl_dolphin_os_queue_release(sl_dolphin_os_message_queue* queue) {
    if (const sl_os_queue old = unbind(queue); old.id)
        sl_os_queue_destroy(old);
}

extern "C" sl_os_queue sl_dolphin_os_queue_handle(const sl_dolphin_os_message_queue* queue) { return find(queue); }

// The SDK's state is nonzero when interrupts are enabled; core's is nonzero when they are disabled.
extern "C" int sl_dolphin_os_disable_interrupts(void) { return !sl_os_irq_disable(); }
extern "C" int sl_dolphin_os_enable_interrupts(void) { return !sl_os_irq_enable(); }

extern "C" int sl_dolphin_os_restore_interrupts(int enabled) {
    const int was_disabled = sl_os_irq_disable();
    sl_os_irq_restore(enabled ? 0 : 1);
    return !was_disabled;
}

extern "C" int64_t sl_dolphin_os_get_time(void) { return static_cast<int64_t>(sl_os_ticks()); }
extern "C" uint32_t sl_dolphin_os_get_tick(void) { return static_cast<uint32_t>(sl_os_ticks()); }
extern "C" uint32_t sl_dolphin_os_bus_clock(void) { return sl_os_time_base_hz() * 4u; }
