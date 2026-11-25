// SPDX-License-Identifier: GPL-3.0-or-later
// The presenter's pacing: which swap mode a window presents with, the frame limiter, and the records of presented
// frames.
//
// A pacing mode becomes a plan: the swap mode to present with, chosen from those the present target supports,
// and the limiter's rate when the plan needs one. The limiter waits for event times on its own schedule,
// anchor + n periods, so its average rate is exact; it sleeps through the clock's sleep_until
// (sl_time_sleep_until_ns on the host clock: to the deadline on Linux, the last stretch spun elsewhere). A frame
// more than one period late restarts the schedule from now instead of hurrying to catch up.
//
// A frame that showed nothing (a minimized window, a present that failed) waits for no swap either, so the next
// frame begins no sooner than a refresh period after it began, under a faster limiter too: such frames never spin.
//
// The pacer neither owns a loop nor computes alpha: whoever drives presentation calls wait_for_present(), takes
// alpha for the time it returns, draws, presents and calls presented(). The clock is injected, so tests run it on
// manual time.
//
// Not thread-safe: one thread, the one presenting. Never allocates.
#pragma once

#include "runtime/runtime.hpp"

#include <sonar/window.h>

#include <cstdint>

namespace sonar {

// Where frames are presented: the window's software surface or a GPU swapchain, each implementing this interface.
class PresentTarget {
  public:
    virtual ~PresentTarget() = default;
    // Pacer::swap_* bits.
    virtual uint32_t swap_modes() const = 0;
    // One of swap_modes(); false when the target refused.
    virtual bool set_swap(uint32_t swap) = 0;
    // Presents the frame; false on failure.
    virtual bool present() = 0;
    // Whether the last present showed an image: false when it failed or there was none to show, a minimized
    // window's. A target that shows nothing by design, a virtual window's, counts as showing.
    virtual bool shown() const { return true; }
};

class Pacer {
  public:
    // Swap modes, as present targets support them.
    static constexpr uint32_t swap_fifo = 1;      // waits for the vertical blank; one image per refresh
    static constexpr uint32_t swap_mailbox = 2;   // replaces the queued image; never waits, never tears
    static constexpr uint32_t swap_immediate = 4; // presents at once; may tear

    struct Plan {
        uint32_t swap = swap_immediate;
        sl_rate limit = {0, 0};   // the limiter's rate; {0, 0}: no limiter
        sl_rate refresh = {0, 0}; // the display's, which frames that showed nothing wait for; {0, 0}: 60 Hz
    };

    // The plan for a mode on a target supporting `swaps`, with the limiter's rate `limit` ({0, 0}: the refresh
    // rate) and the display's refresh rate ({0, 0} unknown, taken as 60 Hz). Each mode falls back to the nearest
    // the target has, adding the limiter where the swap mode no longer paces:
    //   VSync      FIFO; else mailbox or immediate, limited to the refresh rate.
    //   Mailbox    mailbox; else FIFO or immediate, limited to the refresh rate, which keeps FIFO from queueing
    //              images ahead of the display.
    //   Immediate  immediate; else mailbox; else FIFO.
    //   Limiter    immediate, else mailbox, else FIFO, limited to `limit`.
    // A target supporting nothing gets immediate: presenting without a swap mode waits for nothing. The plan's
    // refresh is the display's.
    static Plan plan(sl_window_pacing mode, uint32_t swaps, sl_rate limit, sl_rate refresh);
    // The period a frame is presented in under a plan, in nanoseconds rounded down: the limiter's when the plan has
    // one, else the refresh's ({0, 0} unknown, taken as 60 Hz); and at least the period of `ticks`, the tick rate
    // frames are held to while interpolation is off ({0, 0} while it is on). Dynamic resolution's target.
    static uint64_t frame_ns(const Plan& plan, sl_rate refresh, sl_rate ticks);

    explicit Pacer(const Clock& clock = {}) : clock_(clock) {}

    // Takes a new plan. A change of the limiter's rate restarts its schedule.
    void set_plan(const Plan& plan);
    const Plan& plan() const { return plan_; }
    // Starts the limiter's schedule again at the next frame, which then waits for nothing.
    void restart() { started_ = false; }

    // Waits until the next frame may begin, given that it is ready at now, and returns the time it begins: now
    // without a limiter or when the frame is late, else the limiter's event time. A frame after one that showed
    // nothing begins no sooner than a refresh period after that one began.
    uint64_t wait_for_present(uint64_t now);
    // wait_for_present() at the clock's now.
    uint64_t wait_for_present() { return wait_for_present(clock_.now()); }
    // Records the frame that last began: it was submitted to the target at submit_ns, the present returned at
    // present_ns, it showed the state at alpha, and shown: whether the target showed it (PresentTarget::shown). A
    // frame presented without wait_for_present() begins at submit_ns, having waited for nothing. gpu_ns is the GPU's
    // latest timed frame (render_gpu_frame_ns), 0 for none.
    void presented(uint64_t submit_ns, uint64_t present_ns, float alpha, bool shown = true, uint64_t gpu_ns = 0);

    // Writes the records of the latest frames, up to cap and SL_WINDOW_FRAME_RECORDS, oldest first, none for a
    // null out. Returns how many it holds.
    uint32_t records(sl_window_frame_record* out, uint32_t cap) const;
    uint64_t frame_count() const { return frames_; }
    const Clock& clock() const { return clock_; }

  private:
    Clock clock_;
    Plan plan_;
    // The limiter's schedule: frame n begins at anchor_ + n periods.
    bool started_ = false;
    uint64_t anchor_ = 0;
    uint64_t scheduled_ = 0; // frames since anchor_
    // The frame between wait_for_present() and presented().
    bool begun_ = false;
    uint64_t begin_ns_ = 0;
    uint64_t wait_ns_ = 0;
    uint64_t last_present_ns_ = 0;
    bool unshown_ = false; // the frame presented last showed nothing
    uint64_t frames_ = 0;
    sl_window_frame_record records_[SL_WINDOW_FRAME_RECORDS] = {};
};

} // namespace sonar
