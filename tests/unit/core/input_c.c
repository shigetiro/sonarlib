// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the input header is valid C, and a C caller can drive the module. */
#include <sonar/input.h>

int sl_test_input_c(void);

int sl_test_input_c(void) {
    sl_input_desc desc = {SL_SIZE(sl_input_desc), .port_count = 2, .keyboard_port = SL_INPUT_PORT_NONE};
    if (sl_input_init(&desc) != SL_ERROR_NOT_INITIALIZED || sl_input_is_initialized())
        return 4;
    sl_init_desc init = {SL_SIZE(sl_init_desc), .app_name = "input-c", .log_level = SL_LOG_WARN};
    if (sl_init(&init) != SL_OK)
        return 1;
    /* An unknown profile: a value C can store in the enum, but C++ cannot. */
    sl_input_desc unknown = {SL_SIZE(sl_input_desc), .profile = (sl_input_profile)77};
    if (sl_input_init(&unknown) != SL_ERROR_INVALID_ARGUMENT || sl_input_is_initialized()) {
        sl_shutdown();
        return 3;
    }
    if (sl_input_init(&desc) != SL_OK) {
        sl_shutdown();
        return 1;
    }
    sl_input_device_desc device_desc = {SL_SIZE(sl_input_device_desc), .kind = SL_INPUT_DEVICE_GAMEPAD, .backend_id = 7,
                                        .persistent_id = 7};
    sl_input_device pad = sl_input_device_add(&device_desc, 0);
    sl_input_event press = {
        .time_ns = 5, .type = SL_INPUT_EVENT_GAMEPAD_BUTTON, .code = SL_INPUT_GAMEPAD_SOUTH, .value = 1};
    sl_input_event tilt = {
        .time_ns = 6, .type = SL_INPUT_EVENT_GAMEPAD_AXIS, .code = SL_INPUT_GAMEPAD_LEFT_X, .value = 32767};
    int ok = sl_input_is_initialized() && sl_input_port_count() == 2 && pad.id != 0 &&
             sl_input_device_get_port(pad) == 0 && sl_input_device_event(pad, &press) == SL_OK &&
             sl_input_device_event(pad, &tilt) == SL_OK;
    sl_input_update();
    sl_input_begin_tick(10);
    sl_input_gc_pad gc;
    ok = ok && sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &gc) == SL_OK && gc.connected &&
         gc.buttons == SL_INPUT_GC_BUTTON_A && gc.pressed == SL_INPUT_GC_BUTTON_A && gc.stick_x == 101 &&
         gc.stick_y == 0;
    sl_input_state state;
    ok = ok && sl_input_read(1, SL_INPUT_VIEW_RETRACE, &state) == SL_OK && !state.connected &&
         state.axis_count == SL_INPUT_GC_AXIS_COUNT;
    sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
    ok = ok && sl_input_default_bindings(SL_INPUT_PROFILE_GAMECUBE, bindings, SL_INPUT_MAX_BINDINGS) > 0;
    sl_input_stick_settings stick = {SL_SIZE(sl_input_stick_settings)};
    sl_input_trigger_settings trigger = {SL_SIZE(sl_input_trigger_settings)};
    ok = ok && sl_input_port_get_stick(0, SL_INPUT_GC_STICK_MAIN, &stick) == SL_OK && stick.saturation > 0.9f &&
         sl_input_port_set_stick(1, SL_INPUT_GC_STICK_C, &stick, 11) == SL_OK &&
         sl_input_port_get_trigger(0, SL_INPUT_GC_TRIGGER_L, &trigger) == SL_OK && trigger.click == 1.0f &&
         sl_input_port_set_trigger(1, SL_INPUT_GC_TRIGGER_R, &trigger, 11) == SL_OK;
    ok = ok && sl_input_rumble(0, SL_INPUT_RUMBLE_START) == SL_OK;
    sl_input_shutdown();
    ok = ok && !sl_input_is_initialized() && sl_input_port_count() == 0 &&
         sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &gc) == SL_ERROR_NOT_INITIALIZED && !gc.connected;
    sl_shutdown();
    return ok ? 0 : 2;
}
