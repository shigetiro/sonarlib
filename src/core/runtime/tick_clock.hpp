// SPDX-License-Identifier: GPL-3.0-or-later
// The tick clock: when each simulation tick is due, and where a presented frame sits between the two latest ticks.
//
// A pure state machine. It never sleeps and never reads a clock: every call that depends on time takes `now` from
// the caller. The runtime reads its time source once per loop iteration and hands the same instant to this clock,
// the retrace clock, input partitioning and the presenter, so they agree on one "now"; deterministic mode can feed
// the retrace clock virtual time while this clock paces on host time; and tests drive it with ManualTime.
//
// Two timelines:
//   simulation time  tick k starts at S(k). Excludes paused time and time dropped by the catch-up limit, so it
//                    depends only on the ticks run and the rates they ran at, never on wall time (fixed mode).
//   wall time        tick k is scheduled to start at W(k), on the time source's clock. W(k) is the tick's
//                    deadline: input events at or before it belong to tick k.
//
// Fixed mode schedules on exact integers: a rate segment starts at tick `first` with simulation time E and wall
// time F, and S(k) = E + sl_rate_time_ns(rate, k - first), W(k) = F + sl_rate_time_ns(rate, k - first + skip).
// Nothing is accumulated, so no error builds up. A rate change starts a new segment at the next tick, at that
// tick's exact old-rate times. A pause moves F later by the paused time. The catch-up limit drops whole ticks by
// raising `skip`, so wall deadlines stay on the same exact grid.
//
// Retrace-locked rates need no mode of their own: a tick rate of video_rate / d (sl_rate_divide) schedules tick m
// of a segment exactly where retrace m * d of the same segment falls, so the retrace clock (os/retrace_clock.hpp)
// puts exactly d retraces in every tick and the first on the tick's deadline.
//
// Variable mode paces ticks on the same wall grid at the rate (at most one due, no catch-up), and advances
// simulation time by the real time elapsed between tick starts, clamped to max_elapsed_ns.
//
// Not thread-safe. Its owner thread drives it: the game thread in game-thread mode, the main thread in callback
// mode. The runtime publishes to the presenter what it needs (the latest two ticks' times) at frame submission.
// Never allocates.
#pragma once

#include "os/retrace_clock.hpp"

#include <sonar/rate.h>

#include <cstdint>

namespace sonar {

class TickClock {
  public:
    enum class Mode : uint8_t { fixed, variable };

    static constexpr sl_rate default_rate = {60000, 1001};
    static constexpr uint32_t default_catch_up_limit = 4;

    // Zeroed fields mean the documented defaults.
    struct Desc {
        sl_rate rate = {0, 0};       // ticks per second; zero: 60000/1001 (NTSC)
        Mode mode = Mode::fixed;     //
        uint32_t catch_up_limit = 0; // most ticks due back to back after a stall; zero: 4. Fixed mode only.
        uint64_t max_elapsed_ns = 0; // variable mode's clamp; zero: catch_up_limit periods at the current rate
    };

    // One tick, as begin_tick() reports it.
    struct Tick {
        uint64_t index = 0;             // k, counting from 0
        uint64_t sim_ns = 0;            // S(k)
        uint64_t sim_end_ns = 0;        // S(k + 1); variable mode: S(k) plus one period, the nominal end
        uint64_t wall_ns = 0;           // W(k), moved later by any pause that started after it
        uint64_t elapsed_ns = 0;        // S(k) - S(k - 1): what a variable-rate game steps by; 0 for tick 0
        uint64_t rate_epoch_sim_ns = 0; // simulation time at which this tick's rate took effect
        sl_rate rate = {0, 0};          // the rate this tick runs at
        uint32_t dropped = 0;           // ticks dropped just before this one by the catch-up limit
    };

    // Tick 0 is due at start_ns. Owner thread (it becomes the owner).
    explicit TickClock(const Desc& desc, uint64_t start_ns = 0) noexcept;
    // The defaults, tick 0 due at time 0.
    TickClock() noexcept : TickClock(Desc{}, 0) {}

    // Starts over: no tick run, counters cleared, tick 0 due at start_ns. Keeps the rate, mode and limits.
    // Owner thread.
    void reset(uint64_t start_ns) noexcept;

    // Sets the rate from the next tick on: the tick in progress keeps its end, and the next tick starts the new
    // rate at that end's exact time; the rate it runs at already changes nothing. Returns false, changing nothing,
    // for an invalid rate. Owner thread.
    bool set_rate(sl_rate rate) noexcept;
    // The rate of the next tick. Owner thread.
    sl_rate rate() const noexcept { return seg_.rate; }
    Mode mode() const noexcept { return mode_; }

    // Zero means the default. Take effect at the next due() or begin_tick(). Owner thread.
    void set_catch_up_limit(uint32_t ticks) noexcept { catch_up_limit_ = ticks ? ticks : default_catch_up_limit; }
    uint32_t catch_up_limit() const noexcept { return catch_up_limit_; }
    void set_max_elapsed_ns(uint64_t ns) noexcept { max_elapsed_ns_ = ns; }
    // The clamp in effect: the set value, or catch_up_limit periods at the current rate. Owner thread.
    uint64_t max_elapsed_ns() const noexcept;

    // Ticks due at `now` that have not begun, at most the catch-up limit (one in variable mode); 0 while paused.
    // Owner thread.
    uint32_t due(uint64_t now) const noexcept;

    // Begins the next tick if one is due at `now` and fills `out`; false otherwise. In fixed mode, when more ticks
    // are due than the catch-up limit allows, first drops the excess: the next tick moves forward on the wall
    // grid so that exactly catch_up_limit ticks are due, and its simulation time does not change. Owner thread.
    bool begin_tick(uint64_t now, Tick* out = nullptr) noexcept;

    // W of the next tick to begin: its deadline. Before a drop, it may be in the past. UINT64_MAX while paused.
    // Owner thread.
    uint64_t next_deadline() const noexcept { return paused_ ? UINT64_MAX : next_wall(); }

    // Where a frame presented at wall time present_ns sits between the previous tick's frame and the current
    // one's: alpha = (present_ns - W(k)) / (W(k + 1) - W(k)) for the current tick k, clamped to [0, 1]. Exactly 0
    // at the current tick's scheduled start (the image is the previous frame) and exactly 1 at its end, the next
    // tick's deadline (the image is the current frame, bit-identical to rendering it without interpolation). It
    // never extrapolates past 1, rises monotonically with present_ns within a tick, and holds still while
    // paused. 1 before the first tick. Owner thread.
    double alpha(uint64_t present_ns) const noexcept;
    // A present shown `delay` of a tick late (0 to 1, sonar.video.present_delay): the tick whose frame is the newer of
    // the pair it falls between, by its simulation time, and its alpha between that frame and the one before.
    struct Shown {
        double alpha = 1.0;
        uint64_t sim_ns = UINT64_MAX; // none before the first tick
    };
    // alpha(present_ns) less delay, in the current tick, while that stays at or above 0; below 0 it is in the
    // previous tick, one tick on: 1 + alpha(present_ns) - delay. With delay 0 it is alpha(present_ns), in the current
    // tick. Before the first tick, 1 and no tick; in the first, never below 0. Owner thread.
    Shown shown(uint64_t present_ns, double delay) const noexcept;

    // Excludes time from now until resume() from simulation time: nothing is due while paused. Pausing twice is
    // one pause. Owner thread.
    void pause(uint64_t now) noexcept;
    void resume(uint64_t now) noexcept;
    bool paused() const noexcept { return paused_; }

    // The latest tick begun (current) and the one before it. Each is valid once that many ticks have begun.
    // Owner thread.
    const Tick& current() const noexcept { return cur_; }
    const Tick& previous() const noexcept { return prev_; }
    // Ticks begun: the simulation tick counter. Owner thread.
    uint64_t tick_count() const noexcept { return next_; }
    // S of the current tick, excluding paused and dropped time; 0 before the first. Owner thread.
    uint64_t sim_time_ns() const noexcept { return cur_.sim_ns; }

    // Statistics since construction or reset(). Owner thread.
    uint64_t dropped_ticks() const noexcept { return dropped_ticks_; }
    // Wall time removed from the schedule: dropped ticks, and variable mode's clamped excess.
    uint64_t dropped_ns() const noexcept { return dropped_ns_; }
    uint64_t paused_ns() const noexcept { return paused_ns_; }

  private:
    // A run of ticks at one rate. Fixed mode: S(k) = sim_epoch + T(k - first), W(k) = wall_epoch + T(k - first +
    // skip), T being sl_rate_time_ns at the segment's rate.
    struct Segment {
        sl_rate rate;
        uint64_t first;
        uint64_t sim_epoch;
        uint64_t wall_epoch;
        uint64_t skip;
    };

    uint64_t slot(uint64_t k) const noexcept { return k - seg_.first + seg_.skip; }
    uint64_t wall_of_slot(uint64_t s) const noexcept { return seg_.wall_epoch + sl_rate_time_ns(seg_.rate, s); }
    uint64_t next_wall() const noexcept { return wall_of_slot(slot(next_)); }
    uint64_t sim_of(uint64_t k) const noexcept { return seg_.sim_epoch + sl_rate_time_ns(seg_.rate, k - seg_.first); }
    uint64_t due_unlimited(uint64_t now) const noexcept;

    Mode mode_;
    uint32_t catch_up_limit_;
    uint64_t max_elapsed_ns_;
    Segment seg_ = {};
    uint64_t next_ = 0; // ticks begun: the index of the next
    Tick cur_ = {};
    Tick prev_ = {};
    bool paused_ = false;
    uint64_t pause_start_ns_ = 0;
    uint64_t last_start_ns_ = 0; // variable mode: the `now` the current tick began at, moved by pauses
    uint64_t dropped_ticks_ = 0;
    uint64_t dropped_ns_ = 0;
    uint64_t paused_ns_ = 0;
};

// The retrace clock's view of a tick. Any thread.
inline TickSpan retrace_span(const TickClock::Tick& tick) noexcept {
    return {tick.sim_ns, tick.sim_end_ns, tick.wall_ns, tick.rate_epoch_sim_ns};
}

} // namespace sonar
