// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/names.hpp"

#include <sonar/input.h>

#include <cstddef>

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
    {"a", SL_INPUT_KEY_A},
    {"b", SL_INPUT_KEY_B},
    {"c", SL_INPUT_KEY_C},
    {"d", SL_INPUT_KEY_D},
    {"e", SL_INPUT_KEY_E},
    {"f", SL_INPUT_KEY_F},
    {"g", SL_INPUT_KEY_G},
    {"h", SL_INPUT_KEY_H},
    {"i", SL_INPUT_KEY_I},
    {"j", SL_INPUT_KEY_J},
    {"k", SL_INPUT_KEY_K},
    {"l", SL_INPUT_KEY_L},
    {"m", SL_INPUT_KEY_M},
    {"n", SL_INPUT_KEY_N},
    {"o", SL_INPUT_KEY_O},
    {"p", SL_INPUT_KEY_P},
    {"q", SL_INPUT_KEY_Q},
    {"r", SL_INPUT_KEY_R},
    {"s", SL_INPUT_KEY_S},
    {"t", SL_INPUT_KEY_T},
    {"u", SL_INPUT_KEY_U},
    {"v", SL_INPUT_KEY_V},
    {"w", SL_INPUT_KEY_W},
    {"x", SL_INPUT_KEY_X},
    {"y", SL_INPUT_KEY_Y},
    {"z", SL_INPUT_KEY_Z},
    {"1", SL_INPUT_KEY_1},
    {"2", SL_INPUT_KEY_2},
    {"3", SL_INPUT_KEY_3},
    {"4", SL_INPUT_KEY_4},
    {"5", SL_INPUT_KEY_5},
    {"6", SL_INPUT_KEY_6},
    {"7", SL_INPUT_KEY_7},
    {"8", SL_INPUT_KEY_8},
    {"9", SL_INPUT_KEY_9},
    {"0", SL_INPUT_KEY_0},
    {"return", SL_INPUT_KEY_RETURN},
    {"escape", SL_INPUT_KEY_ESCAPE},
    {"backspace", SL_INPUT_KEY_BACKSPACE},
    {"tab", SL_INPUT_KEY_TAB},
    {"space", SL_INPUT_KEY_SPACE},
    {"minus", SL_INPUT_KEY_MINUS},
    {"equals", SL_INPUT_KEY_EQUALS},
    {"leftbracket", SL_INPUT_KEY_LEFTBRACKET},
    {"rightbracket", SL_INPUT_KEY_RIGHTBRACKET},
    {"backslash", SL_INPUT_KEY_BACKSLASH},
    {"nonushash", SL_INPUT_KEY_NONUSHASH},
    {"semicolon", SL_INPUT_KEY_SEMICOLON},
    {"apostrophe", SL_INPUT_KEY_APOSTROPHE},
    {"grave", SL_INPUT_KEY_GRAVE},
    {"comma", SL_INPUT_KEY_COMMA},
    {"period", SL_INPUT_KEY_PERIOD},
    {"slash", SL_INPUT_KEY_SLASH},
    {"capslock", SL_INPUT_KEY_CAPSLOCK},
    {"f1", SL_INPUT_KEY_F1},
    {"f2", SL_INPUT_KEY_F2},
    {"f3", SL_INPUT_KEY_F3},
    {"f4", SL_INPUT_KEY_F4},
    {"f5", SL_INPUT_KEY_F5},
    {"f6", SL_INPUT_KEY_F6},
    {"f7", SL_INPUT_KEY_F7},
    {"f8", SL_INPUT_KEY_F8},
    {"f9", SL_INPUT_KEY_F9},
    {"f10", SL_INPUT_KEY_F10},
    {"f11", SL_INPUT_KEY_F11},
    {"f12", SL_INPUT_KEY_F12},
    {"printscreen", SL_INPUT_KEY_PRINTSCREEN},
    {"scrolllock", SL_INPUT_KEY_SCROLLLOCK},
    {"pause", SL_INPUT_KEY_PAUSE},
    {"insert", SL_INPUT_KEY_INSERT},
    {"home", SL_INPUT_KEY_HOME},
    {"pageup", SL_INPUT_KEY_PAGEUP},
    {"delete", SL_INPUT_KEY_DELETE},
    {"end", SL_INPUT_KEY_END},
    {"pagedown", SL_INPUT_KEY_PAGEDOWN},
    {"right", SL_INPUT_KEY_RIGHT},
    {"left", SL_INPUT_KEY_LEFT},
    {"down", SL_INPUT_KEY_DOWN},
    {"up", SL_INPUT_KEY_UP},
    {"numlock", SL_INPUT_KEY_NUMLOCK},
    {"kp-divide", SL_INPUT_KEY_KP_DIVIDE},
    {"kp-multiply", SL_INPUT_KEY_KP_MULTIPLY},
    {"kp-minus", SL_INPUT_KEY_KP_MINUS},
    {"kp-plus", SL_INPUT_KEY_KP_PLUS},
    {"kp-enter", SL_INPUT_KEY_KP_ENTER},
    {"kp-1", SL_INPUT_KEY_KP_1},
    {"kp-2", SL_INPUT_KEY_KP_2},
    {"kp-3", SL_INPUT_KEY_KP_3},
    {"kp-4", SL_INPUT_KEY_KP_4},
    {"kp-5", SL_INPUT_KEY_KP_5},
    {"kp-6", SL_INPUT_KEY_KP_6},
    {"kp-7", SL_INPUT_KEY_KP_7},
    {"kp-8", SL_INPUT_KEY_KP_8},
    {"kp-9", SL_INPUT_KEY_KP_9},
    {"kp-0", SL_INPUT_KEY_KP_0},
    {"kp-period", SL_INPUT_KEY_KP_PERIOD},
    {"nonusbackslash", SL_INPUT_KEY_NONUSBACKSLASH},
    {"application", SL_INPUT_KEY_APPLICATION},
    {"f13", SL_INPUT_KEY_F13},
    {"f14", SL_INPUT_KEY_F14},
    {"f15", SL_INPUT_KEY_F15},
    {"f16", SL_INPUT_KEY_F16},
    {"f17", SL_INPUT_KEY_F17},
    {"f18", SL_INPUT_KEY_F18},
    {"f19", SL_INPUT_KEY_F19},
    {"f20", SL_INPUT_KEY_F20},
    {"f21", SL_INPUT_KEY_F21},
    {"f22", SL_INPUT_KEY_F22},
    {"f23", SL_INPUT_KEY_F23},
    {"f24", SL_INPUT_KEY_F24},
    {"lctrl", SL_INPUT_KEY_LCTRL},
    {"lshift", SL_INPUT_KEY_LSHIFT},
    {"lalt", SL_INPUT_KEY_LALT},
    {"lgui", SL_INPUT_KEY_LGUI},
    {"rctrl", SL_INPUT_KEY_RCTRL},
    {"rshift", SL_INPUT_KEY_RSHIFT},
    {"ralt", SL_INPUT_KEY_RALT},
    {"rgui", SL_INPUT_KEY_RGUI},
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
bool find_code(const Name (&names)[N], std::string_view name, uint16_t& code) {
    for (const Name& n : names)
        if (name == n.name) {
            code = n.code;
            return true;
        }
    return false;
}

template <size_t N>
const char* find_name(const Name (&names)[N], uint16_t code) {
    for (const Name& n : names)
        if (n.code == code)
            return n.name;
    return nullptr;
}

} // namespace

bool gamepad_button_code(std::string_view name, uint16_t& code) noexcept {
    return find_code(gamepad_buttons, name, code);
}
bool gamepad_axis_code(std::string_view name, uint16_t& code) noexcept { return find_code(gamepad_axes, name, code); }
bool key_code(std::string_view name, uint16_t& code) noexcept { return find_code(keys, name, code); }
const char* gamepad_button_name(uint16_t code) noexcept { return find_name(gamepad_buttons, code); }
const char* gamepad_axis_name(uint16_t code) noexcept { return find_name(gamepad_axes, code); }
const char* key_name(uint16_t code) noexcept { return find_name(keys, code); }

} // namespace sonar::input
