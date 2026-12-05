// SPDX-License-Identifier: GPL-3.0-or-later
// Bindings: from one device's raw state to what that device contributes to its port's profile controls, and from the
// contributions of every device on a port to the port's profile values.
//
// The steps, all on the main side and in event order, so the result is a function of the event stream:
//   evaluate  one device's raw state through the port's bindings. Digital bindings (buttons, stick directions,
//             triggers from buttons) are active while every source is held; a toggle binding flips on each
//             activation, which is why evaluation keeps per-device state and must see every event. Analog
//             sticks and triggers get their deadzone here, in device space, before anything is combined or
//             quantized. A stick driven by directions points at the sum of the held directions, at full length.
//   combine   the contributions of a port's devices: buttons ORed; per stick and per trigger, the one pushed
//             furthest wins, earlier devices on ties.
//   resolve   the combined contribution to the profile's values: profile.hpp's quantization, and trigger clicks.
//
// Not thread-safe; the main side owns it. Never allocates.
#pragma once

#include "input/profile.hpp"

#include <sonar/input.h>

#include <cstdint>

namespace sonar::input {

// A device's raw state, as its events left it. Each kind of device uses its own fields.
struct DeviceRaw {
    uint32_t buttons = 0;                           // gamepad buttons
    int32_t axes[SL_INPUT_GAMEPAD_AXIS_COUNT] = {}; // gamepad axes, as reported
    uint64_t keys[SL_INPUT_KEY_COUNT / 64] = {};    // keyboard
    uint32_t mouse = 0;                             // mouse buttons
};

// Per-device binding state: bit b is binding b.
struct ToggleState {
    uint64_t active = 0;  // the binding's sources were held at the last evaluation
    uint64_t toggled = 0; // a toggle binding's current state
};

// What one device, or a whole port, makes of the profile's controls, before quantization.
struct Contribution {
    uint64_t buttons = 0;
    double stick_x[SL_INPUT_MAX_STICKS] = {};
    double stick_y[SL_INPUT_MAX_STICKS] = {};
    double stick_length2[SL_INPUT_MAX_STICKS] = {};
    double trigger[SL_INPUT_MAX_TRIGGERS] = {};
};

// A port's settings: its profile and how devices drive it.
struct PortSettings {
    const ProfileDesc* profile = nullptr;
    sl_input_binding bindings[SL_INPUT_MAX_BINDINGS] = {};
    uint32_t binding_count = 0;
    StickSettings sticks[SL_INPUT_MAX_STICKS] = {};
    TriggerSettings triggers[SL_INPUT_MAX_TRIGGERS] = {};

    // The profile's defaults: bindings, sticks and triggers. A null profile clears everything.
    void reset(const ProfileDesc* desc) noexcept;
};

// A raw axis value as a fraction: -1 to 1 (or 0 to 1 for a trigger).
double normalize_axis(int32_t value) noexcept;

// False when a binding cannot be used: an unknown control or source, or a control the profile lacks.
bool binding_valid(const ProfileDesc& profile, const sl_input_binding& binding) noexcept;

// Toggles released, with the sources held now counted as already seen: a hold that began before the bindings
// changed or the device joined the port does not flip a toggle.
void reset_toggles(const PortSettings& port, sl_input_device_kind kind, const DeviceRaw& raw,
                   ToggleState& toggles) noexcept;
// The same with bindings of the device's own, for the port's profile.
void reset_toggles(const sl_input_binding* bindings, uint32_t count, sl_input_device_kind kind, const DeviceRaw& raw,
                   ToggleState& toggles) noexcept;
// Applies the port's bindings to one device. Updates the device's toggles.
void evaluate(const PortSettings& port, sl_input_device_kind kind, const DeviceRaw& raw, ToggleState& toggles,
              Contribution& out) noexcept;
// The same with bindings of the device's own, valid for the port's profile, and the port's stick and trigger
// settings.
void evaluate(const PortSettings& port, const sl_input_binding* bindings, uint32_t count, sl_input_device_kind kind,
              const DeviceRaw& raw, ToggleState& toggles, Contribution& out) noexcept;
// Folds `from` into `into`.
void combine(Contribution& into, const Contribution& from) noexcept;
// The profile's button bits and axis values for a combined contribution. axes holds the profile's axis count.
void resolve(const PortSettings& port, const Contribution& contribution, uint64_t& buttons, int32_t* axes) noexcept;

} // namespace sonar::input
