// SPDX-License-Identifier: GPL-3.0-or-later
// The Dolphin SDK's OS objects on core os. Each bound object's address maps to its core handle in a table under its
// own lock, which is never held across a core call: a call that blocks gives up the token, an interrupt delivered
// in one may call back into the kit, and another thread's call on the table must still go through.
#include <sonar/base/hash_map.hpp>
#include <sonar/base/sized.h>
#include <sonar/log.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/kit/dolphin_os/dolphin_os.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace {

// What each table binds an object to: one core handle, or for a thread queue a condition and its mutex.
struct Sleeper {
    sl_os_cond cond;
    sl_os_mutex mutex;
};

bool valid(sl_os_mutex h) { return h.id != 0; }
bool valid(sl_os_cond h) { return h.id != 0; }
bool valid(sl_os_alarm h) { return h.id != 0; }
bool valid(Sleeper h) { return h.cond.id != 0 && h.mutex.id != 0; }

void release(sl_os_queue h) {
    if (h.id)
        sl_os_queue_destroy(h);
}
void release(sl_os_mutex h) {
    if (h.id)
        sl_os_mutex_destroy(h);
}
void release(sl_os_cond h) {
    if (h.id)
        sl_os_cond_destroy(h);
}
void release(sl_os_alarm h) {
    if (h.id)
        sl_os_alarm_destroy(h);
}
void release(Sleeper h) {
    release(h.cond);
    release(h.mutex);
}

template <class H>
struct Table {
    std::mutex m;
    sonar::HashMap<uintptr_t, H> bound;
};

template <class H>
Table<H>& table() {
    static Table<H> t;
    return t;
}

uintptr_t key(const void* object) { return reinterpret_cast<uintptr_t>(object); }

template <class H>
H find(const void* object) {
    Table<H>& t = table<H>();
    std::lock_guard lock(t.m);
    const H* handle = t.bound.find(key(object));
    return handle ? *handle : H{};
}

// Removes the binding and releases its handle.
template <class H>
void unbind(const void* object) {
    Table<H>& t = table<H>();
    H handle{};
    {
        std::lock_guard lock(t.m);
        if (const H* found = t.bound.find(key(object))) {
            handle = *found;
            t.bound.erase(key(object));
        }
    }
    release(handle);
}

// Binds the object to `made`, replacing any binding; releases `made` when the table has no room. Nonzero on
// success.
template <class H>
bool bind(const void* object, H made, const char* what) {
    unbind<H>(object);
    Table<H>& t = table<H>();
    bool bound;
    {
        std::lock_guard lock(t.m);
        bound = t.bound.insert(key(object), made).value != nullptr;
    }
    if (!bound) {
        SL_ERROR("dolphin_os", "%s: out of memory binding the object", what);
        release(made);
    }
    return bound;
}

// The object's binding, made by `create` if it has none, as the SDK used a zeroed object that was never
// initialized. Two threads binding at once keep the first binding.
template <class H, class Create>
H bound_or_bind(const void* object, Create create, const char* what) {
    if (const H found = find<H>(object); valid(found))
        return found;
    const H made = create();
    if (!valid(made)) {
        SL_ERROR("dolphin_os", "%s: core os made no object", what);
        release(made); // the half of a Sleeper that was made
        return H{};
    }
    Table<H>& t = table<H>();
    H result{};
    {
        std::lock_guard lock(t.m);
        const auto inserted = t.bound.insert(key(object), made);
        if (inserted.value)
            result = *inserted.value;
        if (inserted.value && inserted.inserted)
            return result;
    }
    if (!valid(result))
        SL_ERROR("dolphin_os", "%s: out of memory binding the object", what);
    release(made);
    return result;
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
    const sl_os_queue handle = find<sl_os_queue>(queue);
    if (!handle.id) {
        SL_ERROR("dolphin_os", "%s on a queue that was never initialized", front ? "OSJamMessage" : "OSSendMessage");
        return 0;
    }
    // Update the game-visible ring metadata before sl_os_queue_send/jam wakes a higher-priority receiver:
    // the receiver may preempt inside send/jam, receive the message, and immediately free the struct holding queue.
    const int32_t count = queue->msg_count;
    const uint32_t cur = sl_os_queue_count(handle);
    if (count > 0 && cur < static_cast<uint32_t>(count)) {
        if (front) {
            queue->first_index = (queue->first_index - 1 + count) % count;
        }
        queue->used_count = static_cast<int32_t>(cur + 1);
        const sl_result result =
            front ? sl_os_queue_jam(handle, message, SL_OS_NOBLOCK) : sl_os_queue_send(handle, message, SL_OS_NOBLOCK);
        if (result == SL_OK) {
            return 1;
        }
        if (flags != SL_DOLPHIN_OS_MESSAGE_BLOCK) {
            queue->used_count = static_cast<int32_t>(sl_os_queue_count(handle));
            return 0;
        }
    }
    const sl_result result =
        front ? sl_os_queue_jam(handle, message, block_of(flags)) : sl_os_queue_send(handle, message, block_of(flags));
    if (result != SL_OK)
        return 0;
    if (sl_os_queue_count(handle) > 0) {
        step(queue, handle, front ? -1 : 0);
    }
    return 1;
}

// ---- Threads

// A bound thread. A created thread's suspend count is kept here until it first reaches 0 and the core thread
// starts, as core's count starts at 0; after that core keeps it.
struct Thread {
    sl_os_thread handle{};
    sl_dolphin_os_thread_fn fn = nullptr;
    void* param = nullptr;
    uint32_t pending = 0;
    bool started = false;
    bool detached = false;
};

struct Threads {
    std::mutex m;
    sonar::HashMap<uintptr_t, Thread*> bound;
    sonar::HashMap<uint32_t, void*> game_of; // core thread id to the game's OSThread
};

Threads& threads() {
    static Threads t;
    return t;
}

// A bound thread's fields, read under the lock for use outside it.
struct Snapshot {
    sl_os_thread handle{};
    bool found = false;
    bool detached = false;
};

Snapshot look(const void* thread) {
    Threads& t = threads();
    std::lock_guard lock(t.m);
    Thread* const* found = t.bound.find(key(thread));
    if (!found)
        return {};
    return {(*found)->handle, true, (*found)->detached};
}

bool in_range(int32_t priority) {
    return priority >= SL_DOLPHIN_OS_PRIORITY_MIN && priority <= SL_DOLPHIN_OS_PRIORITY_MAX;
}

// The SDK runs priority 0 first; core runs the larger first.
int32_t core_priority(int32_t priority) { return -priority; }

sl_os_thread_state core_state(sl_os_thread handle) {
    sl_os_thread_info info{};
    return sl_os_thread_get_info(handle, &info) == SL_OK ? info.state : SL_OS_THREAD_INVALID;
}

bool ended(sl_os_thread handle) {
    const sl_os_thread_state state = core_state(handle);
    return state == SL_OS_THREAD_EXITED || state == SL_OS_THREAD_INVALID;
}

// Ends the binding of `thread` to `handle` if it is still that one, destroying the core thread, which has ended.
void end_binding(const void* thread, sl_os_thread handle) {
    Threads& t = threads();
    Thread* record = nullptr;
    {
        std::lock_guard lock(t.m);
        Thread* const* found = t.bound.find(key(thread));
        if (!found || (*found)->handle.id != handle.id)
            return;
        record = *found;
        t.bound.erase(key(thread));
        t.game_of.erase(handle.id);
    }
    sl_os_thread_destroy(handle);
    sonar::mem_delete(record);
}

// Ends the bindings of detached threads that have ended, which no join will.
void sweep() {
    struct Detached {
        uintptr_t thread;
        sl_os_thread handle;
    };
    sonar::Vector<Detached> detached;
    {
        Threads& t = threads();
        std::lock_guard lock(t.m);
        for (auto [thread, record] : t.bound)
            if (record->detached && !detached.push_back({thread, record->handle}))
                break;
    }
    for (const Detached& d : detached)
        if (ended(d.handle))
            end_binding(reinterpret_cast<const void*>(d.thread), d.handle);
}

void* trampoline(void* arg) {
    const Thread* record = static_cast<const Thread*>(arg);
    return record->fn(record->param);
}

// ---- Thread queues, mutexes and conditions

Sleeper make_sleeper() {
    sl_os_cond_desc cond{};
    cond.name = "OSThreadQueue";
    sl_os_mutex_desc mutex{};
    mutex.name = "OSThreadQueue";
    return {sl_os_cond_create(&cond), sl_os_mutex_create(&mutex)};
}

sl_os_mutex make_mutex() {
    sl_os_mutex_desc desc{};
    desc.name = "OSMutex";
    return sl_os_mutex_create(&desc);
}

sl_os_cond make_cond() {
    sl_os_cond_desc desc{};
    desc.name = "OSCond";
    return sl_os_cond_create(&desc);
}

// ---- Alarms

// Runs in interrupt context, as the SDK's alarm handler did: a one-shot alarm is disarmed and a periodic one's
// fire moves to its next occurrence before the game's handler runs, so the handler may set or cancel it again.
void on_alarm(void* user, sl_os_alarm) {
    auto* alarm = static_cast<sl_dolphin_os_alarm*>(user);
    const sl_dolphin_os_alarm_handler handler = alarm->handler;
    if (alarm->period > 0)
        alarm->fire += alarm->period;
    else
        alarm->handler = nullptr;
    if (handler)
        handler(alarm, nullptr);
}

void arm(sl_dolphin_os_alarm* alarm, int64_t fire, int64_t period, sl_dolphin_os_alarm_handler handler,
         const char* what) {
    const sl_os_alarm handle = bound_or_bind<sl_os_alarm>(
        alarm,
        [alarm] {
            sl_os_alarm_desc desc{};
            desc.fn = on_alarm;
            desc.user = alarm;
            desc.name = "OSAlarm";
            return sl_os_alarm_create(&desc);
        },
        what);
    if (!handle.id)
        return;
    // As the SDK did, with interrupts disabled, so the alarm cannot fire between its fields and its setting.
    const int disabled = sl_os_irq_disable();
    alarm->handler = handler;
    alarm->fire = fire;
    alarm->period = period;
    sl_os_alarm_set(handle, fire < 0 ? 0 : static_cast<uint64_t>(fire), static_cast<uint64_t>(period));
    sl_os_irq_restore(disabled);
}

} // namespace

extern "C" void sl_dolphin_os_reset(void) {
    {
        Threads& t = threads();
        std::lock_guard lock(t.m);
        for (auto [thread, record] : t.bound)
            sonar::mem_delete(record);
        t.bound.clear();
        t.game_of.clear();
    }
    const auto forget = [](auto& t) {
        std::lock_guard lock(t.m);
        t.bound.clear();
    };
    forget(table<sl_os_queue>());
    forget(table<sl_os_mutex>());
    forget(table<sl_os_cond>());
    forget(table<sl_os_alarm>());
    forget(table<Sleeper>());
}

// ---- Message queues

extern "C" void sl_dolphin_os_queue_init(sl_dolphin_os_message_queue* queue, void** messages, int32_t count) {
    unbind<sl_os_queue>(queue);
    // Every byte, the padding the host's layout adds among them, which assigning the fields would leave as it was.
    std::memset(queue, 0, sizeof *queue);
    queue->msg_array = messages;
    queue->msg_count = count;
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
    bind(queue, handle, "OSInitMessageQueue");
}

extern "C" int sl_dolphin_os_queue_send(sl_dolphin_os_message_queue* queue, void* message, int32_t flags) {
    return put(queue, message, flags, false);
}

extern "C" int sl_dolphin_os_queue_jam(sl_dolphin_os_message_queue* queue, void* message, int32_t flags) {
    return put(queue, message, flags, true);
}

extern "C" int sl_dolphin_os_queue_receive(sl_dolphin_os_message_queue* queue, void** message, int32_t flags) {
    const sl_os_queue handle = find<sl_os_queue>(queue);
    if (!handle.id) {
        SL_ERROR("dolphin_os", "OSReceiveMessage on a queue that was never initialized");
        return 0;
    }
    if (sl_os_queue_receive(handle, message, block_of(flags)) != SL_OK)
        return 0;
    step(queue, handle, 1);
    return 1;
}

extern "C" void sl_dolphin_os_queue_release(sl_dolphin_os_message_queue* queue) { unbind<sl_os_queue>(queue); }

extern "C" sl_os_queue sl_dolphin_os_queue_handle(const sl_dolphin_os_message_queue* queue) {
    return find<sl_os_queue>(queue);
}

// ---- Threads

extern "C" int sl_dolphin_os_thread_bind_current(void* thread, int32_t priority) {
    const sl_os_thread self = sl_os_thread_current();
    if (!self.id || sl_os_is_irq_active() || !in_range(priority)) {
        SL_ERROR("dolphin_os", "binding the default thread: not a game thread, or priority %d",
                 static_cast<int>(priority));
        return 0;
    }
    if (const Snapshot old = look(thread); old.found) {
        if (old.handle.id == self.id)
            return sl_os_thread_set_priority(self, core_priority(priority)) == SL_OK;
        if (!ended(old.handle)) {
            SL_ERROR("dolphin_os", "binding the default thread at %p, which another thread is bound to", thread);
            return 0;
        }
        end_binding(thread, old.handle);
    }
    auto* record = sonar::mem_new<Thread>();
    if (!record)
        return 0;
    record->handle = self;
    record->started = true;
    sl_os_thread_set_priority(self, core_priority(priority));
    Threads& t = threads();
    std::lock_guard lock(t.m);
    if (!t.bound.insert(key(thread), record).inserted || !t.game_of.insert_or_assign(self.id, thread)) {
        t.bound.erase(key(thread));
        sonar::mem_delete(record);
        return 0;
    }
    return 1;
}

extern "C" int sl_dolphin_os_thread_create(void* thread, sl_dolphin_os_thread_fn fn, void* param, int32_t priority) {
    if (!fn || !in_range(priority)) {
        SL_ERROR("dolphin_os", "OSCreateThread with priority %d", static_cast<int>(priority));
        return 0;
    }
    sweep();
    if (const Snapshot old = look(thread); old.found) {
        if (!ended(old.handle)) {
            SL_ERROR("dolphin_os", "OSCreateThread at %p, a thread that could still run", thread);
            return 0;
        }
        end_binding(thread, old.handle);
    }
    auto* record = sonar::mem_new<Thread>();
    if (!record)
        return 0;
    record->fn = fn;
    record->param = param;
    record->pending = 1;
    sl_os_thread_desc desc{};
    desc.entry = trampoline;
    desc.arg = record;
    desc.priority = core_priority(priority);
    desc.name = "OSThread";
    record->handle = sl_os_thread_create(&desc);
    if (!record->handle.id) {
        SL_ERROR("dolphin_os", "OSCreateThread: core os made no thread");
        sonar::mem_delete(record);
        return 0;
    }
    bool bound;
    {
        Threads& t = threads();
        std::lock_guard lock(t.m);
        bound = t.bound.insert(key(thread), record).inserted;
        if (bound && !t.game_of.insert_or_assign(record->handle.id, thread)) {
            t.bound.erase(key(thread));
            bound = false;
        }
    }
    if (!bound) {
        // Another thread bound the address meanwhile, or the table had no room.
        SL_ERROR("dolphin_os", "OSCreateThread: could not bind the thread at %p", thread);
        sl_os_thread_destroy(record->handle);
        sonar::mem_delete(record);
    }
    return bound;
}

extern "C" int32_t sl_dolphin_os_thread_resume(void* thread) {
    sl_os_thread running{};
    sl_os_thread start{};
    int32_t previous = -1;
    {
        Threads& t = threads();
        std::lock_guard lock(t.m);
        Thread* const* found = t.bound.find(key(thread));
        if (!found)
            return -1;
        Thread* record = *found;
        if (record->started) {
            running = record->handle;
        } else {
            previous = static_cast<int32_t>(record->pending);
            if (record->pending > 0 && --record->pending == 0) {
                record->started = true;
                start = record->handle;
            }
        }
    }
    if (running.id)
        return static_cast<int32_t>(sl_os_thread_resume(running));
    if (start.id)
        sl_os_thread_start(start);
    return previous;
}

extern "C" int32_t sl_dolphin_os_thread_suspend(void* thread) {
    sl_os_thread running{};
    {
        Threads& t = threads();
        std::lock_guard lock(t.m);
        Thread* const* found = t.bound.find(key(thread));
        if (!found)
            return -1;
        if (!(*found)->started)
            return static_cast<int32_t>((*found)->pending++);
        running = (*found)->handle;
    }
    return static_cast<int32_t>(sl_os_thread_suspend(running));
}

extern "C" void* sl_dolphin_os_thread_current(void) {
    const sl_os_thread self = sl_os_thread_current();
    if (!self.id)
        return nullptr;
    Threads& t = threads();
    std::lock_guard lock(t.m);
    void* const* thread = t.game_of.find(self.id);
    return thread ? *thread : nullptr;
}

extern "C" void sl_dolphin_os_thread_exit(void* value) { sl_os_thread_exit(value); }

extern "C" void sl_dolphin_os_thread_cancel(void* thread) {
    Snapshot s;
    {
        Threads& t = threads();
        std::lock_guard lock(t.m);
        Thread* const* found = t.bound.find(key(thread));
        if (!found)
            return;
        // A thread that never started ends here, and a later resume must not start it.
        (*found)->started = true;
        s = {(*found)->handle, true, (*found)->detached};
    }
    const bool self = sl_os_thread_current().id == s.handle.id && !sl_os_is_irq_active();
    sl_os_thread_cancel(s.handle);
    if (s.detached && !self)
        end_binding(thread, s.handle);
}

extern "C" int sl_dolphin_os_thread_join(void* thread, void** value) {
    const Snapshot s = look(thread);
    if (!s.found || s.detached)
        return 0;
    void* result = nullptr;
    if (sl_os_thread_join(s.handle, &result) != SL_OK)
        return 0;
    if (value)
        *value = result;
    end_binding(thread, s.handle);
    return 1;
}

extern "C" void sl_dolphin_os_thread_detach(void* thread) {
    sl_os_thread handle{};
    {
        Threads& t = threads();
        std::lock_guard lock(t.m);
        Thread* const* found = t.bound.find(key(thread));
        if (!found)
            return;
        (*found)->detached = true;
        handle = (*found)->handle;
    }
    if (ended(handle) && sl_os_thread_current().id != handle.id)
        end_binding(thread, handle);
}

extern "C" int sl_dolphin_os_thread_is_terminated(void* thread) {
    const Snapshot s = look(thread);
    return !s.found || ended(s.handle);
}

extern "C" int32_t sl_dolphin_os_thread_state(void* thread) {
    const Snapshot s = look(thread);
    if (!s.found)
        return 0;
    switch (core_state(s.handle)) {
    case SL_OS_THREAD_CREATED:
    case SL_OS_THREAD_READY: return SL_DOLPHIN_OS_THREAD_READY;
    case SL_OS_THREAD_RUNNING: return SL_DOLPHIN_OS_THREAD_RUNNING;
    case SL_OS_THREAD_WAITING:
    case SL_OS_THREAD_HOST: // in a blocking host call, such as a disc read, which the console waited on
        return SL_DOLPHIN_OS_THREAD_WAITING;
    case SL_OS_THREAD_EXITED: return SL_DOLPHIN_OS_THREAD_MORIBUND;
    case SL_OS_THREAD_INVALID: break;
    }
    return 0;
}

extern "C" int32_t sl_dolphin_os_thread_priority(void* thread) {
    const Snapshot s = look(thread);
    sl_os_thread_info info{};
    if (!s.found || sl_os_thread_get_info(s.handle, &info) != SL_OK)
        return -1;
    return -info.base_priority;
}

extern "C" int sl_dolphin_os_thread_set_priority(void* thread, int32_t priority) {
    const Snapshot s = look(thread);
    if (!s.found || !in_range(priority))
        return 0;
    return sl_os_thread_set_priority(s.handle, core_priority(priority)) == SL_OK;
}

extern "C" void sl_dolphin_os_thread_yield(void) { sl_os_thread_yield(); }

extern "C" int32_t sl_dolphin_os_thread_count(void) {
    sweep();
    Threads& t = threads();
    std::lock_guard lock(t.m);
    return static_cast<int32_t>(t.bound.size());
}

// With interrupts disabled from the sleep to the wait, as the SDK slept, so no wakeup comes between them.
extern "C" void sl_dolphin_os_thread_sleep(sl_dolphin_os_thread_queue* queue) {
    const Sleeper s = bound_or_bind<Sleeper>(queue, make_sleeper, "OSSleepThread");
    if (!valid(s))
        return;
    const int disabled = sl_os_irq_disable();
    sl_os_mutex_lock(s.mutex);
    sl_os_cond_wait(s.cond, s.mutex);
    sl_os_mutex_unlock(s.mutex);
    sl_os_irq_restore(disabled);
}

extern "C" void sl_dolphin_os_thread_wakeup(sl_dolphin_os_thread_queue* queue) {
    if (const Sleeper s = find<Sleeper>(queue); valid(s))
        sl_os_cond_broadcast(s.cond);
}

// ---- Mutexes and conditions

extern "C" void sl_dolphin_os_mutex_init(sl_dolphin_os_mutex* mutex) {
    unbind<sl_os_mutex>(mutex);
    std::memset(mutex, 0, sizeof *mutex); // every byte, as a queue's
    if (const sl_os_mutex handle = make_mutex(); handle.id)
        bind(mutex, handle, "OSInitMutex");
    else
        SL_ERROR("dolphin_os", "OSInitMutex: core os made no mutex");
}

// The owner and count are the locking thread's to write, after it locks and before it unlocks.
extern "C" void sl_dolphin_os_mutex_lock(sl_dolphin_os_mutex* mutex) {
    const sl_os_mutex handle = bound_or_bind<sl_os_mutex>(mutex, make_mutex, "OSLockMutex");
    if (!handle.id || sl_os_mutex_lock(handle) != SL_OK)
        return;
    mutex->thread = sl_dolphin_os_thread_current();
    ++mutex->count;
}

extern "C" int sl_dolphin_os_mutex_try_lock(sl_dolphin_os_mutex* mutex) {
    const sl_os_mutex handle = bound_or_bind<sl_os_mutex>(mutex, make_mutex, "OSTryLockMutex");
    if (!handle.id || sl_os_mutex_try_lock(handle) != SL_OK)
        return 0;
    mutex->thread = sl_dolphin_os_thread_current();
    ++mutex->count;
    return 1;
}

extern "C" void sl_dolphin_os_mutex_unlock(sl_dolphin_os_mutex* mutex) {
    if (mutex->count <= 0 || mutex->thread != sl_dolphin_os_thread_current())
        return;
    const sl_os_mutex handle = find<sl_os_mutex>(mutex);
    if (!handle.id)
        return;
    if (--mutex->count == 0)
        mutex->thread = nullptr;
    sl_os_mutex_unlock(handle);
}

extern "C" void sl_dolphin_os_cond_init(sl_dolphin_os_cond* cond) {
    unbind<sl_os_cond>(cond);
    cond->queue = {};
    if (const sl_os_cond handle = make_cond(); handle.id)
        bind(cond, handle, "OSInitCond");
    else
        SL_ERROR("dolphin_os", "OSInitCond: core os made no condition");
}

extern "C" void sl_dolphin_os_cond_wait(sl_dolphin_os_cond* cond, sl_dolphin_os_mutex* mutex) {
    void* const self = sl_dolphin_os_thread_current();
    if (mutex->count <= 0 || mutex->thread != self)
        return;
    const sl_os_mutex lock = find<sl_os_mutex>(mutex);
    const sl_os_cond handle = bound_or_bind<sl_os_cond>(cond, make_cond, "OSWaitCond");
    if (!lock.id || !handle.id)
        return;
    // Core releases and retakes every lock; the mirror shows the mutex free meanwhile, as the SDK's did.
    const int32_t count = mutex->count;
    mutex->count = 0;
    mutex->thread = nullptr;
    sl_os_cond_wait(handle, lock);
    mutex->thread = self;
    mutex->count = count;
}

extern "C" void sl_dolphin_os_cond_signal(sl_dolphin_os_cond* cond) {
    if (const sl_os_cond handle = find<sl_os_cond>(cond); handle.id)
        sl_os_cond_broadcast(handle);
}

// ---- Alarms

extern "C" void sl_dolphin_os_alarm_create(sl_dolphin_os_alarm* alarm) {
    unbind<sl_os_alarm>(alarm);
    alarm->handler = nullptr;
}

extern "C" void sl_dolphin_os_alarm_set(sl_dolphin_os_alarm* alarm, int64_t ticks,
                                        sl_dolphin_os_alarm_handler handler) {
    arm(alarm, sl_dolphin_os_get_time() + ticks, 0, handler, "OSSetAlarm");
}

extern "C" void sl_dolphin_os_alarm_set_abs(sl_dolphin_os_alarm* alarm, int64_t time,
                                            sl_dolphin_os_alarm_handler handler) {
    arm(alarm, time, 0, handler, "OSSetAbsAlarm");
}

extern "C" void sl_dolphin_os_alarm_set_periodic(sl_dolphin_os_alarm* alarm, int64_t start, int64_t period,
                                                 sl_dolphin_os_alarm_handler handler) {
    if (period <= 0) {
        SL_ERROR("dolphin_os", "OSSetPeriodicAlarm with period %lld", static_cast<long long>(period));
        return;
    }
    alarm->start = start;
    // The SDK's first occurrence: the start, or once it has passed, the first one after now.
    const int64_t now = sl_dolphin_os_get_time();
    const int64_t fire = start < now ? start + period * ((now - start) / period + 1) : start;
    arm(alarm, fire, period, handler, "OSSetPeriodicAlarm");
}

extern "C" void sl_dolphin_os_alarm_cancel(sl_dolphin_os_alarm* alarm) {
    const sl_os_alarm handle = find<sl_os_alarm>(alarm);
    const int disabled = sl_os_irq_disable();
    if (handle.id)
        sl_os_alarm_cancel(handle);
    alarm->handler = nullptr;
    sl_os_irq_restore(disabled);
}

// ---- Interrupts and time

// The SDK's state is nonzero when interrupts are enabled; core's is nonzero when they are disabled.
extern "C" int sl_dolphin_os_disable_interrupts(void) { return !sl_os_irq_disable(); }
extern "C" int sl_dolphin_os_enable_interrupts(void) { return !sl_os_irq_enable(); }

extern "C" int sl_dolphin_os_restore_interrupts(int enabled) {
    const int was_disabled = sl_os_irq_disable();
    sl_os_irq_restore(enabled ? 0 : 1);
    return !was_disabled;
}

extern "C" int64_t sl_dolphin_os_get_time(void) { return static_cast<int64_t>(sl_os_get_ticks()); }
extern "C" uint32_t sl_dolphin_os_get_tick(void) { return static_cast<uint32_t>(sl_os_get_ticks()); }
extern "C" uint32_t sl_dolphin_os_bus_clock(void) { return sl_os_time_base_hz() * 4u; }

// ---- System settings

namespace {

// Serializes the read-modify-write of core's settings, so two setters don't lose each other's change.
std::mutex settings_mutex;

template <class F>
void change_settings(F change) {
    std::lock_guard<std::mutex> lock(settings_mutex);
    sl_os_settings settings;
    sl_os_settings_get(&settings);
    change(settings);
    sl_os_settings_set(&settings);
}

sl_os_settings current_settings() {
    sl_os_settings settings;
    sl_os_settings_get(&settings);
    return settings;
}

} // namespace

extern "C" uint32_t sl_dolphin_os_sound_mode(void) {
    return current_settings().sound_mode == SL_OS_SOUND_MONO ? SL_DOLPHIN_OS_SOUND_MONO : SL_DOLPHIN_OS_SOUND_STEREO;
}

extern "C" void sl_dolphin_os_set_sound_mode(uint32_t mode) {
    change_settings([mode](sl_os_settings& s) { s.sound_mode = (mode & 1u) ? SL_OS_SOUND_STEREO : SL_OS_SOUND_MONO; });
}

extern "C" uint32_t sl_dolphin_os_progressive_mode(void) {
    return current_settings().progressive_scan == SL_OS_TOGGLE_ON ? 1u : 0u;
}

extern "C" void sl_dolphin_os_set_progressive_mode(uint32_t mode) {
    change_settings(
        [mode](sl_os_settings& s) { s.progressive_scan = (mode & 1u) ? SL_OS_TOGGLE_ON : SL_OS_TOGGLE_OFF; });
}

extern "C" uint16_t sl_dolphin_os_font_encode(void) {
    return current_settings().font_encoding == SL_OS_FONT_SHIFT_JIS ? SL_DOLPHIN_OS_FONT_SJIS : SL_DOLPHIN_OS_FONT_ANSI;
}

// ---- Reset

extern "C" sl_result sl_dolphin_os_reset_system(int32_t reset, uint32_t code, const void* region, size_t region_size) {
    sl_os_reset_desc desc{};
    switch (reset) {
    case SL_DOLPHIN_OS_RESET_HOTRESET:
        // The SDK wrote the code shifted left by three into the reset register, and read it back shifted right.
        desc.code = code & 0x1FFFFFFFu;
        break;
    case SL_DOLPHIN_OS_RESET_RESTART: desc.code = SL_DOLPHIN_OS_RESETCODE_RESTART; break;
    default: return SL_ERROR_UNSUPPORTED;
    }
    desc.region = region;
    desc.region_size = region ? region_size : 0;
    return sl_os_reset(&desc);
}

extern "C" uint32_t sl_dolphin_os_reset_code(void) {
    uint32_t code = 0;
    return sl_os_boot_reset(&code, nullptr, 0, nullptr) ? code : 0;
}

// ---- Main memory

namespace {

struct Memory {
    std::mutex m; // serializes create and destroy
    sl_mem_arena arena{};
    std::atomic<unsigned char*> base{nullptr};
    std::atomic<uint32_t> size{0};
    std::atomic<void*> arena_lo{reinterpret_cast<void*>(-1)}; // the SDK's values before the console's boot set them
    std::atomic<void*> arena_hi{nullptr};
};

Memory& memory() {
    static Memory m;
    return m;
}

} // namespace

extern "C" sl_result sl_dolphin_os_memory_create(uint32_t size, const sl_mem_arena_desc* options) {
    if (size <= SL_DOLPHIN_OS_LOW_MEMORY_SIZE || size % 32u)
        return SL_ERROR_INVALID_ARGUMENT;
    Memory& mem = memory();
    std::lock_guard<std::mutex> lock(mem.m);
    if (mem.arena.id)
        return SL_ERROR_ALREADY_INITIALIZED;
    sl_mem_arena_desc desc{};
    sl_mem_arena_desc scratch;
    if (options && !(options = SL_SIZED_READ_GROWN(sl_mem_arena_desc, place_align, options, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    if (options)
        desc = *options;
    desc.struct_size = sizeof desc;
    desc.size = size;
    desc.kind = SL_MEM_ARENA_MAIN;
    desc.name = "main memory";
    desc.place_align = uint64_t{1} << 32; // physical 0 at a host address whose low 32 bits are the console's
    desc.place_offset = SL_DOLPHIN_OS_BASE_CACHED;
    const sl_mem_arena arena = sl_mem_arena_create(&desc);
    sl_mem_arena_info info{};
    if (!arena.id || sl_mem_arena_get_info(arena, &info) != SL_OK) {
        if (arena.id)
            sl_mem_arena_destroy(arena);
        SL_ERROR("dolphin_os", "could not create %u bytes of main memory", size);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    auto* base = static_cast<unsigned char*>(info.base);
    std::memset(base, 0, SL_DOLPHIN_OS_LOW_MEMORY_SIZE);
    std::memcpy(base + SL_DOLPHIN_OS_LOW_MEMORY_SIZE_FIELD, &size, sizeof size);
    mem.arena = arena;
    mem.size.store(size);
    mem.arena_lo.store(base + SL_DOLPHIN_OS_LOW_MEMORY_SIZE);
    mem.arena_hi.store(base + size);
    mem.base.store(base);
    return SL_OK;
}

extern "C" void sl_dolphin_os_memory_destroy(void) {
    Memory& mem = memory();
    std::lock_guard<std::mutex> lock(mem.m);
    if (!mem.arena.id)
        return;
    mem.base.store(nullptr);
    mem.size.store(0);
    mem.arena_lo.store(reinterpret_cast<void*>(-1));
    mem.arena_hi.store(nullptr);
    sl_mem_arena_destroy(mem.arena);
    mem.arena = sl_mem_arena{};
}

extern "C" void* sl_dolphin_os_memory_base(void) { return memory().base.load(); }
extern "C" uint32_t sl_dolphin_os_memory_size(void) { return memory().size.load(); }

extern "C" sl_mem_arena sl_dolphin_os_memory_arena(void) {
    Memory& mem = memory();
    std::lock_guard<std::mutex> lock(mem.m);
    return mem.arena;
}

extern "C" void* sl_dolphin_os_arena_lo(void) { return memory().arena_lo.load(); }
extern "C" void* sl_dolphin_os_arena_hi(void) { return memory().arena_hi.load(); }
extern "C" void sl_dolphin_os_set_arena_lo(void* lo) { memory().arena_lo.store(lo); }
extern "C" void sl_dolphin_os_set_arena_hi(void* hi) { memory().arena_hi.store(hi); }
