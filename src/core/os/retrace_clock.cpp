// SPDX-License-Identifier: GPL-3.0-or-later
#include "os/retrace_clock.hpp"

#include <sonar/base/config.h>

namespace sonar {
namespace {

// The number of retraces i >= 0 with sl_rate_time_ns(rate, i) < t: those strictly before time t on a grid
// starting at 0.
uint64_t count_before(sl_rate rate, uint64_t t) { return t == 0 ? 0 : sl_rate_count_at_ns(rate, t - 1) + 1; }

} // namespace

RetraceClock::RetraceClock(sl_rate video_rate, Mode mode) noexcept : rate_(video_rate), mode_(mode) {
    SL_ASSERT(sl_rate_is_valid(video_rate));
    if (!sl_rate_is_valid(rate_))
        rate_ = ntsc;
}

void RetraceClock::reset() noexcept {
    fired_ = scheduled_end_ = tick_first_ = 0;
    tick_sim_ns_ = tick_wall_ns_ = 0;
    grid_first_ = grid_sim_ns_ = 0;
    anchored_ = false;
}

uint32_t RetraceClock::begin_tick(const TickSpan& span) noexcept {
    while (fired_ < scheduled_end_)
        fire_one();

    // A new rate segment restarts the grid at its first tick, which is then always on a retrace.
    if (!anchored_ || span.rate_epoch_sim_ns != grid_sim_ns_) {
        grid_first_ = scheduled_end_;
        grid_sim_ns_ = span.rate_epoch_sim_ns;
        anchored_ = true;
    }
    tick_first_ = scheduled_end_;
    tick_sim_ns_ = span.sim_ns;
    tick_wall_ns_ = span.wall_ns;

    // Everything on the grid before the next tick's start. In variable mode the previous tick may have ended
    // past its nominal end, so this can include retraces before span.sim_ns, which fire at once.
    const uint64_t end_ns = span.sim_end_ns > grid_sim_ns_ ? span.sim_end_ns - grid_sim_ns_ : 0;
    const uint64_t end = grid_first_ + count_before(rate_, end_ns);
    if (end > scheduled_end_)
        scheduled_end_ = end;
    const uint64_t count = scheduled_end_ - tick_first_;
    return count > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(count);
}

uint32_t RetraceClock::poll(uint64_t now) noexcept {
    uint32_t fired = 0;
    while (fired_ < scheduled_end_) {
        const uint64_t due = mode_ == Mode::real_time ? deadline(fired_) : sim_time(fired_);
        if (due > now)
            break;
        fire_one();
        ++fired;
    }
    return fired;
}

bool RetraceClock::fire_next() noexcept {
    if (fired_ >= scheduled_end_)
        return false;
    fire_one();
    return true;
}

uint64_t RetraceClock::sim_time(uint64_t index) const noexcept {
    if (!scheduled(index))
        return UINT64_MAX;
    return grid_sim_ns_ + sl_rate_time_ns(rate_, index - grid_first_);
}

uint64_t RetraceClock::deadline(uint64_t index) const noexcept {
    const uint64_t sim = sim_time(index);
    if (sim == UINT64_MAX)
        return UINT64_MAX;
    if (sim >= tick_sim_ns_)
        return tick_wall_ns_ + (sim - tick_sim_ns_);
    const uint64_t early = tick_sim_ns_ - sim; // backlog from a long variable-mode tick: already due
    return tick_wall_ns_ > early ? tick_wall_ns_ - early : 0;
}

bool RetraceClock::add_callback(Callback fn, void* user) noexcept {
    if (!fn || callback_count_ == max_callbacks)
        return false;
    callbacks_[callback_count_++] = {fn, user};
    return true;
}

bool RetraceClock::remove_callback(Callback fn, void* user) noexcept {
    for (uint32_t i = 0; i < callback_count_; ++i) {
        if (callbacks_[i].fn != fn || callbacks_[i].user != user)
            continue;
        for (uint32_t j = i + 1; j < callback_count_; ++j)
            callbacks_[j - 1] = callbacks_[j];
        callbacks_[--callback_count_] = {};
        return true;
    }
    return false;
}

void RetraceClock::fire_one() noexcept {
    const uint64_t index = fired_++;
    for (uint32_t i = 0; i < callback_count_; ++i)
        callbacks_[i].fn(callbacks_[i].user, index);
}

} // namespace sonar
