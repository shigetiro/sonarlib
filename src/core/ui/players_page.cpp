// SPDX-License-Identifier: GPL-3.0-or-later
// The Players & Controllers page: seating mode, rumble, player slot assignment (single-player shared + co-op),
// auto-detected controller family with manual override, live interactive button/key remapping, and built-in +
// user-saved presets.
#include "ui/pages.hpp"

#include <sonar/runtime.h>
#include <sonar/settings.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace sonar::ui {
namespace {

const char* kind_name(sl_input_device_kind kind) {
    switch (kind) {
    case SL_INPUT_DEVICE_GAMEPAD: return "Controller";
    case SL_INPUT_DEVICE_KEYBOARD: return "Keyboard";
    case SL_INPUT_DEVICE_MOUSE: return "Mouse";
    }
    return "Device";
}

const char* shown_name(const sl_input_device_info& info) { return info.name[0] ? info.name : kind_name(info.kind); }

uint32_t free_port() {
    const uint32_t ports = sl_input_port_count();
    for (uint32_t p = 0; p < ports; ++p)
        if (sl_input_port_device_count(p) == 0)
            return p;
    return SL_INPUT_PORT_NONE;
}

struct ControlRow {
    uint16_t control;
    const char* label;
    bool keyboard_only; // stick directions (shown for keyboard; gamepads show stick axes or directions)
};

constexpr ControlRow gc_controls[] = {
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_A), "A", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_B), "B", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_X), "X", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_Y), "Y", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_Z), "Z", false},
    {SL_INPUT_CONTROL_TRIGGER(SL_INPUT_GC_TRIGGER_L), "L Trigger", false},
    {SL_INPUT_CONTROL_TRIGGER(SL_INPUT_GC_TRIGGER_R), "R Trigger", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_START), "Start", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_UP), "D-Pad Up", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_DOWN), "D-Pad Down", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_LEFT), "D-Pad Left", false},
    {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_RIGHT), "D-Pad Right", false},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_UP), "Stick Up", true},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_DOWN), "Stick Down", true},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_LEFT), "Stick Left", true},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_RIGHT), "Stick Right", true},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_UP), "C-Stick Up", true},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_DOWN), "C-Stick Down", true},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_LEFT), "C-Stick Left", true},
    {SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_RIGHT), "C-Stick Right", true},
};

const char* control_label(uint16_t control) {
    for (const ControlRow& row : gc_controls)
        if (row.control == control)
            return row.label;
    return "Control";
}

bool source_matches_kind(sl_input_device_kind kind, uint8_t src_kind) {
    if (kind == SL_INPUT_DEVICE_GAMEPAD)
        return src_kind == SL_INPUT_SOURCE_GAMEPAD_BUTTON || src_kind == SL_INPUT_SOURCE_GAMEPAD_AXIS;
    if (kind == SL_INPUT_DEVICE_KEYBOARD)
        return src_kind == SL_INPUT_SOURCE_KEY;
    if (kind == SL_INPUT_DEVICE_MOUSE)
        return src_kind == SL_INPUT_SOURCE_MOUSE_BUTTON;
    return false;
}

void format_binding_for_control(const sl_input_device_info& info, const sl_input_binding* bindings, uint32_t count,
                                uint16_t control, char* out, size_t cap) {
    out[0] = '\0';
    size_t len = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (bindings[i].control != control)
            continue;
        if (!source_matches_kind(info.kind, bindings[i].sources[0].kind))
            continue;
        if (len > 0 && len + 3 < cap) {
            std::memcpy(out + len, " / ", 3);
            len += 3;
            out[len] = '\0';
        }
        char part[48];
        for (uint32_t s = 0; s < SL_INPUT_MAX_COMBO && bindings[i].sources[s].kind != SL_INPUT_SOURCE_NONE; ++s) {
            if (s > 0 && len + 1 < cap)
                out[len++] = '+';
            sl_input_source_label(info.controller_type, bindings[i].sources[s], part, sizeof part);
            const size_t plen = std::strlen(part);
            const size_t copy = len + plen < cap ? plen : (cap > len + 1 ? cap - len - 1 : 0);
            if (copy > 0) {
                std::memcpy(out + len, part, copy);
                len += copy;
            }
            out[len] = '\0';
        }
    }
    if (len == 0)
        std::snprintf(out, cap, "Unbound");
}

} // namespace

void PlayersPage::set_notice(const char* text, bool warn) {
    std::snprintf(notice_, sizeof notice_, "%s", text ? text : "");
    notice_warn_ = warn;
}

bool PlayersPage::take_notice(char (&out)[notice_size], bool& warn) {
    if (!notice_[0])
        return false;
    std::memcpy(out, notice_, sizeof out);
    warn = notice_warn_;
    notice_[0] = '\0';
    return true;
}

void PlayersPage::read() {
    device_count_ = 0;
    total_ = sl_input_device_list(devices_, max_players_devices);
    const uint32_t listed = total_ < max_players_devices ? total_ : max_players_devices;
    for (uint32_t i = 0; i < listed; ++i) {
        sl_input_device_info info{};
        info.struct_size = sizeof info;
        if (sl_input_device_get_info(devices_[i], &info) != SL_OK)
            continue;
        devices_[device_count_] = devices_[i];
        infos_[device_count_++] = info;
    }
    preset_count_ = sl_input_preset_list(SL_INPUT_PROFILE_GAMECUBE, presets_, max_presets);
    if (preset_count_ > max_presets)
        preset_count_ = max_presets;
}

int PlayersPage::find_selected_device() const {
    if (device_count_ == 0)
        return -1;
    for (uint32_t i = 0; i < device_count_; ++i)
        if (devices_[i].id == selected_id_)
            return static_cast<int>(i);
    // Prefer the first gamepad, otherwise the first device (keyboard).
    for (uint32_t i = 0; i < device_count_; ++i)
        if (infos_[i].kind == SL_INPUT_DEVICE_GAMEPAD)
            return static_cast<int>(i);
    return 0;
}

void PlayersPage::load_effective_bindings(int dev_idx, sl_input_binding* out, uint32_t& count) const {
    count = 0;
    if (dev_idx < 0 || static_cast<uint32_t>(dev_idx) >= device_count_)
        return;
    sl_input_profile own = SL_INPUT_PROFILE_NONE;
    const uint32_t own_count = sl_input_device_get_bindings(devices_[dev_idx], &own, out, SL_INPUT_MAX_BINDINGS);
    if (own == SL_INPUT_PROFILE_GAMECUBE && own_count > 0) {
        count = own_count < SL_INPUT_MAX_BINDINGS ? own_count : SL_INPUT_MAX_BINDINGS;
        return;
    }
    const uint32_t port = infos_[dev_idx].port != SL_INPUT_PORT_NONE ? infos_[dev_idx].port : 0;
    const uint32_t port_count = sl_input_port_get_bindings(port, out, SL_INPUT_MAX_BINDINGS);
    if (port_count > 0) {
        count = port_count < SL_INPUT_MAX_BINDINGS ? port_count : SL_INPUT_MAX_BINDINGS;
        return;
    }
    count = sl_input_default_bindings_for_type(SL_INPUT_PROFILE_GAMECUBE, infos_[dev_idx].controller_type,
                                               infos_[dev_idx].kind, out, SL_INPUT_MAX_BINDINGS);
}

void PlayersPage::field(const char* name, const char* text) {
    if (std::strcmp(name, "pl-preset-name") == 0)
        std::snprintf(preset_name_, sizeof preset_name_, "%s", text ? text : "");
}

bool PlayersPage::capture_source(sl_input_source source) {
    if (!capture_active_)
        return false;
    read();
    const int dev_idx = find_selected_device();
    if (dev_idx < 0) {
        capture_active_ = false;
        return false;
    }
    const sl_input_device_info& info = infos_[dev_idx];
    if (!source_matches_kind(info.kind, source.kind)) {
        // Allow keyboard to cancel with Escape; ignore mismatched device events while listening.
        if (source.kind == SL_INPUT_SOURCE_KEY && source.code == SL_INPUT_KEY_ESCAPE) {
            capture_active_ = false;
            set_notice("Rebind cancelled");
            return true;
        }
        return false;
    }
    if (source.kind == SL_INPUT_SOURCE_KEY && source.code == SL_INPUT_KEY_ESCAPE) {
        capture_active_ = false;
        set_notice("Rebind cancelled");
        return true;
    }

    sl_input_binding current[SL_INPUT_MAX_BINDINGS];
    uint32_t current_count = 0;
    load_effective_bindings(dev_idx, current, current_count);

    // Build updated device-specific binding list keeping all other controls intact.
    sl_input_binding updated[SL_INPUT_MAX_BINDINGS];
    uint32_t n = 0;
    for (uint32_t i = 0; i < current_count && n < SL_INPUT_MAX_BINDINGS; ++i) {
        if (!source_matches_kind(info.kind, current[i].sources[0].kind))
            continue;
        if (current[i].control == capture_control_)
            continue;
        updated[n++] = current[i];
    }
    if (n < SL_INPUT_MAX_BINDINGS) {
        sl_input_binding b{};
        b.control = capture_control_;
        b.sources[0] = source;
        updated[n++] = b;
    }
    const sl_result r =
        sl_input_device_set_bindings(devices_[dev_idx], SL_INPUT_PROFILE_GAMECUBE, updated, n, sl_runtime_time_ns());
    capture_active_ = false;
    if (r == SL_OK) {
        char lbl[48], msg[notice_size];
        sl_input_source_label(info.controller_type, source, lbl, sizeof lbl);
        std::snprintf(msg, sizeof msg, "Bound %s to %s", control_label(capture_control_), lbl);
        set_notice(msg);
    } else {
        set_notice("Could not bind that input", true);
    }
    return true;
}

void PlayersPage::write(Markup& m, Snapshot& snapshot, const SettingRules& rules) {
    if (!sl_input_is_initialized()) {
        m.leaf("div", "pl-none", "lines");
        m.raw("<div class=\"line\">Input is not started.</div>");
        return;
    }
    read();
    const uint32_t ports = sl_input_port_count();

    if (capture_active_) {
        m.leaf("div", "pl-listening", "banner");
        m.format("Listening for <b>%s</b> &mdash; press any button, key, or trigger (Esc to cancel)...",
                 control_label(capture_control_));
    }

    // Seating & rumble settings right in the Controllers hub.
    const sl_setting seats_s = sl_settings_find("sonar.input.seats");
    const sl_setting rumble_s = sl_settings_find("sonar.input.rumble");
    if ((seats_s.id && setting_shown(seats_s, rules)) || (rumble_s.id && setting_shown(rumble_s, rules))) {
        m.open("div", "pl-mode", "section");
        m.leaf("h2", nullptr, nullptr);
        m.raw("Mode &amp; rumble");
        m.open("div", nullptr, "rows");
        bool first = true;
        if (seats_s.id && write_setting(m, seats_s, "pl-seats", first, snapshot, rules))
            first = false;
        if (rumble_s.id && write_setting(m, rumble_s, "pl-rumble", first, snapshot, rules))
            first = false;
        m.close();
        m.close();
    }

    // Players overview & swap buttons.
    m.open("div", "pl-players", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Players");
    m.leaf("div", "pl-how", "lines");
    const sl_input_seating seating = sl_input_get_seating();
    m.raw(seating == SL_INPUT_SEATING_SHARED
              ? "<div class=\"line\">Keyboard and Controller 1 share Player 1; extra controllers auto-join co-op.</div>"
          : seating == SL_INPUT_SEATING_PRESS
              ? "<div class=\"line\">Any button makes player 1; then a controller joins with Start, keyboard "
                "with Enter.</div>"
              : "<div class=\"line\">Each controller takes a player as it is plugged in.</div>");
    m.open("div", "pl-players-box", "box");
    m.open("table", "pl-ports", "t");
    m.leaf("tr", "pl-ports-head", nullptr);
    m.raw("<th>Player</th><th>Devices</th>");
    char id[32], value[80];
    for (uint32_t p = 0; p < ports; ++p) {
        std::snprintf(id, sizeof id, "pl-p%u", p);
        m.leaf("tr", id, nullptr);
        m.format("<td>Player %u</td><td%s>", p + 1, sl_input_port_device_count(p) ? "" : " class=\"dim\"");
        bool any = false;
        for (uint32_t i = 0; i < device_count_; ++i) {
            if (infos_[i].port != p)
                continue;
            if (any)
                m.raw(", ");
            m.text(shown_name(infos_[i]));
            any = true;
        }
        if (!any)
            m.raw("None");
        m.raw("</td>");
    }
    m.close();
    m.close();
    if (ports > 1) {
        m.open("div", "pl-swaps", "btns");
        for (uint32_t p = 0; p + 1 < ports; ++p) {
            std::snprintf(id, sizeof id, "pl-swap%u", p);
            std::snprintf(value, sizeof value, "%u", p);
            m.stop("div", id, "btn small", action_stop(StopKind::button, "swap", value));
            m.format("Swap %u and %u", p + 1, p + 2);
        }
        m.close();
    }
    m.close();

    // Devices with auto-detected type, 1-click player slot pills, and Configure selection.
    const int sel_idx = find_selected_device();
    if (sel_idx >= 0)
        selected_id_ = devices_[sel_idx].id;

    m.open("div", "pl-devices", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Devices &amp; assignment");
    if (device_count_ == 0) {
        m.leaf("div", "pl-no-devices", "lines");
        m.raw("<div class=\"line\">No devices connected.</div>");
    } else {
        m.open("div", "pl-devices-box", "box");
        m.open("table", "pl-devs", "t");
        m.leaf("tr", "pl-devs-head", nullptr);
        m.raw("<th>Device</th><th>Type</th><th>Player Slot</th><th></th>");
        for (uint32_t i = 0; i < device_count_; ++i) {
            const sl_input_device_info& info = infos_[i];
            std::snprintf(id, sizeof id, "pl-d%u", i);
            std::snprintf(value, sizeof value, "%u", i);
            m.stop("tr", id, static_cast<int>(i) == sel_idx ? "pick sel" : "pick",
                   action_stop(StopKind::button, "seat", value));
            m.raw("<td>");
            m.text(shown_name(info));
            m.raw("</td><td>");
            if (info.kind == SL_INPUT_DEVICE_GAMEPAD) {
                m.raw("<span class=\"tag accent\">");
                m.text(sl_input_controller_type_name(info.controller_type));
                m.raw("</span>");
            } else {
                m.format("<span class=\"dim\">%s</span>", kind_name(info.kind));
            }
            m.raw("</td><td><span class=\"btns\">");
            // Direct 1-click player slot pills: Off, P1..P4.
            const uint32_t shown_ports = ports < 4 ? ports : 4;
            for (uint32_t p = 0; p < shown_ports; ++p) {
                const bool active = info.port == p;
                m.format("<span class=\"btn small%s\" data-act=\"assign\" data-v=\"%u:%u\">P%u</span>",
                         active ? " active" : "", i, p, p + 1);
            }
            const bool unseated = info.port == SL_INPUT_PORT_NONE;
            m.format("<span class=\"btn small%s\" data-act=\"assign\" data-v=\"%u:off\">Off</span>",
                     unseated ? " active" : "", i);
            m.raw("</span></td><td>");
            m.format("<span class=\"btn small%s\" data-act=\"select-dev\" data-v=\"%u\">Map</span>",
                     static_cast<int>(i) == sel_idx ? " primary" : "", i);
            m.raw("</td>");
        }
        m.close();
        m.close();
        if (total_ > device_count_) {
            m.leaf("div", "pl-more", "lines");
            m.format("<div class=\"line\">%u more not listed.</div>", total_ - device_count_);
        }
    }
    m.close();

    if (sel_idx < 0)
        return;

    const sl_input_device_info& sel = infos_[sel_idx];

    // Controller type selector (for gamepads) + Presets bar.
    m.open("div", "pl-config", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Mapping &amp; presets &mdash; ");
    m.text(shown_name(sel));

    if (sel.kind == SL_INPUT_DEVICE_GAMEPAD) {
        m.open("div", "pl-type-row", "rows");
        m.leaf("div", "pl-type-ctrl", "row first");
        m.raw("<div class=\"lbl\"><span class=\"name\">Controller type</span><span class=\"note\">Auto: ");
        m.text(sl_input_controller_type_name(sel.detected_type));
        m.raw("</span></div><div class=\"ctl\"><div class=\"btns\">");
        struct TypeOpt {
            sl_input_controller_type type;
            const char* label;
        };
        static constexpr TypeOpt types[] = {
            {SL_INPUT_CONTROLLER_UNKNOWN, "Auto"},   {SL_INPUT_CONTROLLER_XBOX, "Xbox"},
            {SL_INPUT_CONTROLLER_PLAYSTATION, "PS"}, {SL_INPUT_CONTROLLER_NINTENDO_SWITCH, "Switch"},
            {SL_INPUT_CONTROLLER_GAMECUBE, "GC"},    {SL_INPUT_CONTROLLER_GENERIC, "Generic"},
        };
        for (const TypeOpt& t : types) {
            const bool active = (t.type == SL_INPUT_CONTROLLER_UNKNOWN && sel.controller_type == sel.detected_type) ||
                                (t.type != SL_INPUT_CONTROLLER_UNKNOWN && sel.controller_type == t.type);
            m.format("<span class=\"btn small%s\" data-act=\"set-type\" data-v=\"%u\">%s</span>",
                     active ? " active" : "", static_cast<unsigned>(t.type), t.label);
        }
        m.raw("</div></div>");
        m.close();
    }

    // Presets list & save bar.
    m.open("div", "pl-presets-box", "rows");
    m.leaf("div", "pl-preset-load", "row first");
    m.raw("<div class=\"lbl\"><span class=\"name\">Load preset</span></div><div class=\"ctl\"><div class=\"btns\">");
    for (uint32_t i = 0; i < preset_count_; ++i) {
        const sl_input_preset_info& p = presets_[i];
        // Show presets relevant to this device kind (or user presets with device_kind == 0).
        if (p.device_kind != 0 && p.device_kind != sel.kind)
            continue;
        m.raw("<span class=\"btn small\" data-act=\"load-preset\" data-v=\"");
        m.text(p.name);
        m.raw("\">");
        m.text(p.name);
        m.raw("</span>");
        if (!p.builtin) {
            m.raw("<span class=\"btn small danger\" data-act=\"del-preset\" data-v=\"");
            m.text(p.name);
            m.raw("\">&#x00D7;</span>");
        }
    }
    m.raw("</div></div>");

    m.stop("div", "pl-preset-save-row", "field-row", action_stop(StopKind::field, "", "pl-preset-in"));
    m.raw("<span class=\"k\">Save preset</span><input type=\"text\" class=\"field\" id=\"pl-preset-in\" "
          "data-field=\"pl-preset-name\" value=\"");
    m.text(preset_name_);
    m.raw("\"/><span class=\"btn small primary\" data-act=\"save-preset\" data-v=\"\">Save</span>"
          "<span class=\"btn small\" data-act=\"reset-binds\" data-v=\"\">Reset Defaults</span>");
    m.close();

    // Interactive Button / Key Remapping Table.
    sl_input_binding effective[SL_INPUT_MAX_BINDINGS];
    uint32_t effective_count = 0;
    load_effective_bindings(sel_idx, effective, effective_count);

    m.open("div", "pl-binds-box", "box");
    m.open("table", "pl-binds", "t");
    m.leaf("tr", "pl-binds-head", nullptr);
    m.raw("<th>Control</th><th>Current Binding</th><th></th>");
    char binding_text[96];
    for (uint32_t c = 0; c < std::size(gc_controls); ++c) {
        const ControlRow& row = gc_controls[c];
        if (row.keyboard_only && sel.kind == SL_INPUT_DEVICE_GAMEPAD)
            continue;
        const bool listening = capture_active_ && capture_control_ == row.control;
        format_binding_for_control(sel, effective, effective_count, row.control, binding_text, sizeof binding_text);
        std::snprintf(id, sizeof id, "pl-b%u", c);
        std::snprintf(value, sizeof value, "%u", static_cast<unsigned>(row.control));
        m.stop("tr", id, listening ? "pick sel" : "pick", action_stop(StopKind::button, "rebind", value));
        m.raw("<td>");
        m.text(row.label);
        m.raw("</td><td><span class=\"bind-key");
        if (listening)
            m.raw(" listening");
        m.raw("\">");
        m.text(listening ? "Press input..." : binding_text);
        m.raw("</span></td><td>");
        m.format("<span class=\"btn small\" data-act=\"rebind\" data-v=\"%u\">%s</span>",
                 static_cast<unsigned>(row.control), listening ? "Cancel" : "Bind");
        m.raw("</td>");
    }
    m.close();
    m.close();
    m.close();
}

bool PlayersPage::act(const char* act, const char* value) {
    if (!sl_input_is_initialized())
        return std::strcmp(act, "swap") == 0 || std::strcmp(act, "seat") == 0;
    read();
    const uint64_t now = sl_runtime_time_ns();
    if (std::strcmp(act, "swap") == 0) {
        const uint32_t index = static_cast<uint32_t>(std::strtoul(value ? value : "", nullptr, 10));
        (void)sl_input_port_swap(index, index + 1, now);
        return true;
    }
    if (std::strcmp(act, "seat") == 0) {
        const uint32_t index = static_cast<uint32_t>(std::strtoul(value ? value : "", nullptr, 10));
        if (index >= device_count_)
            return true;
        sl_input_device_info info{};
        info.struct_size = sizeof info;
        if (sl_input_device_get_info(devices_[index], &info) != SL_OK)
            return true;
        if (info.port != SL_INPUT_PORT_NONE) {
            (void)sl_input_device_set_port(devices_[index], SL_INPUT_PORT_NONE, now);
            return true;
        }
        const uint32_t port = free_port();
        if (port == SL_INPUT_PORT_NONE)
            return true;
        (void)sl_input_device_set_port(devices_[index], port, now);
        if (info.kind != SL_INPUT_DEVICE_GAMEPAD)
            for (uint32_t i = 0; i < device_count_; ++i)
                if (i != index && infos_[i].kind != SL_INPUT_DEVICE_GAMEPAD &&
                    sl_input_device_get_port(devices_[i]) == SL_INPUT_PORT_NONE)
                    (void)sl_input_device_set_port(devices_[i], port, now);
        return true;
    }
    if (std::strcmp(act, "assign") == 0 && value) {
        const char* colon = std::strchr(value, ':');
        if (!colon)
            return true;
        const uint32_t index = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        if (index >= device_count_)
            return true;
        const char* target = colon + 1;
        const uint32_t port = std::strcmp(target, "off") == 0
                                  ? SL_INPUT_PORT_NONE
                                  : static_cast<uint32_t>(std::strtoul(target, nullptr, 10));
        if (sl_input_device_set_port(devices_[index], port, now) == SL_OK) {
            char msg[notice_size];
            if (port == SL_INPUT_PORT_NONE)
                std::snprintf(msg, sizeof msg, "%s unassigned", shown_name(infos_[index]));
            else
                std::snprintf(msg, sizeof msg, "%s assigned to Player %u", shown_name(infos_[index]), port + 1);
            set_notice(msg);
        }
        return true;
    }
    if (std::strcmp(act, "select-dev") == 0) {
        const uint32_t index = static_cast<uint32_t>(std::strtoul(value ? value : "", nullptr, 10));
        if (index < device_count_) {
            selected_id_ = devices_[index].id;
            capture_active_ = false;
        }
        return true;
    }
    if (std::strcmp(act, "set-type") == 0) {
        const int sel = find_selected_device();
        if (sel >= 0) {
            const auto type = static_cast<sl_input_controller_type>(std::strtoul(value ? value : "0", nullptr, 10));
            if (sl_input_device_set_controller_type(devices_[sel], type) == SL_OK) {
                char msg[notice_size];
                std::snprintf(msg, sizeof msg, "Controller type: %s",
                              type == SL_INPUT_CONTROLLER_UNKNOWN ? "Auto" : sl_input_controller_type_name(type));
                set_notice(msg);
            }
        }
        return true;
    }
    if (std::strcmp(act, "rebind") == 0) {
        const uint16_t ctrl = static_cast<uint16_t>(std::strtoul(value ? value : "0", nullptr, 10));
        if (capture_active_ && capture_control_ == ctrl) {
            capture_active_ = false;
        } else {
            capture_active_ = true;
            capture_control_ = ctrl;
        }
        return true;
    }
    if (std::strcmp(act, "load-preset") == 0 && value && value[0]) {
        const int sel = find_selected_device();
        if (sel >= 0) {
            const sl_result r = sl_input_device_apply_preset(devices_[sel], value, now);
            char msg[notice_size];
            if (r == SL_OK)
                std::snprintf(msg, sizeof msg, "Loaded preset: %s", value);
            else
                std::snprintf(msg, sizeof msg, "Preset failed: %s", sl_result_string(r));
            set_notice(msg, r != SL_OK);
        }
        return true;
    }
    if (std::strcmp(act, "save-preset") == 0) {
        const int sel = find_selected_device();
        if (sel < 0 || !preset_name_[0]) {
            set_notice("Enter a preset name first", true);
            return true;
        }
        sl_input_binding binds[SL_INPUT_MAX_BINDINGS];
        uint32_t count = 0;
        load_effective_bindings(sel, binds, count);
        // Save only bindings belonging to this device kind so presets stay clean and portable.
        sl_input_binding filtered[SL_INPUT_MAX_BINDINGS];
        uint32_t n = 0;
        for (uint32_t i = 0; i < count && n < SL_INPUT_MAX_BINDINGS; ++i)
            if (source_matches_kind(infos_[sel].kind, binds[i].sources[0].kind))
                filtered[n++] = binds[i];
        const sl_result r = sl_input_preset_save(preset_name_, SL_INPUT_PROFILE_GAMECUBE, filtered, n);
        char msg[notice_size];
        if (r == SL_OK)
            std::snprintf(msg, sizeof msg, "Saved preset: %s", preset_name_);
        else
            std::snprintf(msg, sizeof msg, "Save failed: %s", sl_result_string(r));
        set_notice(msg, r != SL_OK);
        return true;
    }
    if (std::strcmp(act, "del-preset") == 0 && value && value[0]) {
        const sl_result r = sl_input_preset_delete(value);
        char msg[notice_size];
        if (r == SL_OK)
            std::snprintf(msg, sizeof msg, "Deleted preset: %s", value);
        else
            std::snprintf(msg, sizeof msg, "Delete failed: %s", sl_result_string(r));
        set_notice(msg, r != SL_OK);
        return true;
    }
    if (std::strcmp(act, "reset-binds") == 0) {
        const int sel = find_selected_device();
        if (sel >= 0) {
            const sl_result r = sl_input_device_reset_bindings(devices_[sel], now);
            set_notice(r == SL_OK ? "Reset bindings to controller defaults" : "Reset failed", r != SL_OK);
        }
        return true;
    }
    return false;
}

} // namespace sonar::ui
