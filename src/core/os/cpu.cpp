// SPDX-License-Identifier: GPL-3.0-or-later
// The CPU token, the scheduler, interrupt delivery, the alarm list and os's lifetime.
#include "os/cpu.hpp"
#include "os/hold.h"

#include <sonar/alloc.h>
#include <sonar/base/rate.h>
#include <sonar/base/config.h>
#include <sonar/base/sized.h>
#include <sonar/log.h>
#include <sonar/rate.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <new>

namespace sonar::os {

thread_local Thread* tls_thread = nullptr;
thread_local bool tls_irq = false;
thread_local bool tls_holding = false;

namespace {

alignas(Cpu) unsigned char cpu_storage[sizeof(Cpu)];
std::atomic<Cpu*> started_cpu{nullptr};
std::mutex lifetime;
bool cpu_leaked = false; // under lifetime

bool runnable(const Thread* t) { return t->state == ThreadState::Running && t->suspend_count == 0 && !t->cancelled; }

bool interrupts_pending(const Cpu& c) { return c.raised != 0 || c.alarm_due; }

// Normal mode delivers pending interrupts at handoff points: into `interrupted` when its interrupts are enabled,
// or with no thread interrupted.
bool deliverable(const Cpu& c, const Thread* interrupted) {
    return !c.deterministic && !c.irq_active && interrupts_pending(c) && (!interrupted || !interrupted->irq_disabled);
}

bool alarm_before(const AlarmNode* a, const AlarmNode* b) {
    return a->due < b->due || (a->due == b->due && a->serial < b->serial);
}

void link_alarm(Cpu& c, AlarmNode* node) {
    AlarmNode* prev = nullptr;
    AlarmNode* cur = c.alarms;
    while (cur && !alarm_before(node, cur)) {
        prev = cur;
        cur = cur->next;
    }
    node->prev = prev;
    node->next = cur;
    if (cur)
        cur->prev = node;
    if (prev)
        prev->next = node;
    else
        c.alarms = node;
    node->armed = true;
}

void unlink_alarm(Cpu& c, AlarmNode* node) {
    if (node->prev)
        node->prev->next = node->next;
    else
        c.alarms = node->next;
    if (node->next)
        node->next->prev = node->prev;
    node->prev = node->next = nullptr;
    node->armed = false;
}

// start + index * period, saturating: an occurrence past the end of time never comes.
uint64_t occurrence(const AlarmNode& node) {
    if (node.period && node.index > (UINT64_MAX - node.start) / node.period)
        return UINT64_MAX;
    return node.start + node.index * node.period;
}

// The tick thread is a game thread that waits in os or is suspended.
bool tick_waits(const Cpu& c) {
    if (c.tick_thread == std::thread::id())
        return false;
    bool tick = false;
    c.threads.for_each([&](uint32_t, const Thread& t) {
        if (t.state != ThreadState::Exited && t.host_id == c.tick_thread)
            tick = t.state == ThreadState::Waiting || t.suspend_count != 0;
    });
    return tick;
}

// The idle driver's conditions apart from the CPU being idle: the tick thread waits (tick_waits), and no game
// thread can run or is in a blocking host call.
bool settled(const Cpu& c) {
    if (c.running || c.irq_active || !c.ready.empty())
        return false;
    bool host = false;
    c.threads.for_each([&](uint32_t, const Thread& t) { host = host || t.state == ThreadState::Host; });
    return !host && tick_waits(c);
}

void service_main(void* arg) {
    Cpu& c = *static_cast<Cpu*>(arg);
    host_thread_set_name("sl-os-service");
    Lock lock(c.m);
    while (!c.stopping) {
        const uint64_t now_ns = c.time.now();
        const uint64_t now = c.start_ticks + ns_to_ticks(now_ns > c.epoch_ns ? now_ns - c.epoch_ns : 0, c.hz);
        if (c.alarms && c.alarms->due <= now)
            c.alarm_due = true;
        if (interrupts_pending(c) && idle(c)) {
            dispatch(lock, c);
            grant(c);
            continue;
        }
        // Pending work with the token held waits for the holder's next handoff point, or for the CPU to go idle.
        if (c.alarms && !c.alarm_due) {
            const uint64_t due = c.alarms->due;
            const uint64_t offset = due > c.start_ticks ? ticks_to_ns(due - c.start_ticks, c.hz) : 0;
            const uint64_t at = offset > UINT64_MAX - c.epoch_ns ? UINT64_MAX : c.epoch_ns + offset;
            uint64_t wait = at > now_ns ? at - now_ns : 0;
            const uint64_t max_wait = uint64_t{3600} * SL_NS_PER_SECOND;
            if (wait > max_wait)
                wait = max_wait;
            c.service_cv.wait_for(lock, std::chrono::nanoseconds(static_cast<int64_t>(wait)));
        } else {
            c.service_cv.wait(lock);
        }
    }
}

} // namespace

Cpu* cpu() { return started_cpu.load(std::memory_order_acquire); }

Context context(const Cpu& c) {
    if (tls_irq)
        return Context::Irq;
    if (tls_thread && c.running == tls_thread)
        return Context::Game;
    return Context::Outside;
}

Thread* self(const Cpu& c) { return tls_thread && c.running == tls_thread && !tls_irq ? tls_thread : nullptr; }

bool idle(const Cpu& c) { return !c.running && !c.irq_active && !c.held; }

Cpu& cpu_instance() { return *std::launder(reinterpret_cast<Cpu*>(cpu_storage)); }

// Gives a free token to the first ready thread, or reports the CPU idle.
void grant(Cpu& c) {
    if (c.running || c.irq_active || c.held)
        return;
    if (c.stopping) {
        c.idle_cv.notify_all();
        return;
    }
    Thread* next = c.ready.front();
    if (!next) {
        c.idle_cv.notify_all();
        if (!c.deterministic && interrupts_pending(c))
            c.service_cv.notify_one();
        return;
    }
    c.ready.remove(next);
    next->state = ThreadState::Running;
    c.running = next;
    ++c.handoffs;
    next->cv.notify_one();
}

// The token is free: interrupts first, on this host thread, then the first ready thread.
void pass_token(Lock& lock, Cpu& c) {
    if (!c.held && deliverable(c, nullptr))
        dispatch(lock, c);
    grant(c);
}

void copy_name(char (&out)[32], const char* name) {
    if (!name) {
        out[0] = 0;
        return;
    }
    std::strncpy(out, name, sizeof out - 1);
    out[sizeof out - 1] = 0;
}

// ---- Lists ------------------------------------------------------------------------------------------------

void ThreadList::insert(Thread* thread) {
    SL_ASSERT(!thread->list);
    Thread* after = tail;
    while (after && after->priority < thread->priority)
        after = after->prev;
    thread->prev = after;
    thread->next = after ? after->next : head;
    if (thread->next)
        thread->next->prev = thread;
    else
        tail = thread;
    if (after)
        after->next = thread;
    else
        head = thread;
    thread->list = this;
}

void ThreadList::remove(Thread* thread) {
    SL_ASSERT(thread->list == this);
    if (thread->prev)
        thread->prev->next = thread->next;
    else
        head = thread->next;
    if (thread->next)
        thread->next->prev = thread->prev;
    else
        tail = thread->prev;
    thread->prev = thread->next = nullptr;
    thread->list = nullptr;
}

// ---- Scheduler --------------------------------------------------------------------------------------------

void update_priority(Cpu& c, Thread* thread) {
    (void)c;
    // Follows a chain of owners waiting on each other's mutexes; a cycle is a deadlock the game made, and the walk
    // stops after visiting more threads than can exist.
    for (uint32_t steps = 0; thread && steps <= handle_max_slots; ++steps) {
        int32_t priority = thread->base_priority;
        for (Mutex* m = thread->owned; m; m = m->owned_next)
            if (Thread* waiter = m->waiters.front(); waiter && waiter->priority > priority)
                priority = waiter->priority;
        if (priority == thread->priority)
            return;
        thread->priority = priority;
        if (ThreadList* list = thread->list) {
            list->remove(thread);
            list->insert(thread);
        }
        thread = thread->waiting_mutex ? thread->waiting_mutex->owner : nullptr;
    }
}

void stop_waiting(Cpu& c, Thread* thread) {
    if (thread->list)
        thread->list->remove(thread);
    if (thread->sleep.armed)
        unlink_alarm(c, &thread->sleep);
    if (Mutex* m = thread->waiting_mutex) {
        thread->waiting_mutex = nullptr;
        if (m->owner)
            update_priority(c, m->owner);
    }
}

void make_ready(Cpu& c, Thread* thread) {
    SL_ASSERT(thread->state == ThreadState::Waiting || thread->state == ThreadState::Host ||
              thread->state == ThreadState::Created);
    stop_waiting(c, thread);
    thread->state = ThreadState::Ready;
    if (thread->suspend_count == 0)
        c.ready.insert(thread);
}

void release_mutexes(Cpu& c, Thread* thread) {
    Mutex* m = thread->owned;
    thread->owned = nullptr;
    while (m) {
        Mutex* next = m->owned_next;
        m->owned_next = nullptr;
        m->owner = nullptr;
        m->count = 0;
        while (Thread* waiter = m->waiters.front())
            make_ready(c, waiter);
        m = next;
    }
}

[[noreturn]] void abandon(Lock& lock, Cpu& c, Thread* thread) {
    // The host thread never runs game code again. It parks without unwinding, so nothing on its stack is
    // destroyed and no game code runs without the token.
    host_thread_detach(thread->host);
    thread->parked = true;
    tls_thread = nullptr;
    c.idle_cv.notify_all();
    lock.unlock();
    host_thread_park_forever();
}

void wait_token(Lock& lock, Cpu& c, Thread* thread) {
    while (c.running != thread && !thread->cancelled)
        thread->cv.wait(lock);
    if (thread->cancelled)
        abandon(lock, c, thread);
}

void handoff(Lock& lock, Cpu& c, Thread* thread, bool yield) {
    ++c.handoffs;
    for (;;) {
        if (c.stopping && !thread->attached && c.running == thread) {
            // sl_os_stop waits for the token; this thread never runs game code again.
            thread->cancelled = true;
            thread->state = ThreadState::Exited;
            stop_waiting(c, thread);
            c.running = nullptr;
            abandon(lock, c, thread);
        }
        if (runnable(thread) && deliverable(c, thread)) {
            dispatch(lock, c);
            continue;
        }
        Thread* best = c.ready.front();
        if (runnable(thread)) {
            if (!best || best->priority < thread->priority || (best->priority == thread->priority && !yield))
                return;
            thread->state = ThreadState::Ready;
            c.ready.insert(thread); // behind the threads of its own priority
        } else if (thread->state == ThreadState::Running) {
            thread->state = ThreadState::Ready; // suspended: ready, but off the list until resumed
        }
        // The tick thread waiting or suspended is what normal mode's driver waits for, whoever runs next.
        if (!runnable(thread) && thread->host_id == c.tick_thread)
            c.idle_cv.notify_all();
        yield = false;
        c.running = nullptr;
        pass_token(lock, c);
        wait_token(lock, c, thread);
    }
}

void check_token_hold() {
#if SL_DEBUG_BUILD
    Cpu* c = cpu();
    if (!c)
        return;
    bool report = false;
    char name[sizeof(Thread::name)] = {};
    {
        Lock lock(c->m);
        if (context(*c) != Context::Outside)
            return;
        const Thread* holder = c->irq_active ? nullptr : c->running;
        const bool same = holder && holder == c->hold_thread && c->handoffs == c->hold_handoffs;
        report = same && !c->hold_reported;
        if (report)
            std::memcpy(name, holder->name, sizeof name);
        c->hold_reported = same;
        c->hold_thread = holder;
        c->hold_handoffs = c->handoffs;
    }
    // Logged outside the lock, as interrupt callbacks are run.
    if (report)
        SL_WARN("os",
                "game thread \"%s\" has held the CPU token for a retrace without reaching a handoff point; a loop "
                "that spins on hardware or an interrupt's flag needs sl_os_thread_sleep(1)",
                name[0] ? name : "unnamed");
#endif
}

void block(Lock& lock, Cpu& c, Thread* thread, ThreadList* list) {
    thread->state = ThreadState::Waiting;
    if (list)
        list->insert(thread);
    handoff(lock, c, thread);
}

void after_change(Lock& lock, Cpu& c, Context ctx) {
    if (ctx == Context::Game)
        handoff(lock, c, tls_thread);
    else if (ctx == Context::Outside)
        grant(c);
}

void dispatch(Lock& lock, Cpu& c) {
    SL_ASSERT(!c.irq_active);
    c.irq_active = true;
    tls_irq = true;
    c.alarm_due = false;
    // Everything due by the time delivery starts fires, in order; later occurrences wait for the next delivery,
    // so a short period cannot keep interrupt context busy for good.
    const uint64_t now = system_ticks(c);
    for (;;) {
        if (AlarmNode* node = c.alarms; node && node->due <= now) {
            unlink_alarm(c, node);
            if (node->period) {
                ++node->index;
                node->due = occurrence(*node);
                link_alarm(c, node);
            }
            if (node->sleeper) {
                make_ready(c, node->sleeper);
                continue;
            }
            const uint32_t id = node->alarm_id;
            const Alarm* alarm = c.alarm_pool.get(id);
            const sl_os_alarm_fn fn = alarm->fn;
            void* const user = alarm->user;
            lock.unlock();
            fn(user, sl_os_alarm{id});
            lock.lock();
            continue;
        }
        Irq* irq = c.irq_first;
        while (irq && !irq->pending)
            irq = irq->next;
        if (!irq)
            break;
        --irq->pending;
        --c.raised;
        const sl_os_irq_fn fn = irq->fn;
        void* const user = irq->user;
        lock.unlock();
        fn(user);
        lock.lock();
    }
    c.irq_active = false;
    tls_irq = false;
    if (!c.deterministic)
        c.service_cv.notify_one();
    c.idle_cv.notify_all();
}

// ---- Time -------------------------------------------------------------------------------------------------

uint64_t ns_to_ticks(uint64_t ns, uint32_t hz) { return sl_muldiv_u64(ns, hz, SL_NS_PER_SECOND); }

uint64_t ticks_to_ns(uint64_t ticks, uint32_t hz) {
    // ceil(ticks * 10^9 / hz), split so every product fits in 64 bits: the remainder times 10^9 is below
    // hz * 10^9 < 2^63.
    const uint64_t whole = ticks / hz;
    const uint64_t rest = ticks % hz;
    const uint64_t fraction = (rest * SL_NS_PER_SECOND + hz - 1) / hz;
    if (whole > (UINT64_MAX - fraction) / SL_NS_PER_SECOND)
        return UINT64_MAX;
    return whole * SL_NS_PER_SECOND + fraction;
}

uint64_t system_ticks(const Cpu& c) {
    const uint64_t now = c.time.now();
    return c.start_ticks + ns_to_ticks(now > c.epoch_ns ? now - c.epoch_ns : 0, c.hz);
}

void arm(Cpu& c, AlarmNode* node, uint64_t due, uint64_t period) {
    if (node->armed)
        unlink_alarm(c, node);
    node->start = due;
    node->period = period;
    node->index = 0;
    node->due = due;
    link_alarm(c, node);
    if (!c.deterministic && c.alarms == node)
        c.service_cv.notify_one();
}

void disarm(Cpu& c, AlarmNode* node) {
    if (node->armed)
        unlink_alarm(c, node);
}

// ---- Idle time --------------------------------------------------------------------------------------------

void set_tick_thread(std::thread::id id) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    c->tick_thread = id;
    c->idle_cv.notify_all();
}

bool wait_quiescent(const std::atomic<bool>& stop) {
    Cpu* c = cpu();
    if (!c)
        return false;
    Lock lock(c->m);
    for (;;) {
        if (stop.load(std::memory_order_acquire) || c->stopping)
            return false;
        if (!c->held && settled(*c))
            return true;
        c->idle_cv.wait(lock);
    }
}

bool quiescent() {
    Cpu* c = cpu();
    if (!c)
        return false;
    Lock lock(c->m);
    return !c->stopping && settled(*c);
}

bool wait_tick_waiting(const std::atomic<bool>& stop) {
    Cpu* c = cpu();
    if (!c)
        return false;
    Lock lock(c->m);
    for (;;) {
        if (stop.load(std::memory_order_acquire) || c->stopping)
            return false;
        if (tick_waits(*c))
            return true;
        c->idle_cv.wait(lock);
    }
}

bool tick_thread_waiting() {
    Cpu* c = cpu();
    if (!c)
        return false;
    Lock lock(c->m);
    return !c->stopping && tick_waits(*c);
}

sl_result irq_raise(sl_os_irq handle, bool hand_off) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    Irq* irq = c->irqs.get(handle);
    if (!irq)
        return SL_ERROR_NOT_FOUND;
    if (irq->pending == UINT32_MAX)
        return SL_ERROR_BUSY;
    ++irq->pending;
    ++c->raised;
    const Context ctx = context(*c);
    if (ctx == Context::Game) {
        if (hand_off)
            handoff(lock, *c, tls_thread);
    } else if (!c->deterministic && idle(*c)) {
        c->service_cv.notify_one();
    }
    return SL_OK;
}

sl_result irq_dispatch_waiting() {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    switch (context(*c)) {
    case Context::Irq: return SL_OK;
    case Context::Game:
        dispatch(lock, *c);
        handoff(lock, *c, tls_thread);
        return SL_OK;
    case Context::Outside: break;
    }
    return SL_ERROR_UNSUPPORTED;
}

} // namespace sonar::os

using namespace sonar;
using namespace sonar::os;

extern "C" {

sl_result sl_os_start(const sl_os_desc* desc) {
    const sl_os_desc defaults{};
    sl_os_desc scratch;
    desc = desc ? SL_SIZED_READ(sl_os_desc, desc, &scratch) : &defaults;
    if (!desc)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> guard(lifetime);
    if (started_cpu.load(std::memory_order_acquire))
        return SL_ERROR_ALREADY_INITIALIZED;
    if (cpu_leaked) {
        SL_ERROR("os", "the CPU model cannot start again: an attached thread was left in it at sl_os_stop");
        return SL_ERROR_BUSY;
    }
    if (tls_thread)
        return SL_ERROR_BUSY;

    Cpu* c = ::new (static_cast<void*>(cpu_storage)) Cpu();
    c->hz = desc->time_base_hz ? desc->time_base_hz : SL_OS_TIME_BASE_GAMECUBE;
    c->deterministic = desc->deterministic != 0;
    if (desc->time_fn)
        c->time = TimeSource{desc->time_fn, desc->time_user};
    else if (c->deterministic)
        c->time = deterministic_time().source();
    c->epoch_ns = c->time.now();
    c->start_ticks = calendar_start_ticks(desc->start_calendar, c->hz);
    c->stack_size = desc->stack_size ? desc->stack_size : host_thread_default_stack();
    if (!c->deterministic) {
#if defined(SL_PLATFORM_DREAMCAST)
        constexpr size_t service_stack = 32 * 1024;
#else
        constexpr size_t service_stack = 256 * 1024;
#endif
        if (!host_thread_start(c->service, service_main, c, service_stack)) {
            c->~Cpu();
            SL_ERROR("os", "cannot start the os service thread");
            return SL_ERROR_OUT_OF_MEMORY;
        }
        c->service_running = true;
    }
    started_cpu.store(c, std::memory_order_release);
    SL_DEBUG("os", "CPU model started: time base %u Hz, %s mode", c->hz, c->deterministic ? "deterministic" : "normal");
    return SL_OK;
}

void sl_os_stop(void) {
    std::lock_guard<std::mutex> guard(lifetime);
    Cpu* c = started_cpu.load(std::memory_order_acquire);
    if (!c)
        return;
    if (tls_thread) {
        SL_ERROR("os", "sl_os_stop called from a game thread");
        SL_ASSERT_FAIL("sl_os_stop called from a game thread");
        return;
    }
    bool leak = false;
    {
        Lock lock(c->m);
        if (tls_holding) {
            c->held = false;
            tls_holding = false;
        }
        // From here no thread takes the token, and the holder gives it up at its next handoff point.
        c->stopping = true;
        c->idle_cv.notify_all();
        while (!idle(*c))
            c->idle_cv.wait(lock);
        c->held = true;
        c->threads.for_each([&](uint32_t, Thread& t) {
            if (t.attached) {
                if (t.state != ThreadState::Exited) {
                    SL_ERROR("os", "attached game thread '%s' did not exit before sl_os_stop", t.name);
                    leak = true;
                }
                return;
            }
            if (t.state != ThreadState::Exited) {
                stop_waiting(*c, &t);
                t.state = ThreadState::Exited;
            }
            t.cancelled = true;
            t.cv.notify_one();
        });
        c->service_cv.notify_all();
    }
    if (c->service_running)
        host_thread_join(c->service);
    if (leak) {
        // A thread still waits inside the CPU's objects; freeing them would pull them from under it. The storage
        // stays taken, so os cannot start again in this process.
        cpu_leaked = true;
        started_cpu.store(nullptr, std::memory_order_release);
        SL_ASSERT_FAIL("attached game thread still in the CPU model at sl_os_stop");
        return;
    }
    {
        // Every host thread lets go of the CPU: threads that never ran return, the rest park. A thread inside a
        // blocking host call (sl_os_token_release) parks when it calls sl_os_token_acquire.
        Lock lock(c->m);
        c->threads.for_each([&](uint32_t, Thread& t) {
            while (!t.attached && !t.parked && !t.host_done)
                c->idle_cv.wait(lock);
        });
    }
    started_cpu.store(nullptr, std::memory_order_release);
    c->threads.for_each([](uint32_t, Thread& t) { host_thread_join(t.host); });
    c->queues.for_each([](uint32_t, Queue& q) {
        if (q.owns_slots)
            sl_mem_free(q.slots, sizeof(void*) * q.capacity, alignof(void*));
    });
    c->~Cpu();
    SL_DEBUG("os", "CPU model stopped");
}

int sl_os_is_started(void) { return cpu() ? 1 : 0; }

int sl_os_is_deterministic(void) {
    const Cpu* c = cpu();
    return c && c->deterministic ? 1 : 0;
}

// ---- Interrupts -------------------------------------------------------------------------------------------

sl_os_irq sl_os_irq_create(const sl_os_irq_desc* desc) {
    Cpu* c = cpu();
    sl_os_irq_desc scratch;
    if (!c || !desc || !(desc = SL_SIZED_READ(sl_os_irq_desc, desc, &scratch)) || !desc->fn)
        return {};
    Lock lock(c->m);
    const uint32_t id = c->irqs.create();
    if (!id)
        return {};
    Irq* irq = c->irqs.get(id);
    irq->fn = desc->fn;
    irq->user = desc->user;
    copy_name(irq->name, desc->name);
    irq->prev = c->irq_last;
    if (c->irq_last)
        c->irq_last->next = irq;
    else
        c->irq_first = irq;
    c->irq_last = irq;
    return sl_os_irq{id};
}

void sl_os_irq_destroy(sl_os_irq handle) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    Irq* irq = c->irqs.get(handle);
    if (!irq)
        return;
    c->raised -= irq->pending;
    if (irq->prev)
        irq->prev->next = irq->next;
    else
        c->irq_first = irq->next;
    if (irq->next)
        irq->next->prev = irq->prev;
    else
        c->irq_last = irq->prev;
    c->irqs.destroy(handle);
}

sl_result sl_os_irq_raise(sl_os_irq handle) { return irq_raise(handle, true); }

int sl_os_irq_disable(void) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    switch (context(*c)) {
    case Context::Irq: return 1;
    case Context::Game: {
        const bool previous = tls_thread->irq_disabled;
        tls_thread->irq_disabled = true;
        return previous ? 1 : 0;
    }
    case Context::Outside: break;
    }
    return 0;
}

void sl_os_irq_restore(int previous) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    if (context(*c) != Context::Game)
        return;
    tls_thread->irq_disabled = previous != 0;
    if (!previous)
        handoff(lock, *c, tls_thread);
}

int sl_os_irq_enable(void) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    switch (context(*c)) {
    case Context::Irq: return 1;
    case Context::Game: {
        const bool previous = tls_thread->irq_disabled;
        tls_thread->irq_disabled = false;
        handoff(lock, *c, tls_thread);
        return previous ? 1 : 0;
    }
    case Context::Outside: break;
    }
    return 0;
}

int sl_os_is_irq_active(void) { return tls_irq ? 1 : 0; }

sl_result sl_os_irq_dispatch(void) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    switch (context(*c)) {
    case Context::Irq: return SL_OK;
    case Context::Game:
        if (tls_thread->irq_disabled)
            return SL_ERROR_BUSY;
        dispatch(lock, *c);
        handoff(lock, *c, tls_thread);
        return SL_OK;
    case Context::Outside: break;
    }
    if (tls_holding) {
        dispatch(lock, *c);
        return SL_OK;
    }
    if (tls_thread)
        return SL_ERROR_UNSUPPORTED; // a game thread that gave the token up
    while (!idle(*c))
        c->idle_cv.wait(lock);
    dispatch(lock, *c);
    grant(*c);
    return SL_OK;
}

void sl_os_hold_begin(void) {
    Cpu* c = cpu();
    if (!c || tls_holding || tls_irq)
        return;
    Lock lock(c->m);
    if (Thread* thread = tls_thread) {
        if (context(*c) != Context::Game) {
            SL_ASSERT_FAIL("sl_os_hold_begin from a game thread without the token");
            return;
        }
        // Gives the token up as sl_os_token_release does; the other threads run until none is ready.
        thread->state = ThreadState::Host;
        c->running = nullptr;
        pass_token(lock, *c);
    }
    while (!idle(*c))
        c->idle_cv.wait(lock);
    c->held = true;
    tls_holding = true;
}

void sl_os_hold_end(void) {
    Cpu* c = cpu();
    if (!c || !tls_holding)
        return;
    Lock lock(c->m);
    c->held = false;
    tls_holding = false;
    Thread* thread = tls_thread;
    if (!thread) {
        pass_token(lock, *c);
        return;
    }
    // Ready before the token passes, so which thread runs next never depends on host timing.
    if (thread->cancelled)
        abandon(lock, *c, thread);
    make_ready(*c, thread);
    pass_token(lock, *c);
    wait_token(lock, *c, thread);
    handoff(lock, *c, thread);
}

// ---- Alarms -----------------------------------------------------------------------------------------------

sl_os_alarm sl_os_alarm_create(const sl_os_alarm_desc* desc) {
    Cpu* c = cpu();
    sl_os_alarm_desc scratch;
    if (!c || !desc || !(desc = SL_SIZED_READ(sl_os_alarm_desc, desc, &scratch)) || !desc->fn)
        return {};
    Lock lock(c->m);
    const uint32_t id = c->alarm_pool.create();
    if (!id)
        return {};
    Alarm* alarm = c->alarm_pool.get(id);
    alarm->fn = desc->fn;
    alarm->user = desc->user;
    alarm->node.alarm_id = id;
    alarm->node.serial = ++c->serial;
    copy_name(alarm->name, desc->name);
    return sl_os_alarm{id};
}

void sl_os_alarm_destroy(sl_os_alarm handle) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    if (Alarm* alarm = c->alarm_pool.get(handle)) {
        disarm(*c, &alarm->node);
        c->alarm_pool.destroy(handle);
    }
}

} // extern "C"

namespace sonar::os {

// Public time base values carry the game's clock offset; the alarm list keeps system ticks.
uint64_t to_system(uint64_t ticks) {
    const int64_t offset = clock_offset();
    if (offset >= 0)
        return ticks >= static_cast<uint64_t>(offset) ? ticks - static_cast<uint64_t>(offset) : 0;
    const uint64_t add = static_cast<uint64_t>(-(offset + 1)) + 1;
    return ticks > UINT64_MAX - add ? UINT64_MAX : ticks + add;
}

uint64_t to_public(uint64_t ticks) {
    const int64_t offset = clock_offset();
    if (offset < 0) {
        const uint64_t sub = static_cast<uint64_t>(-(offset + 1)) + 1;
        return ticks >= sub ? ticks - sub : 0;
    }
    return ticks > UINT64_MAX - static_cast<uint64_t>(offset) ? UINT64_MAX : ticks + static_cast<uint64_t>(offset);
}

namespace {

// What an alarm's `when` counts from.
enum class AlarmBase { Public, Relative, System };

sl_result alarm_arm(sl_os_alarm handle, AlarmBase base, uint64_t when, uint64_t period) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    Alarm* alarm = c->alarm_pool.get(handle);
    if (!alarm)
        return SL_ERROR_NOT_FOUND;
    uint64_t due = when;
    if (base == AlarmBase::Relative) {
        const uint64_t now = system_ticks(*c);
        due = when > UINT64_MAX - now ? UINT64_MAX : now + when;
    } else if (base == AlarmBase::Public) {
        due = to_system(when);
    }
    arm(*c, &alarm->node, due, period);
    after_change(lock, *c, context(*c));
    return SL_OK;
}

} // namespace

uint64_t system_now() {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    return system_ticks(*c);
}

sl_result alarm_set_system(sl_os_alarm alarm, uint64_t due) { return alarm_arm(alarm, AlarmBase::System, due, 0); }

} // namespace sonar::os

extern "C" {

sl_result sl_os_alarm_set(sl_os_alarm alarm, uint64_t due, uint64_t period) {
    return alarm_arm(alarm, AlarmBase::Public, due, period);
}

sl_result sl_os_alarm_set_in(sl_os_alarm alarm, uint64_t delay, uint64_t period) {
    return alarm_arm(alarm, AlarmBase::Relative, delay, period);
}

sl_result sl_os_alarm_cancel(sl_os_alarm handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    Alarm* alarm = c->alarm_pool.get(handle);
    if (!alarm)
        return SL_ERROR_NOT_FOUND;
    disarm(*c, &alarm->node);
    after_change(lock, *c, context(*c));
    return SL_OK;
}

uint64_t sl_os_alarm_due(sl_os_alarm handle) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    const Alarm* alarm = c->alarm_pool.get(handle);
    return alarm && alarm->node.armed ? to_public(alarm->node.due) : 0;
}

// ---- Time base --------------------------------------------------------------------------------------------

uint64_t sl_os_get_ticks(void) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    if (context(*c) == Context::Game)
        handoff(lock, *c, tls_thread);
    return to_public(system_ticks(*c));
}

} // extern "C"
