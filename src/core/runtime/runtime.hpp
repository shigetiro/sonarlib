// SPDX-License-Identifier: GPL-3.0-or-later
// The game-thread loop: sl_tick_wait and sl_retrace_wait over the tick clock and the retrace clock, on one clock that
// is either the host's or virtual time.
//
// The game's frame thread ends each tick with wait_tick(), which sleeps until the next tick is due, begins it and
// runs the tick boundary's work. Retraces fire at their wall deadlines while anyone waits: the frame thread
// inside wait_tick(), or another thread inside wait_retrace(), such as a pad manager's loop. A retrace that falls
// while every thread is busy fires at the next wait or tick boundary, so the count per tick never changes.
//
// The tick thread. The thread that last called wait_tick() (or start()) owns the ticks. When it waits for a
// retrace past the last one its tick holds, the wait begins the next tick as wait_tick() would, so a loop that
// waits only for retraces, such as a load screen's, keeps time moving. Any other thread waiting past the
// current tick's retraces waits for the tick thread to begin the next tick: retraces never run ahead of the
// ticks. One thread at a time drives ticks; a second wait_tick() meanwhile fails with SL_ERROR_BUSY.
//
// Virtual time (deterministic mode). With a virtual clock a wait moves time forward to its deadline at once, so ticks
// and retraces depend only on the waits made, never on the host. Only the thread driving ticks moves time; other
// threads wait for it. While the tick thread waits outside the runtime, the library's idle driver moves time one
// retrace at a time with idle_retrace(), as the tick thread's own retrace wait would, whenever its hooks say nothing
// else can run.
//
// Paced runs. A virtual clock paced by a host clock keeps a schedule: virtual time t falls at host time t + offset, the
// offset set at start. A wait that would move time to a deadline first sleeps, without the lock and holding no more of
// the CPU than before, until the host reaches the deadline's time, at most one retrace period per sleep, then goes
// round. Time still moves only to deadlines, so the run is the unpaced run's; only when it happens on the host changes.
// A jump more than one retrace period late moves the schedule to it, and resume sets it again, so the run never hurries
// through time it missed.
//
// Normal mode. While the tick thread waits outside the runtime, the same driver fires each retrace at its wall
// deadline with realtime_retrace(), beginning ticks as they fall due, whenever its hooks say the tick thread waits.
//
// Thread-safe: a mutex guards the clocks. Retrace callbacks run under it, like interrupts; the tick boundary's
// work and the blocking hooks run outside it. Never allocates.
#pragma once

#include "os/retrace_clock.hpp"
#include "os/time_source.hpp"
#include "runtime/tick_clock.hpp"

#include <sonar/sonar.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace sonar {

// The time the runtime reads and waits for.
struct Clock {
    TimeSource time;
    // Returns once time has reached deadline_ns.
    void (*sleep_until)(void* user, uint64_t deadline_ns) = host_sleep_until;
    void* sleep_user = nullptr;
    // True when sleep_until moves time itself, at once, instead of waiting for it.
    bool is_virtual = false;

    uint64_t now() const { return time.now(); }
    static void host_sleep_until(void*, uint64_t deadline_ns) { sl_time_sleep_until_ns(deadline_ns); }
};

// Virtual time as a runtime clock: waits jump it to their deadlines instead of sleeping.
inline Clock virtual_clock(VirtualTime& time) { return {time.source(), VirtualTime::jump, &time, true}; }

class Runtime {
  public:
    using Tick = TickClock::Tick;

    struct Hooks {
        // The tick boundary's work, on the thread that began the tick, outside the lock. The tick's first
        // retrace has fired and been delivered by then, and with a virtual clock the CPU is still held, so nothing
        // the hook delivers or reads races the game's threads. It must not stop the runtime.
        void (*tick)(void* user, const Tick& tick) = nullptr;
        // Input partitions, under the lock, so they interleave with retraces exactly: tick_locked runs when a
        // tick begins, after the previous tick's last retrace and before the tick's first; retrace runs on every
        // retrace, before the game's callbacks, with the retrace's wall deadline. Neither may block or call the
        // runtime.
        void (*tick_locked)(void* user, const Tick& tick) = nullptr;
        void (*retrace)(void* user, uint64_t retrace, uint64_t deadline_ns) = nullptr;
        // Around every block of a waiting thread, outside the lock: a game thread gives up the CPU token.
        // block_end runs only when block_begin returned true.
        bool (*block_begin)(void* user) = nullptr;
        void (*block_end)(void* user) = nullptr;
        // The fixed points of the thread driving ticks, outside the lock. With a virtual clock, hold_begin runs
        // before time jumps, to stop every other thread that could observe it; hold_end runs only when it returned
        // true. fixed_point delivers what the retraces and ticks fired since the last one raised: before the tick
        // hook, before hold_end, before the thread blocks, and before its wait returns.
        bool (*hold_begin)(void* user) = nullptr;
        void (*hold_end)(void* user) = nullptr;
        void (*fixed_point)(void* user) = nullptr;
        // An idle step's check, under the lock, inside the hold hold_begin took: true when nothing but the step
        // can move the game on. Null: always true.
        bool (*quiescent)(void* user) = nullptr;
        // A real-time step's check, under the lock, at the retrace's deadline: true while the tick thread still
        // waits outside the runtime. Null: always true.
        bool (*tick_waiting)(void* user) = nullptr;
        void* user = nullptr;
    };

    struct Desc {
        TickClock::Desc tick;        // a zero rate means the video rate
        sl_rate video_rate = {0, 0}; // zero: 60000/1001
        Clock clock;
        Hooks hooks;
        // With a virtual clock: wait for host before each move of time (Paced runs). Ignored with a host clock.
        bool paced = false;
        Clock host;
    };

    Runtime() = default;
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    ~Runtime() { stop(); }

    // Starts the clocks and begins tick 0, running the tick hook, on the calling thread, which becomes the tick
    // thread. Fails with SL_ERROR_ALREADY_INITIALIZED when running and SL_ERROR_INVALID_ARGUMENT for an invalid
    // rate. Any thread.
    sl_result start(const Desc& desc);
    // Wakes every wait, which returns SL_ERROR_NOT_INITIALIZED, and returns once none is left. Forgets the retrace
    // callbacks. Any thread, not from a retrace callback or the tick hook.
    void stop();
    bool running() const { return running_.load(std::memory_order_acquire); }
    // True while running on a virtual clock that no host clock paces: a headless run, as fast as the host goes. Any
    // thread.
    bool unpaced_virtual() const { return running() && clock_.is_virtual && !paced_; }
    // True on the thread that owns the ticks: the last to call start or wait_tick.
    bool is_tick_thread() const;

    // Waits until the next tick is due and begins it. With ticks already due after a stall it returns at once,
    // up to the catch-up limit per stall. The calling thread becomes the tick thread. Fails with SL_ERROR_BUSY
    // while another thread drives ticks, SL_ERROR_UNSUPPORTED from a retrace callback.
    sl_result wait_tick(Tick* out = nullptr);
    // What callback mode runs before anything due fires or begins: the platform's events up to now_ns.
    struct Pump {
        void (*fn)(void* user, uint64_t now_ns) = nullptr;
        void* user = nullptr;
    };
    // Callback mode's wait (sl_runtime_run): drives ticks as wait_tick() does, until a tick begins (*began is
    // true and *out is the tick) or time reaches until, whichever comes first; a tick due at until begins first.
    // Every pass calls pump, outside the lock, with the time it is about to fire retraces and begin ticks for, so
    // the events it reports are in their partitions. Fails as wait_tick() does.
    sl_result wait_event(uint64_t until, Pump pump, Tick* out, bool* began);
    // Waits for the next retrace and returns the retrace count after it. Any thread; SL_ERROR_UNSUPPORTED from a
    // retrace callback.
    sl_result wait_retrace(uint64_t* count = nullptr);

    // One step of the idle driver, with a virtual clock: what the tick thread's wait_retrace does when it drives,
    // from a thread that never becomes the tick thread. Holds the CPU first and moves time only when the quiescent
    // hook still holds inside the hold. SL_OK when it moved time; SL_ERROR_BUSY when a thread drives ticks or the
    // hook no longer holds, changing nothing; SL_ERROR_NOT_INITIALIZED when stopped; SL_ERROR_UNSUPPORTED with a
    // host clock or while paused. The tick thread's waits meanwhile wait for the step to end, then drive as before.
    sl_result idle_retrace();
    // One step of the driver with a host clock: sleeps, without the lock, until the next retrace's deadline, then
    // fires it and begins the ticks due as the tick thread's own retrace wait would, when no thread drives ticks
    // and the tick_waiting hook still holds. The tick hook runs inside a CPU hold (hold_begin), as the tick thread
    // runs it holding its token; retraces need none. SL_OK when it fired; SL_ERROR_BUSY when a thread drives ticks
    // or the hook no longer holds, changing nothing; SL_ERROR_NOT_INITIALIZED when stopped or stop is set;
    // SL_ERROR_UNSUPPORTED with a virtual clock or while paused. The tick thread's waits during the step wait for
    // it to end, then drive as before; during the sleep they drive as if there were no driver.
    sl_result realtime_retrace(const std::atomic<bool>& stop);
    // Blocks until the runtime is not paused and no thread drives ticks (true), or stop is set or the runtime
    // stops (false), so a driver given SL_ERROR_BUSY or SL_ERROR_UNSUPPORTED never spins.
    bool wait_steppable(const std::atomic<bool>& stop);
    // Wakes wait_steppable once its stop flag is set.
    void wake_steppable();
    // The thread that owns the ticks. Any thread.
    std::thread::id tick_thread_id() const;

    // From the next tick on. False for an invalid rate, when stopped, or from a retrace callback. Any thread.
    bool set_rate(sl_rate rate);
    // The rate of the next tick; zero when stopped. Any thread.
    sl_rate rate() const;
    sl_rate video_rate() const;
    // Nothing is due while paused; paused time is excluded from simulation time. No-ops when stopped or from a
    // retrace callback. Any thread.
    void pause();
    void resume();
    bool paused() const;

    // Callbacks run on every retrace, in registration order, under the runtime's lock, on whichever thread fires
    // the retrace. They may read the counters and the clock, and must not call anything else here. False when
    // stopped, full, for a null fn, or from a callback. Any thread.
    bool add_retrace_callback(RetraceClock::Callback fn, void* user);
    bool remove_retrace_callback(RetraceClock::Callback fn, void* user);

    // Lock-free. Any thread, retrace callbacks included; now() only while running, since start() replaces the
    // clock.
    uint64_t tick_count() const { return ticks_.load(std::memory_order_acquire); }
    uint64_t retrace_count() const { return retraces_.load(std::memory_order_acquire); }
    uint64_t now() const { return clock_.now(); }

    // The latest tick begun, and where a frame presented at present_ns sits between it and the one before
    // (TickClock::alpha). Any thread.
    Tick current_tick() const;
    double alpha(uint64_t present_ns) const;
    // When the next tick is due on the runtime's clock; UINT64_MAX while paused or stopped. Any thread.
    uint64_t next_tick_deadline() const;
    // When the next input partition begins on the runtime's clock, the earlier of the next tick's deadline and the
    // next retrace's; UINT64_MAX while paused or stopped, when none is due. For the window's pump. Any thread.
    uint64_t next_partition_deadline() const;
    // A frame presented at host_ns, on the runtime's clock, for alpha: host_ns with a host clock, host_ns less
    // the schedule's offset in a paced run, now() in an unpaced one, and host_ns when stopped. Any thread.
    uint64_t frame_time(uint64_t host_ns) const;
    // A present at present_ns shown `delay` of a tick late (TickClock::shown); alpha 1 and no tick while stopped. Any
    // thread.
    TickClock::Shown shown(uint64_t present_ns, double delay) const;
    // How far into the current tick host_ns is, on the runtime's clock (frame_time, alpha): false, with nothing set,
    // while stopped, paused, before the first tick or in a retrace callback. For the presentation delay, at each
    // frame's submit. Any thread.
    bool tick_fraction(uint64_t host_ns, double* out) const;

  private:
    using Lock = std::unique_lock<std::mutex>;

    // Waits until done(now) holds, firing retraces and, when drive is set, beginning ticks and waking by until.
    // The lock is held on entry and on return.
    template <class Done>
    sl_result wait(Lock& lock, bool drive, uint64_t until, Done done);
    // Begins the next tick if one is due at now, then ends the fixed point with the tick hook. True when one began.
    bool begin_tick(Lock& lock, uint64_t now);
    // Fires the retraces due at now and wakes the waiters when any fired.
    void poll(uint64_t now);
    // Sleeps until deadline or, for UINT64_MAX or a virtual clock, until the state changes. A thread driving
    // ticks on a virtual clock jumps time instead, at a fixed point.
    void block(Lock& lock, uint64_t deadline);
    // Waits until no thread is inside a wait or the tick hook, giving the CPU token up meanwhile.
    void wait_idle(Lock& lock);
    // Waits until no idle step runs, giving the CPU token up meanwhile, before a wait decides whether to drive.
    void wait_idle_step(Lock& lock);
    // Opens a fixed point on the driving thread: holds the CPU before virtual time moves.
    void begin_fixed_point(Lock& lock);
    // Ends the open fixed point, if any: delivers what fired, runs the tick hook for tick when one is given, then
    // releases the CPU.
    void end_fixed_point(Lock& lock, const Tick* tick = nullptr);
    // Ends a fixed point opened with nothing moved since: releases the CPU, delivering nothing.
    void cancel_fixed_point(Lock& lock);
    // A paced run's sleep for deadline's host time, at most one retrace period, without the lock. True when it
    // slept, so the clocks may have changed; false when the time has come, or the run is unpaced.
    bool pace(Lock& lock, uint64_t deadline);
    void notify() {
        ++epoch_;
        changed_.notify_all();
    }
    static void count_retrace(void* self, uint64_t retrace);

    mutable std::mutex mutex_;
    std::condition_variable changed_; // epoch_ moved (a tick began, a retrace fired, resume, or stop), or a thread
                                      // stopped driving
    std::condition_variable idle_;    // a wait ended, for stop()
    TickClock tick_clock_;
    RetraceClock retrace_clock_;
    Clock clock_;
    Hooks hooks_;
    // A paced run: its host clock, and its schedule, virtual time t at host time t + offset_ (modulo 2^64).
    bool paced_ = false;
    Clock host_;
    uint64_t offset_ = 0;
    uint64_t period_ns_ = 0; // one retrace: the longest paced sleep, and how late a jump runs on schedule
    std::thread::id tick_thread_;
    uint64_t epoch_ = 0;
    uint32_t inside_ = 0;     // threads inside a wait or the tick hook
    bool driving_ = false;    // a thread is beginning ticks: inside wait_tick, a tick thread's wait_retrace, or a step
    bool idle_step_ = false;  // inside idle_retrace, or realtime_retrace's step
    bool hold_ticks_ = false; // a host clock's tick hooks run in a CPU hold: realtime_retrace's step
    // The driving thread's fixed point: none, opened (the CPU held, the deadline not yet reached), or reached
    // (time jumped, what fell due not yet delivered).
    enum class Fixed : uint8_t { none, opened, reached };
    Fixed fixed_ = Fixed::none;
    bool held_ = false;  // hold_begin returned true for the open fixed point
    bool fired_ = false; // retraces fired or a tick began since the last fixed point
    Pump pump_;          // the driving thread's, inside wait_event
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> ticks_{0};
    std::atomic<uint64_t> retraces_{0};
};

// Stops the library's runtime, for sl_shutdown.
void runtime_shutdown();
// A frame presented at host_ns, on the library's runtime's clock (Runtime::frame_time), for the window.
uint64_t runtime_frame_time(uint64_t host_ns);
// The library's runtime's next partition (Runtime::next_partition_deadline), for the window's pump.
uint64_t runtime_next_partition_deadline();
// True on the library's runtime's tick thread (Runtime::is_tick_thread).
bool runtime_is_tick_thread();
// True while the library's runtime runs headless (Runtime::unpaced_virtual), for sl_os_reset.
bool runtime_is_unpaced_virtual();
// The library's runtime's Runtime::shown and Runtime::tick_fraction, for the window's presentation delay.
TickClock::Shown runtime_shown(uint64_t present_ns, double delay);
bool runtime_tick_fraction(uint64_t host_ns, double* out);
// sl_init_desc.app_name as sl_init was given it, cut to 63 bytes, or "sonarlib" for none; "" before sl_init. Main
// thread, between sl_init and sl_shutdown.
const char* runtime_app_name();
// Whether a caller built against headers of version `header` may run on a library of version `library`, both
// SL_MAKE_VERSION numbers: the same major; before 1.0 the same minor, from 1.0 a minor no newer than the library's.
// The patch is ignored.
bool version_compatible(uint32_t header, uint32_t library);
// Whether id may be sl_init_desc.app_id, by the D-Bus and freedesktop rule: two or more dot-separated parts of ASCII
// letters, digits, '_' and '-', none empty or starting with a digit, 255 bytes at most.
bool app_id_valid(const char* id);

} // namespace sonar
