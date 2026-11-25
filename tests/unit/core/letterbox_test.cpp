// SPDX-License-Identifier: GPL-3.0-or-later
// Where the main target lands in a window: scaled to fit, aspect kept, centered, rounded to whole pixels.
#include "runtime/swapchain_target.hpp"

#include "sl_test.hpp"

using sonar::letterbox;

namespace {

bool same(sonar::Letterbox a, sonar::Letterbox b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

} // namespace

TEST_CASE("letterbox: equal aspects fill the window") {
    CHECK(same(letterbox(640, 480, 640, 480), {0, 0, 640, 480}));
    CHECK(same(letterbox(640, 480, 1280, 960), {0, 0, 1280, 960}));
    CHECK(same(letterbox(640, 480, 320, 240), {0, 0, 320, 240}));
}

TEST_CASE("letterbox: a wider window gets bars left and right, a taller one above and below") {
    CHECK(same(letterbox(640, 480, 1920, 1080), {240, 0, 1440, 1080}));
    CHECK(same(letterbox(640, 480, 640, 960), {0, 240, 640, 480}));
    CHECK(same(letterbox(1920, 1080, 640, 480), {0, 60, 640, 360}));
    // An odd remainder leaves the extra pixel on the right or bottom.
    CHECK(same(letterbox(100, 100, 101, 100), {0, 0, 100, 100}));
    CHECK(same(letterbox(100, 100, 100, 103), {0, 1, 100, 100}));
}

TEST_CASE("letterbox: rounding, extremes and empty sizes") {
    // 640 x 480 into 1000 wide: 750 high exactly; into 1001: 750.75, rounded to 751.
    CHECK(same(letterbox(640, 480, 1000, 2000), {0, 625, 1000, 750}));
    CHECK(same(letterbox(640, 480, 1001, 2000), {0, 624, 1001, 751}));
    // Never thinner than a pixel.
    CHECK(same(letterbox(10000, 1, 100, 100), {0, 49, 100, 1}));
    CHECK(same(letterbox(1, 10000, 100, 100), {49, 0, 1, 100}));
    // Large sizes stay exact in 64 bits.
    CHECK(same(letterbox(16384, 16384, 4294967295u, 16384), {2147475455u, 0, 16384, 16384}));
    CHECK(same(letterbox(0, 480, 640, 480), {0, 0, 0, 0}));
    CHECK(same(letterbox(640, 480, 640, 0), {0, 0, 0, 0}));
}
