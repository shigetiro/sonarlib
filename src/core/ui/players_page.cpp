// SPDX-License-Identifier: GPL-3.0-or-later
// The Players page: input's ports as the game's players, each with its devices, and every device with its player.
//
// The devices are read as the page writes, each frame it shows: input's list and infos are copies of a few small
// records, with no allocation. A move goes to input at the runtime's time, as a player's own would.
#include "ui/pages.hpp"

#include <sonar/runtime.h>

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

// The lowest port with no device, or SL_INPUT_PORT_NONE.
uint32_t free_port() {
    const uint32_t ports = sl_input_port_count();
    for (uint32_t p = 0; p < ports; ++p)
        if (sl_input_port_device_count(p) == 0)
            return p;
    return SL_INPUT_PORT_NONE;
}

} // namespace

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
}

void PlayersPage::write(Markup& m) {
    if (!sl_input_is_initialized()) {
        m.leaf("div", "pl-none", "lines");
        m.raw("<div class=\"line\">Input is not started.</div>");
        return;
    }
    read();
    const uint32_t ports = sl_input_port_count();

    // The players: each port's devices in the order they were added, or none.
    m.open("div", "pl-players", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Players");
    m.leaf("div", "pl-how", "lines");
    m.raw(sl_input_get_seating() == SL_INPUT_SEATING_PRESS
              ? "<div class=\"line\">Any button makes player 1; then a controller joins with Start, the keyboard "
                "with Enter.</div>"
              : "<div class=\"line\">Each controller takes a player as it is plugged in.</div>");
    m.open("div", "pl-players-box", "box");
    m.open("table", "pl-ports", "t");
    m.leaf("tr", "pl-ports-head", nullptr);
    m.raw("<th>Player</th><th>Devices</th>");
    char id[24], value[16];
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

    // The devices: each with its player, and Join or Leave.
    m.open("div", "pl-devices", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Devices");
    if (device_count_ == 0) {
        m.leaf("div", "pl-no-devices", "lines");
        m.raw("<div class=\"line\">No devices.</div>");
    } else {
        m.open("div", "pl-devices-box", "box");
        m.open("table", "pl-devs", "t");
        m.leaf("tr", "pl-devs-head", nullptr);
        m.raw("<th>Device</th><th>Kind</th><th>Player</th><th></th>");
        for (uint32_t i = 0; i < device_count_; ++i) {
            const sl_input_device_info& info = infos_[i];
            std::snprintf(id, sizeof id, "pl-d%u", i);
            std::snprintf(value, sizeof value, "%u", i);
            m.stop("tr", id, "pick", action_stop(StopKind::button, "seat", value));
            m.raw("<td>");
            m.text(shown_name(info));
            m.format("</td><td class=\"dim\">%s</td>", kind_name(info.kind));
            if (info.port != SL_INPUT_PORT_NONE)
                m.format("<td class=\"n\">%u</td><td><span class=\"btn small\">Leave</span></td>", info.port + 1);
            else
                m.raw("<td class=\"n dim\">-</td><td><span class=\"btn small\">Join</span></td>");
        }
        m.close();
        m.close();
        if (total_ > device_count_) {
            m.leaf("div", "pl-more", "lines");
            m.format("<div class=\"line\">%u more not listed.</div>", total_ - device_count_);
        }
    }
    m.close();
}

bool PlayersPage::act(const char* act, const char* value) {
    if (!sl_input_is_initialized())
        return std::strcmp(act, "swap") == 0 || std::strcmp(act, "seat") == 0;
    const uint32_t index = static_cast<uint32_t>(std::strtoul(value ? value : "", nullptr, 10));
    const uint64_t now = sl_runtime_time_ns();
    if (std::strcmp(act, "swap") == 0) {
        (void)sl_input_port_swap(index, index + 1, now);
        return true;
    }
    if (std::strcmp(act, "seat") == 0) {
        if (index >= device_count_)
            return true;
        sl_input_device_info info{};
        info.struct_size = sizeof info;
        if (sl_input_device_get_info(devices_[index], &info) != SL_OK)
            return true; // gone since the page was written
        if (info.port != SL_INPUT_PORT_NONE) {
            (void)sl_input_device_set_port(devices_[index], SL_INPUT_PORT_NONE, now);
            return true;
        }
        const uint32_t port = free_port();
        if (port == SL_INPUT_PORT_NONE)
            return true;
        (void)sl_input_device_set_port(devices_[index], port, now);
        // A keyboard or mouse brings the others without a port, as a press of Enter does.
        if (info.kind != SL_INPUT_DEVICE_GAMEPAD)
            for (uint32_t i = 0; i < device_count_; ++i)
                if (i != index && infos_[i].kind != SL_INPUT_DEVICE_GAMEPAD &&
                    sl_input_device_get_port(devices_[i]) == SL_INPUT_PORT_NONE)
                    (void)sl_input_device_set_port(devices_[i], port, now);
        return true;
    }
    return false;
}

} // namespace sonar::ui
