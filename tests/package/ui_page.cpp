// The overlay's ImGui, built against the installed headers and sonarlib's ImGui configuration.
#include <sonar/ui_imgui.hpp>

#include <cstring>

extern "C" int package_test_ui_page(void) { return std::strcmp(ImGui::GetVersion(), IMGUI_VERSION) == 0 ? 0 : 1; }
