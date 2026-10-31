// The one definition of ImGui's current-context pointer, which sonar_imconfig.h renames into the library's
// names, ImGui's debug output and its item hooks (sonar_imgui_hooks.h).
#include "imgui.h"
#include "imgui_internal.h"
#include "sonar_imgui_hooks.h"

#include <sonar/base/log.h>

#include <cstdarg>

ImGuiContext* sl_imgui_context = nullptr;

void sl_imgui_debug_printf(const char* format, ...) {
    va_list args;
    va_start(args, format);
    sl_log_writev(SL_LOG_WARN, "ui", __FILE__, __LINE__, format, args);
    va_end(args);
}

sl_imgui_item_fn sl_imgui_item_hook = nullptr;
void* sl_imgui_item_user = nullptr;

// Most widgets register their rectangle, then their label: the label belongs to the rectangle registered last.
// Tabs give their label first: it waits for its rectangle, which comes within the same call.
static ImGuiID sl_imgui_last_id = 0;
static ImRect sl_imgui_last_rect;
static ImGuiID sl_imgui_label_id = 0;
static const char* sl_imgui_label = nullptr;

void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID id, const ImRect& bb, const ImGuiLastItemData*) {
    sl_imgui_last_id = id;
    sl_imgui_last_rect = bb;
    if (sl_imgui_item_hook && id != 0 && id == sl_imgui_label_id)
        sl_imgui_item_hook(sl_imgui_item_user, sl_imgui_label, bb.Min.x, bb.Min.y, bb.Max.x, bb.Max.y);
    sl_imgui_label_id = 0;
    sl_imgui_label = nullptr;
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (!sl_imgui_item_hook || !label || id == 0)
        return;
    if (id == sl_imgui_last_id) {
        sl_imgui_item_hook(sl_imgui_item_user, label, sl_imgui_last_rect.Min.x, sl_imgui_last_rect.Min.y,
                           sl_imgui_last_rect.Max.x, sl_imgui_last_rect.Max.y);
    } else {
        sl_imgui_label_id = id;
        sl_imgui_label = label;
    }
}

void sl_imgui_label_next(const char* label) {
    ImGuiContext& g = *GImGui;
    if (g.TestEngineHookItems)
        ImGuiTestEngineHook_ItemInfo(&g, ImGui::GetID(label), label, 0);
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }
