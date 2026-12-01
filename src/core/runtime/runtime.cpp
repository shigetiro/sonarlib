// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/runtime.hpp"

#include "os/cpu.hpp"

#include <sonar/base/config.h>

#include <algorithm>

namespace sonar {
namespace {

// What the calling thread is running on the runtime's behalf, so a call that would deadlock fails instead.
enum class Inside : uint8_t { nothing, retrace_callback, tick_hook };

thread_local Inside t_inside = Inside::nothing;

class InsideScope {
  public:
    explicit InsideScope(Inside inside) : saved_(t_inside) { t_inside = inside; }
    ~InsideScope() { t_inside = saved_; }
    InsideScope(const InsideScope&) = delete;
    InsideScope& operator=(const InsideScope&) = delete;

  private:
    Inside saved_;
};

bool is_zero(sl_rate rate) { return rate.num == 0 && rate.den == 0; }

} // namespace

void Runtime::count_retrace(void* self, uint64_t retrace) {
    Runtime& runtime = *static_cast<Runtime*>(self);
    runtime.retraces_.store(retrace + 1, std::memory_order_release);
    runtime.fired_ = true;
    if (runtime.hooks_.retrace)
        runtime.hooks_.retrace(runtime.hooks_.user, retrace, runtime.retrace_clock_.deadline(retrace));
}

sl_result Runtime::start(const Desc& desc) {
    if (t_inside != Inside::nothing)
        return SL_ERROR_UNSUPPORTED;
    const sl_rate video = is_zero(desc.video_rate) ? RetraceClock::ntsc : desc.video_rate;
    TickClock::Desc tick = desc.tick;
    if (is_zero(tick.rate))
        tick.rate = video;
    if (!sl_rate_is_valid(video) || !sl_rate_is_valid(tick.rate) || !desc.clock.time.now_ns || !desc.clock.sleep_until)
        return SL_ERROR_INVALID_ARGUMENT;

    Lock lock(mutex_);
    if (running())
        return SL_ERROR_ALREADY_INITIALIZED;
    // Waits still leaving a stopped run would otherwise see this one.
    wait_idle(lock);
    clock_ = desc.clock;
    hooks_ = desc.hooks;
    const uint64_t now = clock_.now();
    paced_ = desc.paced && clock_.is_virtual;
    host_ = desc.host;
    offset_ = paced_ ? host_.now() - now : 0;
    period_ns_ = sl_rate_period_ns(video);
    tick_clock_ = TickClock(tick, now);
    retrace_clock_ = RetraceClock(video, RetraceClock::Mode::real_time);
    // First, so the counter includes each retrace by the time the game's callbacks run.
    (void)retrace_clock_.add_callback(count_retrace, this);
    ticks_.store(0, std::memory_order_release);
    retraces_.store(0, std::memory_order_release);
    fired_ = false;
    tick_thread_ = std::this_thread::get_id();
    os::set_tick_thread(tick_thread_);
    running_.store(true, std::memory_order_release);

    ++inside_;
    driving_ = true;
    (void)begin_tick(lock, now);
    driving_ = false;
    changed_.notify_all();
    const bool still_running = running();
    if (--inside_ == 0)
        idle_.notify_all();
    return still_running ? SL_OK : SL_ERROR_NOT_INITIALIZED;
}

void Runtime::stop() {
    SL_ASSERT(t_inside == Inside::nothing);
    if (t_inside != Inside::nothing)
        return;
    Lock lock(mutex_);
    if (running()) {
        running_.store(false, std::memory_order_release);
        os::set_tick_thread({});
        notify();
    }
    wait_idle(lock);
}

void Runtime::wait_idle_step(Lock& lock) {
    while (idle_step_ && running()) {
        // The step holds the CPU until the game's threads block, so this thread gives its token up meanwhile.
        const Hooks hooks = hooks_;
        lock.unlock();
        const bool released = hooks.block_begin && hooks.block_begin(hooks.user);
        lock.lock();
        changed_.wait(lock, [&] { return !idle_step_ || !running(); });
        if (released) {
            lock.unlock();
            hooks.block_end(hooks.user);
            lock.lock();
        }
    }
}

void Runtime::wait_idle(Lock& lock) {
    if (inside_ == 0)
        return;
    // A driving thread may be holding the CPU for a fixed point, waiting for this thread to give its token up.
    const Hooks hooks = hooks_;
    lock.unlock();
    const bool released = hooks.block_begin && hooks.block_begin(hooks.user);
    lock.lock();
    idle_.wait(lock, [&] { return inside_ == 0; });
    if (released) {
        lock.unlock();
        hooks.block_end(hooks.user);
        lock.lock();
    }
}

template <class Done>
sl_result Runtime::wait(Lock& lock, bool drive, uint64_t until, Done done) {
    sl_result result = SL_ERROR_NOT_INITIALIZED;
    while (running()) {
        const uint64_t now = clock_.now();
        if (drive && pump_.fn) {
            const Pump pump = pump_;
            lock.unlock();
            pump.fn(pump.user, now);
            lock.lock();
        }
        poll(now);
        if (done(now)) {
            result = SL_OK;
            break;
        }
        if (drive && begin_tick(lock, now))
            continue;
        uint64_t deadline = retrace_clock_.next_deadline();
        if (drive)
            deadline = std::min({deadline, tick_clock_.next_deadline(), until});
        if (drive && clock_.is_virtual && deadline != UINT64_MAX) {
            // Virtual time moves only inside a fixed point, one per deadline. Holding the CPU let other threads run
            // first, and they may have changed the clocks, so the deadline is computed again once held. A paced run
            // waits for the deadline's host time before the fixed point opens; one whose time is ahead again once
            // held ends with nothing moved, and the wait goes round.
            if (fixed_ == Fixed::reached)
                end_fixed_point(lock);
            else if (fixed_ == Fixed::none) {
                if (!pace(lock, deadline))
                    begin_fixed_point(lock);
            } else if (paced_ && static_cast<int64_t>(deadline + offset_ - host_.now()) > 0)
                cancel_fixed_point(lock);
            else {
                // More than a retrace late, the schedule moves to the jump, so the run slows instead of hurrying
                // through the time it missed, as a window's limiter does.
                if (paced_) {
                    const uint64_t host_now = host_.now();
                    if (static_cast<int64_t>(host_now - (deadline + offset_)) > static_cast<int64_t>(period_ns_))
                        offset_ = host_now - deadline;
                }
                clock_.sleep_until(clock_.sleep_user, deadline);
                fixed_ = Fixed::reached;
            }
            continue;
        }
        if (drive)
            end_fixed_point(lock);
        block(lock, deadline);
    }
    if (drive)
        end_fixed_point(lock);
    return result;
}

void Runtime::begin_fixed_point(Lock& lock) {
    const Hooks hooks = hooks_;
    fixed_ = Fixed::opened;
    if (!hooks.hold_begin)
        return;
    lock.unlock();
    const bool held = hooks.hold_begin(hooks.user);
    lock.lock();
    held_ = held;
}

void Runtime::cancel_fixed_point(Lock& lock) {
    const Hooks hooks = hooks_;
    const bool held = held_;
    fixed_ = Fixed::none;
    held_ = false;
    if (held) {
        lock.unlock();
        hooks.hold_end(hooks.user);
        lock.lock();
    }
}

bool Runtime::pace(Lock& lock, uint64_t deadline) {
    if (!paced_ || deadline == UINT64_MAX)
        return false;
    const Clock host = host_;
    const uint64_t now = host.now();
    const uint64_t due = deadline + offset_;
    if (static_cast<int64_t>(due - now) <= 0)
        return false;
    lock.unlock();
    host.sleep_until(host.sleep_user, due - now > period_ns_ ? now + period_ns_ : due);
    lock.lock();
    return true;
}

void Runtime::end_fixed_point(Lock& lock, const Tick* tick) {
    if (!fired_ && fixed_ == Fixed::none)
        return;
    const Hooks hooks = hooks_;
    bool held = held_;
    fixed_ = Fixed::none;
    fired_ = held_ = false;
    const bool run_tick = tick && hooks.tick;
    if (!hooks.fixed_point && !held && !run_tick)
        return;
    lock.unlock();
    // A wait that returned between the jump and the tick released its hold, so the tick holds again.
    if (run_tick && !held && (clock_.is_virtual || hold_ticks_) && hooks.hold_begin)
        held = hooks.hold_begin(hooks.user);
    if (hooks.fixed_point)
        hooks.fixed_point(hooks.user);
    if (run_tick) {
        InsideScope scope(Inside::tick_hook);
        hooks.tick(hooks.user, *tick);
    }
    if (held)
        hooks.hold_end(hooks.user);
    lock.lock();
}

bool Runtime::begin_tick(Lock& lock, uint64_t now) {
    Tick tick;
    {
        InsideScope scope(Inside::retrace_callback);
        if (!tick_clock_.begin_tick(now, &tick))
            return false;
        retrace_clock_.begin_tick(retrace_span(tick));
        if (hooks_.tick_locked)
            hooks_.tick_locked(hooks_.user, tick);
        retrace_clock_.poll(now);
    }
    ticks_.store(tick_clock_.tick_count(), std::memory_order_release);
    notify();
    fired_ = true;
    // Still held, so what the tick hook delivers and reads (read completions, a dump) lands at the same point of
    // the game's run every time.
    end_fixed_point(lock, &tick);
    return true;
}

void Runtime::poll(uint64_t now) {
    uint32_t fired;
    {
        InsideScope scope(Inside::retrace_callback);
        fired = retrace_clock_.poll(now);
    }
    if (fired)
        notify();
}

void Runtime::block(Lock& lock, uint64_t deadline) {
    const Hooks hooks = hooks_;
    const Clock clock = clock_;
    // Virtual time moves only when the driving thread jumps it, so every other thread waits for the change.
    const bool sleep = deadline != UINT64_MAX && !clock.is_virtual;
    const uint64_t seen = epoch_;
    lock.unlock();
    const bool released = hooks.block_begin && hooks.block_begin(hooks.user);
    if (sleep)
        clock.sleep_until(clock.sleep_user, deadline);
    lock.lock();
    if (!sleep)
        changed_.wait(lock, [&] { return epoch_ != seen; });
    if (released) {
        lock.unlock();
        hooks.block_end(hooks.user);
        lock.lock();
    }
}

sl_result Runtime::wait_tick(Tick* out) {
    if (t_inside != Inside::nothing)
        return SL_ERROR_UNSUPPORTED;
    Lock lock(mutex_);
    wait_idle_step(lock);
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (driving_)
        return SL_ERROR_BUSY;
    driving_ = true;
    ++inside_;
    tick_thread_ = std::this_thread::get_id();
    os::set_tick_thread(tick_thread_);
    const uint64_t target = tick_clock_.tick_count() + 1;
    const sl_result result = wait(lock, true, UINT64_MAX, [&](uint64_t) { return tick_clock_.tick_count() >= target; });
    if (result == SL_OK && out)
        *out = tick_clock_.current();
    driving_ = false;
    changed_.notify_all();
    if (--inside_ == 0)
        idle_.notify_all();
    return result;
}

sl_result Runtime::wait_event(uint64_t until, Pump pump, Tick* out, bool* began) {
    *began = false;
    if (t_inside != Inside::nothing)
        return SL_ERROR_UNSUPPORTED;
    Lock lock(mutex_);
    wait_idle_step(lock);
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (driving_)
        return SL_ERROR_BUSY;
    driving_ = true;
    ++inside_;
    tick_thread_ = std::this_thread::get_id();
    os::set_tick_thread(tick_thread_);
    pump_ = pump;
    const uint64_t start = tick_clock_.tick_count();
    const sl_result result = wait(lock, true, until, [&](uint64_t now) {
        return tick_clock_.tick_count() > start || (now >= until && tick_clock_.next_deadline() > now);
    });
    if (result == SL_OK && tick_clock_.tick_count() > start) {
        *began = true;
        *out = tick_clock_.current();
    }
    pump_ = {};
    driving_ = false;
    changed_.notify_all();
    if (--inside_ == 0)
        idle_.notify_all();
    return result;
}

sl_result Runtime::wait_retrace(uint64_t* count) {
    if (t_inside != Inside::nothing)
        return SL_ERROR_UNSUPPORTED;
    Lock lock(mutex_);
    wait_idle_step(lock);
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    const bool drive = !driving_ && tick_thread_ == std::this_thread::get_id();
    if (drive)
        driving_ = true;
    ++inside_;
    const uint64_t target = retrace_clock_.count() + 1;
    const sl_result result = wait(lock, drive, UINT64_MAX, [&](uint64_t) { return retrace_clock_.count() >= target; });
    if (result == SL_OK && count)
        *count = retrace_clock_.count();
    if (drive) {
        driving_ = false;
        changed_.notify_all();
    }
    if (--inside_ == 0)
        idle_.notify_all();
    return result;
}

sl_result Runtime::idle_retrace() {
    Lock lock(mutex_);
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!clock_.is_virtual || tick_clock_.paused())
        return SL_ERROR_UNSUPPORTED;
    if (driving_ || idle_step_)
        return SL_ERROR_BUSY;
    // A paced run's step sleeps for its deadline holding nothing, so a game thread that wakes meanwhile drives, and
    // the driver checks again that nothing else can run before it steps.
    ++inside_;
    const bool slept = pace(lock, std::min(retrace_clock_.next_deadline(), tick_clock_.next_deadline()));
    if (--inside_ == 0)
        idle_.notify_all();
    if (slept)
        return running() ? SL_ERROR_BUSY : SL_ERROR_NOT_INITIALIZED;
    // Set before the hold, so a wait that would drive waits for the step instead; driving_ only once the check
    // passes, so a game thread waiting here with its token never keeps the hold from being taken.
    idle_step_ = true;
    ++inside_;
    begin_fixed_point(lock);
    sl_result result = SL_ERROR_BUSY;
    if (!running())
        result = SL_ERROR_NOT_INITIALIZED;
    else if (tick_clock_.paused())
        result = SL_ERROR_UNSUPPORTED;
    else if (!driving_ && (!hooks_.quiescent || hooks_.quiescent(hooks_.user))) {
        driving_ = true;
        const uint64_t target = retrace_clock_.count() + 1;
        result = wait(lock, true, UINT64_MAX, [&](uint64_t) { return retrace_clock_.count() >= target; });
        driving_ = false;
    }
    // No step: the hold ends with nothing moved or delivered.
    if (fixed_ != Fixed::none)
        cancel_fixed_point(lock);
    idle_step_ = false;
    changed_.notify_all();
    if (--inside_ == 0)
        idle_.notify_all();
    return result;
}

sl_result Runtime::realtime_retrace(const std::atomic<bool>& stop) {
    Lock lock(mutex_);
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (clock_.is_virtual || tick_clock_.paused())
        return SL_ERROR_UNSUPPORTED;
    // The tick's next retrace, or once its retraces have fired, the next tick's deadline, where its first falls.
    const uint64_t deadline = std::min(retrace_clock_.next_deadline(), tick_clock_.next_deadline());
    if (deadline == UINT64_MAX)
        return SL_ERROR_UNSUPPORTED;
    const Clock clock = clock_;
    // Inside, so stop() waits out the sleep; nothing else is set, so a tick thread that wakes meanwhile drives.
    ++inside_;
    lock.unlock();
    clock.sleep_until(clock.sleep_user, deadline);
    lock.lock();
    sl_result result = SL_ERROR_BUSY;
    if (!running() || stop.load(std::memory_order_acquire))
        result = SL_ERROR_NOT_INITIALIZED;
    else if (tick_clock_.paused())
        result = SL_ERROR_UNSUPPORTED;
    else if (!driving_ && !idle_step_ && (!hooks_.tick_waiting || hooks_.tick_waiting(hooks_.user))) {
        idle_step_ = true;
        driving_ = true;
        hold_ticks_ = true;
        const uint64_t target = retrace_clock_.count() + 1;
        result = wait(lock, true, UINT64_MAX, [&](uint64_t) { return retrace_clock_.count() >= target; });
        hold_ticks_ = false;
        driving_ = false;
        idle_step_ = false;
        changed_.notify_all();
    }
    if (--inside_ == 0)
        idle_.notify_all();
    return result;
}

bool Runtime::wait_steppable(const std::atomic<bool>& stop) {
    Lock lock(mutex_);
    changed_.wait(lock, [&] {
        return stop.load(std::memory_order_acquire) || !running() || (!tick_clock_.paused() && !driving_);
    });
    return !stop.load(std::memory_order_acquire) && running();
}

void Runtime::wake_steppable() {
    std::lock_guard lock(mutex_);
    changed_.notify_all();
}

std::thread::id Runtime::tick_thread_id() const {
    std::lock_guard lock(mutex_);
    return tick_thread_;
}

bool Runtime::set_rate(sl_rate rate) {
    if (t_inside == Inside::retrace_callback)
        return false;
    std::lock_guard lock(mutex_);
    return running() && tick_clock_.set_rate(rate);
}

sl_rate Runtime::rate() const {
    std::lock_guard lock(mutex_);
    return running() ? tick_clock_.rate() : sl_rate{0, 0};
}

sl_rate Runtime::video_rate() const {
    std::lock_guard lock(mutex_);
    return running() ? retrace_clock_.video_rate() : sl_rate{0, 0};
}

void Runtime::pause() {
    if (t_inside == Inside::retrace_callback)
        return;
    std::lock_guard lock(mutex_);
    if (running())
        tick_clock_.pause(clock_.now());
}

void Runtime::resume() {
    if (t_inside == Inside::retrace_callback)
        return;
    std::lock_guard lock(mutex_);
    if (!running() || !tick_clock_.paused())
        return;
    tick_clock_.resume(clock_.now());
    // The schedule starts again from now, so a paced run never catches up its paused time.
    if (paced_)
        offset_ = host_.now() - clock_.now();
    notify();
}

bool Runtime::paused() const {
    std::lock_guard lock(mutex_);
    return running() && tick_clock_.paused();
}

bool Runtime::add_retrace_callback(RetraceClock::Callback fn, void* user) {
    if (t_inside == Inside::retrace_callback)
        return false;
    std::lock_guard lock(mutex_);
    return running() && retrace_clock_.add_callback(fn, user);
}

bool Runtime::remove_retrace_callback(RetraceClock::Callback fn, void* user) {
    if (t_inside == Inside::retrace_callback || fn == count_retrace)
        return false;
    std::lock_guard lock(mutex_);
    return running() && retrace_clock_.remove_callback(fn, user);
}

bool Runtime::is_tick_thread() const {
    std::lock_guard lock(mutex_);
    return tick_thread_ == std::this_thread::get_id();
}

Runtime::Tick Runtime::current_tick() const {
    std::lock_guard lock(mutex_);
    return tick_clock_.current();
}

double Runtime::alpha(uint64_t present_ns) const {
    std::lock_guard lock(mutex_);
    return tick_clock_.alpha(present_ns);
}

uint64_t Runtime::next_tick_deadline() const {
    std::lock_guard lock(mutex_);
    return running() ? tick_clock_.next_deadline() : UINT64_MAX;
}

uint64_t Runtime::next_partition_deadline() const {
    std::lock_guard lock(mutex_);
    if (!running() || tick_clock_.paused())
        return UINT64_MAX;
    return std::min(retrace_clock_.next_deadline(), tick_clock_.next_deadline());
}

uint64_t Runtime::frame_time(uint64_t host_ns) const {
    std::lock_guard lock(mutex_);
    if (!running() || !clock_.is_virtual)
        return host_ns;
    return paced_ ? host_ns - offset_ : clock_.now();
}

TickClock::Shown Runtime::shown(uint64_t present_ns, double delay) const {
    std::lock_guard lock(mutex_);
    return running() ? tick_clock_.shown(present_ns, delay) : TickClock::Shown{};
}

bool Runtime::tick_fraction(uint64_t host_ns, double* out) const {
    if (t_inside == Inside::retrace_callback) // a frame submitted from one, under the lock
        return false;
    std::lock_guard lock(mutex_);
    if (!running() || tick_clock_.paused() || tick_clock_.tick_count() == 0)
        return false;
    *out = tick_clock_.alpha(!clock_.is_virtual ? host_ns : paced_ ? host_ns - offset_ : clock_.now());
    return true;
}

} // namespace sonar
