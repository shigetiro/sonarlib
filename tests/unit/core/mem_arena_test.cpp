// SPDX-License-Identifier: GPL-3.0-or-later
// Arenas: guards, fill patterns, placement, the state-dump directory, heap high-water marks and guard corruption,
// scale factors and the console sizes a pool reads.
#include <sonar/mem.h>
#include <sonar/dev/mem.h>

#include "sl_test.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <thread>

namespace {

bool all_bytes(const unsigned char* p, size_t size, unsigned char value) {
    for (size_t i = 0; i < size; ++i)
        if (p[i] != value)
            return false;
    return true;
}

const sl_mem_directory_entry* directory_entry(sl_mem_arena arena) {
    for (uint32_t i = 0; i < sl_mem_arena_directory.count; ++i)
        if (sl_mem_arena_directory.entries[i].id == arena.id)
            return &sl_mem_arena_directory.entries[i];
    return nullptr;
}

} // namespace

TEST_CASE("an arena is aligned, filled, guarded and listed in the directory") {
    sl_mem_arena_desc desc{};
    desc.size = 24 * 1024 * 1024 + 8; // not a multiple of the alignment
    desc.kind = SL_MEM_ARENA_MAIN;
    desc.guard_size = 100;
    desc.fill = 1;
    desc.name = "main memory";
    const sl_mem_arena arena = sl_mem_arena_create(&desc);
    REQUIRE(arena.id != 0);
    sl_mem_arena_info info{};
    REQUIRE(sl_mem_arena_get_info(arena, &info) == SL_OK);
    auto* base = static_cast<unsigned char*>(info.base);
    CHECK_EQ(reinterpret_cast<uintptr_t>(base) % 64, uintptr_t{0});
    CHECK_EQ(info.size, desc.size);
    CHECK_EQ(info.guard_size, size_t{128});
    CHECK_EQ(info.kind, SL_MEM_ARENA_MAIN);
    CHECK_EQ(info.heap_count, 0u);
    CHECK(std::strcmp(info.name, "main memory") == 0);
    CHECK(all_bytes(base, info.size, 0xCD));
    CHECK(all_bytes(base - 128, 128, 0xFD));
    CHECK(all_bytes(base + info.size, 128, 0xFD));

    CHECK_EQ(sl_mem_arena_find(base).id, arena.id);
    CHECK_EQ(sl_mem_arena_find(base + info.size - 1).id, arena.id);
    CHECK_EQ(sl_mem_arena_find(base + info.size).id, 0u);
    CHECK_EQ(sl_mem_arena_find(base - 1).id, 0u);

    CHECK_EQ(sl_mem_arena_directory.magic, SL_MEM_DIRECTORY_MAGIC);
    CHECK_EQ(sl_mem_arena_directory.version, 1u);
    const sl_mem_directory_entry* entry = directory_entry(arena);
    REQUIRE(entry != nullptr);
    CHECK(entry->base == info.base);
    CHECK_EQ(entry->size, uint64_t{desc.size});
    CHECK_EQ(entry->kind, uint32_t{SL_MEM_ARENA_MAIN});
    CHECK(std::strcmp(entry->name, "main memory") == 0);

    std::memset(base + 64, 0x11, 32);
    sl_mem_arena_note_free(arena, base + 64, 16);
    CHECK(all_bytes(base + 64, 16, 0xDD));
    CHECK(all_bytes(base + 80, 16, 0x11));
    sl_mem_arena_note_free(arena, base + info.size - 8, 16); // runs past the end: ignored
    CHECK(all_bytes(base + info.size - 8, 8, 0xCD));

    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);
    base[info.size] = 0; // one byte past the end
    CHECK_EQ(sl_mem_arena_check(arena), SL_ERROR_IO);
    base[info.size] = 0xFD;
    base[-1] = 0x42; // one byte before
    CHECK_EQ(sl_mem_arena_check(arena), SL_ERROR_IO);
    base[-1] = 0xFD;
    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);

    const uint32_t count = sl_mem_arena_directory.count;
    sl_mem_arena_destroy(arena);
    CHECK_EQ(sl_mem_arena_directory.count, count - 1);
    CHECK(directory_entry(arena) == nullptr);
    CHECK_EQ(sl_mem_arena_get_info(arena, &info), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_mem_arena_check(arena), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_mem_arena_find(base).id, 0u);
}

TEST_CASE("an arena without guards or fill") {
    sl_mem_arena_desc desc{};
    desc.size = 4096;
    const sl_mem_arena arena = sl_mem_arena_create(&desc);
    REQUIRE(arena.id != 0);
    sl_mem_arena_info info{};
    sl_mem_arena_get_info(arena, &info);
    CHECK_EQ(info.guard_size, size_t{0});
    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);
    auto* base = static_cast<unsigned char*>(info.base);
    base[0] = 7;
    sl_mem_arena_note_free(arena, base, 1); // no fill: left alone
    CHECK_EQ(base[0], static_cast<unsigned char>(7));
    sl_mem_arena_destroy(arena);
    sl_mem_arena_desc empty{};
    CHECK_EQ(sl_mem_arena_create(&empty).id, 0u);
    CHECK_EQ(sl_mem_arena_create(nullptr).id, 0u);
}

TEST_CASE("a placed arena's first byte lies its offset past a multiple of its alignment") {
    sl_mem_arena_desc desc{};
    desc.size = 1024 * 1024 + 8;
    desc.guard_size = 100;
    desc.fill = 1;
    desc.place_align = uint64_t{1} << 20;
    desc.place_offset = 0x40;
    const sl_mem_arena arena = sl_mem_arena_create(&desc);
    REQUIRE(arena.id != 0);
    sl_mem_arena_info info{};
    REQUIRE(sl_mem_arena_get_info(arena, &info) == SL_OK);
    auto* base = static_cast<unsigned char*>(info.base);
    CHECK_EQ(reinterpret_cast<uintptr_t>(base) % (uintptr_t{1} << 20), uintptr_t{0x40});
    CHECK_EQ(info.size, desc.size);
    CHECK(all_bytes(base, info.size, 0xCD));
    CHECK(all_bytes(base - 128, 128, 0xFD));
    CHECK(all_bytes(base + info.size, 128, 0xFD));
    CHECK_EQ(sl_mem_arena_find(base + info.size - 1).id, arena.id);
    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);
    base[info.size] = 0;
    CHECK_EQ(sl_mem_arena_check(arena), SL_ERROR_IO);
    base[info.size] = 0xFD;
    sl_mem_arena_destroy(arena);
    CHECK_EQ(sl_mem_arena_find(base).id, 0u);
}

TEST_CASE("on a 64-bit host an arena placed at 2^32 has the console's low 32 bits, two at once") {
    if constexpr (sizeof(void*) < 8)
        return; // a 32-bit host cannot reserve 2^32 bytes: the arena comes from the allocator (the fallback case)
    sl_mem_arena_desc desc{};
    desc.size = 64 * 1024 * 1024;
    desc.guard_size = 64;
    desc.place_align = uint64_t{1} << 32;
    desc.place_offset = 0x80000000u;
    for (int round = 0; round < 2; ++round) { // the second round places again where the first released
        const sl_mem_arena first = sl_mem_arena_create(&desc);
        const sl_mem_arena second = sl_mem_arena_create(&desc);
        REQUIRE(first.id != 0);
        REQUIRE(second.id != 0);
        sl_mem_arena_info a{};
        sl_mem_arena_info b{};
        REQUIRE(sl_mem_arena_get_info(first, &a) == SL_OK);
        REQUIRE(sl_mem_arena_get_info(second, &b) == SL_OK);
        CHECK_EQ(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(a.base)), 0x80000000u);
        CHECK_EQ(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b.base)), 0x80000000u);
        CHECK(a.base != b.base);
        auto* base = static_cast<unsigned char*>(a.base);
        std::memset(base, 0x5A, a.size); // every page committed
        CHECK_EQ(base[a.size - 1], static_cast<unsigned char>(0x5A));
        CHECK_EQ(sl_mem_arena_check(first), SL_OK);
        CHECK_EQ(sl_mem_arena_find(base + a.size - 1).id, first.id);
        sl_mem_arena_destroy(second);
        sl_mem_arena_destroy(first);
    }
}

TEST_CASE("an arena the host cannot place comes from the allocator, unplaced") {
    sl_mem_arena_desc desc{};
    desc.size = 4096;
    desc.fill = 1;
    desc.place_align = uint64_t{1} << 62; // more address space than any host gives
    const sl_mem_arena arena = sl_mem_arena_create(&desc);
    REQUIRE(arena.id != 0);
    sl_mem_arena_info info{};
    REQUIRE(sl_mem_arena_get_info(arena, &info) == SL_OK);
    CHECK_EQ(reinterpret_cast<uintptr_t>(info.base) % 64, uintptr_t{0});
    CHECK(all_bytes(static_cast<unsigned char*>(info.base), info.size, 0xCD));
    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);
    sl_mem_arena_destroy(arena);
}

TEST_CASE("an arena's placement must be a power of two of at least 64 and an offset of 64s below it") {
    sl_mem_arena_desc desc{};
    desc.size = 4096;
    const uint64_t bad[][2] = {
        {3, 0}, {32, 0}, {96, 0}, {uint64_t{1} << 20, uint64_t{1} << 20}, {uint64_t{1} << 20, 0x20}};
    for (const auto& [align, offset] : bad) {
        desc.place_align = align;
        desc.place_offset = offset;
        CHECK_EQ(sl_mem_arena_create(&desc).id, 0u);
    }
    desc.place_align = 0; // no placement: the offset is not read
    desc.place_offset = 0x20;
    const sl_mem_arena unplaced = sl_mem_arena_create(&desc);
    CHECK(unplaced.id != 0);
    sl_mem_arena_destroy(unplaced);
    // A caller built before the placement fields were appended passes a shorter struct: they read as 0.
    desc.struct_size = static_cast<uint32_t>(offsetof(sl_mem_arena_desc, place_align));
    desc.place_align = 3;
    const sl_mem_arena old = sl_mem_arena_create(&desc);
    CHECK(old.id != 0);
    sl_mem_arena_destroy(old);
}

TEST_CASE("heaps keep high-water marks and their guards catch overruns") {
    sl_mem_arena_desc desc{};
    desc.size = 1 << 20;
    desc.guard_size = 64;
    desc.name = "arena";
    const sl_mem_arena arena = sl_mem_arena_create(&desc);
    REQUIRE(arena.id != 0);
    sl_mem_arena_info info{};
    sl_mem_arena_get_info(arena, &info);
    auto* base = static_cast<unsigned char*>(info.base);

    sl_mem_heap_desc hd{};
    hd.base = base + 4096;
    hd.size = 64 * 1024;
    hd.original_size = 40 * 1024;
    hd.guard_size = 32;
    hd.name = "game heap";
    const sl_mem_heap heap = sl_mem_heap_register(arena, &hd);
    REQUIRE(heap.id != 0);
    sl_mem_arena_get_info(arena, &info);
    CHECK_EQ(info.heap_count, 1u);

    sl_mem_heap_note_used(heap, 1000);
    sl_mem_heap_note_used(heap, 50'000);
    sl_mem_heap_note_used(heap, 20'000);
    sl_mem_heap_stats stats{};
    REQUIRE(sl_mem_heap_get_stats(heap, &stats) == SL_OK);
    CHECK(stats.base == hd.base);
    CHECK_EQ(stats.size, hd.size);
    CHECK_EQ(stats.original_size, hd.original_size);
    CHECK_EQ(stats.used, size_t{20'000});
    CHECK_EQ(stats.high_water, size_t{50'000});
    CHECK(std::strcmp(stats.name, "game heap") == 0);

    char message[256];
    const int length = sl_mem_heap_describe_failure(heap, 70'000, message, sizeof message);
    CHECK(length > 0);
    CHECK(std::strstr(message, "game heap") != nullptr);
    CHECK(std::strstr(message, "70000") != nullptr);
    CHECK(std::strstr(message, "50000") != nullptr);
    CHECK(std::strstr(message, "40960") != nullptr);

    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);
    unsigned char* end = base + 4096 + hd.size;
    end[31] = 0; // the last guard byte
    CHECK_EQ(sl_mem_arena_check(arena), SL_ERROR_IO);
    end[31] = 0xFD;
    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);

    // Heaps must fit, guard included.
    sl_mem_heap_desc outside = hd;
    outside.base = base + info.size - hd.size - 16; // the guard would run past the arena
    CHECK_EQ(sl_mem_heap_register(arena, &outside).id, 0u);
    outside.base = base - 64;
    CHECK_EQ(sl_mem_heap_register(arena, &outside).id, 0u);
    outside.base = base + info.size - hd.size - 32; // just fits
    const sl_mem_heap last = sl_mem_heap_register(arena, &outside);
    CHECK(last.id != 0);
    CHECK_EQ(sl_mem_arena_check(arena), SL_OK);

    sl_mem_heap_unregister(heap);
    CHECK_EQ(sl_mem_heap_get_stats(heap, &stats), SL_ERROR_NOT_FOUND);
    sl_mem_arena_get_info(arena, &info);
    CHECK_EQ(info.heap_count, 1u);
    sl_mem_arena_destroy(arena); // takes the last heap with it
    CHECK_EQ(sl_mem_heap_get_stats(last, &stats), SL_ERROR_NOT_FOUND);
}

TEST_CASE("scale factors round up to 32 bytes and saturate") {
    CHECK_EQ(sl_mem_scale_size(0, 2, 1), size_t{0});
    CHECK_EQ(sl_mem_scale_size(1, 1, 1), size_t{32});
    CHECK_EQ(sl_mem_scale_size(0x10000, 2, 1), size_t{0x20000});
    CHECK_EQ(sl_mem_scale_size(0x10000, 3, 2), size_t{0x18000});
    CHECK_EQ(sl_mem_scale_size(100, 3, 2), size_t{160});  // 150 rounds up to 160
    CHECK_EQ(sl_mem_scale_size(33, 1, 0), size_t{64});    // den 0 means 1
    CHECK_EQ(sl_mem_scale_size(1000, 1, 3), size_t{352}); // ceil(333.3) = 334, then 352
    CHECK_EQ(sl_mem_scale_size(SIZE_MAX, 2, 1), SIZE_MAX);
    CHECK_EQ(sl_mem_scale_size(SIZE_MAX - 5, 1, 1), SIZE_MAX);
    // (2^62 - 1) * 3 / 2 = 3 * 2^61 - 1.5: no overflow in between, then up to 32.
    if constexpr (sizeof(size_t) == 8)
        CHECK_EQ(static_cast<uint64_t>(sl_mem_scale_size(static_cast<size_t>((uint64_t{1} << 62) - 1), 3, 2)),
                 uint64_t{3} << 61);
}

TEST_CASE("a pool reads the console's size said for its allocation until the block is given") {
    // None said: the host's size is the console's.
    CHECK_EQ(sl_mem_console_size(24, 2), size_t{24});
    // Said for a record of 0x118 bytes here and 0xd0 on the console: read again by a pool that falls back to another.
    sl_mem_console_size_next(0x118, 0xd0);
    CHECK_EQ(sl_mem_console_size(0x118, 2), size_t{0xd0});
    CHECK_EQ(sl_mem_console_size(0x118, 2), size_t{0xd0});
    sl_mem_console_size_done();
    CHECK_EQ(sl_mem_console_size(0x118, 2), size_t{0x118});
    // An allocation of another size reads its own and forgets the one said.
    sl_mem_console_size_next(0x118, 0xd0);
    CHECK_EQ(sl_mem_console_size(40, 2), size_t{40});
    CHECK_EQ(sl_mem_console_size(0x118, 2), size_t{0x118});
    // A later one replaces it, and each thread has its own.
    sl_mem_console_size_next(0x118, 0xd0);
    sl_mem_console_size_next(0x60, 0x30);
    CHECK_EQ(sl_mem_console_size(0x60, 2), size_t{0x30});
    size_t other = 0;
    std::thread([&] { other = sl_mem_console_size(0x60, 2); }).join();
    CHECK_EQ(other, size_t{0x60});
    sl_mem_console_size_done();
}

TEST_CASE("a record its pool's slot does not hold is counted at the fewest bytes whose slot holds it") {
    uint64_t before = sl_mem_console_size_overruns();
    // Twice the console's size holds the host's: no overrun, up to the slot's last byte.
    sl_mem_console_size_next(0x30, 0x18);
    CHECK_EQ(sl_mem_console_size(0x30, 2), size_t{0x18});
    CHECK_EQ(sl_mem_console_size_overruns(), before);
    // 0x31 host bytes in a slot of 0x30: counted as 0x19, logged and counted once a read.
    sl_mem_console_size_next(0x31, 0x18);
    CHECK_EQ(sl_mem_console_size(0x31, 2), size_t{0x19});
    CHECK_EQ(sl_mem_console_size_overruns(), before + 1);
    // A scale of 0 is 1: the host's size whole.
    sl_mem_console_size_next(0x30, 0x18);
    CHECK_EQ(sl_mem_console_size(0x30, 0), size_t{0x30});
    CHECK_EQ(sl_mem_console_size_overruns(), before + 2);
    // A size said that the scale would carry past SIZE_MAX holds any host's.
    sl_mem_console_size_next(SIZE_MAX, SIZE_MAX / 2 + 1);
    CHECK_EQ(sl_mem_console_size(SIZE_MAX, 2), SIZE_MAX / 2 + 1);
    CHECK_EQ(sl_mem_console_size_overruns(), before + 2);
    sl_mem_console_size_done();
}
