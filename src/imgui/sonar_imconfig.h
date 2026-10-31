// Dear ImGui's build configuration for sonarlib (IMGUI_USER_CONFIG). Every file that includes imgui.h must see
// it, which the sonar::imgui target arranges, since it changes ImGui's types and names.
#pragma once

// Nothing reads or writes files, opens a shell or calls malloc: the overlay sets io.IniFilename to null, and
// ImGui allocates through sl_mem (src/core/ui/overlay.cpp).
#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#define IMGUI_DISABLE_FILE_FUNCTIONS
#define IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS
#define IMGUI_DISABLE_DEFAULT_ALLOCATORS
#define IMGUI_DISABLE_DEMO_WINDOWS
#define IMGUI_DISABLE_DEBUG_TOOLS
// Item hooks, so headless tests find widgets by label (sonar_imgui_hooks.h). They cost one branch per item while
// no hook is installed.
#define IMGUI_ENABLE_TEST_ENGINE
// ImGui's error and debug messages go to sonarlib's log (module "ui"), not stdout.
void sl_imgui_debug_printf(const char* format, ...);
#define IMGUI_DEBUG_PRINTF(_FMT, ...) sl_imgui_debug_printf(_FMT, __VA_ARGS__)

// State dumps compare the writable globals outside the library's own names (namespace sonar or an sl_ prefix).
// ImGui's mutable globals are renamed into the library's so that the overlay never shows up as a difference.
// The context pointer is defined in sonar_imgui.cpp.
struct ImGuiContext;
extern ImGuiContext* sl_imgui_context;
#define GImGui sl_imgui_context
#define GImAllocatorAllocFunc sl_imgui_alloc_func
#define GImAllocatorFreeFunc sl_imgui_free_func
#define GImAllocatorUserData sl_imgui_alloc_user
#define GKeyNames sl_imgui_key_names
#define GLocalizationEntriesEnUS sl_imgui_localization_en_us
#define GDataTypeInfo sl_imgui_data_type_info
#define stb__barrier_in_b sl_imgui_stb_barrier_in_b
#define stb__barrier_out_b sl_imgui_stb_barrier_out_b
#define stb__barrier_out_e sl_imgui_stb_barrier_out_e
#define stb__dout sl_imgui_stb_dout
#define g_CharClassifierIsSeparator_0000_007f sl_imgui_separator_0000_007f
#define g_CharClassifierIsSeparator_3000_300f sl_imgui_separator_3000_300f
