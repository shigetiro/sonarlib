// The time every core module reads as "now": the console time base, alarms, read completions and the clocks.
// Host time by default. Deterministic mode (decisions.md D29) installs virtual time derived from the tick
// counter, so nothing the game can observe depends on wall time.
#pragma once

#include <sonar/base/time.h>

#include <cstdint>

namespace sonar {

struct TimeSource {
    uint64_t (*now_ns)(void* user) = host_now;
    void* user = nullptr;

    // Any thread, provided the source's own function is safe to call from it (the host clock is).
    uint64_t now() const { return now_ns(user); }

    static uint64_t host_now(void*) { return sl_time_now_ns(); }
};

// Time that moves only when told to: deterministic mode and tests. Not thread-safe; the owner advances it
// between ticks.
class ManualTime {
  public:
    explicit ManualTime(uint64_t start_ns = 0) : ns_(start_ns) {}

    uint64_t now() const { return ns_; }
    void set(uint64_t ns) { ns_ = ns; }
    void advance(uint64_t ns) { ns_ += ns; }
    TimeSource source() { return {read, this}; }

  private:
    static uint64_t read(void* self) { return static_cast<ManualTime*>(self)->ns_; }
    uint64_t ns_;
};

} // namespace sonar
