// The image's read-only and initialized data (mem.h, sl_mem_image_data): this test's own initialized and const
// arrays lie in a range, and its zero-initialized array, a function and a heap block in none; the ranges are in
// address order and do not overlap; a max below the count writes max. Where the host gives no ranges (not ELF), it
// checks only that the count is 0.
#include <sonar/mem.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstdlib>
#include <vector>

#if defined(__ELF__) && __has_include(<link.h>)
#define SL_TEST_ELF 1
#endif

namespace {

int initialized[64] = {1, 2, 3, 4, 5, 6, 7, 8};
const int constant[64] = {9, 10, 11, 12, 13, 14, 15, 16};
int zeroed[64];

int function(int x) { return x * 3 + initialized[x & 63] + zeroed[x & 63]; }

std::vector<sl_mem_range> ranges() {
    const uint32_t count = sl_mem_image_data(nullptr, 0);
    std::vector<sl_mem_range> out(count);
    if (count)
        CHECK_EQ(sl_mem_image_data(out.data(), count), count);
    return out;
}

// The range holding [p, p + size) whole, or -1 when none holds its first byte; -2 when one holds only part of it.
int holder(const std::vector<sl_mem_range>& in, const void* p, size_t size) {
    const auto b = reinterpret_cast<uintptr_t>(p);
    for (size_t i = 0; i < in.size(); ++i) {
        const auto rb = reinterpret_cast<uintptr_t>(in[i].begin), re = reinterpret_cast<uintptr_t>(in[i].end);
        if (b >= rb && b < re)
            return b + size <= re ? static_cast<int>(i) : -2;
    }
    return -1;
}

} // namespace

#if defined(SL_TEST_ELF)

TEST_CASE("an initialized array and a const one lie in the image's data, and zeroed data, code and the heap do not") {
    // Used, so neither array is dropped or folded into code.
    volatile int sink = function(3) + constant[5];
    (void)sink;
    const std::vector<sl_mem_range> in = ranges();
    REQUIRE(!in.empty());
    CHECK(holder(in, initialized, sizeof initialized) >= 0);
    CHECK(holder(in, constant, sizeof constant) >= 0);
    CHECK_EQ(holder(in, zeroed, sizeof zeroed), -1);
    CHECK_EQ(holder(in, reinterpret_cast<const void*>(&function), 1), -1);
    void* block = std::malloc(256);
    REQUIRE(block != nullptr);
    CHECK_EQ(holder(in, block, 256), -1);
    std::free(block);
}

TEST_CASE("the image's data ranges are in address order and do not overlap") {
    const std::vector<sl_mem_range> in = ranges();
    REQUIRE(!in.empty());
    for (size_t i = 0; i < in.size(); ++i) {
        CHECK(reinterpret_cast<uintptr_t>(in[i].begin) < reinterpret_cast<uintptr_t>(in[i].end));
        if (i > 0)
            CHECK(reinterpret_cast<uintptr_t>(in[i - 1].end) <= reinterpret_cast<uintptr_t>(in[i].begin));
    }
}

TEST_CASE("a max below the count writes max ranges and returns the count") {
    const std::vector<sl_mem_range> in = ranges();
    REQUIRE(in.size() >= 2);
    const uint32_t count = static_cast<uint32_t>(in.size());
    std::vector<sl_mem_range> out(count, sl_mem_range{nullptr, nullptr});
    CHECK_EQ(sl_mem_image_data(out.data(), 1), count);
    CHECK(out[0].begin == in[0].begin && out[0].end == in[0].end);
    for (uint32_t i = 1; i < count; ++i)
        CHECK(out[i].begin == nullptr && out[i].end == nullptr);
    CHECK_EQ(sl_mem_image_data(nullptr, 0), count);
}

#else

TEST_CASE("a host that is not ELF gives no ranges") {
    sl_mem_range out[4] = {};
    CHECK_EQ(sl_mem_image_data(out, 4), 0u);
    CHECK_EQ(sl_mem_image_data(nullptr, 0), 0u);
}

#endif
