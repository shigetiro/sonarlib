// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU clock: a present's GPU time, measured by fences on a thread of the clock's own, since SDL_GPU has no
// timestamp queries. The GPU sink runs one while dynamic resolution is on, on a device whose fence queries take no lock
// a submit takes (gpu::Caps::query_beside_submit).
//
// The sink closes a span by submitting an empty command buffer with a fence: after each present's draw (a draw
// close), and after each window's present of it (a window close). The thread polls the fences in order and takes
// the time C each signaled, the middle of its last two polls (signaled_ns). It polls since SDL 3.4's fence waits
// take the submit's lock (Vulkan's once the fence signals), which a present holds while it waits for the display.
// It gives each span C - max(s, C_prev), s the close's start and C_prev the span before's end (span_ns). A
// present's report is its draw's span, with a window followed its draw's and its window's (present_ns), at its
// window close; a window close of a present not followed, or a second of one, is passed over.
//
// At most `capacity` closes are pending; close() refuses one past it, and the report it would have ended is marked a
// gap. The thread never releases a fence: take() releases those it found done at the take before, one present
// later, as the sink's presents do, since SDL cleans up a command buffer at a later submit. stop() joins the thread,
// which polls for at most a frame of GPU work, then releases the rest.
//
// Main thread, but for the thread's own.
#pragma once

#include <sonar/base/jobs.hpp>

#include <atomic>
#include <cstdint>

namespace sonar::gpu {
class Device;
struct Fence;
} // namespace sonar::gpu

namespace sonar::render {

class GpuClock {
  public:
    static constexpr uint32_t capacity = 16;

    // A close: the sink's empty submit and what it ends.
    struct Close {
        gpu::Fence* fence;
        bool window;      // a window's present of the present, else the present's draw
        bool followed;    // a draw close's present is reported at its window close, a window being followed
        uint64_t present; // the present's number
        uint32_t scale;   // the draw scale it drew at, in sixteenths
        uint32_t ceiling; // the ceiling then
        uint64_t target;  // the target then, ns
        uint64_t start;   // s: a draw close's first submit, a window close's call, on the host clock
    };
    // A present's GPU time, with what it was drawn at.
    struct Report {
        uint64_t present;
        uint64_t ns;
        uint64_t target;
        uint32_t scale;
        uint32_t ceiling;
        bool gap; // a close of it was refused, or it ended a span begun after one was
    };

    explicit GpuClock(gpu::Device& device) : device_(device) {}
    GpuClock(const GpuClock&) = delete;
    GpuClock& operator=(const GpuClock&) = delete;
    ~GpuClock() { stop(); }

    // Starts the thread. False, with nothing started, when the host refuses it.
    bool start();
    // Joins the thread and releases every fence. Does nothing when stopped.
    void stop();
    bool running() const { return jobs_.running(); }

    // True when a close may be queued. False when `capacity` are pending or the clock is stopped, and the report
    // the close would have ended is then a gap: the sink submits nothing for it.
    bool open();
    // Queues a close after open(), whose fence the clock then owns. A null fence, a submit that failed, is taken as
    // a refused close.
    void close(const Close& close);
    // Writes the reports found since the take before, oldest first, up to `cap` (any past it are dropped), and
    // releases the fences found done at the take before. Returns how many it wrote.
    uint32_t take(Report* out, uint32_t cap);

  private:
    enum State : uint8_t { state_free, state_queued, state_done };
    struct Slot {
        Close close = {};
        bool after_gap = false; // a close was refused since the one before
        // The thread's, before state_done.
        Report report = {};
        bool reports = false;
        std::atomic<uint8_t> state{state_free};
        // The main thread's: the take that found it done, 0 before.
        uint64_t found = 0;
        GpuClock* clock = nullptr;
    };

    static void run(void* slot);
    void time(Slot& slot);
    // The time `fence` signaled, polled as poll_interval_ns(target) says; waited for past poll_span_ns(target), and
    // `ok` false when that wait fails.
    uint64_t poll(gpu::Fence* fence, uint64_t target, bool& ok);

    gpu::Device& device_;
    JobSystem jobs_;
    JobGroup group_;
    Slot slots_[capacity];
    // The main thread's: the oldest slot not freed, and how many are not freed.
    uint32_t head_ = 0, used_ = 0;
    uint64_t takes_ = 0;
    bool refused_ = false; // a close was refused since the last queued
    // The thread's.
    uint64_t prev_end_ = 0;
    uint64_t draw_present_ = 0, draw_ns_ = 0;
    bool draw_gap_ = true;
    uint64_t window_present_ = 0;
};

} // namespace sonar::render
