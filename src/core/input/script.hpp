// SPDX-License-Identifier: GPL-3.0-or-later
// Device scripts (input.h, sl_input_script_load): the devices a test plugs in and works, and the settings it
// changes, at given retraces. A line a step:
//
//   <retrace> <device> add gamepad|keyboard
//   <retrace> <device> remove
//   <retrace> <device> press|release <control>
//   <retrace> <device> axis <axis> <value>
//   <retrace> set <key>=<value>
//   <retrace> size <width> <height>
//   <retrace> close
//
// and, once before every step, `seats press` or `seats plug` (no retrace). A device is 0 to 15, the script's own
// number. A control is input.h's gamepad button or key name after its prefix, lowercase with hyphens
// (SL_INPUT_GAMEPAD_DPAD_UP is dpad-up, SL_INPUT_KEY_RETURN return); an axis its gamepad axis name the same way. `#`
// starts a comment; blank lines are skipped; CR LF ends a line as LF does. Retraces never decrease from one line to the
// next.
//
// Parsing checks each line on its own and against the devices the lines before added: a press on a device not
// added, or an add of one already there, is refused. A set step's key and value are checked by the caller, which
// knows the settings registered. A close step closes the window as a player's close does, and a size step, 1 to
// 16384 on each side, resizes it as a player's drag does (sonar/dev/input_script.h).
#pragma once

#include <sonar/base/vector.hpp>
#include <sonar/input.h>
#include <sonar/dev/input_script.h>

#include <cstdint>
#include <string_view>

namespace sonar::input {

inline constexpr uint32_t script_devices = 16;

struct ScriptStep {
    enum Kind : uint8_t { add, remove, event, set, close, size, seats } kind = event;
    uint64_t retrace = 0;
    uint32_t line = 0;
    uint32_t device = 0;
    sl_input_device_kind device_kind = SL_INPUT_DEVICE_GAMEPAD; // add
    sl_input_event_type event_type = SL_INPUT_EVENT_GAMEPAD_BUTTON;
    uint16_t code = 0;
    int32_t value = 0;    // seats: the sl_input_seating
    std::string_view key; // set: views of the script's text
    std::string_view text;
    uint32_t width = 0, height = 0; // size
};

struct ScriptError {
    uint32_t line = 0;
    const char* message = nullptr; // static text
};

// Reads a script into its steps, in order. SL_ERROR_INVALID_ARGUMENT with `error` set for the first line it
// refuses, SL_ERROR_OUT_OF_MEMORY. Allocates.
sl_result parse_script(std::string_view text, Vector<ScriptStep>& out, ScriptError& error);

} // namespace sonar::input
