// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/script.hpp"

#include <charconv>

namespace sonar::input {
namespace {

struct Name {
    const char* name;
    uint16_t code;
};

constexpr Name gamepad_buttons[] = {
    {"south", SL_INPUT_GAMEPAD_SOUTH},
    {"east", SL_INPUT_GAMEPAD_EAST},
    {"west", SL_INPUT_GAMEPAD_WEST},
    {"north", SL_INPUT_GAMEPAD_NORTH},
    {"back", SL_INPUT_GAMEPAD_BACK},
    {"guide", SL_INPUT_GAMEPAD_GUIDE},
    {"start", SL_INPUT_GAMEPAD_START},
    {"left-stick", SL_INPUT_GAMEPAD_LEFT_STICK},
    {"right-stick", SL_INPUT_GAMEPAD_RIGHT_STICK},
    {"left-shoulder", SL_INPUT_GAMEPAD_LEFT_SHOULDER},
    {"right-shoulder", SL_INPUT_GAMEPAD_RIGHT_SHOULDER},
    {"dpad-up", SL_INPUT_GAMEPAD_DPAD_UP},
    {"dpad-down", SL_INPUT_GAMEPAD_DPAD_DOWN},
    {"dpad-left", SL_INPUT_GAMEPAD_DPAD_LEFT},
    {"dpad-right", SL_INPUT_GAMEPAD_DPAD_RIGHT},
};

constexpr Name keys[] = {
    {"a", SL_INPUT_KEY_A},         {"d", SL_INPUT_KEY_D},           {"e", SL_INPUT_KEY_E},
    {"i", SL_INPUT_KEY_I},         {"j", SL_INPUT_KEY_J},           {"k", SL_INPUT_KEY_K},
    {"l", SL_INPUT_KEY_L},         {"q", SL_INPUT_KEY_Q},           {"r", SL_INPUT_KEY_R},
    {"s", SL_INPUT_KEY_S},         {"w", SL_INPUT_KEY_W},           {"1", SL_INPUT_KEY_1},
    {"3", SL_INPUT_KEY_3},         {"return", SL_INPUT_KEY_RETURN}, {"space", SL_INPUT_KEY_SPACE},
    {"right", SL_INPUT_KEY_RIGHT}, {"left", SL_INPUT_KEY_LEFT},     {"down", SL_INPUT_KEY_DOWN},
    {"up", SL_INPUT_KEY_UP},       {"lshift", SL_INPUT_KEY_LSHIFT},
};

constexpr Name gamepad_axes[] = {
    {"left-x", SL_INPUT_GAMEPAD_LEFT_X},
    {"left-y", SL_INPUT_GAMEPAD_LEFT_Y},
    {"right-x", SL_INPUT_GAMEPAD_RIGHT_X},
    {"right-y", SL_INPUT_GAMEPAD_RIGHT_Y},
    {"left-trigger", SL_INPUT_GAMEPAD_LEFT_TRIGGER},
    {"right-trigger", SL_INPUT_GAMEPAD_RIGHT_TRIGGER},
};

template <size_t N>
bool find_name(const Name (&names)[N], std::string_view name, uint16_t& code) {
    for (const Name& n : names)
        if (name == n.name) {
            code = n.code;
            return true;
        }
    return false;
}

bool space(char c) { return c == ' ' || c == '\t'; }

std::string_view trim(std::string_view s) {
    while (!s.empty() && space(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && space(s.back()))
        s.remove_suffix(1);
    return s;
}

// The next space-separated word of `rest`, taken off it; empty at the end.
std::string_view word(std::string_view& rest) {
    rest = trim(rest);
    size_t n = 0;
    while (n < rest.size() && !space(rest[n]))
        ++n;
    const std::string_view w = rest.substr(0, n);
    rest.remove_prefix(n);
    return w;
}

template <class T>
bool number(std::string_view s, T& out) {
    if (s.empty() || s.front() == '+')
        return false;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && end == s.data() + s.size();
}

// One line's step, given the devices the lines before added (none for a slot not added).
const char* parse_line(std::string_view line, const sl_input_device_kind* added, ScriptStep& step) {
    std::string_view rest = line;
    if (!number(word(rest), step.retrace))
        return "the retrace is not a number";
    const std::string_view device = word(rest);
    if (device == "set") {
        rest = trim(rest);
        const size_t eq = rest.find('=');
        if (eq == std::string_view::npos)
            return "set takes key=value";
        step.kind = ScriptStep::set;
        step.key = trim(rest.substr(0, eq));
        step.text = trim(rest.substr(eq + 1));
        for (const char c : step.key)
            if (space(c))
                return "set takes key=value";
        return step.key.empty() ? "set takes key=value" : nullptr;
    }
    if (device == "close") {
        step.kind = ScriptStep::close;
        return word(rest).empty() ? nullptr : "close takes nothing after it";
    }
    if (!number(device, step.device) || step.device >= script_devices)
        return "the device is not 0 to 15";
    const sl_input_device_kind kind = added[step.device];
    const std::string_view verb = word(rest);
    const char* refused = nullptr;
    if (verb == "add") {
        const std::string_view what = word(rest);
        step.kind = ScriptStep::add;
        if (what == "gamepad")
            step.device_kind = SL_INPUT_DEVICE_GAMEPAD;
        else if (what == "keyboard")
            step.device_kind = SL_INPUT_DEVICE_KEYBOARD;
        else
            return "add takes gamepad or keyboard";
        if (kind != 0)
            return "the device is already added";
    } else if (kind == 0) {
        return verb == "remove" || verb == "press" || verb == "release" || verb == "axis" ? "the device is not added"
                                                                                          : "unknown step";
    } else if (verb == "remove") {
        step.kind = ScriptStep::remove;
    } else if (verb == "press" || verb == "release") {
        const std::string_view control = word(rest);
        step.kind = ScriptStep::event;
        step.value = verb == "press" ? 1 : 0;
        if (kind == SL_INPUT_DEVICE_GAMEPAD) {
            step.event_type = SL_INPUT_EVENT_GAMEPAD_BUTTON;
            refused = find_name(gamepad_buttons, control, step.code) ? nullptr : "unknown control";
        } else {
            step.event_type = SL_INPUT_EVENT_KEY;
            refused = find_name(keys, control, step.code) ? nullptr : "unknown control";
        }
    } else if (verb == "axis") {
        if (kind != SL_INPUT_DEVICE_GAMEPAD)
            return "a keyboard has no axes";
        step.kind = ScriptStep::event;
        step.event_type = SL_INPUT_EVENT_GAMEPAD_AXIS;
        if (!find_name(gamepad_axes, word(rest), step.code))
            return "unknown axis";
        if (!number(word(rest), step.value))
            return "the axis value is not a number";
        const bool trigger = step.code == SL_INPUT_GAMEPAD_LEFT_TRIGGER || step.code == SL_INPUT_GAMEPAD_RIGHT_TRIGGER;
        if (step.value < (trigger ? 0 : -32768) || step.value > 32767)
            return "the axis value is out of range";
    } else {
        return "unknown step";
    }
    if (refused)
        return refused;
    return trim(rest).empty() ? nullptr : "the line goes on past its step";
}

} // namespace

sl_result parse_script(std::string_view text, Vector<ScriptStep>& out, ScriptError& error) {
    out.clear();
    sl_input_device_kind added[script_devices] = {};
    uint64_t last = 0;
    uint32_t line_number = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        ++line_number;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        line = trim(line.substr(0, line.find('#')));
        if (line.empty())
            continue;
        ScriptStep step;
        step.line = line_number;
        const char* refused = parse_line(line, added, step);
        if (!refused && step.retrace < last)
            refused = "the retrace is before the line before's";
        if (refused) {
            error = {line_number, refused};
            return SL_ERROR_INVALID_ARGUMENT;
        }
        last = step.retrace;
        if (step.kind == ScriptStep::add)
            added[step.device] = step.device_kind;
        else if (step.kind == ScriptStep::remove)
            added[step.device] = sl_input_device_kind{}; // none
        if (!out.push_back(step))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    return SL_OK;
}

} // namespace sonar::input
