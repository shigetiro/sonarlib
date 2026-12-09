// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/time.h>
#include <sonar/base/config.h>

#include <chrono>
#if defined(SL_PLATFORM_CONSOLE)
#include <thread>
#if defined(SL_PLATFORM_DREAMCAST)
#include <kos/thread.h>
#endif
#endif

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
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif

#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#define SL_CPU_RELAX() _mm_pause()
#elif defined(SL_COMPILER_MSVC) && (defined(_M_ARM64) || defined(_M_ARM))
#include <intrin.h>
#define SL_CPU_RELAX() __yield()
#elif defined(__aarch64__) || defined(__arm__)
#define SL_CPU_RELAX() __asm__ __volatile__("yield")
#else
#define SL_CPU_RELAX() ((void)0)
#endif

namespace {

#if defined(SL_PLATFORM_WINDOWS)

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002 // Windows 10 1803 and later; older SDKs lack the name
#endif

// The spin covers a high-resolution timer's lateness, or Sleep's 15.6 ms default granularity when there is no such
// timer (Windows before 10 1803). Sleep is used without timeBeginPeriod, which would raise the timer frequency for
// the whole system.
constexpr uint64_t spin_ns_high_resolution = 500'000;
constexpr uint64_t spin_ns_sleep = 16'000'000;

// One timer per thread that waits, created on its first wait and closed when the thread exits.
struct WaitTimer {
    HANDLE handle = nullptr;
    bool tried = false;
    ~WaitTimer() {
        if (handle)
            CloseHandle(handle);
    }
};
thread_local WaitTimer wait_timer;

HANDLE high_resolution_timer() {
    if (!wait_timer.tried) {
        wait_timer.tried = true;
        wait_timer.handle =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    }
    return wait_timer.handle;
}

uint64_t spin_ns() { return high_resolution_timer() ? spin_ns_high_resolution : spin_ns_sleep; }

// Sleeps about ns, possibly less or more.
void os_sleep_ns(uint64_t ns) {
    if (HANDLE timer = high_resolution_timer()) {
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>(ns / 100); // negative: relative, in 100 ns units
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }
    const uint64_t ms = ns / 1'000'000;
    Sleep(ms > 0xffff'fffeu ? 0xffff'fffeu : static_cast<DWORD>(ms));
}

#else

#if !defined(SL_PLATFORM_CONSOLE)
timespec to_timespec(uint64_t ns) {
    timespec ts;
    ts.tv_sec = static_cast<time_t>(ns / 1'000'000'000u);
    ts.tv_nsec = static_cast<long>(ns % 1'000'000'000u);
    return ts;
}
#endif

// Covers nanosleep's lateness: timer slack (50 us by default on Linux) plus the scheduler's wake-up latency.
constexpr uint64_t spin_ns_posix = 200'000;

#if defined(__linux__)

// A wait sleeps to its deadline itself, on CLOCK_MONOTONIC, the clock sl_time_now_ns reads, with its thread's timer
// slack at 1 ns, set at the thread's first wait. The kernel holds a sleeper's wake back by the slack, 50 us by default,
// to batch wake-ups; at 1 ns the wake is late by the scheduler's latency alone, a few microseconds, so the wait does
// not spin. A thread whose slack cannot be set keeps the spin. The slack is the thread's from then on, for every timed
// wait it makes.
enum class Slack : uint8_t { untried, set, refused };
thread_local Slack slack = Slack::untried;

uint64_t spin_ns() {
    if (slack == Slack::untried)
        slack = prctl(PR_SET_TIMERSLACK, 1ul, 0ul, 0ul, 0ul) == 0 ? Slack::set : Slack::refused;
    return slack == Slack::set ? 0 : spin_ns_posix;
}

// Sleeps until target_ns or a signal.
void os_sleep_until_ns(uint64_t target_ns, uint64_t) {
    const timespec ts = to_timespec(target_ns);
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
}

#elif defined(SL_PLATFORM_CONSOLE)

// Single-core consoles must never busy-spin waiting on a timer deadline, as spinning starves the game and audio
// threads.
uint64_t spin_ns() { return 0; }

#else

uint64_t spin_ns() { return spin_ns_posix; }

#endif

// Sleeps about ns, possibly less (a signal) or more.
void os_sleep_ns(uint64_t ns) {
#if defined(SL_PLATFORM_DREAMCAST)
    const uint64_t ms = ns / 1'000'000u;
    if (ms > 0)
        thd_sleep(static_cast<int>(ms > 0x7fffffffu ? 0x7fffffffu : ms));
    else
        thd_pass();
#elif defined(SL_PLATFORM_CONSOLE)
    std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
#else
    const timespec ts = to_timespec(ns);
    nanosleep(&ts, nullptr);
#endif
}

#endif

#if !defined(__linux__)
// Sleeps until about target_ns on sl_time_now_ns's clock, now_ns being its time before the call: a relative sleep.
void os_sleep_until_ns(uint64_t target_ns, uint64_t now_ns) { os_sleep_ns(target_ns - now_ns); }
#endif

} // namespace

extern "C" {

uint64_t sl_time_now_ns(void) {
#if defined(__linux__)
    // What steady_clock reads with libstdc++ and libc++ on Linux, read directly so a wait's deadline is on the clock
    // it sleeps on.
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000u + static_cast<uint64_t>(ts.tv_nsec);
#else
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
#endif
}

void sl_time_sleep_until_ns(uint64_t deadline_ns) {
    uint64_t now = sl_time_now_ns();
    if (now >= deadline_ns)
        return;
    // Sleeps to the spin's start, measured against sl_time_now_ns, so the deadline is on the same clock whatever the
    // OS sleeps on. A sleep that ends early (a signal) or late just goes round again or straight to the spin. With no
    // spin (Linux) the sleep's target is the deadline itself.
    const uint64_t spin = spin_ns();
    while (deadline_ns - now > spin) {
        os_sleep_until_ns(deadline_ns - spin, now);
        now = sl_time_now_ns();
        if (now >= deadline_ns)
            return;
    }
    while (sl_time_now_ns() < deadline_ns)
        SL_CPU_RELAX();
}

void sl_time_sleep_ns(uint64_t ns) {
    if (ns)
        os_sleep_ns(ns);
}

} // extern "C"
