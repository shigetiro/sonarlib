// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/buffer_ranges.hpp"

#include "sl_test.hpp"

using sonar::render::BufferRanges;

namespace {

// In 1,000 bytes, ranges of 80 and 120 at multiples of 40 and one of 12 at a multiple of 4: at 0, 80 and 200.
void allocate_three(BufferRanges& ranges) {
    REQUIRE_EQ(ranges.allocate(80, 40, 0), 0u);
    REQUIRE_EQ(ranges.allocate(120, 40, 0), 80u);
    REQUIRE_EQ(ranges.allocate(12, 4, 0), 200u);
}

} // namespace

TEST_CASE("buffer ranges: first fit at aligned offsets") {
    BufferRanges ranges(1000);
    CHECK_EQ(ranges.capacity(), 1000u);
    allocate_three(ranges);
    // 788 bytes are left, from 212.
    CHECK_EQ(ranges.allocate(800, 4, 0), BufferRanges::none);
    CHECK_EQ(ranges.used(), 212u);
}

TEST_CASE("buffer ranges: a range given back is free only once its present completed") {
    BufferRanges ranges(1000);
    allocate_three(ranges);
    ranges.release(80, 120, 5);
    CHECK_EQ(ranges.used(), 92u);
    CHECK_EQ(ranges.allocate(120, 40, 4), 240u);
    CHECK_EQ(ranges.allocate(120, 40, 5), 80u);
    CHECK_EQ(ranges.used(), 332u);
}

TEST_CASE("buffer ranges: neighbors join") {
    BufferRanges ranges(1000);
    allocate_three(ranges);
    ranges.release(0, 80, 1);
    ranges.release(80, 120, 1);
    CHECK_EQ(ranges.allocate(200, 40, 1), 0u);
}

TEST_CASE("buffer ranges: an aligned range leaves the bytes before it free") {
    BufferRanges ranges(100);
    CHECK_EQ(ranges.allocate(4, 4, 0), 0u);
    CHECK_EQ(ranges.allocate(40, 40, 0), 40u);
    CHECK_EQ(ranges.allocate(32, 4, 0), 4u);
    // 4 bytes are left at 36 and 20 at 80.
    CHECK_EQ(ranges.allocate(24, 4, 0), BufferRanges::none);
    CHECK_EQ(ranges.allocate(20, 4, 0), 80u);
}

TEST_CASE("buffer ranges: all given back") {
    BufferRanges ranges(1000);
    allocate_three(ranges);
    CHECK_EQ(ranges.allocate(300, 100, 0), 300u);
    ranges.release(200, 12, 2);
    ranges.release(0, 80, 1);
    ranges.release(300, 300, 3);
    ranges.release(80, 120, 2);
    CHECK_EQ(ranges.used(), 0u);
    CHECK_EQ(ranges.allocate(1000, 4, 2), BufferRanges::none);
    CHECK_EQ(ranges.allocate(1000, 4, 3), 0u);
    CHECK_EQ(ranges.used(), 1000u);
}
