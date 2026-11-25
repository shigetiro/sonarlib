// SPDX-License-Identifier: GPL-3.0-or-later
// Dynamic resolution as functions of numbers alone: the drawn size at a draw scale, the GPU clock's polls, spans and
// reports, and the controller that takes the reports and the target and gives the next draw scale. The GPU sink draws
// by them, and its clock reports by them.
//
// A draw scale is n sixteenths of a logical pixel, from 16, 1x, the floor, to the ceiling, 16 times the render scale
// or less at a followed window's box (draw_scale_ceiling). Times are nanoseconds.
#pragma once

#include <algorithm>
#include <cstdint>

namespace sonar::render {

constexpr uint32_t draw_scale_floor = 16;                   // 1x
constexpr uint32_t draw_scale_most = 256;                   // 16x, the most render scale
constexpr uint64_t resolution_target_most = 10'000'000'000; // 10 s
constexpr uint64_t report_most = uint64_t{1} << 40;         // a report is taken as at most this

// The pixels `logical` columns or rows are drawn in at n sixteenths: the nearest pixel, halves up.
constexpr uint32_t drawn_pixels(uint32_t logical, uint32_t n) {
    return static_cast<uint32_t>((uint64_t{logical} * n + 8) / 16);
}

// The ceiling of a target of target_width x target_height pixels holding a display of `display` x `height` logical
// pixels: the draw scale at which the whole target is drawn, 16 times each side's pixels over its logical pixels,
// rounded down, the lesser of the two. 16 times the scale at a whole scale, and less at a followed window's box,
// whose drawn region at it is the whole target, up to a sixteenth of a logical pixel more than drawn_pixels gives.
constexpr uint32_t draw_scale_ceiling(uint32_t display, uint32_t height, uint32_t target_width,
                                      uint32_t target_height) {
    return std::min(16 * target_width / display, 16 * target_height / height);
}

// The clock polls a fence a 32nd of the target apart, 50 us to 1 ms, and waits for one still not done after 8
// targets, 100 ms at least, the target taken as at most 10 s.
constexpr uint64_t poll_least_ns = 50'000;
constexpr uint64_t poll_most_ns = 1'000'000;
constexpr uint64_t poll_span_least_ns = 100'000'000;
constexpr uint64_t poll_interval_ns(uint64_t target) { return std::clamp(target / 32, poll_least_ns, poll_most_ns); }
constexpr uint64_t poll_span_ns(uint64_t target) {
    return std::max(std::min(target, resolution_target_most) * 8, poll_span_least_ns);
}

// The time a fence signaled: the middle of the last poll that found it not done and the first that found it done.
constexpr uint64_t signaled_ns(uint64_t before, uint64_t found) {
    return found > before ? before + (found - before) / 2 : found;
}

// A span the clock measures: from its start, or the span before's end when that is later, to its end, the time its
// fence was found done. 0 when the span ended before it began.
constexpr uint64_t span_ns(uint64_t start, uint64_t prev_end, uint64_t end) {
    const uint64_t from = std::max(start, prev_end);
    return end > from ? end - from : 0;
}

// A present's GPU time with a window: its draw and the window's present, which can include the swapchain's wait
// for its image and so counts as at most an eighth of the target.
constexpr uint64_t present_ns(uint64_t draw, uint64_t window, uint64_t target) {
    return draw + std::min(window, target / 8);
}

// The largest n' at most `most` with n'^2 * m <= n^2 * a; `most` when m is 0.
constexpr uint32_t fitting_scale(uint32_t n, uint64_t a, uint64_t m, uint32_t most) {
    const uint64_t budget = uint64_t{n} * n * a;
    uint32_t lo = 0, hi = most; // lo fits
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo + 1) / 2;
        if (uint64_t{mid} * mid * m <= budget)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}

// The controller. With the target T its thresholds are H = T * 15/16, A = T * 13/16 and L = T * 11/16:
//   - two reports in a row over H lower n to max(16, min(n - 1, n')), n' the largest with n'^2 * m <= n^2 * A, m
//     the larger of the two;
//   - 32 in a row under L raise n to min(ceiling, max(n + 1, n')), n' as above with M, the most of the 32;
//   - a report between L and H resets both runs, one over H the run under L, one under L the run over H, and a
//     decision both;
//   - a report drawn at another draw scale or ceiling, or marked a gap, is passed over.
// A target is 1 ns to 10 s; a report past report_most is taken as report_most, so the products fit in 64 bits.
class ResolutionController {
  public:
    static constexpr uint32_t over_run = 2;
    static constexpr uint32_t under_run = 32;

    // Starts at the ceiling, the runs empty: when dynamic resolution is turned on and when the ceiling changes.
    constexpr void start(uint32_t ceiling) {
        ceiling_ = ceiling;
        scale_ = ceiling;
        reset();
    }
    constexpr uint32_t scale() const { return scale_; }
    constexpr uint32_t ceiling() const { return ceiling_; }

    // Takes a report of `ns` for a present drawn at draw scale `scale` under `ceiling`, against `target`. True when
    // it changed the draw scale.
    constexpr bool report(uint64_t ns, uint64_t target, uint32_t scale, uint32_t ceiling, bool gap) {
        if (gap || scale != scale_ || ceiling != ceiling_ || !target)
            return false;
        const uint64_t t = std::min(target, resolution_target_most);
        const uint64_t ms = std::min(ns, report_most);
        const uint64_t high = t * 15 / 16, aim = t * 13 / 16, low = t * 11 / 16;
        if (ms > high) {
            under_ = 0;
            over_max_ = over_ ? std::max(over_max_, ms) : ms;
            if (++over_ < over_run)
                return false;
            const uint32_t fit = fitting_scale(scale_, aim, over_max_, scale_);
            return decide(std::max(draw_scale_floor, std::min(scale_ - 1, fit)));
        }
        if (ms < low) {
            over_ = 0;
            under_max_ = under_ ? std::max(under_max_, ms) : ms;
            if (++under_ < under_run)
                return false;
            const uint32_t fit = fitting_scale(scale_, aim, under_max_, ceiling_);
            return decide(std::min(ceiling_, std::max(scale_ + 1, fit)));
        }
        reset();
        return false;
    }

  private:
    constexpr void reset() {
        over_ = under_ = 0;
        over_max_ = under_max_ = 0;
    }
    constexpr bool decide(uint32_t next) {
        reset();
        const uint32_t held = std::clamp(next, std::min(draw_scale_floor, ceiling_), ceiling_);
        if (held == scale_)
            return false;
        scale_ = held;
        return true;
    }

    uint32_t ceiling_ = draw_scale_floor;
    uint32_t scale_ = draw_scale_floor;
    uint32_t over_ = 0, under_ = 0;
    uint64_t over_max_ = 0, under_max_ = 0;
};

} // namespace sonar::render
