// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/base/arena.hpp>

#include "sl_test.hpp"

#include <cstdint>
#include <utility>

namespace {

bool aligned(const void* p, size_t align) { return reinterpret_cast<uintptr_t>(p) % align == 0; }

struct Point {
    float x, y, z;
};

} // namespace

TEST_CASE("allocations are aligned, and a request that does not fit returns nullptr") {
    alignas(64) unsigned char buffer[256];
    // Start one byte in, so alignment comes from the address, not the offset.
    sonar::LinearArena arena(buffer + 1, sizeof buffer - 1);
    CHECK_EQ(arena.capacity(), size_t{255});
    void* a = arena.alloc(3, 1);
    CHECK(a == buffer + 1);
    void* b = arena.alloc(8, 8);
    REQUIRE(b != nullptr);
    CHECK(aligned(b, 8));
    CHECK(b == buffer + 8);
    void* c = arena.alloc(16, 64);
    CHECK(c == buffer + 64);
    CHECK_EQ(arena.used(), size_t{64 + 16 - 1});

    const size_t used = arena.used();
    CHECK(arena.alloc(arena.remaining() + 1, 1) == nullptr);
    CHECK(arena.alloc(SIZE_MAX, 1) == nullptr);
    CHECK(arena.alloc(arena.remaining(), 128) == nullptr);
    CHECK_EQ(arena.used(), used);
    CHECK(arena.alloc(arena.remaining(), 1) != nullptr);
    CHECK_EQ(arena.remaining(), size_t{0});
    CHECK(arena.alloc(1, 1) == nullptr);
    CHECK(arena.alloc(0, 1) != nullptr);
}

TEST_CASE("marks, resets and the high-water mark") {
    unsigned char buffer[1024];
    sonar::LinearArena arena(buffer, sizeof buffer);
    REQUIRE(arena.alloc(100, 1) != nullptr);
    const sonar::LinearArena::Mark mark = arena.mark();
    void* scratch = arena.alloc(500, 1);
    REQUIRE(scratch != nullptr);
    CHECK_EQ(arena.used(), size_t{600});
    arena.reset_to(mark);
    CHECK_EQ(arena.used(), size_t{100});
    CHECK(arena.alloc(500, 1) == scratch);
    CHECK_EQ(arena.high_water(), size_t{600});
    arena.reset();
    CHECK_EQ(arena.used(), size_t{0});
    CHECK_EQ(arena.high_water(), size_t{600});
    arena.reset_high_water();
    CHECK_EQ(arena.high_water(), size_t{0});
    REQUIRE(arena.alloc(10, 1) != nullptr);
    CHECK_EQ(arena.high_water(), size_t{10});
}

TEST_CASE("typed helpers construct, zero and reject overflow") {
    alignas(16) unsigned char buffer[256];
    sonar::LinearArena arena(buffer, sizeof buffer);
    Point* p = arena.create<Point>(Point{1, 2, 3});
    REQUIRE(p != nullptr);
    CHECK(aligned(p, alignof(Point)));
    CHECK_EQ(p->z, 3.0f);
    const uint64_t* zeros = arena.create_array<uint64_t>(8);
    REQUIRE(zeros != nullptr);
    CHECK(aligned(zeros, alignof(uint64_t)));
    for (int i = 0; i < 8; ++i)
        CHECK_EQ(zeros[i], uint64_t{0});
    const size_t used = arena.used();
    CHECK(arena.create_array<uint64_t>(SIZE_MAX / 4) == nullptr);
    CHECK(arena.create_array<uint64_t>(0) == nullptr);
    CHECK(arena.create_array<Point>(100) == nullptr);
    CHECK_EQ(arena.used(), used);
}

TEST_CASE("an owned block comes from sl_mem and goes back") {
    const sl_alloc_stats before = sl_mem_stats();
    {
        sonar::LinearArena arena;
        CHECK(arena.alloc(1, 1) == nullptr);
        REQUIRE(arena.init(4096));
        CHECK_EQ(sl_mem_stats().bytes_live - before.bytes_live, uint64_t{4096});
        void* p = arena.alloc(64, 64);
        REQUIRE(p != nullptr);
        CHECK(aligned(p, 64));
        sonar::LinearArena moved = std::move(arena);
        CHECK_EQ(moved.capacity(), size_t{4096});
        CHECK_EQ(moved.used(), size_t{64});
        CHECK_EQ(arena.capacity(), size_t{0});
        REQUIRE(moved.init(8192));
        CHECK_EQ(moved.used(), size_t{0});
        CHECK_EQ(sl_mem_stats().bytes_live - before.bytes_live, uint64_t{8192});
        unsigned char buffer[32];
        moved.init(buffer, sizeof buffer);
        CHECK_EQ(sl_mem_stats().bytes_live, before.bytes_live);
        CHECK(moved.alloc(32, 1) == buffer);
    }
    const sl_alloc_stats after = sl_mem_stats();
    CHECK_EQ(after.bytes_live, before.bytes_live);
    CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
}
