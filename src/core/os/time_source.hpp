// SPDX-License-Identifier: GPL-3.0-or-later
// The time every core module reads as "now": the console time base, alarms, read completions and the clocks. Host time
// by default. Deterministic mode installs virtual time derived from the tick counter, so nothing the game can observe
// depends on wall time.
#pragma once

#include <sonar/base/time.h>

#include <atomic>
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

// Time that only waits move: deterministic mode, and tests. Readable from any thread.
class VirtualTime {
  public:
    explicit VirtualTime(uint64_t start_ns = 0) : ns_(start_ns) {}

    uint64_t now() const { return ns_.load(std::memory_order_acquire); }
    // Moves time forward to ns; never backward.
    void advance_to(uint64_t ns) {
        uint64_t seen = ns_.load(std::memory_order_relaxed);
        while (seen < ns && !ns_.compare_exchange_weak(seen, ns, std::memory_order_acq_rel)) {}
    }
    void set(uint64_t ns) { ns_.store(ns, std::memory_order_release); }
    TimeSource source() { return {read, this}; }
    static void jump(void* self, uint64_t ns) { static_cast<VirtualTime*>(self)->advance_to(ns); }

  private:
    static uint64_t read(void* self) { return static_cast<VirtualTime*>(self)->now(); }
    std::atomic<uint64_t> ns_;
};

// The process's deterministic time: the runtime moves it in deterministic mode, and os reads it there unless
// given another source.
VirtualTime& deterministic_time();

} // namespace sonar
