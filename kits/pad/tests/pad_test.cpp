// SPDX-License-Identifier: GPL-3.0-or-later
// The pad kit on input: reads in PADStatus's layout at their partition's deadline in either view, the tap rule,
// connection, and the motor through input's rumble. Input runs without the runtime, so the tests begin its
// partitions themselves.
#include <sonar/kit/pad/pad.h>

#include "sl_test.hpp"

#include <cstdint>

extern "C" int sl_test_pad_c(void);

namespace {

// Records what input's rumble delivered.
struct Rumble {
    struct Call {
        uint64_t backend_id;
        float intensity;
        int hard_stop;
    };
    Call calls[64] = {};
    int count = 0;

    static void record(void* user, sl_input_device, uint64_t backend_id, float intensity, int hard_stop) {
        auto* self = static_cast<Rumble*>(user);
        if (self->count < 64)
            self->calls[self->count++] = {backend_id, intensity, hard_stop};
    }
};

// The library and input with a rumble-recording backend, for one case.
struct Rig {
    Rig() {
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        backend.rumble = Rumble::record;
        backend.user = &rumble;
        sl_input_desc desc{};
        desc.backend = &backend;
        started = sl_init(&init) == SL_OK && sl_input_init(&desc) == SL_OK;
    }
    ~Rig() {
        sl_pad_shutdown();
        sl_input_shutdown();
        sl_shutdown();
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    // A gamepad that can rumble, whose backend id and persistent id are both `id`.
    static sl_input_device add(uint64_t id, uint64_t time_ns) {
        sl_input_device_desc desc{};
        desc.kind = SL_INPUT_DEVICE_GAMEPAD;
        desc.caps = SL_INPUT_DEVICE_CAN_RUMBLE;
        desc.backend_id = id;
        desc.persistent_id = id;
        return sl_input_device_add(&desc, time_ns);
    }
    static bool button(sl_input_device device, uint64_t time_ns, sl_input_gamepad_button code, int held) {
        const sl_input_event event{time_ns, SL_INPUT_EVENT_GAMEPAD_BUTTON, static_cast<uint16_t>(code), held};
        return sl_input_device_event(device, &event) == SL_OK;
    }
    static bool axis(sl_input_device device, uint64_t time_ns, sl_input_gamepad_axis code, int32_t value) {
        const sl_input_event event{time_ns, SL_INPUT_EVENT_GAMEPAD_AXIS, static_cast<uint16_t>(code), value};
        return sl_input_device_event(device, &event) == SL_OK;
    }

    Rumble rumble;
    sl_input_backend backend{};
    bool started = false;
};

bool empty(const sl_pad_status& s) {
    return s.err == SL_PAD_ERR_NO_CONTROLLER && s.button == 0 && s.stick_x == 0 && s.stick_y == 0 &&
           s.substick_x == 0 && s.substick_y == 0 && s.trigger_l == 0 && s.trigger_r == 0 && s.analog_a == 0 &&
           s.analog_b == 0;
}

uint16_t read_buttons(uint32_t* result = nullptr) {
    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    const uint32_t read = sl_pad_read(status);
    if (result)
        *result = read;
    return status[0].button;
}

} // namespace

TEST_CASE("pad.h compiles as C") { CHECK_EQ(sl_test_pad_c(), 0); }

TEST_CASE("before init and after shutdown every channel reads no controller, with zero fields") {
    Rig rig;
    REQUIRE(rig.started);
    const sl_input_device pad = Rig::add(1, 0);
    REQUIRE(pad.id != 0);
    REQUIRE(Rig::button(pad, 10, SL_INPUT_GAMEPAD_SOUTH, 1));
    sl_input_begin_retrace(100);

    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    CHECK_EQ(sl_pad_read(status), 0u);
    for (const sl_pad_status& s : status)
        CHECK(empty(s));
    REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
    CHECK_EQ(sl_pad_read(status), SL_PAD_CHAN0_BIT);
    sl_pad_shutdown();
    CHECK_EQ(sl_pad_read(status), 0u);
    for (const sl_pad_status& s : status)
        CHECK(empty(s));
    CHECK_EQ(sl_pad_read(nullptr), 0u);
}

TEST_CASE("one pad reads on channel 0 as the GameCube profile maps it, in analog mode 3") {
    Rig rig;
    REQUIRE(rig.started);
    REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
    const sl_input_device pad = Rig::add(1, 0);
    REQUIRE(pad.id != 0);
    REQUIRE(Rig::button(pad, 10, SL_INPUT_GAMEPAD_SOUTH, 1));
    REQUIRE(Rig::button(pad, 11, SL_INPUT_GAMEPAD_START, 1));
    REQUIRE(Rig::button(pad, 12, SL_INPUT_GAMEPAD_DPAD_UP, 1));
    REQUIRE(Rig::axis(pad, 13, SL_INPUT_GAMEPAD_LEFT_X, 32767));
    REQUIRE(Rig::axis(pad, 14, SL_INPUT_GAMEPAD_LEFT_Y, -32768)); // up
    REQUIRE(Rig::axis(pad, 15, SL_INPUT_GAMEPAD_RIGHT_X, -32768));
    REQUIRE(Rig::axis(pad, 16, SL_INPUT_GAMEPAD_RIGHT_Y, 32767)); // C-stick down
    REQUIRE(Rig::axis(pad, 17, SL_INPUT_GAMEPAD_LEFT_TRIGGER, 32767));
    REQUIRE(Rig::axis(pad, 18, SL_INPUT_GAMEPAD_RIGHT_TRIGGER, 16384));
    sl_input_begin_retrace(100);

    sl_input_gc_pad profile;
    REQUIRE_EQ(sl_input_gc_read(0, SL_INPUT_VIEW_RETRACE, &profile), SL_OK);
    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    CHECK_EQ(sl_pad_read(status), SL_PAD_CHAN0_BIT);
    const sl_pad_status& s = status[0];
    // L's click: the left trigger is pulled all the way.
    CHECK_EQ(s.button, static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A | SL_INPUT_GC_BUTTON_START | SL_INPUT_GC_BUTTON_UP |
                                             SL_INPUT_GC_BUTTON_L));
    CHECK_EQ(s.stick_x, profile.stick_x);
    CHECK_EQ(s.stick_y, profile.stick_y);
    CHECK_EQ(s.substick_x, profile.substick_x);
    CHECK_EQ(s.substick_y, profile.substick_y);
    CHECK_EQ(s.trigger_l, profile.trigger_l);
    CHECK_EQ(s.trigger_r, profile.trigger_r);
    CHECK(s.stick_x > 0);
    CHECK(s.stick_y > 0);
    CHECK(s.substick_x < 0);
    CHECK(s.substick_y < 0);
    CHECK(s.trigger_l > s.trigger_r);
    CHECK(s.trigger_r > 0);
    CHECK_EQ(s.analog_a, uint8_t{0});
    CHECK_EQ(s.analog_b, uint8_t{0});
    CHECK_EQ(s.err, int8_t{SL_PAD_ERR_NONE});
    for (int n = 1; n < SL_PAD_MAX_CHANNELS; ++n)
        CHECK(empty(status[n]));
}

TEST_CASE("an event at a retrace's deadline is in that retrace's read; one after it is in the next") {
    Rig rig;
    REQUIRE(rig.started);
    REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
    const sl_input_device pad = Rig::add(1, 0);
    sl_input_begin_retrace(1000);
    CHECK_EQ(read_buttons(), uint16_t{0});

    REQUIRE(Rig::button(pad, 2000, SL_INPUT_GAMEPAD_SOUTH, 1));
    REQUIRE(Rig::button(pad, 2001, SL_INPUT_GAMEPAD_WEST, 1));
    sl_input_begin_retrace(2000);
    CHECK_EQ(read_buttons(), static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A));
    sl_input_begin_retrace(3000);
    CHECK_EQ(read_buttons(), static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A | SL_INPUT_GC_BUTTON_B));
}

TEST_CASE("a press and release inside one partition reads as held, then released in the next") {
    Rig rig;
    REQUIRE(rig.started);
    REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
    const sl_input_device pad = Rig::add(1, 0);
    sl_input_begin_retrace(1000);
    REQUIRE(Rig::button(pad, 1200, SL_INPUT_GAMEPAD_SOUTH, 1));
    REQUIRE(Rig::button(pad, 1300, SL_INPUT_GAMEPAD_SOUTH, 0));
    sl_input_begin_retrace(2000);
    CHECK_EQ(read_buttons(), static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A));
    sl_input_begin_retrace(3000);
    CHECK_EQ(read_buttons(), uint16_t{0});
}

TEST_CASE("with tick_view set, reads follow the tick partition, not later retraces") {
    Rig rig;
    REQUIRE(rig.started);
    const sl_pad_desc desc{.tick_view = 1};
    REQUIRE_EQ(sl_pad_init(&desc), SL_OK);
    const sl_input_device pad = Rig::add(1, 0);
    REQUIRE(Rig::button(pad, 500, SL_INPUT_GAMEPAD_SOUTH, 1));
    sl_input_begin_tick(1000);
    CHECK_EQ(read_buttons(), static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A));

    REQUIRE(Rig::button(pad, 1500, SL_INPUT_GAMEPAD_SOUTH, 0));
    REQUIRE(Rig::button(pad, 1600, SL_INPUT_GAMEPAD_WEST, 1));
    sl_input_begin_retrace(2000);
    CHECK_EQ(read_buttons(), static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A));
    sl_input_begin_tick(3000);
    CHECK_EQ(read_buttons(), static_cast<uint16_t>(SL_INPUT_GC_BUTTON_B));

    // A second init replaces the desc: the retrace view again.
    REQUIRE(Rig::button(pad, 3500, SL_INPUT_GAMEPAD_WEST, 0));
    sl_input_begin_retrace(4000);
    CHECK_EQ(read_buttons(), static_cast<uint16_t>(SL_INPUT_GC_BUTTON_B));
    REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
    CHECK_EQ(read_buttons(), uint16_t{0});
}

TEST_CASE("removing the device reads no controller, and adding it again restores channel 0") {
    Rig rig;
    REQUIRE(rig.started);
    REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
    sl_input_device pad = Rig::add(7, 0);
    sl_input_begin_retrace(1000);
    uint32_t result = 0;
    read_buttons(&result);
    CHECK_EQ(result, SL_PAD_CHAN0_BIT);

    REQUIRE_EQ(sl_input_device_remove(pad, 1500), SL_OK);
    sl_input_begin_retrace(2000);
    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    CHECK_EQ(sl_pad_read(status), 0u);
    CHECK(empty(status[0]));

    pad = Rig::add(7, 2500);
    REQUIRE(pad.id != 0);
    REQUIRE(Rig::button(pad, 2600, SL_INPUT_GAMEPAD_NORTH, 1));
    sl_input_begin_retrace(3000);
    CHECK_EQ(sl_pad_read(status), SL_PAD_CHAN0_BIT);
    CHECK_EQ(status[0].err, int8_t{SL_PAD_ERR_NONE});
    CHECK_EQ(status[0].button, static_cast<uint16_t>(SL_INPUT_GC_BUTTON_Y));
}

TEST_CASE("the motor reaches input's rumble; bad arguments send nothing, before init too") {
    Rig rig;
    REQUIRE(rig.started);
    for (uint64_t id = 100; id < 104; ++id)
        REQUIRE(Rig::add(id, 0).id != 0);
    sl_input_begin_retrace(1000);

    const uint32_t bad[SL_PAD_MAX_CHANNELS] = {SL_PAD_MOTOR_RUMBLE, SL_PAD_MOTOR_RUMBLE, 3, SL_PAD_MOTOR_RUMBLE};
    const uint32_t rumble[SL_PAD_MAX_CHANNELS] = {SL_PAD_MOTOR_RUMBLE, SL_PAD_MOTOR_RUMBLE, SL_PAD_MOTOR_RUMBLE,
                                                  SL_PAD_MOTOR_RUMBLE};
    for (int pass = 0; pass < 2; ++pass) {
        CHECK_EQ(sl_pad_control_motor(-1, SL_PAD_MOTOR_RUMBLE), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_pad_control_motor(4, SL_PAD_MOTOR_RUMBLE), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_pad_control_motor(0, 3), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_pad_control_all_motors(nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_pad_control_all_motors(bad), SL_ERROR_INVALID_ARGUMENT);
        sl_input_update();
        CHECK_EQ(rig.rumble.count, 0);
        if (pass == 0) {
            CHECK_EQ(sl_pad_control_motor(0, SL_PAD_MOTOR_RUMBLE), SL_ERROR_NOT_INITIALIZED);
            CHECK_EQ(sl_pad_control_all_motors(rumble), SL_ERROR_NOT_INITIALIZED);
            sl_input_update();
            CHECK_EQ(rig.rumble.count, 0);
            REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
        }
    }

    CHECK_EQ(sl_pad_control_motor(0, SL_PAD_MOTOR_RUMBLE), SL_OK);
    sl_input_update();
    REQUIRE_EQ(rig.rumble.count, 1);
    CHECK_EQ(rig.rumble.calls[0].backend_id, uint64_t{100});
    CHECK_EQ(rig.rumble.calls[0].intensity, 1.0f);
    CHECK_EQ(sl_pad_control_motor(0, SL_PAD_MOTOR_STOP), SL_OK);
    sl_input_update();
    REQUIRE_EQ(rig.rumble.count, 2);
    CHECK_EQ(rig.rumble.calls[1].intensity, 0.0f);
    CHECK_EQ(rig.rumble.calls[1].hard_stop, 0);
    CHECK_EQ(sl_pad_control_motor(0, SL_PAD_MOTOR_STOP_HARD), SL_OK);
    sl_input_update();
    REQUIRE_EQ(rig.rumble.count, 3);
    CHECK_EQ(rig.rumble.calls[2].intensity, 0.0f);
    CHECK_EQ(rig.rumble.calls[2].hard_stop, 1);
    sl_pad_set_spec(1); // before PAD_SPEC_2: no hard stop
    CHECK_EQ(sl_pad_control_motor(0, SL_PAD_MOTOR_STOP_HARD), SL_OK);
    sl_input_update();
    REQUIRE_EQ(rig.rumble.count, 4);
    CHECK_EQ(rig.rumble.calls[3].intensity, 0.0f);
    CHECK_EQ(rig.rumble.calls[3].hard_stop, 0);
    sl_pad_set_spec(5);

    CHECK_EQ(sl_pad_control_all_motors(rumble), SL_OK);
    sl_input_update();
    REQUIRE_EQ(rig.rumble.count, 8);
    bool reached[4] = {};
    for (int i = 4; i < 8; ++i) {
        CHECK_EQ(rig.rumble.calls[i].intensity, 1.0f);
        const uint64_t id = rig.rumble.calls[i].backend_id;
        if (id >= 100 && id < 104)
            reached[id - 100] = true;
    }
    for (bool r : reached)
        CHECK(r);
}

TEST_CASE("with input stopped, the motor returns input's error") {
    Rig rig;
    REQUIRE(rig.started);
    REQUIRE_EQ(sl_pad_init(nullptr), SL_OK);
    sl_input_shutdown();
    CHECK_EQ(sl_pad_control_motor(0, SL_PAD_MOTOR_RUMBLE), SL_ERROR_NOT_INITIALIZED);
    sl_pad_status status[SL_PAD_MAX_CHANNELS];
    CHECK_EQ(sl_pad_read(status), 0u);
    CHECK(empty(status[0]));
}
