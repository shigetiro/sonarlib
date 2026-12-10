// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/base/alloc.h>
#include <sonar/base/config.h>
#include <sonar/dev/alloc.h>

#include <atomic>
#include <cstddef>
#include <cstdlib>

#if defined(_WIN32) || defined(SL_PLATFORM_CONSOLE)
#include <malloc.h>
#endif
#if defined(SL_PLATFORM_DREAMCAST)
extern "C" void* sbrk(int);
extern "C" uint32_t _arch_mem_top;
#endif

namespace sonar {
namespace {

/* The C allocator, never the replaceable global operator new: a port may replace that with its game's, which can
   call back into the library and take a lock the caller holds. */
void* system_alloc(void*, size_t size, size_t align) {
    // Both are powers of two, so the larger is a multiple of sizeof(void*), as posix_memalign needs.
    if (align < alignof(std::max_align_t))
        align = alignof(std::max_align_t);
    if (align < sizeof(void*))
        align = sizeof(void*);
    if (size == 0)
        size = 1;
#ifdef _WIN32
    return _aligned_malloc(size, align);
#elif defined(SL_PLATFORM_CONSOLE)
    // KOS dlmalloc's malloc() is already max_align_t (8-byte) aligned; avoiding memalign() for standard alignments
    // eliminates front/back chunk splitting and heap fragmentation under tight console RAM.
    return align <= alignof(std::max_align_t) ? std::malloc(size) : memalign(align, size);
#else
    void* ptr = nullptr;
    return posix_memalign(&ptr, align, size) == 0 ? ptr : nullptr;
#endif
}

void system_free(void*, void* ptr, size_t, size_t) {
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

const sl_allocator system_allocator{system_alloc, system_free, nullptr};

std::atomic<const sl_allocator*> installed{&system_allocator};
std::atomic<uint64_t> allocations{0};
std::atomic<uint64_t> frees{0};
std::atomic<uint64_t> bytes_live{0};
std::atomic<uint64_t> bytes_peak{0};
thread_local uint64_t thread_allocations = 0;
thread_local uint32_t host_scopes = 0; // the calling thread's open host scopes

size_t effective_align(size_t align) { return align < alignof(std::max_align_t) ? alignof(std::max_align_t) : align; }

} // namespace
} // namespace sonar

using namespace sonar;

extern "C" {

const sl_allocator* sl_allocator_system(void) { return &system_allocator; }

void sl_mem_set_allocator(const sl_allocator* allocator) {
    installed.store(allocator ? allocator : &system_allocator, std::memory_order_release);
}

void* sl_mem_alloc(size_t size, size_t align) {
    SL_ASSERT((align & (align - 1)) == 0);
    const sl_allocator* allocator = installed.load(std::memory_order_acquire);
    void* ptr = allocator->alloc(allocator->user, size, effective_align(align));
    if (!ptr)
        return nullptr;
    allocations.fetch_add(1, std::memory_order_relaxed);
    ++thread_allocations;
    const uint64_t live = bytes_live.fetch_add(size, std::memory_order_relaxed) + size;
    uint64_t peak = bytes_peak.load(std::memory_order_relaxed);
    while (live > peak && !bytes_peak.compare_exchange_weak(peak, live, std::memory_order_relaxed)) {}
    return ptr;
}

void sl_mem_free(void* ptr, size_t size, size_t align) {
    if (!ptr)
        return;
    const sl_allocator* allocator = installed.load(std::memory_order_acquire);
    allocator->free(allocator->user, ptr, size, effective_align(align));
    frees.fetch_add(1, std::memory_order_relaxed);
    bytes_live.fetch_sub(size, std::memory_order_relaxed);
}

sl_alloc_stats sl_mem_stats(void) {
    return {allocations.load(std::memory_order_relaxed), frees.load(std::memory_order_relaxed),
            bytes_live.load(std::memory_order_relaxed), bytes_peak.load(std::memory_order_relaxed)};
}

uint64_t sl_mem_thread_allocations(void) { return thread_allocations; }

void sl_mem_thread_reset(void) { thread_allocations = 0; }

void sl_mem_host_scope_begin(void) { ++host_scopes; }

void sl_mem_host_scope_end(void) {
    if (host_scopes != 0)
        --host_scopes;
}

int sl_mem_is_in_host_scope(void) { return host_scopes != 0; }

size_t sl_mem_platform_free_bytes(void) {
#if defined(SL_PLATFORM_DREAMCAST)
    const uintptr_t cur_brk = reinterpret_cast<uintptr_t>(sbrk(0));
    const uintptr_t mem_top = static_cast<uintptr_t>(_arch_mem_top);
    const struct mallinfo mi = mallinfo();
    return (mem_top > cur_brk ? (mem_top - cur_brk) : 0u) + static_cast<size_t>(mi.fordblks);
#else
    return 0;
#endif
}

} // extern "C"
