// SPDX-License-Identifier: GPL-3.0-or-later
// Names of device inputs, as device scripts and binding text (layout.hpp) write them: input.h's gamepad button,
// gamepad axis and key names after their prefix, lowercase with hyphens (SL_INPUT_GAMEPAD_DPAD_UP is dpad-up,
// SL_INPUT_KEY_RETURN return). Any thread: constant tables.
#pragma once

#include <cstdint>
#include <string_view>

namespace sonar::input {

// The code a name stands for; false for an unknown name.
bool gamepad_button_code(std::string_view name, uint16_t& code) noexcept;
bool gamepad_axis_code(std::string_view name, uint16_t& code) noexcept;
bool key_code(std::string_view name, uint16_t& code) noexcept;
// A code's name, or nullptr for a code without one.
const char* gamepad_button_name(uint16_t code) noexcept;
const char* gamepad_axis_name(uint16_t code) noexcept;
const char* key_name(uint16_t code) noexcept;

} // namespace sonar::input
