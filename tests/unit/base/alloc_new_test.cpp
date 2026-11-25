// SPDX-License-Identifier: GPL-3.0-or-later
// base's system allocator never reaches the replaceable global operator new or delete. A port may replace those with
// its game's, so this program replaces every form, counting the calls, and checks that sl_mem_alloc and sl_mem_free
// make none, and that host scopes, which a port's replacement asks, nest per thread. It is its own executable because
// the replacement is process-wide.
#include <sonar/alloc.h>
#include <sonar/base/alloc.h>
#include <sonar/dev/alloc.h>

#include "sl_test.hpp"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>

namespace {

std::atomic<int> calls{0};

void* plain_new(std::size_t size) {
    ++calls;
    return std::malloc(size ? size : 1);
}

// malloc gives no alignment beyond max_align_t, so an aligned form takes more and keeps malloc's pointer before the
// block it returns.
void* aligned_new(std::size_t size, std::align_val_t align) {
    ++calls;
    const std::size_t a =
        static_cast<std::size_t>(align) < sizeof(void*) ? sizeof(void*) : static_cast<std::size_t>(align);
    void* raw = std::malloc(size + a + sizeof(void*));
    if (!raw)
        return nullptr;
    const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(raw) + sizeof(void*);
    void* block = reinterpret_cast<void*>((start + a - 1) & ~(std::uintptr_t{a} - 1));
    std::memcpy(static_cast<char*>(block) - sizeof(void*), &raw, sizeof(void*));
    return block;
}

void plain_delete(void* ptr) {
    ++calls;
    std::free(ptr);
}

void aligned_delete(void* ptr) {
    ++calls;
    if (!ptr)
        return;
    void* raw = nullptr;
    std::memcpy(&raw, static_cast<char*>(ptr) - sizeof(void*), sizeof(void*));
    std::free(raw);
}

void* must(void* ptr) {
    if (!ptr)
        throw std::bad_alloc();
    return ptr;
}

} // namespace

void* operator new(std::size_t size) { return must(plain_new(size)); }
void* operator new[](std::size_t size) { return must(plain_new(size)); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return plain_new(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return plain_new(size); }
void* operator new(std::size_t size, std::align_val_t align) { return must(aligned_new(size, align)); }
void* operator new[](std::size_t size, std::align_val_t align) { return must(aligned_new(size, align)); }
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return aligned_new(size, align);
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return aligned_new(size, align);
}

void operator delete(void* ptr) noexcept { plain_delete(ptr); }
void operator delete[](void* ptr) noexcept { plain_delete(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { plain_delete(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { plain_delete(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { plain_delete(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { plain_delete(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { aligned_delete(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { aligned_delete(ptr); }
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { aligned_delete(ptr); }
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { aligned_delete(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { aligned_delete(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { aligned_delete(ptr); }

namespace {

constexpr std::size_t kAligns[] = {1, 16, 64, 4096};
constexpr std::size_t kCount = sizeof(kAligns) / sizeof(kAligns[0]);
constexpr std::size_t kSize = 100;

// Fills a block with a pattern of its own and reads it back, so the block is the caller's whole size.
bool fill_and_check(void* ptr, unsigned char seed) {
    auto* bytes = static_cast<unsigned char*>(ptr);
    for (std::size_t i = 0; i < kSize; ++i)
        bytes[i] = static_cast<unsigned char>(seed + i);
    for (std::size_t i = 0; i < kSize; ++i)
        if (bytes[i] != static_cast<unsigned char>(seed + i))
            return false;
    return true;
}

} // namespace

TEST_CASE("the replacement counts operator new and delete") {
    // Called by name, not through a new-expression, which the compiler may elide.
    const int before = calls.load();
    void* plain = ::operator new(8);
    void* aligned = ::operator new(8, std::align_val_t{64});
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(aligned) % 64, std::uintptr_t{0});
    ::operator delete(aligned, std::align_val_t{64});
    ::operator delete(plain);
    CHECK_EQ(calls.load() - before, 4);
}

TEST_CASE("sl_mem_alloc and sl_mem_free never call operator new or delete") {
    sl_mem_set_allocator(nullptr);
    void* blocks[kCount] = {};
    bool filled[kCount] = {};
    const sl_alloc_stats before = sl_mem_stats();
    const int calls_before = calls.load();
    for (std::size_t i = 0; i < kCount; ++i) {
        blocks[i] = sl_mem_alloc(kSize, kAligns[i]);
        filled[i] = blocks[i] && fill_and_check(blocks[i], static_cast<unsigned char>(i));
    }
    const sl_alloc_stats during = sl_mem_stats();
    for (std::size_t i = 0; i < kCount; ++i)
        sl_mem_free(blocks[i], kSize, kAligns[i]);
    const int calls_after = calls.load();
    const sl_alloc_stats after = sl_mem_stats();

    CHECK_EQ(calls_after - calls_before, 0);
    for (std::size_t i = 0; i < kCount; ++i) {
        REQUIRE(blocks[i] != nullptr);
        CHECK_EQ(reinterpret_cast<std::uintptr_t>(blocks[i]) % kAligns[i], std::uintptr_t{0});
        CHECK(filled[i]);
    }
    CHECK_EQ(during.allocations - before.allocations, uint64_t{kCount});
    CHECK_EQ(after.frees - before.frees, uint64_t{kCount});
    CHECK_EQ(after.bytes_live, before.bytes_live);
}

TEST_CASE("the system allocator called directly never calls operator new or delete") {
    const sl_allocator* system = sl_allocator_system();
    void* blocks[kCount] = {};
    bool filled[kCount] = {};
    const int calls_before = calls.load();
    for (std::size_t i = 0; i < kCount; ++i) {
        blocks[i] = system->alloc(system->user, kSize, kAligns[i]);
        filled[i] = blocks[i] && fill_and_check(blocks[i], static_cast<unsigned char>(0x80 + i));
    }
    for (std::size_t i = 0; i < kCount; ++i)
        system->free(system->user, blocks[i], kSize, kAligns[i]);
    const int calls_after = calls.load();

    CHECK_EQ(calls_after - calls_before, 0);
    for (std::size_t i = 0; i < kCount; ++i) {
        REQUIRE(blocks[i] != nullptr);
        CHECK_EQ(reinterpret_cast<std::uintptr_t>(blocks[i]) % kAligns[i], std::uintptr_t{0});
        CHECK(filled[i]);
    }
}

TEST_CASE("host scopes nest on the calling thread only") {
    CHECK_EQ(sl_mem_is_in_host_scope(), 0);
    sl_mem_host_scope_end(); // without a begin: nothing
    CHECK_EQ(sl_mem_is_in_host_scope(), 0);
    sl_mem_host_scope_begin();
    CHECK(sl_mem_is_in_host_scope() != 0);
    int other = -1;
    std::thread([&other] { other = sl_mem_is_in_host_scope(); }).join();
    CHECK_EQ(other, 0);
    sl_mem_host_scope_begin();
    CHECK(sl_mem_is_in_host_scope() != 0);
    sl_mem_host_scope_end();
    CHECK(sl_mem_is_in_host_scope() != 0);
    sl_mem_host_scope_end();
    CHECK_EQ(sl_mem_is_in_host_scope(), 0);
}
