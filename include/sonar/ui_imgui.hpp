// Overlay pages that draw themselves with Dear ImGui (include/sonar/ui.h, Pages). C++ only: ImGui is a C++ API, and
// its types are sonarlib's build of it, so a port that includes this header links sonar::imgui, which provides
// ImGui's headers with sonarlib's configuration. A process has one ImGui: a port that uses ImGui for anything else
// uses the same one.
#pragma once

#include <sonar/ui.h>

#include <imgui.h>

extern "C" {

typedef struct sl_ui_custom_page_desc {
    const char* title; /* required, at most SL_UI_MAX_TITLE - 1 bytes; copied */
    /* Required: draws the page's contents with ImGui, inside the overlay's window and the page's tab, while the
       page shows. The overlay's ImGui context is current. Change settings through the settings API (settings.h).
       Must not call sl_ui_* functions. */
    void (*draw)(void* user);
    void* user;
} sl_ui_custom_page_desc;

/* Adds a page drawn by desc->draw after the existing ones. SL_ERROR_BUSY when SL_UI_MAX_PAGES exist. Main
   thread. */
SL_API sl_result sl_ui_add_custom_page(const sl_ui_custom_page_desc* desc, sl_ui_page* out);

} // extern "C"
