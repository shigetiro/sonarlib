// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/base/alloc.h>
#include <sonar/dev/alloc.h>

#include "sl_test.hpp"

#include <initializer_list>

namespace {

struct Recorder {
    int allocs = 0;
    int frees = 0;
    size_t last_size = 0;
    size_t last_align = 0;
};

void* record_alloc(void* user, size_t size, size_t align) {
    auto* r = static_cast<Recorder*>(user);
    ++r->allocs;
    r->last_size = size;
    r->last_align = align;
    return sl_allocator_system()->alloc(nullptr, size, align);
}

void record_free(void* user, void* ptr, size_t size, size_t align) {
    auto* r = static_cast<Recorder*>(user);
    ++r->frees;
    sl_allocator_system()->free(nullptr, ptr, size, align);
}

} // namespace

TEST_CASE("system allocator honours alignment") {
    for (size_t align : {size_t{8}, size_t{16}, size_t{64}, size_t{256}, size_t{4096}}) {
        void* p = sl_mem_alloc(100, align);
        REQUIRE(p != nullptr);
        CHECK_EQ(reinterpret_cast<uintptr_t>(p) % align, uintptr_t{0});
        sl_mem_free(p, 100, align);
    }
}

TEST_CASE("installed allocator receives every call with size and alignment") {
    Recorder recorder;
    const sl_allocator custom{record_alloc, record_free, &recorder};
    sl_mem_set_allocator(&custom);
    void* p = sl_mem_alloc(48, 32);
    CHECK_EQ(recorder.allocs, 1);
    CHECK_EQ(recorder.last_size, size_t{48});
    CHECK_EQ(recorder.last_align, size_t{32});
    sl_mem_free(p, 48, 32);
    CHECK_EQ(recorder.frees, 1);
    sl_mem_free(nullptr, 0, 0);
    CHECK_EQ(recorder.frees, 1);
    sl_mem_set_allocator(nullptr);
    CHECK(sl_allocator_system() != &custom);
}

TEST_CASE("counters track live bytes, peak and per-thread allocations") {
    const sl_alloc_stats before = sl_mem_stats();
    sl_mem_thread_reset();
    void* a = sl_mem_alloc(1000, 0);
    void* b = sl_mem_alloc(500, 0);
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{2});
    const sl_alloc_stats during = sl_mem_stats();
    CHECK_EQ(during.allocations - before.allocations, uint64_t{2});
    CHECK_EQ(during.bytes_live - before.bytes_live, uint64_t{1500});
    CHECK(during.bytes_peak >= during.bytes_live);
    sl_mem_free(a, 1000, 0);
    sl_mem_free(b, 500, 0);
    const sl_alloc_stats after = sl_mem_stats();
    CHECK_EQ(after.bytes_live, before.bytes_live);
    CHECK_EQ(after.frees - before.frees, uint64_t{2});
    sl_mem_thread_reset();
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{0});
}
