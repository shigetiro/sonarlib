// SPDX-License-Identifier: GPL-3.0-or-later
// CodeWarrior's runtime helpers (sonar/legacy/runtime.h), called as a game's units call them: by their own names, with
// constructors and destructors passed as void * and called with CodeWarrior's second argument.
#include <sonar/legacy/runtime.h>

#include "sl_test.hpp"

#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>

extern "C" int sl_test_legacy_runtime_c(void);

namespace {

// What each structor saw: the element's index and the argument, in call order.
struct call {
    int index;
    int argument;
};
call calls[32];
int call_count = 0;
int throw_at = -1;

struct element {
    int index;
    char pad[12];
};

// The index an element at `object` stands for, counted from the array set by the test.
element* base = nullptr;

int index_of(void* object) { return static_cast<int>(static_cast<element*>(object) - base); }

void ctor(void* object, int argument) {
    const int index = index_of(object);
    if (index == throw_at) {
        throw std::runtime_error("constructor");
    }
    static_cast<element*>(object)->index = index;
    calls[call_count++] = {index, argument};
}

void dtor(void* object, int argument) { calls[call_count++] = {-1 - static_cast<element*>(object)->index, argument}; }

void* as_pointer(void (*function)(void*, int)) {
    void* pointer;
    std::memcpy(&pointer, &function, sizeof pointer);
    return pointer;
}

void reset(element* array) {
    base = array;
    call_count = 0;
    throw_at = -1;
}

// The global operator delete[] counts what it frees, so the test sees __destroy_new_array's free.
void* last_freed = nullptr;

} // namespace

void operator delete[](void* block) noexcept {
    last_freed = block;
    std::free(block);
}
void operator delete[](void* block, std::size_t) noexcept {
    last_freed = block;
    std::free(block);
}
void* operator new[](std::size_t size) {
    void* block = std::malloc(size);
    if (block == nullptr) {
        throw std::bad_alloc();
    }
    return block;
}

TEST_CASE("__construct_array and __destroy_arr run first to last, then last to first, with 1 and -1") {
    element array[3];
    reset(array);
    CHECK_EQ(__construct_array(array, as_pointer(ctor), as_pointer(dtor), sizeof(element), 3), array);
    __destroy_arr(array, as_pointer(dtor), sizeof(element), 3);
    __destroy_arr(array, nullptr, sizeof(element), 3);
    REQUIRE_EQ(call_count, 6);
    const call expected[] = {{0, 1}, {1, 1}, {2, 1}, {-3, -1}, {-2, -1}, {-1, -1}};
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ(calls[i].index, expected[i].index);
        CHECK_EQ(calls[i].argument, expected[i].argument);
    }
}

TEST_CASE("a constructor that throws leaves only the elements before it destroyed, last first") {
    element array[4];
    reset(array);
    throw_at = 2;
    bool thrown = false;
    try {
        __construct_array(array, as_pointer(ctor), as_pointer(dtor), sizeof(element), 4);
    } catch (const std::runtime_error&) { thrown = true; }
    CHECK(thrown);
    REQUIRE_EQ(call_count, 4);
    CHECK_EQ(calls[2].index, -2);
    CHECK_EQ(calls[3].index, -1);
}

TEST_CASE("a new-array keeps its size and count in a 16-byte header and frees it with operator delete[]") {
    void* block = ::operator new[](16 + 2 * sizeof(element));
    auto* array = static_cast<element*>(static_cast<void*>(static_cast<char*>(block) + 16));
    reset(array);
    CHECK_EQ(__construct_new_array(block, as_pointer(ctor), as_pointer(dtor), sizeof(element), 2), array);
    uint32_t header[2];
    std::memcpy(header, block, sizeof header);
    CHECK_EQ(header[0], sizeof(element));
    CHECK_EQ(header[1], 2u);
    CHECK_EQ(__construct_new_array(nullptr, as_pointer(ctor), nullptr, sizeof(element), 2), nullptr);
    __destroy_new_array(array, as_pointer(dtor));
    CHECK_EQ(last_freed, block);
    REQUIRE_EQ(call_count, 4);
    CHECK_EQ(calls[2].index, -2);
    CHECK_EQ(calls[3].index, -1);
    __destroy_new_array(nullptr, as_pointer(dtor));
    CHECK_EQ(call_count, 4);
}

TEST_CASE("a new-array with no constructor only writes its header") {
    void* block = ::operator new[](16 + 8);
    reset(nullptr);
    void* array = __construct_new_array(block, nullptr, nullptr, 4, 2);
    CHECK_EQ(array, static_cast<char*>(block) + 16);
    __destroy_new_array(array, nullptr);
    CHECK_EQ(last_freed, block);
    CHECK_EQ(call_count, 0);
}

TEST_CASE("the global chain runs once, last registered first, and never touches the link storage") {
    element objects[3];
    reset(objects);
    for (int i = 0; i < 3; ++i) {
        objects[i].index = i;
    }
    unsigned char links[3][12];
    std::memset(links, 0xa5, sizeof links);
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(__register_global_object(&objects[i], as_pointer(dtor), links[i]), &objects[i]);
    }
    sl_legacy_run_global_destructors();
    sl_legacy_run_global_destructors();
    REQUIRE_EQ(call_count, 3);
    CHECK_EQ(calls[0].index, -3);
    CHECK_EQ(calls[1].index, -2);
    CHECK_EQ(calls[2].index, -1);
    CHECK_EQ(calls[0].argument, -1);
    for (const auto& link : links) {
        for (const unsigned char byte : link) {
            CHECK_EQ(byte, 0xa5);
        }
    }
}

TEST_CASE("__cvt_fp2unsigned converts a double as the console did") {
    static_assert(std::is_same_v<decltype(&__cvt_fp2unsigned), uint32_t (*)(double)>);
    CHECK_EQ(__cvt_fp2unsigned(-1.0), 0u);
    CHECK_EQ(__cvt_fp2unsigned(-0.0), 0u);
    CHECK_EQ(__cvt_fp2unsigned(-1e-300), 0u);
    CHECK_EQ(__cvt_fp2unsigned(0.5), 0u);
    CHECK_EQ(__cvt_fp2unsigned(3.75), 3u);
    // Doubles no float holds, which a float would round up.
    CHECK_EQ(__cvt_fp2unsigned(3.999999999), 3u);
    CHECK_EQ(__cvt_fp2unsigned(16777217.0), 16777217u);
    CHECK_EQ(__cvt_fp2unsigned(2147483647.5), 2147483647u);
    CHECK_EQ(__cvt_fp2unsigned(2147483648.0), 2147483648u);
    CHECK_EQ(__cvt_fp2unsigned(2147483648.75), 2147483648u);
    CHECK_EQ(__cvt_fp2unsigned(3000000001.0), 3000000001u);
    CHECK_EQ(__cvt_fp2unsigned(4294967295.0), 0xFFFFFFFFu);
    CHECK_EQ(__cvt_fp2unsigned(4294967295.999), 0xFFFFFFFFu);
    CHECK_EQ(__cvt_fp2unsigned(4294967296.0), 0xFFFFFFFFu);
    CHECK_EQ(__cvt_fp2unsigned(1e300), 0xFFFFFFFFu);
    CHECK_EQ(__cvt_fp2unsigned(std::numeric_limits<double>::infinity()), 0xFFFFFFFFu);
    CHECK_EQ(__cvt_fp2unsigned(-std::numeric_limits<double>::infinity()), 0u);
    // A NaN compares unordered: not below 0, and not below 2^32.
    CHECK_EQ(__cvt_fp2unsigned(std::numeric_limits<double>::quiet_NaN()), 0xFFFFFFFFu);
    CHECK_EQ(__cvt_fp2unsigned(std::bit_cast<double>(0xfff8000000000001ull)), 0xFFFFFFFFu);
}

TEST_CASE("__copy copies forward a byte at a time, so an overlapping copy repeats its start") {
    char bytes[8] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
    CHECK_EQ(__copy(bytes + 2, bytes, 6), bytes + 2);
    CHECK(std::memcmp(bytes, "ababababab", 8) == 0);
    char to[4] = {'w', 'x', 'y', 'z'};
    CHECK_EQ(__copy(to, "abcd", 0), to);
    CHECK(std::memcmp(to, "wxyz", 4) == 0);
    CHECK_EQ(__copy(nullptr, "abcd", 4), nullptr);
    CHECK_EQ(__copy(to, "abcd", 4), to);
    CHECK(std::memcmp(to, "abcd", 4) == 0);
}

TEST_CASE("the helpers link and work from C, declared as a game's units declare them") {
    CHECK_EQ(sl_test_legacy_runtime_c(), 0);
}
