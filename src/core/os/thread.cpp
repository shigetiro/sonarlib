// SPDX-License-Identifier: GPL-3.0-or-later
// Game threads: creation, the host thread each one runs on, exit, join, cancel, suspend, priorities, sleep and the
// token's release for blocking host calls.
#include "os/cpu.hpp"

#include <sonar/log.h>
#include <sonar/base/config.h>
#include <sonar/base/sized.h>

namespace sonar::os {
namespace {

// Exits the calling thread, which holds the token: wakes joiners, frees its mutexes and gives the token away.
void finish(Lock& lock, Cpu& c, Thread* thread, void* value) {
    thread->state = ThreadState::Exited;
    thread->exit_value = value;
    release_mutexes(c, thread);
    while (Thread* joiner = thread->joiners.front())
        make_ready(c, joiner);
    c.running = nullptr;
    c.idle_cv.notify_all();
    pass_token(lock, c);
}

void host_main(void* arg) {
    Thread* thread = static_cast<Thread*>(arg);
    Cpu& c = cpu_instance();
    host_thread_set_name(thread->name);
    const uintptr_t stack_low = host_thread_stack_low();
    Lock lock(c.m);
    tls_thread = thread;
    while (c.running != thread && !thread->cancelled)
        thread->cv.wait(lock);
    if (thread->cancelled) {
        // Never ran: the host thread ends normally, and destroy or stop joins it.
        thread->state = ThreadState::Exited;
        thread->host_done = true;
        tls_thread = nullptr;
        c.idle_cv.notify_all();
        return;
    }
    thread->entered = true;
    thread->host_id = std::this_thread::get_id();
    thread->stack_low = stack_low;
    thread->stack_anchor = SL_OS_FRAME_TOP();
    handoff(lock, c, thread);
    const sl_os_thread_fn entry = thread->entry;
    void* const entry_arg = thread->arg;
    lock.unlock();
    void* const value = entry(entry_arg);
    lock.lock();
    finish(lock, c, thread, value);
    thread->host_done = true;
    tls_thread = nullptr;
    c.idle_cv.notify_all();
}

// Context checks: a call from the wrong context is a programming error in the caller.
bool require(Context actual, bool game, bool irq, const char* function) {
    if ((actual == Context::Game && game) || (actual == Context::Irq && irq))
        return true;
    SL_ERROR("os", "%s called from %s", function,
             actual == Context::Irq ? "interrupt context" : "a thread that does not hold the CPU token");
    SL_ASSERT_FAIL("os function called from the wrong context");
    return false;
}

Thread* get(Cpu& c, sl_os_thread handle) { return c.threads.get(handle); }

} // namespace
} // namespace sonar::os

using namespace sonar;
using namespace sonar::os;

extern "C" {

sl_os_thread sl_os_thread_create(const sl_os_thread_desc* desc) {
    Cpu* c = cpu();
    sl_os_thread_desc scratch;
    if (!c || !desc || !(desc = SL_SIZED_READ(sl_os_thread_desc, desc, &scratch)) || !desc->entry)
        return {};
    Lock lock(c->m);
    const uint32_t id = c->threads.create();
    if (!id)
        return {};
    Thread* thread = c->threads.get(id);
    thread->id = id;
    thread->base_priority = thread->priority = desc->priority;
    thread->entry = desc->entry;
    thread->arg = desc->arg;
    thread->stack_size = desc->stack_size ? desc->stack_size : c->stack_size;
    thread->sleep.sleeper = thread;
    thread->sleep.serial = ++c->serial;
    copy_name(thread->name, desc->name);
    // Started under the lock, so the new host thread waits in host_main until this record is complete.
    if (!host_thread_start(thread->host, host_main, thread, thread->stack_size)) {
        c->threads.destroy(id);
        SL_ERROR("os", "the host refused a thread for '%s'", desc->name ? desc->name : "");
        return {};
    }
    return sl_os_thread{id};
}

sl_result sl_os_thread_start(sl_os_thread handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    Thread* thread = get(*c, handle);
    if (!thread)
        return SL_ERROR_NOT_FOUND;
    if (thread->started || thread->state != ThreadState::Created)
        return SL_ERROR_BUSY;
    thread->started = true;
    make_ready(*c, thread);
    after_change(lock, *c, context(*c));
    return SL_OK;
}

sl_result sl_os_thread_attach(const sl_os_thread_desc* desc, sl_os_thread* out) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    if (tls_thread || tls_irq)
        return SL_ERROR_BUSY;
    const sl_os_thread_desc defaults{};
    sl_os_thread_desc scratch;
    desc = desc ? SL_SIZED_READ(sl_os_thread_desc, desc, &scratch) : &defaults;
    if (!desc)
        return SL_ERROR_INVALID_ARGUMENT;
    const uintptr_t stack_low = host_thread_stack_low();
    Lock lock(c->m);
    const uint32_t id = c->threads.create();
    if (!id)
        return SL_ERROR_OUT_OF_MEMORY;
    Thread* thread = c->threads.get(id);
    thread->id = id;
    thread->base_priority = thread->priority = desc->priority;
    thread->attached = thread->started = thread->entered = true;
    thread->host_id = std::this_thread::get_id();
    thread->stack_low = stack_low;
    thread->stack_anchor = SL_OS_FRAME_TOP();
    thread->sleep.sleeper = thread;
    thread->sleep.serial = ++c->serial;
    copy_name(thread->name, desc->name);
    tls_thread = thread;
    thread->state = ThreadState::Ready;
    c->ready.insert(thread);
    grant(*c);
    while (c->running != thread)
        thread->cv.wait(lock);
    handoff(lock, *c, thread);
    if (out)
        *out = sl_os_thread{id};
    return SL_OK;
}

void sl_os_thread_exit(void* value) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    if (!require(context(*c), true, false, "sl_os_thread_exit"))
        return;
    Thread* thread = tls_thread;
    finish(lock, *c, thread, value);
    if (thread->attached) {
        thread->host_done = true;
        tls_thread = nullptr;
        return;
    }
    thread->cancelled = true;
    abandon(lock, *c, thread);
}

sl_result sl_os_thread_join(sl_os_thread handle, void** value) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    const Context ctx = context(*c);
    if (ctx == Context::Irq || (ctx == Context::Outside && tls_thread)) {
        require(ctx, true, false, "sl_os_thread_join");
        return SL_ERROR_UNSUPPORTED;
    }
    Thread* thread = get(*c, handle);
    if (!thread)
        return SL_ERROR_NOT_FOUND;
    if (thread == tls_thread)
        return SL_ERROR_INVALID_ARGUMENT;
    while (thread->state != ThreadState::Exited) {
        if (ctx == Context::Game)
            block(lock, *c, tls_thread, &thread->joiners);
        else
            c->idle_cv.wait(lock);
        thread = get(*c, handle);
        if (!thread)
            return SL_ERROR_NOT_FOUND;
    }
    if (value)
        *value = thread->exit_value;
    if (ctx == Context::Game)
        handoff(lock, *c, tls_thread);
    return SL_OK;
}

sl_result sl_os_thread_cancel(sl_os_thread handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    const Context ctx = context(*c);
    if (!require(ctx, true, true, "sl_os_thread_cancel"))
        return SL_ERROR_UNSUPPORTED;
    Thread* thread = get(*c, handle);
    if (!thread)
        return SL_ERROR_NOT_FOUND;
    if (thread->attached)
        return SL_ERROR_INVALID_ARGUMENT;
    if (thread == c->running) {
        if (ctx == Context::Irq)
            return SL_ERROR_INVALID_ARGUMENT; // the interrupted thread: it would stop at an arbitrary point
        lock.unlock();
        sl_os_thread_exit(nullptr);
        return SL_OK; // not reached
    }
    if (thread->state == ThreadState::Exited)
        return SL_OK;
    stop_waiting(*c, thread);
    thread->state = ThreadState::Exited;
    thread->exit_value = nullptr;
    thread->cancelled = true;
    release_mutexes(*c, thread);
    while (Thread* joiner = thread->joiners.front())
        make_ready(*c, joiner);
    thread->cv.notify_one();
    after_change(lock, *c, ctx);
    return SL_OK;
}

sl_result sl_os_thread_destroy(sl_os_thread handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    Thread* thread = get(*c, handle);
    if (!thread)
        return SL_ERROR_NOT_FOUND;
    if (thread->destroying)
        return SL_ERROR_BUSY;
    if (thread->state == ThreadState::Created && !thread->started) {
        thread->state = ThreadState::Exited;
        thread->cancelled = true;
        thread->cv.notify_one();
    }
    if (thread->state != ThreadState::Exited || thread == tls_thread)
        return SL_ERROR_BUSY;
    thread->destroying = true;
    // The host thread lets go of the record first: it returns, or it parks.
    while (!thread->attached && !thread->parked && !thread->host_done)
        c->idle_cv.wait(lock);
    lock.unlock();
    host_thread_join(thread->host);
    lock.lock();
    c->threads.destroy(handle);
    return SL_OK;
}

sl_os_thread sl_os_thread_current(void) {
    Cpu* c = cpu();
    if (!c)
        return {};
    Lock lock(c->m);
    if (tls_irq)
        return c->running ? sl_os_thread{c->running->id} : sl_os_thread{};
    return tls_thread ? sl_os_thread{tls_thread->id} : sl_os_thread{};
}

void sl_os_thread_yield(void) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    if (require(context(*c), true, false, "sl_os_thread_yield"))
        handoff(lock, *c, tls_thread, true);
}

void sl_os_thread_sleep(uint64_t ticks) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    if (!require(context(*c), true, false, "sl_os_thread_sleep"))
        return;
    Thread* thread = tls_thread;
    if (ticks == 0) {
        handoff(lock, *c, thread, true);
        return;
    }
    const uint64_t now = system_ticks(*c);
    arm(*c, &thread->sleep, ticks > UINT64_MAX - now ? UINT64_MAX : now + ticks, 0);
    block(lock, *c, thread, nullptr);
}

uint32_t sl_os_thread_suspend(sl_os_thread handle) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    const Context ctx = context(*c);
    if (!require(ctx, true, true, "sl_os_thread_suspend"))
        return 0;
    Thread* thread = get(*c, handle);
    if (!thread || thread->state == ThreadState::Exited || thread->suspend_count == UINT32_MAX)
        return 0;
    const uint32_t previous = thread->suspend_count++;
    if (thread->list == &c->ready)
        c->ready.remove(thread);
    if (thread->host_id == c->tick_thread)
        c->idle_cv.notify_all();
    if (ctx == Context::Game && thread == tls_thread)
        handoff(lock, *c, thread);
    // In interrupt context the interrupted thread gives the token up at the handoff point it was interrupted at.
    return previous;
}

uint32_t sl_os_thread_resume(sl_os_thread handle) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    const Context ctx = context(*c);
    if (!require(ctx, true, true, "sl_os_thread_resume"))
        return 0;
    Thread* thread = get(*c, handle);
    if (!thread || thread->suspend_count == 0)
        return 0;
    const uint32_t previous = thread->suspend_count--;
    if (thread->suspend_count == 0 && thread->state == ThreadState::Ready && !thread->list)
        c->ready.insert(thread);
    after_change(lock, *c, ctx);
    return previous;
}

sl_result sl_os_thread_set_priority(sl_os_thread handle, int32_t priority) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    const Context ctx = context(*c);
    Thread* thread = get(*c, handle);
    if (!thread)
        return SL_ERROR_NOT_FOUND;
    thread->base_priority = priority;
    update_priority(*c, thread);
    after_change(lock, *c, ctx);
    return SL_OK;
}

sl_result sl_os_thread_get_info(sl_os_thread handle, sl_os_thread_info* info) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    if (!info || !SL_SIZED_CHECK(sl_os_thread_info, info))
        return SL_ERROR_INVALID_ARGUMENT;
    Lock lock(c->m);
    const Thread* thread = get(*c, handle);
    if (!thread)
        return SL_ERROR_NOT_FOUND;
    sl_os_thread_info value{};
    switch (thread->state) {
    case ThreadState::Created: value.state = SL_OS_THREAD_CREATED; break;
    case ThreadState::Ready: value.state = SL_OS_THREAD_READY; break;
    case ThreadState::Running: value.state = SL_OS_THREAD_RUNNING; break;
    case ThreadState::Waiting: value.state = SL_OS_THREAD_WAITING; break;
    case ThreadState::Host: value.state = SL_OS_THREAD_HOST; break;
    case ThreadState::Exited: value.state = SL_OS_THREAD_EXITED; break;
    }
    value.priority = thread->priority;
    value.base_priority = thread->base_priority;
    value.suspend_count = thread->suspend_count;
    value.interrupts_disabled = thread->irq_disabled ? 1 : 0;
    value.name = thread->name;
    SL_SIZED_WRITE(sl_os_thread_info, info, value);
    return SL_OK;
}

void sl_os_token_release(void) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    if (!require(context(*c), true, false, "sl_os_token_release"))
        return;
    Thread* thread = tls_thread;
    thread->state = ThreadState::Host;
    c->running = nullptr;
    pass_token(lock, *c);
}

void sl_os_token_acquire(void) {
    Thread* thread = tls_thread;
    if (!thread || tls_irq || !cpu()) {
        SL_ASSERT_FAIL("sl_os_token_acquire without sl_os_token_release");
        return;
    }
    // While this thread was in its host call, sl_os_stop may have begun; it waits for this thread to come back.
    Cpu& c = cpu_instance();
    Lock lock(c.m);
    if (thread->cancelled)
        abandon(lock, c, thread);
    if (thread->state != ThreadState::Host) {
        SL_ASSERT_FAIL("sl_os_token_acquire without sl_os_token_release");
        return;
    }
    make_ready(c, thread);
    grant(c);
    wait_token(lock, c, thread);
    handoff(lock, c, thread);
}

} // extern "C"
