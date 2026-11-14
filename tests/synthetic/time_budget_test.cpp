// The time module's budget (validation.md, Performance budgets): a wait's CPU. A thousand waits through
// sl_time_sleep_until_ns on a schedule of 1 ms, as the frame limiter waits at 1000 fps, each deadline a period after
// the last: the thread's CPU time over them, a wait's mean, and how late they woke, at the median and the 99th
// percentile. Every build measures and prints them; only a build configured with SONAR_PERF_BUDGETS, the reference
// machine profile, fails when a wait's CPU is over its budget, and only on Linux, where M6 step 16d took the spin
// out (docs/steps/m6-16d.md). Other systems still spin the last stretch of every wait.
#include <sonar/base/time.h>

#include "sl_test.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <time.h>
#endif

#ifndef SL_TEST_ENFORCE_BUDGETS
#define SL_TEST_ENFORCE_BUDGETS 0
#endif

namespace {

constexpr uint64_t period_ns = 1'000'000;
constexpr size_t waits = 1000;
constexpr double budget_us = 20.0;

// The calling thread's CPU time, user and system.
uint64_t thread_cpu_ns() {
#if defined(SL_PLATFORM_WINDOWS)
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user))
        return 0;
    const auto ns = [](FILETIME t) {
        return ((static_cast<uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 100; // 100 ns units
    };
    return ns(kernel) + ns(user);
#else
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000u + static_cast<uint64_t>(ts.tv_nsec);
#endif
}

} // namespace

TEST_CASE("time budget: a wait's CPU at 1000 waits a second") {
    std::vector<uint64_t> late(waits);
    sl_time_sleep_until_ns(sl_time_now_ns() + period_ns); // the thread's first wait, which may set it up
    const uint64_t cpu_start = thread_cpu_ns();
    uint64_t deadline = sl_time_now_ns();
    for (uint64_t& l : late) {
        deadline += period_ns;
        sl_time_sleep_until_ns(deadline);
        l = sl_time_now_ns() - deadline;
    }
    const double cpu_us = static_cast<double>(thread_cpu_ns() - cpu_start) / 1e3 / static_cast<double>(waits);
    std::sort(late.begin(), late.end());
    const double late_median_us = static_cast<double>(late[waits / 2]) / 1e3;
    const double late_99_us = static_cast<double>(late[waits * 99 / 100]) / 1e3;
    std::printf("a wait of 1 ms: CPU %.1f us (budget %.0f, Linux), late %.1f us at the median and %.1f at the 99th "
                "percentile\n",
                cpu_us, budget_us, late_median_us, late_99_us);
    CHECK(cpu_us >= 0.0);
#if SL_TEST_ENFORCE_BUDGETS && defined(__linux__)
    CHECK(cpu_us <= budget_us);
#endif
}
