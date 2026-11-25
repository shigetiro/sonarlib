// SPDX-License-Identifier: GPL-3.0-or-later
#include "os/time_source.hpp"

#include "sl_test.hpp"

TEST_CASE("host time never goes backward") {
    const sonar::TimeSource host;
    uint64_t last = host.now();
    for (int i = 0; i < 1000; ++i) {
        const uint64_t now = host.now();
        CHECK(now >= last);
        last = now;
    }
}

TEST_CASE("manual time moves only when told to") {
    sonar::ManualTime time(100);
    const sonar::TimeSource source = time.source();
    CHECK_EQ(source.now(), uint64_t{100});
    time.advance(16'683'333);
    CHECK_EQ(source.now(), uint64_t{16'683'433});
    time.set(5);
    CHECK_EQ(source.now(), uint64_t{5});
}
