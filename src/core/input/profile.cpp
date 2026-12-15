// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/profile.hpp"

#include <bit>
#include <cmath>

namespace sonar::input {
namespace {

constexpr double pi = 3.14159265358979323846;

constexpr sl_input_source pad_button(uint16_t code) { return {SL_INPUT_SOURCE_GAMEPAD_BUTTON, 0, code}; }
constexpr sl_input_source pad_axis(uint16_t code) { return {SL_INPUT_SOURCE_GAMEPAD_AXIS, 0, code}; }
constexpr sl_input_source key(uint16_t code) { return {SL_INPUT_SOURCE_KEY, 0, code}; }

constexpr sl_input_binding bind(uint16_t control, sl_input_source a, sl_input_source b = {}) {
    return {control, 0, {a, b, {}, {}}};
}

constexpr uint16_t gc_button(int bit) { return SL_INPUT_CONTROL_BUTTON(bit); }

// Gamepads by position, as the GameCube's face buttons sit: A is the bottom one, B left, X right, Y top. The
// right shoulder is Z. Keyboards: WASD for the main stick, IJKL for the C-stick.
constexpr sl_input_binding gc_bindings[] = {
    bind(gc_button(SL_INPUT_GC_BIT_A), pad_button(SL_INPUT_GAMEPAD_SOUTH)),
    bind(gc_button(SL_INPUT_GC_BIT_B), pad_button(SL_INPUT_GAMEPAD_WEST)),
    bind(gc_button(SL_INPUT_GC_BIT_X), pad_button(SL_INPUT_GAMEPAD_EAST)),
    bind(gc_button(SL_INPUT_GC_BIT_Y), pad_button(SL_INPUT_GAMEPAD_NORTH)),
    bind(gc_button(SL_INPUT_GC_BIT_START), pad_button(SL_INPUT_GAMEPAD_START)),
    bind(gc_button(SL_INPUT_GC_BIT_Z), pad_button(SL_INPUT_GAMEPAD_RIGHT_SHOULDER)),
    bind(gc_button(SL_INPUT_GC_BIT_UP), pad_button(SL_INPUT_GAMEPAD_DPAD_UP)),
    bind(gc_button(SL_INPUT_GC_BIT_DOWN), pad_button(SL_INPUT_GAMEPAD_DPAD_DOWN)),
    bind(gc_button(SL_INPUT_GC_BIT_LEFT), pad_button(SL_INPUT_GAMEPAD_DPAD_LEFT)),
    bind(gc_button(SL_INPUT_GC_BIT_RIGHT), pad_button(SL_INPUT_GAMEPAD_DPAD_RIGHT)),
    bind(SL_INPUT_CONTROL_STICK(SL_INPUT_GC_STICK_MAIN), pad_axis(SL_INPUT_GAMEPAD_LEFT_X),
         pad_axis(SL_INPUT_GAMEPAD_LEFT_Y)),
    bind(SL_INPUT_CONTROL_STICK(SL_INPUT_GC_STICK_C), pad_axis(SL_INPUT_GAMEPAD_RIGHT_X),
         pad_axis(SL_INPUT_GAMEPAD_RIGHT_Y)),
    bind(SL_INPUT_CONTROL_TRIGGER(SL_INPUT_GC_TRIGGER_L), pad_axis(SL_INPUT_GAMEPAD_LEFT_TRIGGER)),
    bind(SL_INPUT_CONTROL_TRIGGER(SL_INPUT_GC_TRIGGER_R), pad_axis(SL_INPUT_GAMEPAD_RIGHT_TRIGGER)),

    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_UP), key(SL_INPUT_KEY_W)),
    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_LEFT), key(SL_INPUT_KEY_A)),
    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_DOWN), key(SL_INPUT_KEY_S)),
    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_MAIN, SL_INPUT_DIR_RIGHT), key(SL_INPUT_KEY_D)),
    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_UP), key(SL_INPUT_KEY_I)),
    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_LEFT), key(SL_INPUT_KEY_J)),
    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_DOWN), key(SL_INPUT_KEY_K)),
    bind(SL_INPUT_CONTROL_STICK_DIR(SL_INPUT_GC_STICK_C, SL_INPUT_DIR_RIGHT), key(SL_INPUT_KEY_L)),
    bind(gc_button(SL_INPUT_GC_BIT_A), key(SL_INPUT_KEY_SPACE)),
    bind(gc_button(SL_INPUT_GC_BIT_B), key(SL_INPUT_KEY_Q)),
    bind(gc_button(SL_INPUT_GC_BIT_B), key(SL_INPUT_KEY_BACKSPACE)),
    bind(gc_button(SL_INPUT_GC_BIT_B), key(SL_INPUT_KEY_ESCAPE)),
    bind(gc_button(SL_INPUT_GC_BIT_X), key(SL_INPUT_KEY_E)),
    bind(gc_button(SL_INPUT_GC_BIT_Y), key(SL_INPUT_KEY_F)),
    bind(gc_button(SL_INPUT_GC_BIT_Z), key(SL_INPUT_KEY_R)),
    bind(gc_button(SL_INPUT_GC_BIT_START), key(SL_INPUT_KEY_RETURN)),
    bind(gc_button(SL_INPUT_GC_BIT_START), key(SL_INPUT_KEY_KP_ENTER)),
    bind(gc_button(SL_INPUT_GC_BIT_UP), key(SL_INPUT_KEY_UP)),
    bind(gc_button(SL_INPUT_GC_BIT_DOWN), key(SL_INPUT_KEY_DOWN)),
    bind(gc_button(SL_INPUT_GC_BIT_LEFT), key(SL_INPUT_KEY_LEFT)),
    bind(gc_button(SL_INPUT_GC_BIT_RIGHT), key(SL_INPUT_KEY_RIGHT)),
    bind(SL_INPUT_CONTROL_TRIGGER(SL_INPUT_GC_TRIGGER_L), key(SL_INPUT_KEY_TAB)),
    bind(SL_INPUT_CONTROL_TRIGGER(SL_INPUT_GC_TRIGGER_R), key(SL_INPUT_KEY_LSHIFT)),
};
static_assert(sizeof gc_bindings / sizeof gc_bindings[0] <= SL_INPUT_MAX_BINDINGS);

constexpr StickSettings default_stick = {0.08f, 0.95f, 0, 0, 0, 0};
constexpr TriggerSettings default_trigger = {0.03f, 0.95f, 1.0f};

// Dolphin's averages of genuine controllers, as fractions of the converter's 127 counts.
constexpr double gc_main_radius = 0.7937125 * 127.0;
constexpr double gc_c_radius = 0.7221375 * 127.0;

constexpr uint64_t gc_buttons = SL_INPUT_GC_BUTTON_LEFT | SL_INPUT_GC_BUTTON_RIGHT | SL_INPUT_GC_BUTTON_DOWN |
                                SL_INPUT_GC_BUTTON_UP | SL_INPUT_GC_BUTTON_Z | SL_INPUT_GC_BUTTON_R |
                                SL_INPUT_GC_BUTTON_L | SL_INPUT_GC_BUTTON_A | SL_INPUT_GC_BUTTON_B |
                                SL_INPUT_GC_BUTTON_X | SL_INPUT_GC_BUTTON_Y | SL_INPUT_GC_BUTTON_START;

constexpr ButtonName gc_button_names[] = {
    {"left", SL_INPUT_GC_BIT_LEFT}, {"right", SL_INPUT_GC_BIT_RIGHT}, {"down", SL_INPUT_GC_BIT_DOWN},
    {"up", SL_INPUT_GC_BIT_UP},     {"z", SL_INPUT_GC_BIT_Z},         {"r", SL_INPUT_GC_BIT_R},
    {"l", SL_INPUT_GC_BIT_L},       {"a", SL_INPUT_GC_BIT_A},         {"b", SL_INPUT_GC_BIT_B},
    {"x", SL_INPUT_GC_BIT_X},       {"y", SL_INPUT_GC_BIT_Y},         {"start", SL_INPUT_GC_BIT_START},
};

constexpr const char* gc_axis_names[SL_INPUT_GC_AXIS_COUNT] = {"stick-x",    "stick-y",   "substick-x",
                                                               "substick-y", "trigger-l", "trigger-r"};

constexpr ProfileDesc gamecube = {
    SL_INPUT_PROFILE_GAMECUBE,
    "GameCube",
    gc_buttons,
    SL_INPUT_GC_AXIS_COUNT,
    2,
    2,
    {{SL_INPUT_GC_AXIS_STICK_X, SL_INPUT_GC_AXIS_STICK_Y, gc_main_radius, -128, 127, true},
     {SL_INPUT_GC_AXIS_SUBSTICK_X, SL_INPUT_GC_AXIS_SUBSTICK_Y, gc_c_radius, -128, 127, true},
     {},
     {}},
    {{SL_INPUT_GC_AXIS_TRIGGER_L, SL_INPUT_GC_BIT_L, 255},
     {SL_INPUT_GC_AXIS_TRIGGER_R, SL_INPUT_GC_BIT_R, 255},
     {},
     {}},
    {default_stick, default_stick, default_stick, default_stick},
    {default_trigger, default_trigger, default_trigger, default_trigger},
    gc_bindings,
    sizeof gc_bindings / sizeof gc_bindings[0],
    gc_button_names,
    sizeof gc_button_names / sizeof gc_button_names[0],
    gc_axis_names,
};

double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

// Rescales a magnitude so that the deadzone reads 0 and the saturation 1.
double rescale(double m, double deadzone, double saturation) {
    if (!(m > deadzone))
        return 0.0;
    if (!(saturation > deadzone) || m >= saturation)
        return 1.0;
    return clamp01((m - deadzone) / (saturation - deadzone));
}

} // namespace

const ProfileDesc* find_profile(uint32_t id) noexcept {
    switch (id) {
    case SL_INPUT_PROFILE_GAMECUBE: return &gamecube;
    default: return nullptr;
    }
}

uint8_t profile_axis_count(uint32_t id) noexcept {
    const ProfileDesc* profile = find_profile(id);
    return profile ? profile->axis_count : 0;
}

uint32_t max_profile_events() noexcept {
    constexpr const ProfileDesc* profiles[] = {&gamecube};
    uint32_t most = 0;
    for (const ProfileDesc* profile : profiles) {
        const auto events = static_cast<uint32_t>(1 + std::popcount(profile->buttons) + profile->axis_count);
        most = events > most ? events : most;
    }
    return most;
}

int32_t round_half_away(double v) noexcept {
    if (!(v == v))
        return 0;
    if (v >= 2147483647.0)
        return INT32_MAX;
    if (v <= -2147483648.0)
        return INT32_MIN;
    const double r = v < 0.0 ? -std::floor(-v + 0.5) : std::floor(v + 0.5);
    return static_cast<int32_t>(r);
}

void apply_stick_deadzone(const StickSettings& settings, double& x, double& y) noexcept {
    const double m = std::sqrt(x * x + y * y);
    const double scaled = rescale(m, settings.deadzone, settings.saturation);
    if (scaled == 0.0 || !(m > 0.0)) {
        x = y = 0.0;
        return;
    }
    x = x / m * scaled;
    y = y / m * scaled;
}

double apply_trigger_deadzone(const TriggerSettings& settings, double t) noexcept {
    return rescale(t, settings.deadzone, settings.saturation);
}

void gate_stick(bool octagonal, double& x, double& y) noexcept {
    const double m = std::sqrt(x * x + y * y);
    if (!(m > 0.0))
        return;
    double reach = 1.0;
    if (octagonal) {
        // The angle from the nearest vertex's edge midpoint decides the reach: cos(22.5) / cos(offset).
        double a = std::fmod(std::atan2(y, x), pi / 4.0);
        if (a < 0.0)
            a += pi / 4.0;
        reach = std::cos(pi / 8.0) / std::cos(a - pi / 8.0);
    }
    if (m > reach) {
        x = x / m * reach;
        y = y / m * reach;
    }
}

int32_t stick_counts_to_value(const StickDesc& stick, int32_t counts, int32_t origin) noexcept {
    // The converter: raw - 128 lies in the reported type's range.
    int64_t s = static_cast<int64_t>(origin) + counts;
    if (s < stick.value_min)
        s = stick.value_min;
    if (s > stick.value_max)
        s = stick.value_max;
    // ClampS8: never wrap when the origin is subtracted.
    if (origin > 0 && s < stick.value_min + origin)
        s = stick.value_min + origin;
    if (origin < 0 && s > stick.value_max + origin)
        s = stick.value_max + origin;
    return static_cast<int32_t>(s - origin);
}

void quantize_stick(const StickDesc& stick, const StickSettings& settings, double x, double y, int32_t& out_x,
                    int32_t& out_y) noexcept {
    gate_stick(settings.octagonal_gate != 0, x, y);
    const int32_t cx = round_half_away(x * stick.radius);
    const int32_t cy = round_half_away((stick.y_up ? -y : y) * stick.radius);
    out_x = stick_counts_to_value(stick, cx, settings.origin_x);
    out_y = stick_counts_to_value(stick, cy, settings.origin_y);
}

int32_t quantize_trigger(const TriggerDesc& trigger, double t) noexcept {
    return round_half_away(clamp01(t) * trigger.max);
}

} // namespace sonar::input
