// SPDX-License-Identifier: GPL-3.0-or-later
// The Dolphin SDK's pad library on input. Reads go to input's GameCube profile in the view the desc chose; the motor
// goes to input's rumble. The state is in atomics, so every call but the read is safe on any thread.
#include <sonar/kit/pad/pad.h>
#include <sonar/base/sized.h>

#include <atomic>
#include <cstdint>
#include <cstring>

namespace {

struct State {
    std::atomic<bool> enabled{false};
    std::atomic<bool> tick_view{false};
    std::atomic<uint32_t> spec{5}; // PAD_SPEC_5, the SDK's until PADSetSpec
};

State& state() {
    static State s;
    return s;
}

bool valid_command(uint32_t command) { return command <= SL_PAD_MOTOR_STOP_HARD; }

// One channel's motor, its arguments checked.
sl_result send(uint32_t channel, uint32_t command) {
    const State& s = state();
    if (!s.enabled.load(std::memory_order_acquire))
        return SL_ERROR_NOT_INITIALIZED;
    // Pad.c:461: specs before 2 had no hard stop.
    if (command == SL_PAD_MOTOR_STOP_HARD && s.spec.load(std::memory_order_acquire) < 2)
        command = SL_PAD_MOTOR_STOP;
    sl_input_rumble_command rumble = SL_INPUT_RUMBLE_STOP;
    if (command == SL_PAD_MOTOR_RUMBLE)
        rumble = SL_INPUT_RUMBLE_START;
    else if (command == SL_PAD_MOTOR_STOP_HARD)
        rumble = SL_INPUT_RUMBLE_HARD_STOP;
    return sl_input_rumble(channel, rumble);
}

} // namespace

sl_result sl_pad_init(const sl_pad_desc* desc) {
    sl_pad_desc scratch;
    if (desc && !(desc = SL_SIZED_READ(sl_pad_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    State& s = state();
    s.tick_view.store(desc && desc->tick_view != 0, std::memory_order_relaxed);
    s.enabled.store(true, std::memory_order_release);
    return SL_OK;
}

void sl_pad_shutdown(void) { state().enabled.store(false, std::memory_order_release); }

uint32_t sl_pad_read(sl_pad_status status[SL_PAD_MAX_CHANNELS]) {
    if (!status)
        return 0;
    const State& s = state();
    const bool enabled = s.enabled.load(std::memory_order_acquire);
    const sl_input_view view = s.tick_view.load(std::memory_order_relaxed) ? SL_INPUT_VIEW_TICK : SL_INPUT_VIEW_RETRACE;
    uint32_t read = 0;
    for (uint32_t n = 0; n < SL_PAD_MAX_CHANNELS; ++n) {
        sl_pad_status& out = status[n];
        std::memset(&out, 0, sizeof out);
        out.err = SL_PAD_ERR_NO_CONTROLLER;
        sl_input_gc_pad pad;
        if (!enabled || sl_input_gc_read(n, view, &pad) != SL_OK || !pad.connected)
            continue;
        // A tap within the partition reads as held, so it is never lost between two reads.
        out.button = static_cast<uint16_t>(pad.buttons | pad.pressed);
        out.stick_x = pad.stick_x;
        out.stick_y = pad.stick_y;
        out.substick_x = pad.substick_x;
        out.substick_y = pad.substick_y;
        out.trigger_l = pad.trigger_l;
        out.trigger_r = pad.trigger_r;
        out.err = SL_PAD_ERR_NONE;
        read |= SL_PAD_CHAN0_BIT >> n;
    }
    return read;
}

sl_result sl_pad_control_motor(int32_t channel, uint32_t command) {
    if (channel < 0 || channel >= SL_PAD_MAX_CHANNELS || !valid_command(command))
        return SL_ERROR_INVALID_ARGUMENT;
    return send(static_cast<uint32_t>(channel), command);
}

sl_result sl_pad_control_all_motors(const uint32_t commands[SL_PAD_MAX_CHANNELS]) {
    if (!commands)
        return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t n = 0; n < SL_PAD_MAX_CHANNELS; ++n)
        if (!valid_command(commands[n]))
            return SL_ERROR_INVALID_ARGUMENT;
    sl_result first = SL_OK;
    for (uint32_t n = 0; n < SL_PAD_MAX_CHANNELS; ++n) {
        const sl_result result = send(n, commands[n]);
        if (first == SL_OK)
            first = result;
    }
    return first;
}

void sl_pad_set_spec(uint32_t spec) { state().spec.store(spec, std::memory_order_release); }
