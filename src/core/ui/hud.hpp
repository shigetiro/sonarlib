// SPDX-License-Identifier: GPL-3.0-or-later
// The HUD: a corner of the frame's statistics while the overlay is closed, with sonar.ui.hud on. Its text is averages
// over the last half second of the window's presented frames, the GPU's time among them too, the game's own frame
// rate, and the main target's size, draw scale and antialiasing, read from the statistics page's source
// (ui/stats.hpp).
#pragma once

#include "ui/stats.hpp"

#include <cstddef>
#include <cstdint>

namespace sonar::ui {

class Hud {
  public:
    // How often the text is written anew, in seconds.
    static constexpr double interval_seconds = 0.5;

    // Writes the HUD's markup into out, NUL-terminated and cut to size. Allocates nothing.
    void write(StatsSource& source, sl_window window, char* out, size_t size);

  private:
    sl_window_frame_record records_[SL_WINDOW_FRAME_RECORDS];
    GameRate game_;
};

} // namespace sonar::ui
