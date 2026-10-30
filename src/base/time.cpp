#include <sonar/base/time.h>

#include <chrono>

extern "C" {

uint64_t sl_time_now_ns(void) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

} // extern "C"
