// The virtual retrace clock (time-and-interpolation.md, The retrace clock): the console's vertical retraces at
// its video rate, for game code that waits for retraces outside its frame loop and for retrace callbacks.
//
// Retraces are scheduled per tick. When the tick clock begins a tick, the runtime hands its TickSpan to
// begin_tick(), which schedules exactly the retraces whose simulation time falls inside the tick: those at or
// after its start and before the next tick's start. Retraces are phased from the start of the tick's rate
// segment, so for a tick rate that is the video rate divided by a whole number d (sl_rate_divide), every tick
// starts on a retrace and holds exactly d of them, however wall time behaved: three in Animal Crossing's 20 Hz
// gameplay, one in its menus. The identity behind it: sl_rate_time_ns(video / d, m) == sl_rate_time_ns(video,
// m * d), both being the floor of the same rational number of nanoseconds.
//
// Firing a scheduled retrace advances the retrace counter and runs the callbacks. The modes differ only in when a
// scheduled retrace fires:
//   real time    at its wall deadline: poll(now) with host time;
//   virtual      at its simulation time: poll(now) with virtual time (deterministic mode, decisions.md D29).
// Either way, begin_tick() first fires whatever the previous tick left pending, so the count per tick never
// depends on when anyone polled. Retraces never run ahead of the tick clock: while the game thread is late, no
// retrace beyond its current tick is scheduled.
//
// Not thread-safe. One owner drives it: the runtime, on the thread holding the CPU token (platform.md); a game
// thread blocked in sl_retrace_wait waits on the runtime, not on this object. Never allocates.
#pragma once

#include <sonar/base/rate.h>

#include <cstdint>

namespace sonar {

// One tick's place on the simulation and wall timelines, as the tick clock reports it.
struct TickSpan {
    uint64_t sim_ns = 0;            // the tick's scheduled start in simulation time
    uint64_t sim_end_ns = 0;        // the next tick's scheduled start in simulation time
    uint64_t wall_ns = 0;           // the tick's scheduled start in wall time: its input deadline
    uint64_t rate_epoch_sim_ns = 0; // simulation time at which the tick's rate took effect
};

class RetraceClock {
  public:
    enum class Mode : uint8_t { real_time, virtual_time };

    // Runs on every retrace, in registration order, with the retrace's index (0 for the first). count() already
    // includes it, as the console's retrace counter did by the time its callbacks ran. A callback must not add or
    // remove callbacks.
    using Callback = void (*)(void* user, uint64_t retrace);

    static constexpr uint32_t max_callbacks = 16;
    static constexpr sl_rate ntsc = {60000, 1001};
    static constexpr sl_rate pal = {50, 1};

    // video_rate must be valid; an invalid one asserts in debug builds and falls back to NTSC. Owner thread.
    explicit RetraceClock(sl_rate video_rate = ntsc, Mode mode = Mode::real_time) noexcept;

    // Forgets every retrace, scheduled or fired, and the count; keeps the rate, mode and callbacks. Owner thread.
    void reset() noexcept;

    // Owner thread. A mode change applies from the next poll().
    void set_mode(Mode mode) noexcept { mode_ = mode; }
    Mode mode() const noexcept { return mode_; }
    sl_rate video_rate() const noexcept { return rate_; }

    // Fires every retrace still pending from the previous tick, then schedules the retraces of the tick that just
    // began. Returns how many it scheduled. Owner thread.
    uint32_t begin_tick(const TickSpan& span) noexcept;

    // Fires scheduled retraces in order while the next one's time has come: its wall deadline (real-time mode) or
    // its simulation time (virtual mode) at or before `now`. Returns how many fired. Owner thread.
    uint32_t poll(uint64_t now) noexcept;

    // Fires the next scheduled retrace whatever the time, for the fixed points of deterministic mode. False when
    // none is pending. Owner thread.
    bool fire_next() noexcept;

    // Retraces fired so far: the console's retrace counter. Owner thread.
    uint64_t count() const noexcept { return fired_; }
    // Scheduled retraces not yet fired. Owner thread.
    uint64_t pending() const noexcept { return scheduled_end_ - fired_; }

    // The wall deadline of a retrace of the current tick, for per-retrace input partitioning: events at or before
    // it belong to that retrace. A retrace's offset from its tick's wall start equals its offset from the tick's
    // simulation start, so the first retrace of a tick shares the tick's deadline. UINT64_MAX for an index outside
    // the current tick's schedule. Owner thread.
    uint64_t deadline(uint64_t index) const noexcept;
    // The scheduled retrace's time in simulation time; UINT64_MAX outside the current tick's schedule. Owner
    // thread.
    uint64_t sim_time(uint64_t index) const noexcept;
    // deadline(count()): the next retrace's wall deadline, UINT64_MAX when none is scheduled. Owner thread.
    uint64_t next_deadline() const noexcept { return deadline(fired_); }

    // Adds a callback. False when fn is null or all max_callbacks slots are taken. Owner thread, not from inside
    // a callback.
    bool add_callback(Callback fn, void* user) noexcept;
    // Removes the callback registered with exactly this fn and user, keeping the others' order. False when there
    // is none. Owner thread, not from inside a callback.
    bool remove_callback(Callback fn, void* user) noexcept;
    uint32_t callback_count() const noexcept { return callback_count_; }

  private:
    struct Slot {
        Callback fn;
        void* user;
    };

    void fire_one() noexcept;
    bool scheduled(uint64_t index) const noexcept { return index >= tick_first_ && index < scheduled_end_; }

    sl_rate rate_;
    Mode mode_;
    uint64_t fired_ = 0;         // retraces fired: the index of the next one
    uint64_t scheduled_end_ = 0; // one past the last scheduled retrace
    uint64_t tick_first_ = 0;    // the current tick's first retrace (or backlog, in variable mode)
    uint64_t tick_sim_ns_ = 0;   // the current tick's start, in simulation and wall time
    uint64_t tick_wall_ns_ = 0;
    // The grid: retrace grid_first_ + i falls at simulation time grid_sim_ns_ + sl_rate_time_ns(rate_, i). It is
    // re-anchored at the start of each tick rate segment.
    uint64_t grid_first_ = 0;
    uint64_t grid_sim_ns_ = 0;
    bool anchored_ = false;
    Slot callbacks_[max_callbacks] = {};
    uint32_t callback_count_ = 0;
};

} // namespace sonar
