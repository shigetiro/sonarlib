// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/tick_clock.hpp"

#include <sonar/base/config.h>

namespace sonar {

TickClock::TickClock(const Desc& desc, uint64_t start_ns) noexcept
    : mode_(desc.mode), catch_up_limit_(desc.catch_up_limit ? desc.catch_up_limit : default_catch_up_limit),
      max_elapsed_ns_(desc.max_elapsed_ns) {
    SL_ASSERT((desc.rate.num == 0 && desc.rate.den == 0) || sl_rate_is_valid(desc.rate));
    seg_.rate = sl_rate_is_valid(desc.rate) ? desc.rate : default_rate;
    reset(start_ns);
}

void TickClock::reset(uint64_t start_ns) noexcept {
    seg_ = {seg_.rate, 0, 0, start_ns, 0};
    next_ = 0;
    cur_ = {};
    prev_ = {};
    paused_ = false;
    pause_start_ns_ = 0;
    last_start_ns_ = start_ns;
    dropped_ticks_ = 0;
    dropped_ns_ = 0;
    paused_ns_ = 0;
}

bool TickClock::set_rate(sl_rate rate) noexcept {
    if (!sl_rate_is_valid(rate))
        return false;
    // The rate running already keeps its segment: a new one would start at its first tick's rounded time, and the
    // deadlines after it would fall up to a nanosecond short of the exact grid.
    if (sl_rate_equal(rate, seg_.rate))
        return true;
    // The next tick keeps the time the old rate gave it and starts the new segment. Variable mode's simulation
    // time does not follow the rate, so its segment keeps the epoch the retrace grid is phased from.
    const uint64_t sim = mode_ == Mode::fixed ? sim_of(next_) : seg_.sim_epoch;
    seg_ = {rate, next_, sim, next_wall(), 0};
    return true;
}

uint64_t TickClock::max_elapsed_ns() const noexcept {
    return max_elapsed_ns_ ? max_elapsed_ns_ : sl_rate_time_ns(seg_.rate, catch_up_limit_);
}

uint64_t TickClock::due_unlimited(uint64_t now) const noexcept {
    if (now < seg_.wall_epoch)
        return 0;
    const uint64_t last = sl_rate_count_at_ns(seg_.rate, now - seg_.wall_epoch); // the latest slot at or before now
    const uint64_t s = slot(next_);
    if (last < s)
        return 0;
    return last - s == UINT64_MAX ? UINT64_MAX : last - s + 1;
}

uint32_t TickClock::due(uint64_t now) const noexcept {
    if (paused_)
        return 0;
    const uint64_t n = due_unlimited(now);
    const uint64_t limit = mode_ == Mode::fixed ? catch_up_limit_ : 1;
    return static_cast<uint32_t>(n < limit ? n : limit);
}

bool TickClock::begin_tick(uint64_t now, Tick* out) noexcept {
    if (paused_)
        return false;
    const uint64_t n = due_unlimited(now);
    if (n == 0)
        return false;

    Tick t;
    const uint64_t limit = mode_ == Mode::fixed ? catch_up_limit_ : 1;
    if (n > limit) {
        // Slide the next tick along the wall grid past the excess. Variable mode only paces on the grid; the time
        // it loses shows in the tick's elapsed time instead, so nothing counts as dropped.
        const uint64_t drop = n - limit;
        const uint64_t before = next_wall();
        seg_.skip += drop;
        if (mode_ == Mode::fixed) {
            dropped_ticks_ += drop;
            dropped_ns_ += next_wall() - before;
            t.dropped = drop > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(drop);
        }
    }

    const uint64_t k = next_;
    t.index = k;
    t.rate = seg_.rate;
    t.wall_ns = next_wall();
    t.rate_epoch_sim_ns = seg_.sim_epoch;
    if (mode_ == Mode::fixed) {
        t.sim_ns = sim_of(k);
        t.sim_end_ns = sim_of(k + 1);
    } else {
        uint64_t elapsed = 0;
        if (k != 0) {
            const uint64_t real = now > last_start_ns_ ? now - last_start_ns_ : 0;
            const uint64_t max = max_elapsed_ns();
            elapsed = real < max ? real : max;
            dropped_ns_ += real - elapsed;
        }
        t.sim_ns = (k != 0 ? cur_.sim_ns : seg_.sim_epoch) + elapsed;
        t.sim_end_ns = t.sim_ns + sl_rate_period_ns(seg_.rate);
        last_start_ns_ = now;
    }
    t.elapsed_ns = k != 0 ? t.sim_ns - cur_.sim_ns : 0;

    prev_ = cur_;
    cur_ = t;
    ++next_;
    if (out)
        *out = t;
    return true;
}

double TickClock::alpha(uint64_t present_ns) const noexcept {
    if (next_ == 0)
        return 1.0;
    const uint64_t t = paused_ && present_ns > pause_start_ns_ ? pause_start_ns_ : present_ns;
    const uint64_t start = cur_.wall_ns;
    const uint64_t end = next_wall();
    if (t <= start)
        return 0.0;
    if (t >= end)
        return 1.0;
    return static_cast<double>(t - start) / static_cast<double>(end - start);
}

TickClock::Shown TickClock::shown(uint64_t present_ns, double delay) const noexcept {
    const double a = alpha(present_ns);
    if (next_ == 0)
        return {a, UINT64_MAX};
    if (a >= delay)
        return {a - delay, cur_.sim_ns};
    if (next_ == 1)
        return {0.0, cur_.sim_ns};
    return {1.0 + a - delay, prev_.sim_ns};
}

void TickClock::pause(uint64_t now) noexcept {
    if (paused_)
        return;
    paused_ = true;
    pause_start_ns_ = now;
}

void TickClock::resume(uint64_t now) noexcept {
    if (!paused_)
        return;
    paused_ = false;
    const uint64_t d = now > pause_start_ns_ ? now - pause_start_ns_ : 0;
    // The whole schedule moves later, including the ticks already begun, so alpha resumes where it stopped.
    seg_.wall_epoch += d;
    if (next_ >= 1)
        cur_.wall_ns += d;
    if (next_ >= 2)
        prev_.wall_ns += d;
    last_start_ns_ += d;
    paused_ns_ += d;
}

} // namespace sonar
