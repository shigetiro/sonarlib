// SPDX-License-Identifier: GPL-3.0-or-later
// Arenas and the heaps games carve from them: one block per arena from the allocator, guard bytes around the arena and
// after each registered heap, heap high-water marks, and the directory state dumps read.
#include "mem/arena.hpp"

#include <sonar/alloc.h>
#include <sonar/base/handle_pool.hpp>
#include <sonar/base/sized.h>
#include <sonar/log.h>
#include <sonar/mem.h>
#include <sonar/dev/mem.h>

#include <cstdio>
#include <cstring>
#include <mutex>

extern "C" {
sl_mem_directory sl_mem_arena_directory = {SL_MEM_DIRECTORY_MAGIC, 1, 0, 0, {}};
}

namespace sonar::mem {
namespace {

constexpr unsigned char guard_byte = 0xFD;
constexpr unsigned char fresh_byte = 0xCD;
constexpr unsigned char freed_byte = 0xDD;
constexpr size_t arena_align = 64;

struct Arena {
    uint32_t generation = 0;
    bool live = false;
    unsigned char* block = nullptr;
    size_t block_size = 0;
    unsigned char* base = nullptr;
    size_t size = 0;
    size_t guard = 0;
    sl_mem_arena_kind kind = SL_MEM_ARENA_OTHER;
    bool fill = false;
    uint32_t heap_count = 0;
    char name[32] = {};
};

struct Heap {
    uint32_t arena = 0;
    unsigned char* base = nullptr;
    size_t size = 0;
    size_t original_size = 0;
    size_t guard = 0;
    size_t used = 0;
    size_t high_water = 0;
    char name[32] = {};
};

std::mutex arena_lock;
Arena arenas[SL_MEM_DIRECTORY_MAX]; // under arena_lock
HandlePool<Heap, 16>& heaps() {
    static HandlePool<Heap, 16> pool;
    return pool;
}

void copy_name(char (&out)[32], const char* name) {
    if (!name) {
        out[0] = 0;
        return;
    }
    std::strncpy(out, name, sizeof out - 1);
    out[sizeof out - 1] = 0;
}

Arena* find_arena(sl_mem_arena handle) {
    const uint32_t index = handle_index(handle.id);
    if (handle.id == 0 || index >= SL_MEM_DIRECTORY_MAX)
        return nullptr;
    Arena& arena = arenas[index];
    return arena.live && arena.generation == handle_generation(handle.id) ? &arena : nullptr;
}

uint32_t arena_id(const Arena& arena) {
    return handle_make_id(static_cast<uint32_t>(&arena - arenas), arena.generation);
}

void publish_directory() {
    uint32_t count = 0;
    for (const Arena& arena : arenas) {
        if (!arena.live)
            continue;
        sl_mem_directory_entry& entry = sl_mem_arena_directory.entries[count++];
        entry.base = arena.base;
        entry.size = arena.size;
        entry.kind = static_cast<uint32_t>(arena.kind);
        entry.id = arena_id(arena);
        std::memcpy(entry.name, arena.name, sizeof entry.name);
    }
    for (uint32_t i = count; i < SL_MEM_DIRECTORY_MAX; ++i)
        sl_mem_arena_directory.entries[i] = sl_mem_directory_entry{};
    sl_mem_arena_directory.count = count;
}

size_t round_up(size_t value, size_t multiple) {
    return value > SIZE_MAX - (multiple - 1) ? SIZE_MAX / multiple * multiple
                                             : (value + multiple - 1) / multiple * multiple;
}

// The first byte in [p, p + size) that is not the guard pattern, or nullptr.
const unsigned char* damaged(const unsigned char* p, size_t size) {
    for (size_t i = 0; i < size; ++i)
        if (p[i] != guard_byte)
            return p + i;
    return nullptr;
}

} // namespace

bool visit_arenas(ArenaVisitor& visitor) {
    std::lock_guard<std::mutex> lock(arena_lock);
    for (const Arena& arena : arenas) {
        if (!arena.live)
            continue;
        if (!visitor.arena({arena.base, arena.size, arena.kind, arena.name}))
            return false;
        const uint32_t id = arena_id(arena);
        bool go = true;
        heaps().for_each([&](uint32_t, const Heap& heap) {
            if (go && heap.arena == id)
                go = visitor.heap(
                    {static_cast<size_t>(heap.base - arena.base), heap.size, heap.used, heap.high_water, heap.name});
        });
        if (!go || !visitor.end())
            return false;
    }
    return true;
}

} // namespace sonar::mem

using namespace sonar;
using namespace sonar::mem;

extern "C" {

sl_mem_arena sl_mem_arena_create(const sl_mem_arena_desc* desc) {
    sl_mem_arena_desc scratch;
    if (!desc || !(desc = SL_SIZED_READ(sl_mem_arena_desc, desc, &scratch)) || !desc->size)
        return {};
    const size_t guard = desc->guard_size ? round_up(desc->guard_size, arena_align) : 0;
    const size_t size = desc->size;
    if (guard > (SIZE_MAX - size) / 2 - arena_align)
        return {};
    const size_t block_size = round_up(size + 2 * guard, arena_align);
    std::lock_guard<std::mutex> lock(arena_lock);
    Arena* arena = nullptr;
    for (Arena& candidate : arenas) {
        if (!candidate.live) {
            arena = &candidate;
            break;
        }
    }
    if (!arena) {
        SL_ERROR("os", "no room for arena '%s': at most %d arenas", desc->name ? desc->name : "", SL_MEM_DIRECTORY_MAX);
        return {};
    }
    auto* block = static_cast<unsigned char*>(sl_mem_alloc(block_size, arena_align));
    if (!block) {
        SL_ERROR("os", "out of memory for arena '%s' of %zu bytes", desc->name ? desc->name : "", size);
        return {};
    }
    arena->generation = handle_next_generation(arena->generation);
    arena->live = true;
    arena->block = block;
    arena->block_size = block_size;
    arena->base = block + guard;
    arena->size = size;
    arena->guard = guard;
    arena->kind = desc->kind;
    arena->fill = desc->fill != 0;
    arena->heap_count = 0;
    copy_name(arena->name, desc->name);
    if (guard) {
        std::memset(block, guard_byte, guard);
        std::memset(arena->base + size, guard_byte, block_size - guard - size);
    }
    if (arena->fill)
        std::memset(arena->base, fresh_byte, size);
    publish_directory();
    return sl_mem_arena{arena_id(*arena)};
}

void sl_mem_arena_destroy(sl_mem_arena handle) {
    std::lock_guard<std::mutex> lock(arena_lock);
    Arena* arena = find_arena(handle);
    if (!arena)
        return;
    uint32_t doomed[64];
    for (;;) {
        uint32_t count = 0;
        heaps().for_each([&](uint32_t id, Heap& heap) {
            if (heap.arena == handle.id && count < 64)
                doomed[count++] = id;
        });
        for (uint32_t i = 0; i < count; ++i)
            heaps().destroy(doomed[i]);
        if (count < 64)
            break;
    }
    sl_mem_free(arena->block, arena->block_size, arena_align);
    arena->live = false;
    arena->block = arena->base = nullptr;
    publish_directory();
}

sl_result sl_mem_arena_get_info(sl_mem_arena handle, sl_mem_arena_info* info) {
    if (!info || !SL_SIZED_CHECK(sl_mem_arena_info, info))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(arena_lock);
    const Arena* arena = find_arena(handle);
    if (!arena)
        return SL_ERROR_NOT_FOUND;
    sl_mem_arena_info value{};
    value.base = arena->base;
    value.size = arena->size;
    value.kind = arena->kind;
    value.guard_size = arena->guard;
    value.heap_count = arena->heap_count;
    value.name = arena->name;
    SL_SIZED_WRITE(sl_mem_arena_info, info, value);
    return SL_OK;
}

sl_mem_arena sl_mem_arena_find(const void* ptr) {
    const auto* p = static_cast<const unsigned char*>(ptr);
    std::lock_guard<std::mutex> lock(arena_lock);
    for (const Arena& arena : arenas)
        if (arena.live && p >= arena.base && p < arena.base + arena.size)
            return sl_mem_arena{arena_id(arena)};
    return {};
}

void sl_mem_arena_note_free(sl_mem_arena handle, void* ptr, size_t size) {
    std::lock_guard<std::mutex> lock(arena_lock);
    const Arena* arena = find_arena(handle);
    auto* p = static_cast<unsigned char*>(ptr);
    if (!arena || !arena->fill || !p || p < arena->base || size > arena->size ||
        static_cast<size_t>(p - arena->base) > arena->size - size)
        return;
    std::memset(p, freed_byte, size);
}

sl_result sl_mem_arena_check(sl_mem_arena handle) {
    std::lock_guard<std::mutex> lock(arena_lock);
    const Arena* arena = find_arena(handle);
    if (!arena)
        return SL_ERROR_NOT_FOUND;
    sl_result result = SL_OK;
    if (arena->guard) {
        const unsigned char* front = damaged(arena->block, arena->guard);
        const unsigned char* back =
            front ? nullptr : damaged(arena->base + arena->size, arena->block_size - arena->guard - arena->size);
        if (front || back) {
            const unsigned char* at = front ? front : back;
            SL_ERROR("os", "arena '%s': guard %s the arena overwritten at %p (byte 0x%02x)", arena->name,
                     front ? "before" : "after", static_cast<const void*>(at), *at);
            result = SL_ERROR_IO;
        }
    }
    heaps().for_each([&](uint32_t, const Heap& heap) {
        if (heap.arena != handle.id || !heap.guard)
            return;
        if (const unsigned char* at = damaged(heap.base + heap.size, heap.guard)) {
            if (result == SL_OK)
                SL_ERROR("os",
                         "heap '%s' in arena '%s': guard after the heap overwritten at %p, %zu bytes past its "
                         "end (byte 0x%02x)",
                         heap.name, arena->name, static_cast<const void*>(at),
                         static_cast<size_t>(at - (heap.base + heap.size)), *at);
            result = SL_ERROR_IO;
        }
    });
    return result;
}

sl_mem_heap sl_mem_heap_register(sl_mem_arena arena_handle, const sl_mem_heap_desc* desc) {
    sl_mem_heap_desc scratch;
    if (!desc || !(desc = SL_SIZED_READ(sl_mem_heap_desc, desc, &scratch)) || !desc->base || !desc->size)
        return {};
    std::lock_guard<std::mutex> lock(arena_lock);
    Arena* arena = find_arena(arena_handle);
    if (!arena)
        return {};
    auto* base = static_cast<unsigned char*>(desc->base);
    if (base < arena->base || desc->size > arena->size || desc->guard_size > arena->size - desc->size ||
        static_cast<size_t>(base - arena->base) > arena->size - desc->size - desc->guard_size) {
        SL_ERROR("os", "heap '%s' of %zu bytes and %zu guard bytes does not fit in arena '%s'",
                 desc->name ? desc->name : "", desc->size, desc->guard_size, arena->name);
        return {};
    }
    const uint32_t id = heaps().create();
    if (!id)
        return {};
    Heap* heap = heaps().get(id);
    heap->arena = arena_handle.id;
    heap->base = base;
    heap->size = desc->size;
    heap->original_size = desc->original_size ? desc->original_size : desc->size;
    heap->guard = desc->guard_size;
    copy_name(heap->name, desc->name);
    if (heap->guard)
        std::memset(base + heap->size, guard_byte, heap->guard);
    ++arena->heap_count;
    return sl_mem_heap{id};
}

void sl_mem_heap_unregister(sl_mem_heap handle) {
    std::lock_guard<std::mutex> lock(arena_lock);
    const Heap* heap = heaps().get(handle);
    if (!heap)
        return;
    if (Arena* arena = find_arena(sl_mem_arena{heap->arena}))
        --arena->heap_count;
    heaps().destroy(handle);
}

void sl_mem_heap_note_used(sl_mem_heap handle, size_t used) {
    std::lock_guard<std::mutex> lock(arena_lock);
    if (Heap* heap = heaps().get(handle)) {
        heap->used = used;
        if (used > heap->high_water)
            heap->high_water = used;
    }
}

sl_result sl_mem_heap_get_stats(sl_mem_heap handle, sl_mem_heap_stats* stats) {
    if (!stats || !SL_SIZED_CHECK(sl_mem_heap_stats, stats))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(arena_lock);
    const Heap* heap = heaps().get(handle);
    if (!heap)
        return SL_ERROR_NOT_FOUND;
    sl_mem_heap_stats value{};
    value.base = heap->base;
    value.size = heap->size;
    value.original_size = heap->original_size;
    value.used = heap->used;
    value.high_water = heap->high_water;
    value.name = heap->name;
    SL_SIZED_WRITE(sl_mem_heap_stats, stats, value);
    return SL_OK;
}

int sl_mem_heap_describe_failure(sl_mem_heap handle, size_t request, char* out, size_t out_size) {
    std::lock_guard<std::mutex> lock(arena_lock);
    const Heap* heap = heaps().get(handle);
    if (!heap)
        return std::snprintf(out, out_size, "unknown heap: out of memory for %zu bytes", request);
    return std::snprintf(out, out_size,
                         "heap '%s' out of memory: asked for %zu bytes with %zu of %zu in use (high-water %zu; the "
                         "console heap was %zu bytes)",
                         heap->name, request, heap->used, heap->size, heap->high_water, heap->original_size);
}

size_t sl_mem_scale_size(size_t size, uint32_t num, uint32_t den) {
    if (den == 0)
        den = 1;
    // ceil(size * num / den) without overflow: size = q * den + r, and r * num + den - 1 < 2^64 as r < den.
    const uint64_t q = size / den;
    const uint64_t r = size % den;
    if (num && q > UINT64_MAX / num)
        return SIZE_MAX;
    const uint64_t whole = q * num;
    const uint64_t fraction = (r * num + den - 1) / den;
    if (whole > UINT64_MAX - fraction)
        return SIZE_MAX;
    const uint64_t scaled = whole + fraction;
    if (scaled > SIZE_MAX - 31)
        return SIZE_MAX;
    return static_cast<size_t>((scaled + 31) / 32 * 32);
}

} // extern "C"
