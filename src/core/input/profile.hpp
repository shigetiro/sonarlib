// SPDX-License-Identifier: GPL-3.0-or-later
// Virtual controller profiles: what a profile's controls are, and how a device-space value becomes the value the
// console reported. A profile is data: its buttons, its sticks and triggers and the axes they fill, how each is
// quantized, and its default bindings. Wii and Switch profiles add a table each; a new kind of control (the Wii
// Remote's pointer and motion) adds a member here and a branch in bindings.cpp.
//
// The GameCube stick, as the console's PAD library reported it:
//
//   1. Deadzone, in device space (apply_stick_deadzone). Radial: deflections at or below the deadzone read as
//      rest, and the range above it rescales to start from 0, so small deflections still reach the game and its
//      own deadzones behave as on hardware. Deflections at or above the saturation read as full.
//   2. Gate (gate_stick). A round modern stick reaches every direction at full deflection; the GameCube's stick
//      sits in an octagonal gate. Without the gate, the vector is limited to the unit circle; with it, a vector
//      outside the regular octagon whose vertices lie on the unit circle at 0, 45, 90... degrees is pulled back
//      radially onto the octagon's edge. Inside, nothing changes: the gate only removes positions the original
//      could not reach. Reach at a vertex is 1, at the middle of an edge cos(22.5 degrees), about 0.924.
//   3. Scale and quantize (quantize_stick). The unit circle maps to the profile's radius in counts of the
//      controller's 8-bit converter, Y flipped so up is positive, rounded to the nearest count (halves away from
//      zero). That is the offset q from the stick's resting position.
//   4. Calibrated origin. The controller's converter reads raw = 128 + origin + q, limited to 0..255; origin is
//      where the stick rests, measured when the controller was calibrated. PADRead reports raw - 128 - origin,
//      clamped (ClampS8 in the PAD library) so it cannot wrap: with origin o, values run from max(-128, -128 - o)
//      to min(127, 127 - o). At rest the game reads exactly 0. A nonzero origin setting reproduces a controller
//      whose stick rested off-center: the range on one side shrinks.
//
// Default radii are the averages Dolphin measured across genuine controllers: the main stick's gate reaches
// 0.7937125 of the converter's 127 counts (about 100.8), the C-stick's 0.7221375 (about 91.7). So a full
// deflection right reads 101 on the main stick and 92 on the C-stick, and a full diagonal reads (71, 71) and
// (65, 65).
//
// GameCube triggers: device travel after the deadzone and saturation maps linearly onto 0..255, rounded; the
// digital click (L or R in the button bits) is down while that travel is at or past the click setting, by
// default the end of travel. A digital source bound to a trigger presses it fully: 255 and the click.
//
// Any thread: everything here is pure functions over constant tables.
#pragma once

#include <sonar/input.h>

#include <cstdint>

namespace sonar::input {

// A stick's settings, in device space: magnitudes from 0 at rest to 1 at full deflection.
struct StickSettings {
    float deadzone;         // radial: deflections at or below it read as rest; above it the rest rescales from 0
    float saturation;       // deflections at or above it read as full
    uint8_t octagonal_gate; // nonzero: restrict a round stick to the GameCube's octagonal gate
    int8_t origin_x;        // the calibrated origin's offset from the 8-bit center: shifts the reachable range as a
                            // controller whose stick rests off-center did
    int8_t origin_y;
    uint8_t reserved;
};

// A trigger's settings, in device space: 0 released, 1 fully pressed.
struct TriggerSettings {
    float deadzone;
    float saturation;
    float click; // the digital click, at or above this value after the deadzone and saturation
};

struct StickDesc {
    uint8_t axis_x; // the profile axes it fills
    uint8_t axis_y;
    double radius;     // full deflection, in counts
    int32_t value_min; // the reported type's range: -128..127 for the GameCube
    int32_t value_max;
    bool y_up; // the profile's Y is positive up; device space is positive down
};

struct TriggerDesc {
    uint8_t axis;     // the profile axis it fills
    int8_t click_bit; // the button bit of its digital click, or -1
    int32_t max;      // fully pressed
};

// A button's name in replay scripts: lowercase, unique within its profile.
struct ButtonName {
    const char* name;
    uint8_t bit;
};

struct ProfileDesc {
    sl_input_profile id;
    const char* name; // scripts write it in lowercase
    uint64_t buttons; // the valid button bits
    uint8_t axis_count;
    uint8_t stick_count;
    uint8_t trigger_count;
    StickDesc sticks[SL_INPUT_MAX_STICKS];
    TriggerDesc triggers[SL_INPUT_MAX_TRIGGERS];
    StickSettings stick_defaults[SL_INPUT_MAX_STICKS];
    TriggerSettings trigger_defaults[SL_INPUT_MAX_TRIGGERS];
    const sl_input_binding* default_bindings;
    uint32_t default_binding_count;
    const ButtonName* button_names; // one for each valid button bit
    uint32_t button_name_count;
    const char* const* axis_names; // one for each axis, in order: lowercase, unique, none a button's
};

// The profile's table, or nullptr for SL_INPUT_PROFILE_NONE and unknown values.
const ProfileDesc* find_profile(uint32_t id) noexcept;
// Axes in use by a profile; 0 for none.
uint8_t profile_axis_count(uint32_t id) noexcept;
// The most events one device change can send a port: a connection, then one for each button and axis of the
// largest profile.
uint32_t max_profile_events() noexcept;

// Halves round away from zero. Values outside int32 saturate.
int32_t round_half_away(double v) noexcept;

// Step 1: radial deadzone and saturation in device space. The result's magnitude is at most 1.
void apply_stick_deadzone(const StickSettings& settings, double& x, double& y) noexcept;
// The same for a trigger's travel, 0 to 1.
double apply_trigger_deadzone(const TriggerSettings& settings, double t) noexcept;
// Step 2: the unit circle, or the octagonal gate when `octagonal`.
void gate_stick(bool octagonal, double& x, double& y) noexcept;
// Steps 2 to 4: a device-space vector after the deadzone (y positive down) to the profile's two axis values.
void quantize_stick(const StickDesc& stick, const StickSettings& settings, double x, double y, int32_t& out_x,
                    int32_t& out_y) noexcept;
// One axis's steps 3 and 4: an offset in counts from rest, through the converter and the origin clamp.
int32_t stick_counts_to_value(const StickDesc& stick, int32_t counts, int32_t origin) noexcept;
// A trigger's travel after the deadzone to its profile value.
int32_t quantize_trigger(const TriggerDesc& trigger, double t) noexcept;

} // namespace sonar::input
