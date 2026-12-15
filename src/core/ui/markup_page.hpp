// SPDX-License-Identifier: GPL-3.0-or-later
// A port's markup page (sl_ui_add_markup_page): the writer its write callback is given, over the page's Markup
// (ui/pages.hpp), so a page the port writes keeps its elements from frame to frame as sonarlib's do.
//
// The port's ids are written as "port-<id>"; the field of a port's field row is "pf-<id>", out of the port's reach.
// A button's or toggle's stop acts "port" on the port's id, and the frame's table of the page's controls gives its
// value; a field's data-field is "port:<id>". A page written wrong is told by its first fault, and the overlay then
// writes its one line instead.
//
// Main thread, like the overlay.
#pragma once

#include "ui/pages.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/ui.h>

#include <cstdint>

namespace sonar::ui {

// A control a markup page wrote, by the port's id.
struct PortControl {
    char id[SL_UI_WRITER_ID_MAX_LEN + 1];
    StopKind kind;
    char value[SL_UI_WRITER_VALUE_MAX_LEN + 1]; // a button's value; a toggle's: "1" or "0", the value asked for
};

// What one write of a page gathers, kept until its next write.
struct MarkupPageState {
    Vector<PortControl> controls;
    Vector<sl_setting> settings; // its settings' rows, in order
    bool fault_logged = false;   // its fault went to the log, until it writes without one
};

// Writes the page's body into `markup`, its controls and settings into `state`. False when the page wrote with a
// fault, or the markup failed; the fault is in writer.fault.
bool write_markup_page(sl_ui_writer& writer, Markup& markup, Snapshot& snapshot, const SettingRules& rules,
                       MarkupPageState& state, void (*write)(void* user, sl_ui_writer* writer), void* user);

// Writes one attached page section (`section_id > 0`) into `markup`, isolating its ids and controls under `section_id`.
bool write_page_section(sl_ui_writer& writer, Markup& markup, Snapshot& snapshot, const SettingRules& rules,
                        MarkupPageState& state, uint32_t section_id,
                        void (*write)(void* user, sl_ui_writer* writer, int opened), void* user, bool opened);

// The control of that id the page wrote last; nullptr when none.
const PortControl* find_control(const MarkupPageState& state, const char* id);

} // namespace sonar::ui

// The writer: the C API's opaque type, valid during a page's write alone.
struct sl_ui_writer {
    struct Id {
        char id[SL_UI_WRITER_ID_MAX_LEN + 1];
    };

    sonar::ui::Markup* markup = nullptr;
    sonar::ui::Snapshot* snapshot = nullptr;
    const sonar::ui::SettingRules* rules = nullptr;
    sonar::ui::MarkupPageState* state = nullptr;
    uint32_t section_id = 0; // 0 for a markup page, > 0 for an attached page section
    bool active = false;
    bool first = true;      // the next row is its section's first
    bool in_leaf = false;   // a leaf of the port's is being written
    uint8_t stack[16] = {}; // what is open: 0 the port's element, 1 a section
    uint32_t depth = 0;     // of stack
    uint32_t markup_depth = 0;
    sonar::Vector<Id> ids; // the ids written this frame
    char fault[160] = {};
};
