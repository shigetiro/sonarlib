// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/time.h>

#include "sl_test.hpp"

#if defined(__linux__)
#include <sys/prctl.h>

#include <thread>
#endif

TEST_CASE("sleep_until returns at once for a deadline already past") {
    const uint64_t start = sl_time_now_ns();
    sl_time_sleep_until_ns(0);
    sl_time_sleep_until_ns(start);
    sl_time_sleep_until_ns(start - 1);
    // Three calls that should not wait at all; a second allows for a loaded machine.
    CHECK(sl_time_now_ns() - start < 1'000'000'000u);
}

TEST_CASE("sleep_until never wakes before its deadline") {
    // Lengths below a spin's margin, around it and well past it, where the system spins the last stretch; on Linux
    // every one sleeps to the deadline.
    const uint64_t lengths[] = {1'000, 50'000, 300'000, 2'000'000, 5'000'000};
    for (const uint64_t length : lengths) {
        for (int trial = 0; trial < 3; ++trial) {
            const uint64_t deadline = sl_time_now_ns() + length;
            sl_time_sleep_until_ns(deadline);
            CHECK(sl_time_now_ns() >= deadline);
        }
    }
}

TEST_CASE("sleep returns, at once for 0") {
    // Lenient, as above: a sleep may end early or late, so only that it returns, within a second.
    const uint64_t start = sl_time_now_ns();
    sl_time_sleep_ns(0);
    sl_time_sleep_ns(1'000'000);
    CHECK(sl_time_now_ns() - start < 1'000'000'000u);
}

TEST_CASE("sleep_until wakes soon after its deadline") {
    // Lenient so a loaded machine or a sanitizer build cannot fail it: the best of several 2 ms waits must end
    // within 2 ms of the deadline, and none may take more than a second longer. On an idle machine the lateness is
    // a few microseconds.
    uint64_t best = UINT64_MAX;
    for (int trial = 0; trial < 8; ++trial) {
        const uint64_t deadline = sl_time_now_ns() + 2'000'000;
        sl_time_sleep_until_ns(deadline);
        const uint64_t late = sl_time_now_ns() - deadline;
        CHECK(late < 1'000'000'000u);
        if (late < best)
            best = late;
    }
    CHECK(best < 2'000'000u);
}

#if defined(__linux__)
TEST_CASE("sleep_until sets its thread's timer slack to 1 ns, on Linux") {
    // A thread of its own, given a slack of 50 us first: a new thread takes its creator's, which an earlier wait may
    // have set. A plain sleep leaves the slack alone; a wait sets it, so the wake is not held back to batch it.
    long before = -1, after_sleep = -1, after_wait = -1;
    std::thread([&] {
        prctl(PR_SET_TIMERSLACK, 50'000ul, 0ul, 0ul, 0ul);
        before = prctl(PR_GET_TIMERSLACK, 0ul, 0ul, 0ul, 0ul);
        sl_time_sleep_ns(1'000);
        after_sleep = prctl(PR_GET_TIMERSLACK, 0ul, 0ul, 0ul, 0ul);
        sl_time_sleep_until_ns(sl_time_now_ns() + 100'000);
        after_wait = prctl(PR_GET_TIMERSLACK, 0ul, 0ul, 0ul, 0ul);
    }).join();
    CHECK(before == 50'000);
    CHECK(after_sleep == 50'000);
    CHECK(after_wait == 1);
}
#endif
