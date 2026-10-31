// Setting widgets and the Settings page.
#include "ui/pages.hpp"

#include <imgui.h>
#include <sonar_imgui_hooks.h>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace sonar::ui {
namespace {

// Ranges a slider covers; wider ones get a number field, since a slider could not reach each value.
constexpr int64_t max_int_slider_range = 100000;
constexpr double max_float_slider_range = 1e9;

bool int_slider(const sl_setting_info& info) {
    return info.min_int > INT64_MIN && info.max_int < INT64_MAX && info.max_int - info.min_int <= max_int_slider_range;
}

bool float_slider(const sl_setting_info& info) {
    return std::isfinite(info.min_float) && std::isfinite(info.max_float) &&
           info.max_float - info.min_float <= max_float_slider_range;
}

constexpr const char sim_note[] = "Changes the simulation: applies at the next tick boundary.";

} // namespace

void SettingWidgets::draw(sl_setting setting) {
    sl_setting_info info;
    if (sl_settings_get_info(setting, &info) != SL_OK || (info.flags & SL_SETTING_HIDDEN))
        return;
    const bool sim = info.apply == SL_SETTING_APPLY_TICK;
    // "###key": the widget's id is the key's, whatever its label shows.
    std::snprintf(label_, sizeof label_, "%s%s###%s", info.label[0] ? info.label : info.key, sim ? " [sim]" : "",
                  info.key);

    switch (info.type) {
    case SL_SETTING_BOOL: {
        bool value = info.target_int != 0;
        if (ImGui::Checkbox(label_, &value))
            (void)sl_settings_set_bool(setting, value ? 1 : 0);
        break;
    }
    case SL_SETTING_INT: {
        int64_t value = info.target_int;
        bool changed;
        if (int_slider(info))
            changed = ImGui::SliderScalar(label_, ImGuiDataType_S64, &value, &info.min_int, &info.max_int);
        else {
            const int64_t step = 1;
            changed = ImGui::InputScalar(label_, ImGuiDataType_S64, &value, &step);
        }
        if (changed)
            (void)sl_settings_set_int(setting, value < info.min_int   ? info.min_int
                                               : value > info.max_int ? info.max_int
                                                                      : value);
        break;
    }
    case SL_SETTING_FLOAT: {
        double value = info.target_float;
        bool changed;
        if (float_slider(info))
            changed =
                ImGui::SliderScalar(label_, ImGuiDataType_Double, &value, &info.min_float, &info.max_float, "%.3f");
        else
            changed = ImGui::InputDouble(label_, &value, 0.0, 0.0, "%.3f");
        if (changed && std::isfinite(value))
            (void)sl_settings_set_float(setting, value < info.min_float   ? info.min_float
                                                 : value > info.max_float ? info.max_float
                                                                          : value);
        break;
    }
    case SL_SETTING_CHOICE: {
        const uint32_t current = static_cast<uint32_t>(info.target_int);
        const char* preview = sl_settings_choice_name(setting, current);
        sl_imgui_label_next(label_); // ImGui gives the hooks no label for a combo
        if (ImGui::BeginCombo(label_, preview ? preview : "")) {
            for (uint32_t i = 0; i < info.choice_count; ++i) {
                const bool selected = i == current;
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(sl_settings_choice_name(setting, i), selected))
                    (void)sl_settings_set_choice(setting, i);
                if (selected)
                    ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        break;
    }
    case SL_SETTING_STRING: draw_string(setting, label_); break;
    }

    if ((info.help[0] || sim) && ImGui::BeginItemTooltip()) {
        if (info.help[0])
            ImGui::TextUnformatted(info.help);
        if (sim)
            ImGui::TextDisabled("%s", sim_note);
        ImGui::EndTooltip();
    }
    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Reset to default"))
            (void)sl_settings_reset(setting);
        ImGui::EndPopup();
    }
    if (info.pending) {
        ImGui::SameLine();
        ImGui::TextDisabled("(pending)");
    }
    if (info.overridden) {
        ImGui::SameLine();
        ImGui::TextDisabled("(command line)");
    }
}

// A string field edits a copy of the value and stores it when the edit ends, so a setting changes once per edit
// rather than once per character.
void SettingWidgets::draw_string(sl_setting setting, const char* label) {
    const bool editing = edit_setting_ == setting.id;
    if (!editing && sl_settings_get_string(setting, text_, sizeof text_, nullptr) != SL_OK)
        std::snprintf(text_, sizeof text_, "%s", "");
    char* buffer = editing ? edit_ : text_;
    ImGui::InputText(label, buffer, sizeof text_);
    if (ImGui::IsItemActivated() && !editing) {
        std::memcpy(edit_, text_, sizeof edit_);
        edit_setting_ = setting.id;
    }
    if (ImGui::IsItemDeactivatedAfterEdit())
        (void)sl_settings_set_string(setting, buffer);
    if (ImGui::IsItemDeactivated() && edit_setting_ == setting.id)
        edit_setting_ = 0;
}

bool SettingsPage::rebuild(uint32_t count) {
    ids_.clear();
    groups_.clear();
    if (!ids_.reserve(count))
        return false;
    // Groups in order of first registration, counting their settings.
    for (uint32_t i = 0; i < count; ++i) {
        const sl_setting setting = sl_settings_at(i);
        sl_setting_info info;
        if (sl_settings_get_info(setting, &info) != SL_OK || (info.flags & SL_SETTING_HIDDEN) ||
            std::strncmp(info.key, "sonar.", 6) != 0)
            continue;
        const char* segment = info.key + 6;
        const char* dot = std::strchr(segment, '.');
        const size_t length = dot ? static_cast<size_t>(dot - segment) : std::strlen(segment);
        Group* group = nullptr;
        for (Group& g : groups_)
            if (std::strlen(g.name) == length && std::strncmp(g.name, segment, length) == 0)
                group = &g;
        if (!group) {
            group = groups_.emplace_back();
            if (!group)
                return false;
            std::memcpy(group->name, segment, length);
            group->name[length] = '\0';
            group->first = 0;
            group->count = 0;
        }
        ++group->count;
        (void)ids_.push_back(setting); // reserved
    }
    // Order ids_ by group, keeping registration order within each: a counting sort through a second pass.
    uint32_t first = 0;
    for (Group& g : groups_) {
        g.first = first;
        first += g.count;
        g.count = 0;
    }
    Vector<sl_setting> sorted;
    if (!sorted.resize(ids_.size()))
        return false;
    for (const sl_setting setting : ids_) {
        sl_setting_info info;
        (void)sl_settings_get_info(setting, &info);
        const char* segment = info.key + 6;
        for (Group& g : groups_) {
            const size_t length = std::strlen(g.name);
            if (std::strncmp(g.name, segment, length) == 0 && (segment[length] == '.' || segment[length] == '\0')) {
                sorted[g.first + g.count++] = setting;
                break;
            }
        }
    }
    ids_ = std::move(sorted);
    return true;
}

void SettingsPage::draw(SettingWidgets& widgets) {
    const uint32_t count = sl_settings_count();
    if (count != seen_count_) {
        if (!rebuild(count)) {
            ImGui::TextDisabled("Out of memory.");
            return;
        }
        seen_count_ = count;
    }
    if (groups_.empty())
        ImGui::TextDisabled("No settings.");
    for (const Group& group : groups_) {
        char title[SL_SETTINGS_MAX_KEY];
        std::snprintf(title, sizeof title, "%s", group.name);
        title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));
        ImGui::SeparatorText(title);
        for (uint32_t i = 0; i < group.count; ++i)
            widgets.draw(ids_[group.first + i]);
    }
}

} // namespace sonar::ui
