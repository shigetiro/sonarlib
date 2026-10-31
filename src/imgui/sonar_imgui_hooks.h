// ImGui's item hooks (IMGUI_ENABLE_TEST_ENGINE) as one callback: for each labelled widget the current frame
// submits, its label as given (with any "##" suffix) and its rectangle in viewport units. Headless tests use it to
// click widgets by label. The overlay turns the hooks on in its context while a callback is installed.
#pragma once

using sl_imgui_item_fn = void (*)(void* user, const char* label, float min_x, float min_y, float max_x, float max_y);

extern sl_imgui_item_fn sl_imgui_item_hook;
extern void* sl_imgui_item_user;

// Labels the next widget for the hook, for widgets ImGui does not label itself (combos). Costs nothing while no
// hook is installed. The label must stay valid until the widget is submitted.
void sl_imgui_label_next(const char* label);
