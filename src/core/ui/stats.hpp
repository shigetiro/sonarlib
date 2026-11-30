// SPDX-License-Identifier: GPL-3.0-or-later
// Where the statistics page reads its numbers. The live source reads the public APIs (window.h, render.h), the
// render module's latest present and the arenas' registry; tests install their own with ui_set_stats_source
// (ui/ui.hpp).
#pragma once

#include <sonar/dev/render.h>
#include <sonar/window.h>

#include <cstdint>

namespace sonar::ui {

struct HeapRow {
    char arena[32]; // the arena's name, truncated
    char name[32];  // the heap's name, truncated
    uint64_t size;
    uint64_t used;
    uint64_t high_water;
};

// Called on the main thread from sl_ui_frame while the statistics page shows. Must not allocate.
class StatsSource {
  public:
    // The window's latest presented frames, oldest first, at most `capacity`; returns how many.
    virtual uint32_t frame_records(sl_window window, sl_window_frame_record* out, uint32_t capacity) = 0;
    virtual void render_stats(sl_render_stats& out) = 0;
    // The GPU sink's main target's layout; false without one.
    virtual bool target_layout(sl_target_layout& out) = 0;
    // Every registered heap, at most `capacity`; returns how many, and sets `more` when some were left out.
    virtual uint32_t heaps(HeapRow* out, uint32_t capacity, bool& more) = 0;
    // The latest present's snap counts, by sl_snap_cause (sonar/dev/render.h); false before the first present.
    virtual bool snap_counts(uint32_t (&out)[SL_SNAP_CAUSE_COUNT]) = 0;

  protected:
    ~StatsSource() = default;
};

// The live source.
StatsSource& live_stats();

// The game's frame rate: the frames it submitted (sl_render_stats) over about two seconds of the window's presents.
// The present rate does not show it while the presents interpolate between the game's frames: a game at 30 frames a
// second presents at the display's 180. The HUD and the statistics page each take a sample when they write their
// numbers. Allocates nothing.
class GameRate {
  public:
    // A sample: the frames submitted so far, at the time the window's latest present returned. Returns the frames a
    // second over the samples kept, or a negative number until two of them are apart in time.
    double sample(uint64_t submitted, uint64_t at_ns);

  private:
    static constexpr uint32_t capacity = 8;
    static constexpr uint64_t span_ns = 2'000'000'000;
    struct Sample {
        uint64_t submitted, at_ns;
    };
    Sample samples_[capacity] = {};
    uint32_t count_ = 0;
};

} // namespace sonar::ui
