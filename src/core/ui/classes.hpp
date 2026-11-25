// SPDX-License-Identifier: GPL-3.0-or-later
// Where the Classes page reads the scene's classes (render/classes.hpp). The live source reads the renderer's
// snapshot; tests install their own with ui_set_classes_source (ui/ui.hpp).
#pragma once

#include "render/classes.hpp"

#include <cstdint>

namespace sonar::ui {

// The latest frame classed, but its rows.
struct ClassesSummary {
    uint32_t counts[render::class_count];
    uint32_t row_count;
    uint32_t unshaped;
    uint32_t unnamed;
    uint32_t rules;
    uint32_t bad_lines;
    bool loading;
    uint64_t serial;
};

// Called on the main thread from sl_ui_frame while the Classes page shows, and by the overlay to stop wanting. Must
// not allocate.
class ClassesSource {
  public:
    // The page wants classes found while it shows (render::classes_want_page).
    virtual void want(bool on) = 0;
    // The latest frame's summary; false while none was classed since classes were last wanted.
    virtual bool summary(ClassesSummary& out) = 0;
    // Copies up to count rows of the latest frame from first into out; returns how many.
    virtual uint32_t rows(uint32_t first, uint32_t count, render::ClassesRow* out) = 0;
    // The classes hidden, bit 1 << class.
    virtual uint32_t hidden() = 0;
    virtual void set_hidden(uint32_t mask) = 0;
    // Loads the rule files again.
    virtual void reload() = 0;

  protected:
    ~ClassesSource() = default;
};

// The live source.
ClassesSource& live_classes();

} // namespace sonar::ui
