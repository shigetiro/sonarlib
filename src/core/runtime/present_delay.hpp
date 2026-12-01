// SPDX-License-Identifier: GPL-3.0-or-later
// The presentation delay (sonar.video.present_delay): how late a window that interpolates shows the game, so that its
// presents find each tick's frame already submitted.
//
// A tick's frame is submitted some time after the tick's deadline, once the game has run the tick. A present in that
// time finds the tick begun and its frame missing, and holds the latest frame whole (alpha 1); the next present after
// the submit blends at the clock's alpha again, so the picture stops and then jumps. With the presenter a steady
// fraction out of step with the ticks, such presents come in stretches, each a small stutter.
//
// Shown a delay D late, a present blends the pair of the moment D before it (TickClock::shown). While D is at least
// the time from a tick's deadline to its frame's submit, every present finds its pair, and shows only states the game
// computed. D follows the longest of the last ticks' times, as a fraction of a tick, from 0 up to a quarter of a tick,
// and eases toward that so the shown time never runs backward or jumps: it moves at most an eighth of the time between
// presents up, and a thirty-second down. A tick slower than D still holds, as before.
//
// Pure: the window keeps the times (window_frame_submitted) and each window's delay (WindowSystem::frame_begin).
#pragma once

#include <algorithm>
#include <cstdint>

namespace sonar {

class PresentDelay {
  public:
    static constexpr uint32_t kept = 32;       // the ticks' times D follows
    static constexpr double most = 0.25;       // of a tick
    static constexpr double rise = 1.0 / 8.0;  // the most D grows, per tick between presents
    static constexpr double fall = 1.0 / 32.0; // and shrinks

    // A frame submitted `fraction` of the way through its tick (the clock's alpha at the submit).
    void submitted(double fraction) noexcept {
        times_[next_] = std::clamp(fraction, 0.0, 1.0);
        next_ = (next_ + 1) % kept;
        count_ = std::min(count_ + 1, kept);
    }
    // The longest of the kept times, at most `most`; 0 with none.
    double target() const noexcept {
        double longest = 0.0;
        for (uint32_t i = 0; i < count_; ++i)
            longest = std::max(longest, times_[i]);
        return std::min(longest, most);
    }
    void clear() noexcept { next_ = count_ = 0; }

    // A delay eased toward `target` over `elapsed` ticks between two presents.
    static double ease(double delay, double target, double elapsed) noexcept {
        if (target > delay)
            return std::min(target, delay + rise * elapsed);
        return std::max(target, delay - fall * elapsed);
    }

  private:
    double times_[kept] = {};
    uint32_t next_ = 0;
    uint32_t count_ = 0;
};

} // namespace sonar
