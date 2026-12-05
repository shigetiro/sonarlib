// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/bindings.hpp"

#include <cmath>

namespace sonar::input {
namespace {

// An axis counts as a held button from halfway in its direction.
constexpr double axis_button_threshold = 0.5;

enum class ControlClass { invalid, button, stick, stick_dir, trigger };

ControlClass control_class(uint16_t control) {
    if (control < 64)
        return ControlClass::button;
    switch (control & 0xff00u) {
    case 0x100: return (control & 0xffu) < SL_INPUT_MAX_STICKS ? ControlClass::stick : ControlClass::invalid;
    case 0x200: return (control & 0xffu) < SL_INPUT_MAX_STICKS * 4 ? ControlClass::stick_dir : ControlClass::invalid;
    case 0x300: return (control & 0xffu) < SL_INPUT_MAX_TRIGGERS ? ControlClass::trigger : ControlClass::invalid;
    default: return ControlClass::invalid;
    }
}

bool source_valid(const sl_input_source& source) {
    switch (source.kind) {
    case SL_INPUT_SOURCE_GAMEPAD_BUTTON: return source.code < SL_INPUT_GAMEPAD_BUTTON_COUNT;
    case SL_INPUT_SOURCE_GAMEPAD_AXIS: return source.code < SL_INPUT_GAMEPAD_AXIS_COUNT;
    case SL_INPUT_SOURCE_KEY: return source.code < SL_INPUT_KEY_COUNT;
    case SL_INPUT_SOURCE_MOUSE_BUTTON: return source.code < 32;
    default: return false;
    }
}

double direction(const sl_input_source& source) { return source.direction < 0 ? -1.0 : 1.0; }

// The source's value on this device: an axis's signed fraction (in its direction), or 1 while a button is held.
// Sources of another kind of device read 0.
double source_value(sl_input_device_kind kind, const DeviceRaw& raw, const sl_input_source& source) {
    switch (source.kind) {
    case SL_INPUT_SOURCE_GAMEPAD_BUTTON:
        return kind == SL_INPUT_DEVICE_GAMEPAD && (raw.buttons >> source.code) & 1u ? 1.0 : 0.0;
    case SL_INPUT_SOURCE_GAMEPAD_AXIS:
        return kind == SL_INPUT_DEVICE_GAMEPAD ? normalize_axis(raw.axes[source.code]) * direction(source) : 0.0;
    case SL_INPUT_SOURCE_KEY:
        return kind == SL_INPUT_DEVICE_KEYBOARD && (raw.keys[source.code / 64] >> (source.code % 64)) & 1u ? 1.0 : 0.0;
    case SL_INPUT_SOURCE_MOUSE_BUTTON:
        return kind == SL_INPUT_DEVICE_MOUSE && (raw.mouse >> source.code) & 1u ? 1.0 : 0.0;
    default: return 0.0;
    }
}

// Every source given is held. A binding with no source is never active.
bool sources_held(sl_input_device_kind kind, const DeviceRaw& raw, const sl_input_binding& binding) {
    bool any = false;
    for (const sl_input_source& source : binding.sources) {
        if (source.kind == SL_INPUT_SOURCE_NONE)
            continue;
        any = true;
        if (source_value(kind, raw, source) < axis_button_threshold)
            return false;
    }
    return any;
}

} // namespace

void PortSettings::reset(const ProfileDesc* desc) noexcept {
    profile = desc;
    binding_count = 0;
    for (uint32_t i = 0; i < SL_INPUT_MAX_STICKS; ++i)
        sticks[i] = desc ? desc->stick_defaults[i] : StickSettings{};
    for (uint32_t i = 0; i < SL_INPUT_MAX_TRIGGERS; ++i)
        triggers[i] = desc ? desc->trigger_defaults[i] : TriggerSettings{};
    if (!desc)
        return;
    for (uint32_t i = 0; i < desc->default_binding_count && i < SL_INPUT_MAX_BINDINGS; ++i)
        bindings[binding_count++] = desc->default_bindings[i];
}

double normalize_axis(int32_t value) noexcept {
    const double v = static_cast<double>(value) / 32767.0;
    return v < -1.0 ? -1.0 : (v > 1.0 ? 1.0 : v);
}

bool binding_valid(const ProfileDesc& profile, const sl_input_binding& binding) noexcept {
    bool any = false;
    for (const sl_input_source& source : binding.sources) {
        if (source.kind == SL_INPUT_SOURCE_NONE)
            continue;
        if (!source_valid(source))
            return false;
        any = true;
    }
    if (!any || (binding.flags & ~uint16_t{SL_INPUT_BINDING_TOGGLE}) != 0)
        return false;
    const uint32_t n = binding.control & 0xffu;
    switch (control_class(binding.control)) {
    case ControlClass::button: return (profile.buttons >> binding.control) & 1u;
    case ControlClass::stick:
        return n < profile.stick_count && !(binding.flags & SL_INPUT_BINDING_TOGGLE) &&
               binding.sources[0].kind == SL_INPUT_SOURCE_GAMEPAD_AXIS &&
               binding.sources[1].kind == SL_INPUT_SOURCE_GAMEPAD_AXIS;
    case ControlClass::stick_dir: return (n >> 2) < profile.stick_count;
    case ControlClass::trigger: return n < profile.trigger_count;
    default: return false;
    }
}

void reset_toggles(const PortSettings& port, sl_input_device_kind kind, const DeviceRaw& raw,
                   ToggleState& toggles) noexcept {
    reset_toggles(port.bindings, port.binding_count, kind, raw, toggles);
}

void reset_toggles(const sl_input_binding* bindings, uint32_t count, sl_input_device_kind kind, const DeviceRaw& raw,
                   ToggleState& toggles) noexcept {
    toggles = ToggleState{};
    for (uint32_t b = 0; b < count; ++b)
        if (sources_held(kind, raw, bindings[b]))
            toggles.active |= uint64_t{1} << b;
}

void evaluate(const PortSettings& port, sl_input_device_kind kind, const DeviceRaw& raw, ToggleState& toggles,
              Contribution& out) noexcept {
    evaluate(port, port.bindings, port.binding_count, kind, raw, toggles, out);
}

void evaluate(const PortSettings& port, const sl_input_binding* bindings, uint32_t count, sl_input_device_kind kind,
              const DeviceRaw& raw, ToggleState& toggles, Contribution& out) noexcept {
    out = Contribution{};
    double dir_x[SL_INPUT_MAX_STICKS] = {};
    double dir_y[SL_INPUT_MAX_STICKS] = {};
    for (uint32_t b = 0; b < count; ++b) {
        const sl_input_binding& binding = bindings[b];
        const ControlClass cls = control_class(binding.control);
        const uint32_t n = binding.control & 0xffu;

        if (cls == ControlClass::stick) {
            double x = source_value(kind, raw, binding.sources[0]);
            double y = source_value(kind, raw, binding.sources[1]);
            apply_stick_deadzone(port.sticks[n], x, y);
            const double length2 = x * x + y * y;
            if (length2 > out.stick_length2[n]) {
                out.stick_x[n] = x;
                out.stick_y[n] = y;
                out.stick_length2[n] = length2;
            }
            continue;
        }
        if (cls == ControlClass::trigger && binding.sources[0].kind == SL_INPUT_SOURCE_GAMEPAD_AXIS &&
            !(binding.flags & SL_INPUT_BINDING_TOGGLE)) {
            const double t = apply_trigger_deadzone(port.triggers[n], source_value(kind, raw, binding.sources[0]));
            if (t > out.trigger[n])
                out.trigger[n] = t;
            continue;
        }

        // Digital: held, or toggled by each activation.
        const uint64_t bit = uint64_t{1} << b;
        const bool held = sources_held(kind, raw, binding);
        bool on = held;
        if (binding.flags & SL_INPUT_BINDING_TOGGLE) {
            if (held && !(toggles.active & bit))
                toggles.toggled ^= bit;
            on = (toggles.toggled & bit) != 0;
        }
        toggles.active = held ? toggles.active | bit : toggles.active & ~bit;
        if (!on)
            continue;
        switch (cls) {
        case ControlClass::button: out.buttons |= uint64_t{1} << binding.control; break;
        case ControlClass::stick_dir: {
            const uint32_t stick = n >> 2;
            switch (n & 3u) {
            case SL_INPUT_DIR_UP: dir_y[stick] -= 1.0; break;
            case SL_INPUT_DIR_DOWN: dir_y[stick] += 1.0; break;
            case SL_INPUT_DIR_LEFT: dir_x[stick] -= 1.0; break;
            default: dir_x[stick] += 1.0; break;
            }
            break;
        }
        case ControlClass::trigger: out.trigger[n] = 1.0; break;
        default: break;
        }
    }
    // Directions held together point between them, at full deflection; opposite ones cancel.
    for (uint32_t s = 0; s < SL_INPUT_MAX_STICKS; ++s) {
        const double x = dir_x[s] < 0.0 ? -1.0 : (dir_x[s] > 0.0 ? 1.0 : 0.0);
        const double y = dir_y[s] < 0.0 ? -1.0 : (dir_y[s] > 0.0 ? 1.0 : 0.0);
        if (x == 0.0 && y == 0.0)
            continue;
        const double length = std::sqrt(x * x + y * y);
        if (1.0 > out.stick_length2[s]) {
            out.stick_x[s] = x / length;
            out.stick_y[s] = y / length;
            out.stick_length2[s] = 1.0;
        }
    }
}

void combine(Contribution& into, const Contribution& from) noexcept {
    into.buttons |= from.buttons;
    for (uint32_t s = 0; s < SL_INPUT_MAX_STICKS; ++s) {
        if (from.stick_length2[s] > into.stick_length2[s]) {
            into.stick_x[s] = from.stick_x[s];
            into.stick_y[s] = from.stick_y[s];
            into.stick_length2[s] = from.stick_length2[s];
        }
    }
    for (uint32_t t = 0; t < SL_INPUT_MAX_TRIGGERS; ++t)
        if (from.trigger[t] > into.trigger[t])
            into.trigger[t] = from.trigger[t];
}

void resolve(const PortSettings& port, const Contribution& contribution, uint64_t& buttons, int32_t* axes) noexcept {
    const ProfileDesc* profile = port.profile;
    buttons = 0;
    if (!profile)
        return;
    for (uint32_t i = 0; i < profile->axis_count; ++i)
        axes[i] = 0;
    buttons = contribution.buttons & profile->buttons;
    for (uint32_t s = 0; s < profile->stick_count; ++s) {
        const StickDesc& stick = profile->sticks[s];
        quantize_stick(stick, port.sticks[s], contribution.stick_x[s], contribution.stick_y[s], axes[stick.axis_x],
                       axes[stick.axis_y]);
    }
    for (uint32_t t = 0; t < profile->trigger_count; ++t) {
        const TriggerDesc& trigger = profile->triggers[t];
        const double travel = contribution.trigger[t];
        axes[trigger.axis] = quantize_trigger(trigger, travel);
        if (trigger.click_bit >= 0 && travel > 0.0 && travel >= static_cast<double>(port.triggers[t].click))
            buttons |= uint64_t{1} << trigger.click_bit;
    }
}

} // namespace sonar::input
