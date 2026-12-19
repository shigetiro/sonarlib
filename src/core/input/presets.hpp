// SPDX-License-Identifier: GPL-3.0-or-later
// Controller family detection, native button/axis/source labels, controller-type-aware defaults, and built-in +
// user-saved input binding presets (config:input_presets).
#pragma once

#include <sonar/input.h>

#include <cstddef>
#include <cstdint>

namespace sonar::input {

// Infers a controller family from a gamepad's display name when the backend did not supply one.
sl_input_controller_type infer_controller_type(sl_input_device_kind kind, const char* name) noexcept;

// Human-readable names and labels (never NULL).
const char* controller_type_name(sl_input_controller_type type) noexcept;
const char* button_label(sl_input_controller_type type, sl_input_gamepad_button button) noexcept;
const char* axis_label(sl_input_controller_type type, sl_input_gamepad_axis axis) noexcept;
const char* source_label(sl_input_controller_type type, sl_input_source source, char* buffer, size_t capacity) noexcept;
const char* control_label(sl_input_profile profile, uint16_t control) noexcept;
sl_result set_control_label(sl_input_profile profile, uint16_t control, const char* label);

// Recommended default bindings for a controller family and device kind.
const sl_input_binding* default_bindings_for_type_span(sl_input_profile profile, sl_input_controller_type type,
                                                       sl_input_device_kind kind, uint32_t& count) noexcept;
uint32_t default_bindings_for_type(sl_input_profile profile, sl_input_controller_type type, sl_input_device_kind kind,
                                   sl_input_binding* out, uint32_t capacity) noexcept;

// Built-in, port-registered, and user-saved presets.
sl_result register_preset(const char* name, sl_input_profile profile, sl_input_device_kind kind,
                          const sl_input_binding* bindings, uint32_t count, bool make_default);
void reset_registered_presets() noexcept;
uint32_t preset_list(sl_input_profile profile, sl_input_preset_info* out, uint32_t capacity);
sl_result preset_save(const char* name, sl_input_profile profile, const sl_input_binding* bindings, uint32_t count);
sl_result preset_load(const char* name, sl_input_profile profile, sl_input_binding* out, uint32_t capacity,
                      uint32_t* count);
sl_result preset_delete(const char* name);

} // namespace sonar::input
