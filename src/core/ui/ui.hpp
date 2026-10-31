// The overlay's internal hooks: shutdown for sl_shutdown, the renderer and statistics source attachments, and
// what tests inspect. Main thread, like the C API.
#pragma once

#include "ui/draw.hpp"
#include "ui/stats.hpp"

namespace sonar {

// Stops the overlay; sl_shutdown calls it before render_shutdown.
void ui_shutdown();

// Attaches the renderer that draws the overlay, or detaches it (nullptr). Attaching sends every live texture;
// detaching destroys them in the old renderer. The renderer must outlive its attachment; sl_ui_shutdown
// detaches it. False while the overlay is stopped.
bool ui_set_renderer(ui::Renderer* renderer);

// Replaces the statistics page's source; nullptr restores the live one. False while the overlay is stopped.
bool ui_set_stats_source(ui::StatsSource* source);

// The draw data of the last sl_ui_frame, valid until the next; empty while stopped.
ui::UiDrawData ui_draw_data();

// Calls fn for each labelled widget each later frame submits (src/imgui/sonar_imgui_hooks.h); nullptr stops.
using UiItemFn = void (*)(void* user, const char* label, float min_x, float min_y, float max_x, float max_y);
void ui_set_item_hook(UiItemFn fn, void* user);

} // namespace sonar
