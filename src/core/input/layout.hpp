// SPDX-License-Identifier: GPL-3.0-or-later
// Bindings as text (input.h, sl_input_bindings_to_text): what a settings file keeps for a device's own layout and
// what a player copies out and pastes back. One binding a word, words apart by spaces, tabs or line ends:
//
//   <control>=<source>[+<source>...][,toggle]
//
// A control is a profile button's name (a, start), a stick's (its X axis's name without "-x": stick, substick), a
// stick direction's (stick-up, substick-left) or a trigger's (its axis's name: trigger-l). A source is
//
//   pad:<button>    a gamepad button by names.hpp's name, or its number
//   axis:[-]<axis>  a gamepad axis by name or number; '-' turns it the other way
//   key:<key>       a key by name or its USB usage number
//   mouse:<n>       a mouse button, 1 left, 2 middle, 3 right
//
// so the GameCube's defaults begin "a=pad:south b=pad:west". A stick takes its X from the first source and its Y
// from the second: "stick=axis:left-x+axis:left-y". Any thread: pure functions.
#pragma once

#include "input/profile.hpp"

#include <sonar/input.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sonar::input {

// Writes the bindings as text into out, NUL-terminated when capacity is above 0, and returns the text's length
// without the NUL, also when out is too small. A binding the profile cannot name is left out.
size_t format_bindings(const ProfileDesc& profile, const sl_input_binding* bindings, uint32_t count, char* out,
                       size_t capacity) noexcept;

// Reads text into out, at most capacity bindings, each valid for the profile (binding_valid). Returns nullptr with
// the count read, or why the text was refused with the byte offset of the word that was, out then undefined.
const char* parse_bindings(const ProfileDesc& profile, std::string_view text, sl_input_binding* out, uint32_t capacity,
                           uint32_t& count, size_t& error_at) noexcept;

} // namespace sonar::input
