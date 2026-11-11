#include <sonar/base/time.h>

#include <chrono>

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

// Covers nanosleep's lateness: timer slack (50 us by default on Linux) plus the scheduler's wake-up latency.
constexpr uint64_t spin_ns_posix = 200'000;

uint64_t spin_ns() { return spin_ns_posix; }

// Sleeps about ns, possibly less (a signal) or more.
void os_sleep_ns(uint64_t ns) {
    timespec ts;
    ts.tv_sec = static_cast<time_t>(ns / 1'000'000'000u);
    ts.tv_nsec = static_cast<long>(ns % 1'000'000'000u);
    nanosleep(&ts, nullptr);
}

#endif

} // namespace

extern "C" {

uint64_t sl_time_now_ns(void) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

void sl_time_sleep_until_ns(uint64_t deadline_ns) {
    uint64_t now = sl_time_now_ns();
    if (now >= deadline_ns)
        return;
    // Relative sleeps measured against sl_time_now_ns, so the deadline is on the same clock whatever the OS sleeps
    // on. A sleep that ends early (a signal) or late just goes round again or straight to the spin.
    const uint64_t spin = spin_ns();
    while (deadline_ns - now > spin) {
        os_sleep_ns(deadline_ns - now - spin);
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
