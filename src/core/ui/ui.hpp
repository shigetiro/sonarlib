// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's internal hooks: shutdown for sl_shutdown, the renderer and statistics source attachments, and
// what tests inspect. Main thread, like the C API.
#pragma once

#include "ui/draw.hpp"
#include "ui/classes.hpp"
#include "ui/overlay.hpp"
#include "ui/stats.hpp"

namespace sonar {

// Stops the overlay; sl_shutdown calls it before render_shutdown.
void ui_shutdown();

// Attaches the renderer that draws the overlay, or detaches it (nullptr). Attaching sends every live texture;
// detaching destroys them in the old renderer. The renderer must outlive its attachment; sl_ui_shutdown
// detaches it. False while the overlay is stopped.
bool ui_set_renderer(ui::Renderer* renderer);

// The renderer each started overlay attaches: the GPU sink's, or nullptr. Setting it moves a running overlay to it
// when the overlay has none or the one set before, so a renderer attached with ui_set_renderer stays.
void ui_set_default_renderer(ui::Renderer* renderer);

// The running overlay's renderer; nullptr while stopped.
ui::Renderer* ui_renderer();

// Replaces the statistics page's source; nullptr restores the live one. False while the overlay is stopped.
bool ui_set_stats_source(ui::StatsSource* source);

// Replaces the Classes page's source; nullptr restores the live one. False while the overlay is stopped.
bool ui_set_classes_source(ui::ClassesSource* source);

// The draw data of the last sl_ui_frame, valid until the next; empty while stopped.
ui::UiDrawData ui_draw_data();

// ---- What tests read ----

// The sheet's element of that id as of the last frame shown: its border box in viewport units, its text without
// markup (a text field's value) and its classes. False while stopped or when no element has the id.
bool ui_find_element(const char* id, ui::ElementView& out);

// How many times the running overlay updated and rendered RmlUi's context; 0 while stopped.
uint64_t ui_update_count();

// The overlay's own clipboard's text, set by Copy where the system has no clipboard; "" while stopped.
const char* ui_clipboard();

// The files RmlUi asked the overlay to open, which opens none; 0 while stopped.
uint32_t ui_file_opens();
// An element's computed property as RmlUi writes it (sl_ui_set_theme_token, sl_ui_set_stylesheet); false when the
// overlay, the element or the property is not there.
bool ui_element_property(const char* id, const char* name, char* out, size_t size);

} // namespace sonar
