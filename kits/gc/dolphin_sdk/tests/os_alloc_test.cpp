// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK's heaps (os_alloc.c): OSInitAlloc's layout, first fit, 32-byte alignment, coalescing, running out,
// several heaps, the current heap, a block's size, bad handles and pointers, the reset on sl_dolphin_sdk_shutdown,
// and, under AddressSanitizer, the poison on every byte of a heap the game did not ask for.
#include "sl_test.hpp"

#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>

#if defined(__SANITIZE_ADDRESS__)
#define OS_ALLOC_TEST_ASAN
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define OS_ALLOC_TEST_ASAN
#endif
#endif
#ifdef OS_ALLOC_TEST_ASAN
#include <sanitizer/asan_interface.h>
#endif

extern "C" {
void* OSInitAlloc(void* arenaStart, void* arenaEnd, int maxHeaps);
int OSCreateHeap(void* start, void* end);
void OSDestroyHeap(int heap);
int OSSetCurrentHeap(int heap);
void* OSAllocFromHeap(int heap, uint32_t size);
void OSFreeToHeap(int heap, void* ptr);
uint32_t OSReferentSize(void* ptr);
extern volatile int __OSCurrHeap;
}

namespace {

constexpr std::size_t kArenaSize = 64 * 1024;
alignas(32) unsigned char arena[kArenaSize];

unsigned char* arena_end() { return arena + kArenaSize; }

std::uintptr_t addr(const void* p) { return reinterpret_cast<std::uintptr_t>(p); }

// A fresh allocator with one heap over the whole arena after the descriptors; returns that heap.
int one_heap(int max_heaps = 4) {
    void* lo = OSInitAlloc(arena, arena_end(), max_heaps);
    REQUIRE(lo != nullptr);
    int heap = OSCreateHeap(lo, arena_end());
    REQUIRE_EQ(heap, 0);
    return heap;
}

} // namespace

TEST_CASE("OSInitAlloc keeps 12 bytes per heap and returns the next 32-byte boundary") {
    CHECK_EQ(addr(OSInitAlloc(arena, arena_end(), 1)), addr(arena) + 32);
    CHECK_EQ(addr(OSInitAlloc(arena, arena_end(), 4)), addr(arena) + 64);
    CHECK_EQ(addr(OSInitAlloc(arena, arena_end(), 8)), addr(arena) + 96);
    CHECK_EQ(__OSCurrHeap, -1);
    CHECK(OSInitAlloc(arena, arena, 1) == nullptr);
    CHECK(OSInitAlloc(arena, arena_end(), 0) == nullptr);
}

TEST_CASE("allocations are 32-byte aligned cells, a 32-byte header before each") {
    int heap = one_heap();
    std::uintptr_t lo = addr(arena) + 64;
    void* a = OSAllocFromHeap(heap, 1);
    void* b = OSAllocFromHeap(heap, 33);
    void* c = OSAllocFromHeap(heap, 64);
    void* d = OSAllocFromHeap(heap, 0);
    CHECK_EQ(addr(a), lo + 32);
    CHECK_EQ(addr(b), addr(a) + 64);
    CHECK_EQ(addr(c), addr(b) + 96);
    CHECK_EQ(addr(d), addr(c) + 96);
    for (void* p : {a, b, c, d})
        CHECK_EQ(addr(p) % 32, 0u);
}

TEST_CASE("first fit takes the lowest free cell large enough") {
    int heap = one_heap();
    void* a = OSAllocFromHeap(heap, 32);
    void* b = OSAllocFromHeap(heap, 32);
    void* c = OSAllocFromHeap(heap, 200);
    void* d = OSAllocFromHeap(heap, 32);
    OSFreeToHeap(heap, a);
    OSFreeToHeap(heap, c);
    // a's cell is 64 bytes, too small for 100; c's 256-byte cell is the first that fits.
    CHECK_EQ(addr(OSAllocFromHeap(heap, 100)), addr(c));
    CHECK_EQ(addr(OSAllocFromHeap(heap, 20)), addr(a));
    (void)b;
    (void)d;
}

TEST_CASE("a cell that would leave less than 64 bytes is taken whole") {
    int heap = one_heap();
    void* a = OSAllocFromHeap(heap, 200); // a 256-byte cell
    void* b = OSAllocFromHeap(heap, 32);
    OSFreeToHeap(heap, a);
    // 160 needs 192 bytes; the 64 left over is split off and serves the next 32.
    CHECK_EQ(addr(OSAllocFromHeap(heap, 160)), addr(a));
    void* rest = OSAllocFromHeap(heap, 32);
    CHECK_EQ(addr(rest), addr(a) + 192);
    OSFreeToHeap(heap, a);
    OSFreeToHeap(heap, rest);
    // The two joined again; 180 needs 224 bytes, leaving 32 behind: the whole 256 goes, so the next 32 comes after b.
    void* whole = OSAllocFromHeap(heap, 180);
    CHECK_EQ(addr(whole), addr(a));
    CHECK_EQ(addr(OSAllocFromHeap(heap, 32)), addr(b) + 64);
}

TEST_CASE("freed cells coalesce back to one cell in any order") {
    const int orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (const auto& order : orders) {
        int heap = one_heap();
        std::uint32_t whole = static_cast<std::uint32_t>(kArenaSize - 64 - 32);
        void* p[3] = {OSAllocFromHeap(heap, 100), OSAllocFromHeap(heap, 1000), OSAllocFromHeap(heap, 10)};
        for (void* q : p)
            REQUIRE(q != nullptr);
        CHECK(OSAllocFromHeap(heap, whole) == nullptr);
        for (int i : order)
            OSFreeToHeap(heap, p[i]);
        void* all = OSAllocFromHeap(heap, whole);
        CHECK_EQ(addr(all), addr(arena) + 64 + 32);
        OSFreeToHeap(heap, all);
    }
}

TEST_CASE("running out returns NULL and freeing makes room again") {
    int heap = one_heap();
    CHECK(OSAllocFromHeap(heap, kArenaSize) == nullptr);
    CHECK(OSAllocFromHeap(heap, 0xFFFFFFF0u) == nullptr);
    void* cells[2048];
    int n = 0;
    while (n < 2048 && (cells[n] = OSAllocFromHeap(heap, 96)) != nullptr)
        n++;
    // 128-byte cells over 65,472 bytes: 511 of them, the last 64 bytes too small for another.
    CHECK_EQ(n, 511);
    CHECK(OSAllocFromHeap(heap, 64) == nullptr);
    OSFreeToHeap(heap, cells[100]);
    CHECK_EQ(addr(OSAllocFromHeap(heap, 96)), addr(cells[100]));
}

TEST_CASE("several heaps keep their own cells") {
    void* lo = OSInitAlloc(arena, arena_end(), 2);
    REQUIRE_EQ(addr(lo), addr(arena) + 32);
    unsigned char* mid = arena + 32 * 1024;
    int h0 = OSCreateHeap(lo, mid);
    int h1 = OSCreateHeap(mid + 1, arena_end());
    CHECK_EQ(h0, 0);
    CHECK_EQ(h1, 1);
    CHECK_EQ(OSCreateHeap(mid, arena_end()), -1); // no descriptor left
    void* a = OSAllocFromHeap(h0, 100);
    void* b = OSAllocFromHeap(h1, 100);
    CHECK_EQ(addr(a), addr(lo) + 32);
    CHECK_EQ(addr(b), addr(mid) + 32 + 32); // mid + 1 rounds up to mid + 32
    CHECK(OSAllocFromHeap(h0, 32 * 1024) == nullptr);
    // h1 is 32,736 bytes, 160 of them b's cell.
    CHECK(OSAllocFromHeap(h1, 32 * 1024 - 192) == nullptr);
    CHECK(OSAllocFromHeap(h1, 32 * 1024 - 224) != nullptr);
    OSDestroyHeap(h0);
    CHECK(OSAllocFromHeap(h0, 32) == nullptr);
    CHECK_EQ(OSCreateHeap(lo, mid), 0);
    CHECK_EQ(addr(OSAllocFromHeap(0, 100)), addr(lo) + 32);
}

TEST_CASE("OSSetCurrentHeap sets __OSCurrHeap and returns the one before") {
    void* lo = OSInitAlloc(arena, arena_end(), 2);
    unsigned char* mid = arena + 32 * 1024;
    int h0 = OSCreateHeap(lo, mid);
    int h1 = OSCreateHeap(mid, arena_end());
    CHECK_EQ(OSSetCurrentHeap(h1), -1);
    CHECK_EQ(__OSCurrHeap, h1);
    void* p = OSAllocFromHeap(__OSCurrHeap, 10);
    CHECK(addr(p) > addr(mid));
    OSFreeToHeap(__OSCurrHeap, p);
    CHECK_EQ(OSSetCurrentHeap(h0), h1);
    CHECK_EQ(OSSetCurrentHeap(5), h0); // an invalid handle changes nothing
    CHECK_EQ(__OSCurrHeap, h0);
    OSInitAlloc(arena, arena_end(), 2);
    CHECK_EQ(__OSCurrHeap, -1);
}

TEST_CASE("OSReferentSize gives a block's bytes, its cell less the header") {
    int heap = one_heap();
    void* a = OSAllocFromHeap(heap, 1);
    void* b = OSAllocFromHeap(heap, 33);
    void* c = OSAllocFromHeap(heap, 64);
    void* d = OSAllocFromHeap(heap, 0);
    void* e = OSAllocFromHeap(heap, 200);
    CHECK_EQ(OSReferentSize(a), 32u);
    CHECK_EQ(OSReferentSize(b), 64u);
    CHECK_EQ(OSReferentSize(c), 64u);
    CHECK_EQ(OSReferentSize(d), 0u);
    CHECK_EQ(OSReferentSize(e), 224u);
    // A cell taken whole, as the rest would be under 64 bytes, gives the whole cell.
    void* f = OSAllocFromHeap(heap, 32);
    OSFreeToHeap(heap, e);
    void* whole = OSAllocFromHeap(heap, 180);
    CHECK_EQ(addr(whole), addr(e));
    CHECK_EQ(OSReferentSize(whole), 224u);
    // The last block takes what is left after f's cell, its last 32 bytes too few for a cell of their own.
    const std::uint32_t left = static_cast<std::uint32_t>(arena_end() - static_cast<unsigned char*>(f)) - 64;
    void* last = OSAllocFromHeap(heap, left - 40);
    REQUIRE(last != nullptr);
    CHECK_EQ(OSReferentSize(last), left);
    // A pointer outside the arena or between cells' boundaries gives 0.
    CHECK_EQ(OSReferentSize(nullptr), 0u);
    CHECK_EQ(OSReferentSize(static_cast<unsigned char*>(a) + 4), 0u);
    CHECK_EQ(OSReferentSize(arena_end()), 0u);
    CHECK_EQ(OSReferentSize(arena), 0u);
}

TEST_CASE("bad handles and pointers are refused") {
    int heap = one_heap();
    CHECK(OSAllocFromHeap(-1, 32) == nullptr);
    CHECK(OSAllocFromHeap(3, 32) == nullptr); // a descriptor without a heap
    CHECK(OSAllocFromHeap(4, 32) == nullptr);
    void* a = OSAllocFromHeap(heap, 32);
    OSFreeToHeap(heap, nullptr);
    OSFreeToHeap(heap, static_cast<unsigned char*>(a) + 4);
    OSFreeToHeap(heap, arena_end());
    // None of those touched the heap: the next cell still follows a's.
    CHECK_EQ(addr(OSAllocFromHeap(heap, 32)), addr(a) + 64);
    CHECK_EQ(OSCreateHeap(arena, arena + 1024), -1);        // over the descriptors
    CHECK_EQ(OSCreateHeap(arena + 1024, arena + 1056), -1); // under 64 bytes
}

TEST_CASE("sl_dolphin_sdk_shutdown forgets the heaps") {
    int heap = one_heap();
    OSSetCurrentHeap(heap);
    sl_dolphin_sdk_shutdown();
    CHECK_EQ(__OSCurrHeap, -1);
    CHECK(OSAllocFromHeap(0, 32) == nullptr);
    CHECK_EQ(OSCreateHeap(arena + 64, arena_end()), -1);
}

#ifdef OS_ALLOC_TEST_ASAN
namespace {

// The poisoned bytes of [p, p + size), asked byte by byte.
std::size_t poisoned(const unsigned char* p, std::size_t size) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < size; i++)
        count += __asan_address_is_poisoned(p + i) ? 1u : 0u;
    return count;
}

} // namespace

TEST_CASE("under AddressSanitizer only the bytes asked for are addressable") {
    int heap = one_heap();
    auto* a = static_cast<unsigned char*>(OSAllocFromHeap(heap, 40));
    auto* b = static_cast<unsigned char*>(OSAllocFromHeap(heap, 32));
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(!__asan_region_is_poisoned(a, 40));
    CHECK(__asan_address_is_poisoned(a + 40)); // past the size asked for, in the cell's slack
    CHECK(__asan_address_is_poisoned(a - 1));  // the cell's header
    CHECK(__asan_address_is_poisoned(b - 32)); // the next cell's header
    CHECK(__asan_address_is_poisoned(b + 32)); // the free cell after b
    OSFreeToHeap(heap, a);
    CHECK(__asan_address_is_poisoned(a)); // freed
    auto* c = static_cast<unsigned char*>(OSAllocFromHeap(heap, 7));
    CHECK_EQ(addr(c), addr(a)); // first fit takes a's cell again
    CHECK(!__asan_region_is_poisoned(c, 7));
    CHECK(__asan_address_is_poisoned(c + 7));
    OSDestroyHeap(heap);
    CHECK(!__asan_region_is_poisoned(a - 32, 1024)); // the game may use a destroyed heap's range as it likes
    one_heap();
    sl_dolphin_sdk_shutdown();
    CHECK(!__asan_region_is_poisoned(arena + 64, kArenaSize - 64)); // the shutdown takes the poison off
}

TEST_CASE("under AddressSanitizer each byte of a cell is marked, at the addresses of any build") {
    void* lo = OSInitAlloc(arena, arena_end(), 4);
    REQUIRE_EQ(addr(lo), addr(arena) + 64);
    CHECK_EQ(poisoned(arena, kArenaSize), 0u); // an arena with no heap has no marks
    int heap = OSCreateHeap(lo, arena_end());
    REQUIRE_EQ(heap, 0);
    // A new heap is one free cell, poisoned whole, its header too; the descriptors before it are not.
    CHECK_EQ(poisoned(arena, 64), 0u);
    CHECK_EQ(poisoned(arena + 64, kArenaSize - 64), kArenaSize - 64);
    unsigned char* next = arena + 64;
    for (std::uint32_t size : {0u, 1u, 7u, 8u, 9u, 31u, 32u, 33u, 40u, 63u, 64u, 65u, 100u, 1000u}) {
        auto* block = static_cast<unsigned char*>(OSAllocFromHeap(heap, size));
        REQUIRE(block != nullptr);
        const std::uint32_t cell = (size + 32u + 31u) & ~31u; // the cell a build without the sanitizer gives
        CHECK_EQ(addr(block), addr(next) + 32);
        CHECK_EQ(OSReferentSize(block), cell - 32u);
        CHECK_EQ(poisoned(block - 32, 32), 32u); // the header, the byte before the block too
        CHECK_EQ(poisoned(block, size), 0u);     // each byte asked for
        CHECK_EQ(poisoned(block + size, cell - 32u - size),
                 cell - 32u - size);                           // each byte after them, to the cell's end
        CHECK(__asan_address_is_poisoned(block + cell - 32u)); // the next cell's header
        next += cell;
    }
    // Everything after the last block is still the free cell.
    CHECK_EQ(poisoned(next, static_cast<std::size_t>(arena_end() - next)),
             static_cast<std::size_t>(arena_end() - next));

    // A freed block is poisoned whole, and a block that takes its cell again has the marks of its own size. The
    // heap's own functions read and write the headers under the poison without a report.
    auto* a = static_cast<unsigned char*>(OSAllocFromHeap(heap, 100));
    auto* b = static_cast<unsigned char*>(OSAllocFromHeap(heap, 100));
    auto* c = static_cast<unsigned char*>(OSAllocFromHeap(heap, 100));
    auto* d = static_cast<unsigned char*>(OSAllocFromHeap(heap, 100));
    REQUIRE(d != nullptr);
    CHECK_EQ(addr(a), addr(next) + 32);
    OSFreeToHeap(heap, b);
    CHECK_EQ(poisoned(b - 32, 160), 160u);
    CHECK_EQ(poisoned(a, 100), 0u);
    CHECK_EQ(poisoned(c, 100), 0u);
    CHECK_EQ(OSReferentSize(b), 128u); // a freed block's header is still read without a report
    auto* again = static_cast<unsigned char*>(OSAllocFromHeap(heap, 3));
    CHECK_EQ(addr(again), addr(b));
    CHECK_EQ(poisoned(again - 32, 32), 32u);
    CHECK_EQ(poisoned(again, 3), 0u);
    CHECK_EQ(poisoned(again + 3, 125), 125u);
    // Cells joined by frees in any order are one poisoned range, and one block over them is marked as any other.
    OSFreeToHeap(heap, c);
    OSFreeToHeap(heap, a);
    OSFreeToHeap(heap, again);
    CHECK_EQ(poisoned(a - 32, 480), 480u);
    CHECK_EQ(poisoned(d, 100), 0u);
    auto* wide = static_cast<unsigned char*>(OSAllocFromHeap(heap, 441));
    CHECK_EQ(addr(wide), addr(a));
    CHECK_EQ(OSReferentSize(wide), 448u); // the three cells, joined
    CHECK_EQ(poisoned(wide - 32, 32), 32u);
    CHECK_EQ(poisoned(wide, 441), 0u);
    CHECK_EQ(poisoned(wide + 441, 7), 7u);
    CHECK_EQ(poisoned(d - 32, 32), 32u);
    CHECK_EQ(poisoned(d, 100), 0u);
    sl_dolphin_sdk_shutdown();
    CHECK_EQ(poisoned(arena, kArenaSize), 0u);
}

TEST_CASE("under AddressSanitizer a destroyed heap loses its marks and the other heaps keep theirs") {
    void* lo = OSInitAlloc(arena, arena_end(), 2);
    REQUIRE(lo != nullptr);
    auto* base = static_cast<unsigned char*>(lo);
    int first = OSCreateHeap(base, base + 4096);
    int second = OSCreateHeap(base + 4096, base + 8192);
    REQUIRE_EQ(first, 0);
    REQUIRE_EQ(second, 1);
    auto* in_first = static_cast<unsigned char*>(OSAllocFromHeap(first, 50));
    auto* in_second = static_cast<unsigned char*>(OSAllocFromHeap(second, 50));
    REQUIRE(in_first != nullptr);
    REQUIRE(in_second != nullptr);
    CHECK_EQ(poisoned(base, 4096), 4096u - 50u);
    CHECK_EQ(poisoned(base + 4096, 4096), 4096u - 50u);
    CHECK_EQ(poisoned(base + 8192, 4096), 0u); // the arena after the heaps is the game's
    OSDestroyHeap(first);
    CHECK_EQ(poisoned(base, 4096), 0u);
    CHECK_EQ(poisoned(base + 4096, 4096), 4096u - 50u);
    // The range made a heap again is poisoned again, and a new arena starts without marks.
    REQUIRE_EQ(OSCreateHeap(base, base + 4096), first);
    CHECK_EQ(poisoned(base, 4096), 4096u);
    REQUIRE(OSInitAlloc(arena, arena_end(), 2) != nullptr);
    CHECK_EQ(poisoned(arena, kArenaSize), 0u);
    sl_dolphin_sdk_shutdown();
}
#endif
