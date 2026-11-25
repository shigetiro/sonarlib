// SPDX-License-Identifier: GPL-3.0-or-later
// The C API of state.h: the entries ports register, and their hash at each tick boundary.
#include "dump/dump.hpp"

#include <sonar/hash.h>
#include <sonar/base/config.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/string.hpp>
#include <sonar/dev/state.h>

#include <atomic>
#include <mutex>
#include <string_view>

struct sl_state_hasher {
    sl_hash_state state;
};

namespace sonar {
namespace {

// Entries are linked in the order added and stay where they are until shutdown. A boundary walks the first
// `count` without the lock while an add links the next one, so `next` is atomic.
struct Entry {
    String name;
    const void* data = nullptr;
    size_t size = 0;
    sl_state_hash_fn hash = nullptr;
    void* user = nullptr;
    std::atomic<Entry*> next{nullptr};
};

// The lock guards the list's links, the listener and shutdown. A boundary takes it only to copy the listener,
// which it calls outside it, so the listener and the entries' functions may add entries and set the listener.
struct Registry {
    std::mutex lock;
    std::atomic<uint32_t> count{0};
    Entry* first = nullptr;
    Entry* last = nullptr;
    sl_state_listen_fn listener = nullptr;
    void* listener_user = nullptr;
    std::atomic<uint64_t> latest{0};
};

Registry registry;

bool added(const char* name) {
    for (const Entry* entry = registry.first; entry; entry = entry->next.load(std::memory_order_relaxed))
        if (entry->name.view() == std::string_view(name))
            return true;
    return false;
}

} // namespace

void state_tick_boundary(uint64_t tick) {
    // The entries added before the boundary began: one added meanwhile counts from the next.
    const uint32_t count = registry.count.load(std::memory_order_acquire);
    if (count == 0)
        return;
    sl_state_hasher hasher;
    sl_hash_reset(&hasher.state, 0);
    const Entry* entry = registry.first;
    for (uint32_t i = 0; i < count; ++i) {
        if (entry->hash)
            entry->hash(&hasher, entry->user);
        else
            sl_hash_update(&hasher.state, entry->data, entry->size);
        entry = entry->next.load(std::memory_order_relaxed);
    }
    const uint64_t hash = sl_hash_digest(&hasher.state);
    registry.latest.store(hash, std::memory_order_release);
    sl_state_listen_fn listener;
    void* user;
    {
        std::lock_guard<std::mutex> lock(registry.lock);
        listener = registry.listener;
        user = registry.listener_user;
    }
    if (listener)
        listener(tick, hash, user);
}

void state_shutdown() {
    std::lock_guard<std::mutex> lock(registry.lock);
    Entry* entry = registry.first;
    while (entry) {
        Entry* next = entry->next.load(std::memory_order_relaxed);
        mem_delete(entry);
        entry = next;
    }
    registry.first = nullptr;
    registry.last = nullptr;
    registry.count.store(0, std::memory_order_release);
    registry.listener = nullptr;
    registry.listener_user = nullptr;
    registry.latest.store(0, std::memory_order_release);
}

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_state_add(const sl_state_desc* desc) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (!desc || !desc->name || (desc->data && desc->hash) || (!desc->hash && (!desc->data || desc->size == 0)))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(registry.lock);
    if (added(desc->name))
        return SL_ERROR_INVALID_ARGUMENT;
    Entry* entry = mem_new<Entry>();
    if (!entry)
        return SL_ERROR_OUT_OF_MEMORY;
    if (!entry->name.assign(desc->name)) {
        mem_delete(entry);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    entry->data = desc->data;
    entry->size = desc->size;
    entry->hash = desc->hash;
    entry->user = desc->user;
    if (registry.last)
        registry.last->next.store(entry, std::memory_order_relaxed);
    else
        registry.first = entry;
    registry.last = entry;
    registry.count.fetch_add(1, std::memory_order_release);
    return SL_OK;
}

void sl_state_hash_bytes(sl_state_hasher* hasher, const void* data, size_t size) {
    SL_ASSERT(hasher && (data || size == 0));
    sl_hash_update(&hasher->state, data, size);
}

sl_result sl_state_listen(sl_state_listen_fn fn, void* user) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    std::lock_guard<std::mutex> lock(registry.lock);
    registry.listener = fn;
    registry.listener_user = user;
    return SL_OK;
}

uint64_t sl_state_get_hash(void) { return registry.latest.load(std::memory_order_acquire); }

} // extern "C"
