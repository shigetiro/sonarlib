// SPDX-License-Identifier: GPL-3.0-or-later
// Message queues, mutexes and conditions. Waking wakes every waiter in priority order, and each retries when it
// runs, so a waiter that was cancelled or outrun never strands the others.
#include "os/cpu.hpp"

#include <sonar/alloc.h>
#include <sonar/base/config.h>
#include <sonar/base/sized.h>
#include <sonar/log.h>

namespace sonar::os {
namespace {

void wake_all(Cpu& c, ThreadList& list) {
    while (Thread* thread = list.front())
        make_ready(c, thread);
}

// Blocking is for game threads; non-blocking calls also come from interrupt context and outside the model.
bool may_call(Context ctx, sl_os_block block, const char* function) {
    if (block == SL_OS_NOBLOCK ? !(ctx == Context::Outside && tls_thread) : ctx == Context::Game)
        return true;
    SL_ERROR("os", "%s: %s cannot %s", function, ctx == Context::Irq ? "interrupt context" : "this thread",
             block == SL_OS_NOBLOCK ? "call it" : "block");
    SL_ASSERT_FAIL("os queue function called from the wrong context");
    return false;
}

bool game_only(Context ctx, const char* function) {
    if (ctx == Context::Game)
        return true;
    SL_ERROR("os", "%s called outside a game thread holding the CPU token", function);
    SL_ASSERT_FAIL("os mutex function called outside a game thread");
    return false;
}

sl_result queue_put(sl_os_queue handle, void* message, sl_os_block block, bool front) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    const Context ctx = context(*c);
    if (!may_call(ctx, block, front ? "sl_os_queue_jam" : "sl_os_queue_send"))
        return SL_ERROR_UNSUPPORTED;
    for (;;) {
        Queue* queue = c->queues.get(handle);
        if (!queue)
            return SL_ERROR_NOT_FOUND;
        if (queue->count < queue->capacity) {
            if (front) {
                queue->head = queue->head == 0 ? queue->capacity - 1 : queue->head - 1;
                queue->slots[queue->head] = message;
            } else {
                queue->slots[(queue->head + queue->count) % queue->capacity] = message;
            }
            ++queue->count;
            wake_all(*c, queue->receivers);
            after_change(lock, *c, ctx);
            return SL_OK;
        }
        if (block == SL_OS_NOBLOCK) {
            after_change(lock, *c, ctx);
            return SL_ERROR_BUSY;
        }
        os::block(lock, *c, tls_thread, &queue->senders);
    }
}

} // namespace

namespace {

// Lets go of a mutex the caller owns entirely.
void mutex_release(Cpu& c, Thread* owner, Mutex* mutex) {
    for (Mutex** link = &owner->owned; *link; link = &(*link)->owned_next) {
        if (*link == mutex) {
            *link = mutex->owned_next;
            break;
        }
    }
    mutex->owned_next = nullptr;
    mutex->owner = nullptr;
    mutex->count = 0;
    wake_all(c, mutex->waiters);
    update_priority(c, owner);
}

// Takes `handle` for the calling game thread, waiting while another thread owns it.
sl_result mutex_acquire(Lock& lock, Cpu& c, sl_os_mutex handle, bool wait) {
    Thread* self = tls_thread;
    for (;;) {
        Mutex* mutex = c.mutexes.get(handle);
        if (!mutex)
            return SL_ERROR_NOT_FOUND;
        if (!mutex->owner) {
            mutex->owner = self;
            mutex->count = 1;
            mutex->owned_next = self->owned;
            self->owned = mutex;
            return SL_OK;
        }
        if (mutex->owner == self) {
            if (mutex->count == UINT32_MAX)
                return SL_ERROR_BUSY;
            ++mutex->count;
            return SL_OK;
        }
        if (!wait)
            return SL_ERROR_BUSY;
        self->state = ThreadState::Waiting;
        mutex->waiters.insert(self);
        self->waiting_mutex = mutex;
        update_priority(c, mutex->owner);
        handoff(lock, c, self);
    }
}

} // namespace
} // namespace sonar::os

using namespace sonar;
using namespace sonar::os;

extern "C" {

// ---- Queues -----------------------------------------------------------------------------------------------

sl_os_queue sl_os_queue_create(const sl_os_queue_desc* desc) {
    Cpu* c = cpu();
    if (!c)
        return {};
    const sl_os_queue_desc defaults{};
    sl_os_queue_desc scratch;
    desc = desc ? SL_SIZED_READ(sl_os_queue_desc, desc, &scratch) : &defaults;
    if (!desc)
        return {};
    const uint32_t capacity = desc->capacity ? desc->capacity : 1;
    void** slots = desc->storage;
    if (!slots) {
        slots = static_cast<void**>(sl_mem_alloc(sizeof(void*) * capacity, alignof(void*)));
        if (!slots)
            return {};
    }
    Lock lock(c->m);
    const uint32_t id = c->queues.create();
    if (!id) {
        if (!desc->storage)
            sl_mem_free(slots, sizeof(void*) * capacity, alignof(void*));
        return {};
    }
    Queue* queue = c->queues.get(id);
    queue->slots = slots;
    queue->capacity = capacity;
    queue->owns_slots = desc->storage == nullptr;
    copy_name(queue->name, desc->name);
    return sl_os_queue{id};
}

void sl_os_queue_destroy(sl_os_queue handle) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    Queue* queue = c->queues.get(handle);
    if (!queue)
        return;
    wake_all(*c, queue->senders);
    wake_all(*c, queue->receivers);
    void** const slots = queue->owns_slots ? queue->slots : nullptr;
    const uint32_t capacity = queue->capacity;
    c->queues.destroy(handle);
    if (slots)
        sl_mem_free(slots, sizeof(void*) * capacity, alignof(void*));
    after_change(lock, *c, context(*c));
}

sl_result sl_os_queue_send(sl_os_queue queue, void* message, sl_os_block block) {
    return queue_put(queue, message, block, false);
}

sl_result sl_os_queue_jam(sl_os_queue queue, void* message, sl_os_block block) {
    return queue_put(queue, message, block, true);
}

sl_result sl_os_queue_receive(sl_os_queue handle, void** message, sl_os_block block) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    const Context ctx = context(*c);
    if (!may_call(ctx, block, "sl_os_queue_receive"))
        return SL_ERROR_UNSUPPORTED;
    for (;;) {
        Queue* queue = c->queues.get(handle);
        if (!queue)
            return SL_ERROR_NOT_FOUND;
        if (queue->count) {
            if (message)
                *message = queue->slots[queue->head];
            queue->head = queue->head + 1 == queue->capacity ? 0 : queue->head + 1;
            --queue->count;
            wake_all(*c, queue->senders);
            after_change(lock, *c, ctx);
            return SL_OK;
        }
        if (block == SL_OS_NOBLOCK) {
            after_change(lock, *c, ctx);
            return SL_ERROR_BUSY;
        }
        os::block(lock, *c, tls_thread, &queue->receivers);
    }
}

uint32_t sl_os_queue_count(sl_os_queue handle) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    const Queue* queue = c->queues.get(handle);
    return queue ? queue->count : 0;
}

uint32_t sl_os_queue_capacity(sl_os_queue handle) {
    Cpu* c = cpu();
    if (!c)
        return 0;
    Lock lock(c->m);
    const Queue* queue = c->queues.get(handle);
    return queue ? queue->capacity : 0;
}

// ---- Mutexes ----------------------------------------------------------------------------------------------

sl_os_mutex sl_os_mutex_create(const sl_os_mutex_desc* desc) {
    Cpu* c = cpu();
    sl_os_mutex_desc scratch;
    if (!c || (desc && !(desc = SL_SIZED_READ(sl_os_mutex_desc, desc, &scratch))))
        return {};
    Lock lock(c->m);
    const uint32_t id = c->mutexes.create();
    if (id)
        copy_name(c->mutexes.get(id)->name, desc ? desc->name : nullptr);
    return sl_os_mutex{id};
}

void sl_os_mutex_destroy(sl_os_mutex handle) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    Mutex* mutex = c->mutexes.get(handle);
    if (!mutex)
        return;
    if (Thread* owner = mutex->owner)
        mutex_release(*c, owner, mutex);
    wake_all(*c, mutex->waiters);
    c->mutexes.destroy(handle);
    after_change(lock, *c, context(*c));
}

sl_result sl_os_mutex_lock(sl_os_mutex handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    if (!game_only(context(*c), "sl_os_mutex_lock"))
        return SL_ERROR_UNSUPPORTED;
    const sl_result result = mutex_acquire(lock, *c, handle, true);
    handoff(lock, *c, tls_thread);
    return result;
}

sl_result sl_os_mutex_try_lock(sl_os_mutex handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    if (!game_only(context(*c), "sl_os_mutex_try_lock"))
        return SL_ERROR_UNSUPPORTED;
    const sl_result result = mutex_acquire(lock, *c, handle, false);
    handoff(lock, *c, tls_thread);
    return result;
}

sl_result sl_os_mutex_unlock(sl_os_mutex handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    if (!game_only(context(*c), "sl_os_mutex_unlock"))
        return SL_ERROR_UNSUPPORTED;
    Mutex* mutex = c->mutexes.get(handle);
    if (!mutex)
        return SL_ERROR_NOT_FOUND;
    if (mutex->owner != tls_thread)
        return SL_ERROR_INVALID_ARGUMENT;
    if (--mutex->count == 0)
        mutex_release(*c, tls_thread, mutex);
    handoff(lock, *c, tls_thread);
    return SL_OK;
}

// ---- Conditions -------------------------------------------------------------------------------------------

sl_os_cond sl_os_cond_create(const sl_os_cond_desc* desc) {
    Cpu* c = cpu();
    sl_os_cond_desc scratch;
    if (!c || (desc && !(desc = SL_SIZED_READ(sl_os_cond_desc, desc, &scratch))))
        return {};
    Lock lock(c->m);
    const uint32_t id = c->conds.create();
    if (id)
        copy_name(c->conds.get(id)->name, desc ? desc->name : nullptr);
    return sl_os_cond{id};
}

void sl_os_cond_destroy(sl_os_cond handle) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    Cond* cond = c->conds.get(handle);
    if (!cond)
        return;
    wake_all(*c, cond->waiters);
    c->conds.destroy(handle);
    after_change(lock, *c, context(*c));
}

sl_result sl_os_cond_wait(sl_os_cond cond_handle, sl_os_mutex mutex_handle) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    Lock lock(c->m);
    if (!game_only(context(*c), "sl_os_cond_wait"))
        return SL_ERROR_UNSUPPORTED;
    Thread* self = tls_thread;
    Cond* cond = c->conds.get(cond_handle);
    Mutex* mutex = c->mutexes.get(mutex_handle);
    if (!cond || !mutex)
        return SL_ERROR_NOT_FOUND;
    if (mutex->owner != self)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t count = mutex->count;
    mutex_release(*c, self, mutex);
    block(lock, *c, self, &cond->waiters);
    const bool cond_alive = c->conds.get(cond_handle) != nullptr;
    const sl_result result = mutex_acquire(lock, *c, mutex_handle, true);
    if (result == SL_OK)
        c->mutexes.get(mutex_handle)->count = count;
    handoff(lock, *c, self);
    return result != SL_OK ? result : cond_alive ? SL_OK : SL_ERROR_NOT_FOUND;
}

void sl_os_cond_broadcast(sl_os_cond handle) {
    Cpu* c = cpu();
    if (!c)
        return;
    Lock lock(c->m);
    if (Cond* cond = c->conds.get(handle))
        wake_all(*c, cond->waiters);
    after_change(lock, *c, context(*c));
}

} // extern "C"
