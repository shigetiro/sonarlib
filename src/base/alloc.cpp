#include <sonar/base/alloc.h>

#include <atomic>
#include <cstddef>
#include <new>

namespace sonar {
namespace {

void* system_alloc(void*, size_t size, size_t align) {
    return ::operator new(size, std::align_val_t{align}, std::nothrow);
}

void system_free(void*, void* ptr, size_t, size_t align) { ::operator delete(ptr, std::align_val_t{align}); }

const sl_allocator system_allocator{system_alloc, system_free, nullptr};

std::atomic<const sl_allocator*> installed{&system_allocator};
std::atomic<uint64_t> allocations{0};
std::atomic<uint64_t> frees{0};
std::atomic<uint64_t> bytes_live{0};
std::atomic<uint64_t> bytes_peak{0};
thread_local uint64_t thread_allocations = 0;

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

} // extern "C"
