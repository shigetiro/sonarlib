// SPDX-License-Identifier: GPL-3.0-or-later
// The window system on SDL's dummy video driver: displays, windows, pacing records, and SDL events reaching input,
// with a virtual gamepad for buttons and rumble, and a virtual joystick SDL has no mapping for until one is added;
// the route to the overlay, with a fake route that records what it gets and the notices of pads coming and going, and
// the overlay itself; the video settings, the fullscreen keys, with the platform switching behind the
// window system's back, the pointer, and a device script's close; interpolation off, with the null sink's frames;
// and what a bound window's frames record of the settings for the GPU sink.
// Needs no display server.
#include "runtime/window.hpp"

#include <platform/platform.hpp>

#include <sonar/dev/render.h>
#include <sonar/input.h>
#include <sonar/dev/input_script.h>
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/settings.h>
#include <sonar/ui.h>
#include <sonar/window.h>
#include <sonar/dev/window.h>

#include <sonar/log.h>
#include <sonar/time.h>

#include "sl_test.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace {

constexpr uint16_t test_vendor = 0x1234;
constexpr uint16_t test_product = 0x5678;

// The intensity SDL last asked the virtual pad's motors for, 0..65535: its low and high motors.
uint16_t g_motor = 0;
uint16_t g_high = 0;

bool on_rumble(void*, Uint16 low, Uint16 high) {
    g_motor = low;
    g_high = high;
    return true;
}

void start(uint32_t flags = 0) {
    sl_init_desc init{};
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_window_init_desc desc{};
    desc.video_driver = "dummy";
    desc.flags = flags;
    REQUIRE_EQ(sl_window_init(&desc), SL_OK);
}

// Reads port 0 as a GameCube pad, after a tick that takes every event so far.
uint16_t gc_buttons() {
    sl_input_begin_tick(sl_time_now_ns() + 1);
    sl_input_gc_pad pad{};
    if (sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &pad) != SL_OK)
        return 0xFFFF;
    return pad.buttons;
}

void push_key(SDL_Scancode key, bool down) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = key;
    e.key.down = down;
    REQUIRE(SDL_PushEvent(&e));
}

} // namespace

TEST_CASE("window: lifetime") {
    sl_window_init_desc desc{};
    desc.video_driver = "dummy";
    CHECK_EQ(sl_window_init(&desc), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_window_pump(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_display_list(nullptr, 0), 0u);
    CHECK_EQ(sl_window_set_input_hook(nullptr, nullptr), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_window_toggle_fullscreen(), SL_ERROR_NOT_INITIALIZED);
    start();
    CHECK(sl_window_is_initialized());
    CHECK_EQ(sl_window_init(&desc), SL_ERROR_ALREADY_INITIALIZED);
    sl_window_shutdown();
    CHECK(!sl_window_is_initialized());
    // Unknown flags start nothing.
    desc.flags = 0x2;
    CHECK_EQ(sl_window_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    CHECK(!sl_window_is_initialized());
    desc.flags = 0;
    // Again, and sl_shutdown stops it.
    REQUIRE_EQ(sl_window_init(&desc), SL_OK);
    sl_shutdown();
    CHECK(!sl_window_is_initialized());
}

TEST_CASE("window: displays") {
    start();
    sl_display displays[4];
    const uint32_t count = sl_display_list(displays, 4);
    REQUIRE(count >= 1);
    sl_display_info info{};
    REQUIRE_EQ(sl_display_get_info(displays[0], &info), SL_OK);
    // The dummy driver's one display: 1024x768 at an unknown rate.
    CHECK_EQ(info.width, 1024u);
    CHECK_EQ(info.height, 768u);
    CHECK_EQ(info.pixel_width, 1024u);
    CHECK_EQ(info.refresh_rate.num, 0u);
    CHECK_EQ(info.vrr, SL_DISPLAY_VRR_UNKNOWN);
    CHECK(std::strlen(info.name) < SL_DISPLAY_NAME_SIZE);
    CHECK_EQ(sl_display_get_info(sl_display{0xDEAD}, &info), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_display_get_info(displays[0], nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

TEST_CASE("window: create, query, pump, destroy") {
    start();
    sl_window_desc bad{};
    bad.mode = static_cast<sl_window_mode>(3);
    CHECK_EQ(sl_window_create(&bad).id, 0u);
    bad = sl_window_desc{};
    bad.frame_limit = {0, 1};
    CHECK_EQ(sl_window_create(&bad).id, 0u);

    sl_window_desc desc{};
    desc.title = "window test";
    desc.width = 640;
    desc.height = 480;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(sl_window_pump(), SL_OK);

    sl_window_info info{};
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.width, 640u);
    CHECK_EQ(info.height, 480u);
    CHECK_EQ(info.pixel_width, 640u);
    CHECK_EQ(info.pixel_height, 480u);
    CHECK_EQ(info.mode, SL_WINDOW_WINDOWED);
    sl_display first{};
    REQUIRE(sl_display_list(&first, 1) >= 1);
    CHECK_EQ(info.display.id, first.id);
    CHECK_EQ(info.pacing, SL_WINDOW_PACING_VSYNC);
    // The dummy surface cannot wait for vertical blanks and the display's rate is unknown: VSync is a 60 Hz limiter.
    CHECK_EQ(info.present_wait, uint8_t{0});
    CHECK_EQ(info.frame_limit.num, 60u);
    CHECK_EQ(info.frame_limit.den, 1u);
    CHECK(!info.close_requested);
    CHECK(!sl_window_quit_requested());

    CHECK_EQ(sl_window_set_mode(window, SL_WINDOW_BORDERLESS, sl_display{0}), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.mode, SL_WINDOW_BORDERLESS);
    CHECK_EQ(sl_window_set_mode(window, SL_WINDOW_WINDOWED, sl_display{0}), SL_OK);
    CHECK_EQ(sl_window_set_mode(window, SL_WINDOW_WINDOWED, sl_display{0xDEAD}), SL_ERROR_NOT_FOUND);

    sl_window_destroy(window);
    CHECK_EQ(sl_window_get_info(window, &info), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_present(window, 1.0f), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

TEST_CASE("window: a virtual window has its desc's size and rate, and reads back black") {
    start();
    sl_window_desc bad{};
    bad.flags = SL_WINDOW_VIRTUAL;
    bad.refresh_rate = {0, 1};
    CHECK_EQ(sl_window_create(&bad).id, 0u);
    bad.refresh_rate = {0, 0};
    bad.width = 16385;
    CHECK_EQ(sl_window_create(&bad).id, 0u);

    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 16;
    desc.height = 9;
    desc.refresh_rate = {50, 1};
    desc.display = sl_display{0xDEAD}; // ignored: a virtual window has a display of its own
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(sl_window_pump(), SL_OK);

    sl_window_info info{};
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.width, 16u);
    CHECK_EQ(info.height, 9u);
    CHECK_EQ(info.pixel_width, 16u);
    CHECK_EQ(info.pixel_height, 9u);
    CHECK_EQ(info.pixel_density, 1.0f);
    CHECK_EQ(info.mode, SL_WINDOW_WINDOWED);
    CHECK_EQ(info.display.id, 0u);
    CHECK_EQ(info.refresh_rate.num, 50u);
    CHECK_EQ(info.vrr, SL_DISPLAY_VRR_OFF);
    CHECK(info.focused);
    // It presents immediately: VSync is the limiter at its refresh rate.
    CHECK_EQ(info.present_wait, uint8_t{0});
    CHECK_EQ(info.frame_limit.num, 50u);
    CHECK_EQ(sl_window_set_mode(window, SL_WINDOW_BORDERLESS, sl_display{0}), SL_ERROR_UNSUPPORTED);

    // Without a GPU device it shows black, with rows where row_bytes puts them.
    uint8_t pixels[9][80];
    std::memset(pixels, 0x55, sizeof(pixels));
    CHECK_EQ(sl_window_read_pixels(window, pixels, sizeof pixels, 63), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_read_pixels(window, nullptr, 0, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_window_present(window, 0.25f), SL_OK);
    REQUIRE_EQ(sl_window_read_pixels(window, pixels, sizeof pixels, 80), SL_OK);
    bool black = true;
    for (uint32_t y = 0; y < 9; ++y) {
        for (uint32_t x = 0; x < 16; ++x)
            black = black && pixels[y][x * 4] == 0 && pixels[y][x * 4 + 1] == 0 && pixels[y][x * 4 + 2] == 0 &&
                    pixels[y][x * 4 + 3] == 0xff;
        for (uint32_t x = 64; x < 80; ++x)
            black = black && pixels[y][x] == 0x55; // past the row: untouched
    }
    CHECK(black);

    // A present without frame_begin still leaves a record.
    CHECK_EQ(sl_window_present(window, 0.75f), SL_OK);
    sl_window_frame_record records[4];
    REQUIRE_EQ(sl_window_frame_records(window, records, 4), 2u);
    CHECK_EQ(records[1].alpha, 0.75f);
    CHECK_EQ(records[1].wait_ns, 0u);
    CHECK(records[1].present_ns >= records[1].start_ns);

    // A platform window has no pixels to read.
    sl_window_desc plain{};
    plain.width = 64;
    const sl_window other = sl_window_create(&plain);
    REQUIRE(other.id != 0);
    CHECK_EQ(sl_window_read_pixels(other, pixels, sizeof pixels, 0), SL_ERROR_UNSUPPORTED);
    sl_window_destroy(other);
    sl_window_destroy(window);
    CHECK_EQ(sl_window_read_pixels(window, pixels, sizeof pixels, 0), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

TEST_CASE("window: limited frames leave records") {
    start();
    sl_window_desc desc{};
    desc.width = 320;
    desc.pacing = SL_WINDOW_PACING_LIMITER;
    desc.frame_limit = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    sl_window_info info{};
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.height, 240u);
    CHECK_EQ(info.frame_limit.num, 1000u);

    for (int i = 0; i < 6; ++i) {
        CHECK(sl_window_frame_begin(window) != 0);
        CHECK_EQ(sl_window_present(window, 0.5f), SL_OK);
    }
    sl_window_frame_record records[8];
    // The count held comes back whatever fits, so a caller can size its array.
    CHECK_EQ(sl_window_frame_records(window, nullptr, 0), 6u);
    REQUIRE_EQ(sl_window_frame_records(window, records, 2), 6u);
    CHECK_EQ(records[0].index, uint64_t{4}); // the latest two
    CHECK_EQ(records[1].index, uint64_t{5});
    REQUIRE_EQ(sl_window_frame_records(window, records, 8), 6u);
    for (uint32_t i = 1; i < 6; ++i) {
        CHECK_EQ(records[i].index, uint64_t{i});
        // The limiter never begins a frame before its time on the schedule; a loaded host may begin it late.
        CHECK(records[i].start_ns >= records[0].start_ns + i * 1'000'000ull);
        CHECK_EQ(records[i].gpu_ns, 0u);
        CHECK_EQ(records[i].alpha, 0.5f);
        CHECK(records[i].present_ns >= records[i].start_ns);
    }

    CHECK_EQ(sl_window_set_pacing(window, SL_WINDOW_PACING_IMMEDIATE, sl_rate{0, 0}), SL_OK);
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.pacing, SL_WINDOW_PACING_IMMEDIATE);
    CHECK_EQ(info.frame_limit.num, 0u);
    CHECK_EQ(sl_window_set_pacing(window, SL_WINDOW_PACING_LIMITER, sl_rate{0, 1}), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

// Callback mode paced by a window: what each image was given, in loop order.
struct LoopTrace {
    sl_window window = {0};
    uint32_t pumps = 0;
    uint32_t ticks = 0;
    uint32_t images = 0;
    float alpha[64] = {};
    uint64_t time[64] = {};
    uint32_t pumps_before[64] = {};
};

void loop_pump(void* user, uint64_t) { ++static_cast<LoopTrace*>(user)->pumps; }

void loop_tick(void* user, const sl_tick_info* info) {
    ++static_cast<LoopTrace*>(user)->ticks;
    if (info->index >= 6)
        sl_runtime_quit();
}

void loop_present(void* user, float alpha, uint64_t present_ns) {
    auto* t = static_cast<LoopTrace*>(user);
    if (t->images < 64) {
        t->alpha[t->images] = alpha;
        t->time[t->images] = present_ns;
        t->pumps_before[t->images] = t->pumps;
    }
    ++t->images;
}

TEST_CASE("window: a window's pacing paces callback mode") {
    start();
    sl_window_desc desc{};
    desc.pacing = SL_WINDOW_PACING_LIMITER;
    desc.frame_limit = {400, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    sl_runtime_desc rd{};
    rd.tick_rate = {100, 1};
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);

    LoopTrace t;
    sl_loop_desc loop{};
    loop.tick = loop_tick;
    loop.present = loop_present;
    loop.pump = loop_pump;
    loop.window = window;
    loop.user = &t;
    // One pacing source: the window's, with a present callback, in real time.
    loop.present_rate = {60, 1};
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT);
    loop.present_rate = {0, 0};
    loop.uncapped = 1;
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT);
    loop.uncapped = 0;
    loop.present = nullptr;
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT);
    loop.present = loop_present;

    REQUIRE_EQ(sl_runtime_run(&loop), SL_OK);
    CHECK(t.ticks >= 6u);
    // About four images a tick; a loaded host may fit fewer.
    REQUIRE(t.images > t.ticks);
    sl_window_frame_record records[SL_WINDOW_FRAME_RECORDS];
    const uint32_t count = sl_window_frame_records(window, records, SL_WINDOW_FRAME_RECORDS);
    REQUIRE_EQ(count, t.images);
    for (uint32_t i = 0; i < count && i < 64; ++i) {
        // Each image is drawn for the time the window begins it, after a pump, and presented with its alpha.
        CHECK_EQ(t.time[i], records[i].start_ns);
        CHECK_EQ(records[i].alpha, t.alpha[i]);
        CHECK(t.alpha[i] >= 0.0f);
        CHECK(t.alpha[i] <= 1.0f);
        CHECK(t.pumps_before[i] > (i == 0 ? 0u : t.pumps_before[i - 1]));
        if (i > 0)
            CHECK(records[i].start_ns >= records[0].start_ns + i * 2'500'000ull);
    }

    sl_window_destroy(window);
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

TEST_CASE("window: a frame's time is on the runtime's clock") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 16;
    desc.height = 9;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);

    // With no runtime and in real time, the host's.
    for (int run = 0; run < 2; ++run) {
        sl_runtime_desc rd{};
        if (run == 1)
            REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
        const uint64_t before = sl_time_now_ns();
        const uint64_t frame = sl_window_frame_begin(window);
        CHECK(frame >= before);
        CHECK(frame <= sl_time_now_ns());
        CHECK_EQ(sl_window_present(window, 1.0f), SL_OK);
        sl_runtime_stop();
    }

    // Unpaced deterministic: the runtime's time, never 0.
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    CHECK_EQ(sl_window_frame_begin(window), uint64_t{1});
    REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK);
    CHECK_EQ(sl_window_frame_begin(window), sl_runtime_time_ns());
    sl_runtime_stop();

    // Paced: the virtual time the host's falls at, at or after the tick just begun and, but for what the frame
    // waited, within one tick of it.
    rd.paced = 1;
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    const uint64_t tick_ns = sl_rate_period_ns(sl_clock_get_rate()) + 1;
    for (int i = 0; i < 5; ++i) {
        REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK);
        const uint64_t now = sl_runtime_time_ns();
        const uint64_t before = sl_time_now_ns();
        const uint64_t frame = sl_window_frame_begin(window);
        const uint64_t waited = sl_time_now_ns() - before;
        CHECK(frame >= now);
        CHECK(frame - now <= tick_ns + waited);
        const float alpha = sl_clock_alpha(frame);
        CHECK(alpha >= 0.0f);
        CHECK(alpha <= 1.0f);
        CHECK_EQ(sl_window_present(window, alpha), SL_OK);
    }
    sl_runtime_stop();
    sl_window_destroy(window);
    sl_shutdown();
}

TEST_CASE("window: a pushed key reaches input") {
    start();
    // The keyboard appears before input starts; input gets it at the first pump after it starts.
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), 0u);

    push_key(SDL_SCANCODE_SPACE, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_A});
    push_key(SDL_SCANCODE_SPACE, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), 0u);

    // Input restarted: the keyboard joins it again.
    sl_input_shutdown();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    push_key(SDL_SCANCODE_RETURN, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_START});

    // A quit request reaches the game.
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    REQUIRE(SDL_PushEvent(&quit));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(sl_window_quit_requested());
    sl_shutdown();
}

TEST_CASE("window: a virtual gamepad's buttons and rumble") {
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);

    SDL_VirtualJoystickDesc pad;
    SDL_INIT_INTERFACE(&pad);
    pad.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    pad.vendor_id = test_vendor;
    pad.product_id = test_product;
    pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
    pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    pad.name = "sonarlib test pad";
    pad.Rumble = on_rumble;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&pad);
    REQUIRE(id != 0);
    SDL_Joystick* joystick = SDL_OpenJoystick(id);
    REQUIRE(joystick != nullptr);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(sl_input_port_device_count(0), 3u); // with the keyboard and mouse

    REQUIRE(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_A});
    REQUIRE(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), 0u);

    // The game's rumble reaches the pad at the next pump.
    REQUIRE_EQ(sl_input_rumble(0, SL_INPUT_RUMBLE_START), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(g_motor > 0);
    REQUIRE_EQ(sl_input_rumble(0, SL_INPUT_RUMBLE_STOP), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_motor, 0u);

    // Unplugged: input loses the pad.
    SDL_CloseJoystick(joystick);
    REQUIRE(SDL_DetachVirtualJoystick(id));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(sl_input_port_device_count(0), 2u); // the keyboard and mouse remain
    sl_shutdown();
}

TEST_CASE("window: no host devices while a script is loaded") {
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    const char script[] = "# no device of its own\n";
    const sl_input_script_desc desc{script, sizeof script - 1, {}};
    REQUIRE_EQ(sl_input_script_load(&desc, nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    SDL_VirtualJoystickDesc pad;
    SDL_INIT_INTERFACE(&pad);
    pad.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    pad.vendor_id = test_vendor;
    pad.product_id = test_product;
    pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
    pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    pad.name = "sonarlib test pad";
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&pad);
    REQUIRE(id != 0);
    SDL_Joystick* joystick = SDL_OpenJoystick(id);
    REQUIRE(joystick != nullptr);
    CHECK_EQ(sl_window_pump(), SL_OK);
    push_key(SDL_SCANCODE_SPACE, true);
    REQUIRE(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), 0u);
    for (uint32_t port = 0; port < 4; ++port)
        CHECK_EQ(sl_input_port_device_count(port), 0u);

    // Without the script, the host's keyboard, mouse and pad join at the next pump, the pad with East held.
    sl_input_shutdown();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(sl_input_port_device_count(0), 3u);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_X});
    push_key(SDL_SCANCODE_RETURN, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_X | SL_INPUT_GC_BUTTON_START});
    SDL_CloseJoystick(joystick);
    REQUIRE(SDL_DetachVirtualJoystick(id));
    sl_shutdown();
}

TEST_CASE("window: a script's close is a quit") {
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    const char script[] = "0 0 add gamepad\n3 close\n";
    const sl_input_script_desc desc{script, sizeof script - 1, {}};
    REQUIRE_EQ(sl_input_script_load(&desc, nullptr), SL_OK);
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    rd.tick_rate = {60000, 1001};
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    // The close is made at tick 3's boundary, and the first pump after it takes it.
    sl_tick_info info{};
    for (uint64_t tick = 1; tick <= 4; ++tick) {
        REQUIRE_EQ(sl_tick_wait(&info), SL_OK);
        REQUIRE_EQ(info.index, tick);
        CHECK_EQ(sl_window_quit_requested() != 0, tick > 3);
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK_EQ(sl_window_quit_requested() != 0, tick >= 3);
    }
    sl_runtime_stop();
    sl_shutdown();
}

TEST_CASE("window: a script's size resizes the bound window") {
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    sl_window_desc wd{};
    wd.width = 320;
    const sl_window window = sl_window_create(&wd);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const char script[] = "0 0 add gamepad\n2 size 400 300\n3 size 360 270\n";
    const sl_input_script_desc desc{script, sizeof script - 1, {}};
    REQUIRE_EQ(sl_input_script_load(&desc, nullptr), SL_OK);
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    rd.tick_rate = {60000, 1001};
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    // Each is made at its tick's boundary, and the first pump after it asks the platform, as a player's drag does:
    // SDL's dummy driver takes it at once.
    sl_tick_info tick{};
    for (uint64_t index = 1; index <= 4; ++index) {
        REQUIRE_EQ(sl_tick_wait(&tick), SL_OK);
        REQUIRE_EQ(tick.index, index);
        CHECK_EQ(sl_window_pump(), SL_OK);
        sl_window_info info{};
        REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
        CHECK_EQ(info.width, index < 2 ? 320u : index < 3 ? 400u : 360u);
        CHECK_EQ(info.height, index < 2 ? 240u : index < 3 ? 300u : 270u);
    }
    CHECK_EQ(sl_window_quit_requested(), 0);
    sl_runtime_stop();
    sl_shutdown();
}

// Key presses waiting in SDL's queue, which a pump that drains empties.
int queued_keys() { return SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP); }

int shown() { return 1; }

TEST_CASE("window: a pump drains near a partition's deadline") {
    constexpr uint64_t ms = 1'000'000;
    {
        // The rule alone: pumps 1 ms apart toward a deadline at 200 ms drain from two intervals before it.
        sonar::PumpRule rule;
        CHECK(rule.drains(100 * ms, 200 * ms, false)); // the clock's first
        for (uint64_t t = 101; t < 198; ++t)
            CHECK(!rule.drains(t * ms, 200 * ms, false));
        CHECK(rule.drains(198 * ms, 200 * ms, false));
        CHECK(rule.drains(199 * ms, 200 * ms, false));
        CHECK(rule.drains(200 * ms, 200 * ms, false)); // at the deadline
        // A longer interval is taken at once: 50 ms after the last, a deadline 50 ms off drains; then it falls by
        // an eighth a pump, and 20 pumps 1 ms apart later one 29 ms off does not.
        CHECK(rule.drains(250 * ms, 300 * ms, false));
        for (uint64_t t = 251; t <= 270; ++t)
            (void)rule.drains(t * ms, 300 * ms, false);
        CHECK(!rule.drains(271 * ms, 300 * ms, false));
        CHECK(rule.drains(272 * ms, 300 * ms, true));    // asked
        CHECK(rule.drains(273 * ms, UINT64_MAX, false)); // no partition due
        CHECK(rule.drains(5 * ms, 300 * ms, false));     // the clock went back: a runtime started
        CHECK(!rule.drains(6 * ms, 300 * ms, false));    // and the interval with it
        rule.reset();
        CHECK(rule.drains(7 * ms, 300 * ms, false));
    }

    // On the library's runtime, deterministic: its time moves only at the tick waits, so pumps between two are at
    // one time and their interval falls.
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    rd.tick_rate = {60000, 1001};
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    sl_tick_info info{};
    REQUIRE_EQ(sl_tick_wait(&info), SL_OK);
    push_key(SDL_SCANCODE_SPACE, true);
    CHECK_EQ(sl_window_pump(), SL_OK); // the runtime's clock is behind the host's: its first
    CHECK_EQ(queued_keys(), 0);
    // At the same time again, the next retrace a tick off: no drain, and the press waits in the queue.
    push_key(SDL_SCANCODE_SPACE, false);
    for (int i = 0; i < 4; ++i)
        CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 1);
    // A tick later the interval is a tick, and the next deadline within two: the first pump drains.
    REQUIRE_EQ(sl_tick_wait(&info), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 0);
    for (int i = 0; i < 16; ++i)
        CHECK_EQ(sl_window_pump(), SL_OK);
    push_key(SDL_SCANCODE_SPACE, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 1);
    // The overlay shown: every pump drains.
    {
        const sonar::EventRoute route{[](const sl_ui_event&) { return 0; }, [] { return 0u; }, shown, nullptr, nullptr};
        sonar::set_event_route(&route);
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK_EQ(queued_keys(), 0);
        push_key(SDL_SCANCODE_SPACE, false);
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK_EQ(queued_keys(), 0);
        sonar::set_event_route(nullptr);
    }
    push_key(SDL_SCANCODE_SPACE, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 1);
    // The clock paused: nothing is due, and every pump drains.
    sl_clock_pause();
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 0);
    push_key(SDL_SCANCODE_SPACE, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 0);
    sl_clock_resume();
    // The runtime stopped: likewise.
    for (int i = 0; i < 16; ++i)
        CHECK_EQ(sl_window_pump(), SL_OK);
    push_key(SDL_SCANCODE_SPACE, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 1);
    sl_runtime_stop();
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 0);
    push_key(SDL_SCANCODE_SPACE, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(queued_keys(), 0);
    sl_shutdown();
}

TEST_CASE("window: events before the runtime are stamped 0") {
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    push_key(SDL_SCANCODE_SPACE, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    // A deterministic run's time starts at 0, and its tick 0 takes events up to 0: the key pressed before it.
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    sl_input_gc_pad pad{};
    REQUIRE_EQ(sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &pad), SL_OK);
    CHECK_EQ(pad.buttons, uint16_t{SL_INPUT_GC_BUTTON_A});
    CHECK_EQ(pad.pressed, uint16_t{SL_INPUT_GC_BUTTON_A});
    sl_runtime_stop();
    sl_shutdown();
}

// ---- The route to the overlay ---------------------------------------------------------------------------------------

namespace {

// An event the route was handed.
struct Routed {
    sl_ui_event_type type;
    uint32_t code;
    int32_t down;
    float x, y;
    char text[16];
};

// A fake overlay in the pump (sonar::set_event_route): it records what it is handed, takes it while `take` says,
// and wants the devices `wants` names.
struct FakeRoute {
    static constexpr uint32_t capacity = 64;
    Routed events[capacity] = {};
    uint32_t count = 0;
    bool take = false;
    uint32_t wants = 0;
    // The pad family the window told it of with each gamepad event, and how often.
    uint32_t pads = 0;
    uint8_t pad_family = 0xff;
    char pad_face[4] = {};
};

FakeRoute g_fake;

int fake_handle(const sl_ui_event& event) {
    if (g_fake.count < FakeRoute::capacity) {
        Routed& r = g_fake.events[g_fake.count++];
        r = Routed{event.type, event.code, event.down, event.x, event.y, {}};
        if (event.text)
            std::snprintf(r.text, sizeof r.text, "%s", event.text);
    }
    return g_fake.take ? 1 : 0;
}

uint32_t fake_wants() { return g_fake.wants; }

void fake_gamepad(uint8_t family, const char* face) {
    ++g_fake.pads;
    g_fake.pad_family = family;
    std::memcpy(g_fake.pad_face, face, 3);
}

constexpr sonar::EventRoute fake_route{fake_handle, fake_wants, nullptr, fake_gamepad, nullptr};

// Installs the fake route, empty, taking nothing and wanting nothing, for a scope. The route outlives the window
// system, so the scope takes it out again.
class Route {
  public:
    Route() {
        g_fake = FakeRoute{};
        sonar::set_event_route(&fake_route);
    }
    ~Route() { sonar::set_event_route(nullptr); }
    Route(const Route&) = delete;
    Route& operator=(const Route&) = delete;
};

// Checks the route's event at `index`.
void check_routed(uint32_t index, sl_ui_event_type type, uint32_t code, int32_t down) {
    REQUIRE(index < g_fake.count);
    CHECK_EQ(g_fake.events[index].type, type);
    CHECK_EQ(g_fake.events[index].code, code);
    CHECK_EQ(g_fake.events[index].down, down);
}

// Port 0 as a GameCube pad, after a tick that takes every event so far.
sl_input_gc_pad gc_pad() {
    sl_input_begin_tick(sl_time_now_ns() + 1);
    sl_input_gc_pad pad{};
    CHECK_EQ(sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &pad), SL_OK);
    return pad;
}

// Drives a GameCube button from a key or a mouse button on port 0 too, besides the default bindings, so input
// shows whether it saw a key they leave out, and a press and release within one pump show as the tick's edges.
void bind_button(sl_input_source_kind kind, uint32_t code, uint32_t bit) {
    sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
    const uint32_t count = sl_input_port_get_bindings(0, bindings, SL_INPUT_MAX_BINDINGS);
    REQUIRE(count < SL_INPUT_MAX_BINDINGS);
    bindings[count] = sl_input_binding{};
    bindings[count].control = SL_INPUT_CONTROL_BUTTON(bit);
    bindings[count].sources[0] = sl_input_source{static_cast<uint8_t>(kind), 0, static_cast<uint16_t>(code)};
    REQUIRE_EQ(sl_input_port_set_bindings(0, bindings, count + 1, sl_time_now_ns()), SL_OK);
}

// The first platform window, as SDL knows it.
SDL_Window* sdl_window() {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_Window* first = windows && count > 0 ? windows[0] : nullptr;
    SDL_free(windows);
    return first;
}

void push_text(SDL_WindowID window, const char* text) {
    SDL_Event e{};
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.windowID = window;
    e.text.text = text;
    REQUIRE(SDL_PushEvent(&e));
}

void push_motion(SDL_WindowID window, float x, float y) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.windowID = window;
    e.motion.x = x;
    e.motion.y = y;
    REQUIRE(SDL_PushEvent(&e));
}

void push_wheel(SDL_WindowID window, float x, float y) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_WHEEL;
    e.wheel.windowID = window;
    e.wheel.x = x;
    e.wheel.y = y;
    REQUIRE(SDL_PushEvent(&e));
}

void push_button(uint8_t button, bool down) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.button = button;
    e.button.down = down;
    REQUIRE(SDL_PushEvent(&e));
}

void push_focus_lost(SDL_WindowID window) {
    SDL_Event e{};
    e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    e.window.windowID = window;
    REQUIRE(SDL_PushEvent(&e));
}

// A virtual gamepad, as the gamepad case's.
struct Pad {
    SDL_JoystickID id = 0;
    SDL_Joystick* joystick = nullptr;
};

Pad attach_pad() {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = test_vendor;
    desc.product_id = test_product;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "sonarlib test pad";
    Pad pad;
    pad.id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(pad.id != 0);
    pad.joystick = SDL_OpenJoystick(pad.id);
    REQUIRE(pad.joystick != nullptr);
    return pad;
}

void detach_pad(const Pad& pad) {
    SDL_CloseJoystick(pad.joystick);
    CHECK(SDL_DetachVirtualJoystick(pad.id));
}

// A virtual joystick SDL has no gamepad mapping for, as an adapter or an old pad without one shows: 12 buttons,
// 4 axes and a hat. Its rumble lands in g_motor and g_high.
Pad attach_stick() {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_UNKNOWN;
    desc.vendor_id = test_vendor;
    desc.product_id = test_product;
    desc.nbuttons = 12;
    desc.naxes = 4;
    desc.nhats = 1;
    desc.name = "sonarlib test stick";
    desc.Rumble = on_rumble;
    Pad pad;
    pad.id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(pad.id != 0);
    pad.joystick = SDL_OpenJoystick(pad.id);
    REQUIRE(pad.joystick != nullptr);
    return pad;
}

// The notices a route got: how many, and the last one's text and warning.
struct Notices {
    uint32_t count = 0;
    char last[160] = {};
    int warn = -1;
};

Notices g_notices;

void fake_notice(const char* text, int warn) {
    ++g_notices.count;
    std::snprintf(g_notices.last, sizeof g_notices.last, "%s", text);
    g_notices.warn = warn;
}

constexpr sonar::EventRoute notice_route{fake_handle, fake_wants, nullptr, nullptr, fake_notice};

// Installs the notice route, with none yet, for a scope.
class NoticeRoute {
  public:
    NoticeRoute() {
        g_fake = FakeRoute{};
        g_notices = Notices{};
        sonar::set_event_route(&notice_route);
    }
    ~NoticeRoute() { sonar::set_event_route(nullptr); }
    NoticeRoute(const NoticeRoute&) = delete;
    NoticeRoute& operator=(const NoticeRoute&) = delete;
};

// A window on the dummy driver, with input started and every device joined.
sl_window start_with_window(uint32_t flags = 0) {
    start(flags);
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    sl_window_desc desc{};
    desc.width = 320;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(sl_window_pump(), SL_OK);
    return window;
}

} // namespace

TEST_CASE("window: a pad that comes or goes is a notice naming it and its player") {
    NoticeRoute route;
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_notices.count, 0u); // the keyboard and the mouse are no news
    const Pad pad = attach_pad();
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_notices.count, 1u);
    CHECK_EQ(g_notices.last, "sonarlib test pad connected: player 1");
    CHECK_EQ(g_notices.warn, 0);
    detach_pad(pad);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_notices.count, 2u);
    CHECK_EQ(g_notices.last, "sonarlib test pad disconnected: player 1");
    CHECK_EQ(g_notices.warn, 1);

    // A device script's devices are the only ones: a host's pad is no news. A script loads before any device.
    sl_input_shutdown();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    const char script[] = "# no device of its own\n";
    const sl_input_script_desc desc{script, sizeof script - 1, {}};
    REQUIRE_EQ(sl_input_script_load(&desc, nullptr), SL_OK);
    const Pad again = attach_pad();
    CHECK_EQ(sl_window_pump(), SL_OK);
    detach_pad(again);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_notices.count, 2u);
    sl_shutdown();
}

TEST_CASE("window: a joystick without a mapping drives nothing until one is added, then joins as a pad") {
    NoticeRoute route;
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    const Pad stick = attach_stick();
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_notices.count, 1u);
    CHECK_EQ(g_notices.warn, 1);
    CHECK(std::strstr(g_notices.last, "sonarlib test stick") != nullptr);
    CHECK_EQ(sl_input_port_device_count(0), 2u); // the keyboard and the mouse
    REQUIRE(SDL_SetJoystickVirtualButton(stick.joystick, 0, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), 0u);

    // A mapping for its model, as the player's file has them: comments and another platform's line are skipped, and
    // a line naming no platform applies. The joystick comes again as a GameCube pad, its button 0, A, still held.
    char guid[33];
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(stick.id), guid, sizeof guid);
    char mappings[512];
    std::snprintf(mappings, sizeof mappings,
                  "# the player's mappings\n"
                  "%s,sonarlib mapped stick,a:b0,b:b1,x:b2,y:b3,start:b7,leftx:a0,lefty:a1,type:gamecube,\r\n"
                  "%s,another platform's,a:b1,platform:Nowhere,\n",
                  guid, guid);
    CHECK_EQ(sonar::platform::add_gamepad_mappings(mappings, std::strlen(mappings)), 1u);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(sl_input_port_device_count(0), 3u);
    CHECK_EQ(g_notices.count, 2u);
    CHECK_EQ(g_notices.last, "sonarlib mapped stick connected: player 1");
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_A});
    REQUIRE(SDL_SetJoystickVirtualButton(stick.joystick, 0, false));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), 0u);
    // The same mapping again replaces it: no model added.
    CHECK_EQ(sonar::platform::add_gamepad_mappings(mappings, std::strlen(mappings)), 0u);

    // A GameCube pad's motor coasts at the game's stop (SDL's low motor stopped beside a running high one) and brakes
    // at its hard stop (both stopped).
    REQUIRE_EQ(sl_input_rumble(0, SL_INPUT_RUMBLE_START), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(g_motor > 0);
    REQUIRE_EQ(sl_input_rumble(0, SL_INPUT_RUMBLE_STOP), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_motor, 0u);
    CHECK_EQ(g_high, 1u);
    REQUIRE_EQ(sl_input_rumble(0, SL_INPUT_RUMBLE_START), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(g_motor > 0);
    REQUIRE_EQ(sl_input_rumble(0, SL_INPUT_RUMBLE_HARD_STOP), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(g_motor, 0u);
    CHECK_EQ(g_high, 0u);
    detach_pad(stick);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(sl_input_port_device_count(0), 2u);
    sl_shutdown();
}

TEST_CASE("window: the route gets every event, translated") {
    const sl_window window = start_with_window();
    const Pad pad = attach_pad();
    CHECK_EQ(sl_window_pump(), SL_OK);
    bind_button(SL_INPUT_SOURCE_KEY, SDL_SCANCODE_W, SL_INPUT_GC_BIT_Z);
    bind_button(SL_INPUT_SOURCE_MOUSE_BUTTON, 1, SL_INPUT_GC_BIT_X);
    bind_button(SL_INPUT_SOURCE_MOUSE_BUTTON, 2, SL_INPUT_GC_BIT_Y);
    bind_button(SL_INPUT_SOURCE_MOUSE_BUTTON, 3, SL_INPUT_GC_BIT_LEFT);
    (void)gc_pad(); // the edges so far
    const SDL_WindowID id = SDL_GetWindowID(sdl_window());
    REQUIRE(id != 0);
    Route route;

    push_key(SDL_SCANCODE_W, true);
    push_key(SDL_SCANCODE_W, false);
    push_text(id, "h\xc3\xa9");
    push_motion(id, 12.5f, 7.0f);
    push_wheel(id, 1.0f, 1.0f);
    for (uint8_t button = 1; button <= 3; ++button) {
        push_button(button, true);
        push_button(button, false);
    }
    push_focus_lost(id);
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(g_fake.count, 12u);
    check_routed(0, SL_UI_EVENT_KEY, 26, 1);
    check_routed(1, SL_UI_EVENT_KEY, 26, 0);
    check_routed(2, SL_UI_EVENT_TEXT, 0, 0);
    CHECK(std::strcmp(g_fake.events[2].text, "h\xc3\xa9") == 0);
    check_routed(3, SL_UI_EVENT_MOUSE_MOVE, 0, 0);
    CHECK_EQ(g_fake.events[3].x, 12.5f);
    CHECK_EQ(g_fake.events[3].y, 7.0f);
    // The overlay's wheel is positive left.
    check_routed(4, SL_UI_EVENT_MOUSE_WHEEL, 0, 0);
    CHECK_EQ(g_fake.events[4].x, -1.0f);
    CHECK_EQ(g_fake.events[4].y, 1.0f);
    // SDL's left, middle and right are the overlay's 0, 2 and 1.
    const uint32_t ui_buttons[] = {0, 2, 1};
    for (uint32_t i = 0; i < 3; ++i) {
        check_routed(5 + i * 2, SL_UI_EVENT_MOUSE_BUTTON, ui_buttons[i], 1);
        check_routed(6 + i * 2, SL_UI_EVENT_MOUSE_BUTTON, ui_buttons[i], 0);
    }
    check_routed(11, SL_UI_EVENT_FOCUS, 0, 0);
    // The key and the buttons reached input too: each was pressed and released within the tick.
    constexpr uint16_t bound =
        SL_INPUT_GC_BUTTON_Z | SL_INPUT_GC_BUTTON_X | SL_INPUT_GC_BUTTON_Y | SL_INPUT_GC_BUTTON_LEFT;
    sl_input_gc_pad state = gc_pad();
    CHECK_EQ(state.pressed, bound);
    CHECK_EQ(state.released, bound);
    CHECK_EQ(state.buttons, 0u);

    CHECK_EQ(g_fake.pads, 0u); // none of those was a pad's
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(g_fake.count, 13u);
    check_routed(12, SL_UI_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 1);
    // With its event, the pad's family, as the platform layer read it from SDL when the pad opened.
    CHECK_EQ(g_fake.pads, 1u);
    const SDL_GamepadType type = SDL_GetGamepadTypeForID(pad.id);
    const sonar::platform::PadGlyphs glyphs =
        sonar::platform::pad_glyphs(type, SDL_GetGamepadButtonLabelForType(type, SDL_GAMEPAD_BUTTON_SOUTH),
                                    SDL_GetGamepadButtonLabelForType(type, SDL_GAMEPAD_BUTTON_EAST),
                                    SDL_GetGamepadButtonLabelForType(type, SDL_GAMEPAD_BUTTON_NORTH));
    CHECK_EQ(g_fake.pad_family, static_cast<uint8_t>(glyphs.family));
    CHECK_EQ(std::memcmp(g_fake.pad_face, glyphs.face, 3), 0);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_A});
    // At a virtual pad's first axis change, SDL reports each of its axes, some more than once: the route gets
    // them all, the stick among them.
    REQUIRE(SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_LEFTX, 16384));
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE(g_fake.count > 13u);
    bool stick = false;
    for (uint32_t i = 13; i < g_fake.count; ++i) {
        CHECK_EQ(g_fake.events[i].type, SL_UI_EVENT_GAMEPAD_AXIS);
        if (g_fake.events[i].code == SL_INPUT_GAMEPAD_LEFT_X) {
            CHECK_NEAR(g_fake.events[i].x, 0.5f, 0.001f);
            stick = true;
        }
    }
    CHECK(stick);
    state = gc_pad();
    CHECK(state.stick_x > 0);
    CHECK_EQ(state.buttons, uint16_t{SL_INPUT_GC_BUTTON_A});

    detach_pad(pad);
    sl_window_destroy(window);
    sl_shutdown();
}

TEST_CASE("window: each SDL pad type maps to its family of glyphs, and an unknown one to its labels") {
    using sonar::platform::pad_glyphs;
    using sonar::platform::PadFamily;
    const int a = SDL_GAMEPAD_BUTTON_LABEL_A, b = SDL_GAMEPAD_BUTTON_LABEL_B, x = SDL_GAMEPAD_BUTTON_LABEL_X,
              y = SDL_GAMEPAD_BUTTON_LABEL_Y, cross = SDL_GAMEPAD_BUTTON_LABEL_CROSS,
              circle = SDL_GAMEPAD_BUTTON_LABEL_CIRCLE, triangle = SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE,
              none = SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    const auto check = [](sonar::platform::PadGlyphs g, PadFamily family, const char* face) {
        CHECK_EQ(static_cast<int>(g.family), static_cast<int>(family));
        CHECK_EQ(std::memcmp(g.face, face, 3), 0);
    };
    for (int type : {SDL_GAMEPAD_TYPE_XBOX360, SDL_GAMEPAD_TYPE_XBOXONE})
        check(pad_glyphs(type, a, b, y), PadFamily::xbox, "ABY");
    for (int type : {SDL_GAMEPAD_TYPE_PS3, SDL_GAMEPAD_TYPE_PS4, SDL_GAMEPAD_TYPE_PS5})
        check(pad_glyphs(type, cross, circle, triangle), PadFamily::playstation, "\0\0\0");
    for (int type : {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT,
                     SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR,
                     SDL_GAMEPAD_TYPE_GAMECUBE})
        check(pad_glyphs(type, b, a, x), PadFamily::nintendo, "BAX");
    // A family's pad whose labels SDL doesn't know: the family's own letters.
    check(pad_glyphs(SDL_GAMEPAD_TYPE_XBOXONE, none, none, none), PadFamily::xbox, "ABY");
    check(pad_glyphs(SDL_GAMEPAD_TYPE_GAMECUBE, none, none, none), PadFamily::nintendo, "BAX");
    // No type: the labels say which family, or none does.
    check(pad_glyphs(SDL_GAMEPAD_TYPE_STANDARD, cross, circle, triangle), PadFamily::playstation, "\0\0\0");
    check(pad_glyphs(SDL_GAMEPAD_TYPE_UNKNOWN, a, b, y), PadFamily::xbox, "ABY");
    check(pad_glyphs(SDL_GAMEPAD_TYPE_STANDARD, b, a, x), PadFamily::generic, "\0\0\0");
    check(pad_glyphs(SDL_GAMEPAD_TYPE_UNKNOWN, none, none, none), PadFamily::generic, "\0\0\0");
}

TEST_CASE("window: what the route takes goes no further, except releases") {
    const sl_window window = start_with_window();
    const Pad pad = attach_pad();
    CHECK_EQ(sl_window_pump(), SL_OK);
    bind_button(SL_INPUT_SOURCE_MOUSE_BUTTON, 1, SL_INPUT_GC_BIT_X);
    Route route; // wanting nothing: what it takes is all that changes

    // Pressed before the route takes anything: input holds them.
    push_key(SDL_SCANCODE_W, true);
    push_button(1, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    sl_input_gc_pad state = gc_pad();
    CHECK(state.stick_y > 0);
    CHECK_EQ(state.buttons, uint16_t{SL_INPUT_GC_BUTTON_X});

    // A route that takes everything still lets the releases through.
    g_fake.take = true;
    push_key(SDL_SCANCODE_W, false);
    push_button(1, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    state = gc_pad();
    CHECK_EQ(state.stick_y, 0);
    CHECK_EQ(state.buttons, 0u);
    CHECK_EQ(state.released, uint16_t{SL_INPUT_GC_BUTTON_X});

    // The presses and the stick's motion it takes go no further.
    push_key(SDL_SCANCODE_W, true);
    push_button(1, true);
    REQUIRE(SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_LEFTX, 32767));
    CHECK_EQ(sl_window_pump(), SL_OK);
    state = gc_pad();
    CHECK_EQ(state.stick_y, 0);
    CHECK_EQ(state.stick_x, 0);
    CHECK_EQ(state.buttons, 0u);
    CHECK_EQ(state.pressed, 0u);
    bool saw_stick = false;
    for (uint32_t i = 0; i < g_fake.count; ++i)
        saw_stick = saw_stick || (g_fake.events[i].type == SL_UI_EVENT_GAMEPAD_AXIS &&
                                  g_fake.events[i].code == SL_INPUT_GAMEPAD_LEFT_X);
    CHECK(saw_stick);
    // Their releases are harmless: input reads them released.
    push_key(SDL_SCANCODE_W, false);
    push_button(1, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    state = gc_pad();
    CHECK_EQ(state.buttons, 0u);
    CHECK_EQ(state.released, 0u);

    // Taking nothing again, a press reaches input.
    g_fake.take = false;
    push_button(1, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_X});

    detach_pad(pad);
    sl_window_destroy(window);
    sl_shutdown();
}

TEST_CASE("window: input lets go while the route wants a device, and catches up after") {
    const sl_window window = start_with_window();
    const Pad pad = attach_pad();
    CHECK_EQ(sl_window_pump(), SL_OK);
    SDL_Window* sdl = sdl_window();
    REQUIRE(sdl != nullptr);
    Route route;

    push_key(SDL_SCANCODE_W, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(gc_pad().stick_y > 0);
    CHECK(!SDL_TextInputActive(sdl));

    // The route wants the keyboard: at that pump input lets go of W, and text input starts.
    g_fake.wants = SL_UI_WANTS_KEYBOARD;
    g_fake.take = true;
    CHECK_EQ(sl_window_pump(), SL_OK);
    sl_input_gc_pad state = gc_pad();
    CHECK_EQ(state.stick_y, 0);
    CHECK(SDL_TextInputActive(sdl));
    // A window opened meanwhile takes text from the start.
    sl_window_desc desc{};
    desc.width = 64;
    const sl_window other = sl_window_create(&desc);
    REQUIRE(other.id != 0);
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    REQUIRE_EQ(count, 2);
    CHECK(SDL_TextInputActive(windows[0]));
    CHECK(SDL_TextInputActive(windows[1]));
    SDL_free(windows);
    sl_window_destroy(other);

    // D pressed and W released meanwhile, both taken.
    push_key(SDL_SCANCODE_D, true);
    push_key(SDL_SCANCODE_W, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    state = gc_pad();
    CHECK_EQ(state.stick_x, 0);
    CHECK_EQ(state.stick_y, 0);

    // The route lets the keyboard go: at that pump input holds D and not W, and text input stops.
    g_fake.wants = 0;
    g_fake.take = false;
    CHECK_EQ(sl_window_pump(), SL_OK);
    state = gc_pad();
    CHECK(state.stick_x > 0);
    CHECK_EQ(state.stick_y, 0);
    CHECK(!SDL_TextInputActive(sdl));
    push_key(SDL_SCANCODE_D, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().stick_x, 0);

    // The same with the gamepads: the stick held right reads at rest while the route wants them, though it moves
    // meanwhile, and right again after.
    REQUIRE(SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_LEFTX, 32767));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(gc_pad().stick_x > 0);
    g_fake.wants = SL_UI_WANTS_GAMEPAD;
    g_fake.take = true;
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().stick_x, 0);
    CHECK(!SDL_TextInputActive(sdl));
    REQUIRE(SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_LEFTX, 20000));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().stick_x, 0);
    g_fake.wants = 0;
    g_fake.take = false;
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(gc_pad().stick_x > 0);

    detach_pad(pad);
    sl_window_destroy(window);
    sl_shutdown();
}

#if SONAR_WITH_UI
TEST_CASE("window: the overlay itself") {
    const sl_window window = start_with_window();
    // F1, the overlay's toggle, also drives Y, so input shows whether it saw it.
    bind_button(SL_INPUT_SOURCE_KEY, SDL_SCANCODE_F1, SL_INPUT_GC_BIT_Y);
    REQUIRE_EQ(sl_ui_init(nullptr), SL_OK);

    // F1 shows the overlay; neither its press nor W's after it reaches input.
    push_key(SDL_SCANCODE_F1, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(sl_ui_is_visible());
    CHECK_EQ(gc_pad().pressed, 0u);
    push_key(SDL_SCANCODE_F1, false);
    push_key(SDL_SCANCODE_W, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    sl_input_gc_pad state = gc_pad();
    CHECK_EQ(state.pressed, 0u);
    CHECK_EQ(state.stick_y, 0);

    // F1 again hides it, and its press stays the overlay's; W's next press reaches input.
    push_key(SDL_SCANCODE_W, false);
    push_key(SDL_SCANCODE_F1, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(!sl_ui_is_visible());
    state = gc_pad();
    CHECK_EQ(state.pressed, 0u);
    CHECK_EQ(state.buttons, 0u);
    push_key(SDL_SCANCODE_F1, false);
    push_key(SDL_SCANCODE_W, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(gc_pad().stick_y > 0);
    push_key(SDL_SCANCODE_W, false);
    CHECK_EQ(sl_window_pump(), SL_OK);

    // Without the overlay, F1 is a key like any other.
    sl_ui_shutdown();
    push_key(SDL_SCANCODE_F1, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_Y});

    sl_window_destroy(window);
    sl_shutdown();
}
#endif

// ---- Video settings -------------------------------------------------------------------------------------------------

namespace {

// The value a setting holds once its pending change applies.
int64_t target(sl_setting setting) {
    sl_setting_info info{};
    CHECK_EQ(sl_settings_get_info(setting, &info), SL_OK);
    return info.target_int;
}

sl_window_info window_info(sl_window window) {
    sl_window_info info{};
    CHECK_EQ(sl_window_get_info(window, &info), SL_OK);
    return info;
}

// One presented frame, which applies the video settings changed since the last.
void present_frame(sl_window window) {
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_window_present(window, 1.0f), SL_OK);
}

// Counts a module's warnings that hold some text, by default the platform's that a window cannot go fullscreen,
// and every warning of any module, with the console quiet meanwhile.
class Refusals {
  public:
    explicit Refusals(const char* module = "platform", const char* text = "cannot go fullscreen")
        : filter_{module, text, 0, 0} {
        REQUIRE_EQ(sl_log_add_sink(on_record, &filter_, &sink_), SL_OK);
        sl_log_set_console(0);
    }
    ~Refusals() {
        sl_log_set_console(1);
        sl_log_remove_sink(sink_);
    }
    Refusals(const Refusals&) = delete;
    Refusals& operator=(const Refusals&) = delete;
    int count() const { return filter_.count; }
    int warnings() const { return filter_.warnings; }

  private:
    struct Filter {
        const char* module;
        const char* text;
        int count;
        int warnings;
    };
    static void on_record(void* user, const sl_log_record* record) {
        Filter& filter = *static_cast<Filter*>(user);
        if (record->level != SL_LOG_WARN)
            return;
        ++filter.warnings;
        if (std::strcmp(record->module, filter.module) == 0 && std::strstr(record->message, filter.text))
            ++filter.count;
    }
    Filter filter_;
    sl_log_sink sink_{};
};

// A watch that does nothing, to take a watch slot.
void ignore_change(void*, sl_setting) {}

} // namespace

TEST_CASE("window: F11 and Alt+Return switch a bound window") {
    sl_window window = start_with_window();
    // F11 and the left Alt also drive Y and X, so input shows whether it saw them; Return is Start.
    bind_button(SL_INPUT_SOURCE_KEY, SDL_SCANCODE_F11, SL_INPUT_GC_BIT_Y);
    bind_button(SL_INPUT_SOURCE_KEY, SDL_SCANCODE_LALT, SL_INPUT_GC_BIT_X);

    // Unbound, F11 is a key like any other, and no setting is registered.
    push_key(SDL_SCANCODE_F11, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_Y});
    push_key(SDL_SCANCODE_F11, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    CHECK_EQ(sl_settings_find("sonar.video.mode").id, 0u);

    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    REQUIRE(mode.id != 0);
    CHECK_EQ(sl_settings_get_choice(mode), uint32_t{SL_WINDOW_WINDOWED});

    // Bound, F11 asks for borderless, which the next presented frame applies. Its press reaches neither input nor
    // a route that takes everything.
    {
        Route route;
        g_fake.take = true;
        push_key(SDL_SCANCODE_F11, true);
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK_EQ(target(mode), int64_t{SL_WINDOW_BORDERLESS});
        CHECK_EQ(gc_pad().pressed, 0u);
        CHECK_EQ(g_fake.count, 0u);
        push_key(SDL_SCANCODE_F11, false);
        CHECK_EQ(sl_window_pump(), SL_OK);
    }
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    CHECK_EQ(sl_settings_get_choice(mode), uint32_t{SL_WINDOW_BORDERLESS});

    // F11 again: windowed.
    push_key(SDL_SCANCODE_F11, true);
    push_key(SDL_SCANCODE_F11, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);

    // Alt held and Return pressed: borderless again. Input sees Alt, and not Return.
    push_key(SDL_SCANCODE_LALT, true);
    push_key(SDL_SCANCODE_RETURN, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    sl_input_gc_pad state = gc_pad();
    CHECK_EQ(state.buttons, uint16_t{SL_INPUT_GC_BUTTON_X});
    CHECK_EQ(state.pressed, uint16_t{SL_INPUT_GC_BUTTON_X});
    // Return's release reaches input, which reads Return released, as before the press.
    push_key(SDL_SCANCODE_RETURN, false);
    push_key(SDL_SCANCODE_LALT, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, 0u);
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    // The right Alt and keypad Enter do the same; Return alone is Start.
    push_key(SDL_SCANCODE_RALT, true);
    push_key(SDL_SCANCODE_KP_ENTER, true);
    push_key(SDL_SCANCODE_KP_ENTER, false);
    push_key(SDL_SCANCODE_RALT, false);
    push_key(SDL_SCANCODE_RETURN, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_START});
    push_key(SDL_SCANCODE_RETURN, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);

    // The window system forgets Alt when a window loses focus: Return after that is Start, and the mode stays.
    push_key(SDL_SCANCODE_LALT, true);
    push_focus_lost(SDL_GetWindowID(sdl_window()));
    push_key(SDL_SCANCODE_RETURN, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_X | SL_INPUT_GC_BUTTON_START});
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_WINDOWED});
    push_key(SDL_SCANCODE_RETURN, false);
    push_key(SDL_SCANCODE_LALT, false);
    CHECK_EQ(sl_window_pump(), SL_OK);

    // A window destroyed while bound is unbound: F11 reaches input again.
    sl_window_destroy(window);
    sl_window_desc desc{};
    desc.width = 320;
    window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    push_key(SDL_SCANCODE_F11, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_Y});
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_WINDOWED});
    sl_window_destroy(window);
    sl_shutdown();
}

namespace {

// A port's input hook: records what it is handed and takes the presses of one key or gamepad button, toggling
// fullscreen at each when `toggle` says.
struct Hooked {
    static constexpr uint32_t capacity = 64;
    sl_window_input_record records[capacity] = {};
    uint32_t count = 0;
    uint16_t take_type = SL_INPUT_EVENT_KEY;
    uint32_t take = 0; // a HID usage or an sl_input_gamepad_button; 0 with a key takes none
    bool toggle = false;
};

int hook(void* user, const sl_window_input_record* record) {
    Hooked& h = *static_cast<Hooked*>(user);
    if (h.count < Hooked::capacity)
        h.records[h.count++] = *record;
    if (record->event.type != h.take_type || record->event.code != h.take ||
        (h.take_type == SL_INPUT_EVENT_KEY && h.take == 0))
        return 0;
    if (h.toggle && record->event.value != 0)
        CHECK_EQ(sl_window_toggle_fullscreen(), SL_OK);
    return 1;
}

// The hook's last record of an event type, or NULL.
const sl_window_input_record* last_of(const Hooked& h, uint16_t type) {
    for (uint32_t i = h.count; i-- > 0;)
        if (h.records[i].event.type == type)
            return &h.records[i];
    return nullptr;
}

} // namespace

TEST_CASE("window: a port's input hook sees each event first, with the modifiers held, and takes presses") {
    start_with_window();
    const Pad pad = attach_pad();
    CHECK_EQ(sl_window_pump(), SL_OK);
    bind_button(SL_INPUT_SOURCE_KEY, SDL_SCANCODE_G, SL_INPUT_GC_BIT_Y);
    bind_button(SL_INPUT_SOURCE_MOUSE_BUTTON, 1, SL_INPUT_GC_BIT_X);
    (void)gc_pad(); // the edges so far
    Route route;
    Hooked hooked;
    hooked.take = SDL_SCANCODE_G;
    REQUIRE_EQ(sl_window_set_input_hook(hook, &hooked), SL_OK);

    // Ctrl and Shift held, then G: the hook sees each, Ctrl's press with Ctrl, and takes G's press, which reaches
    // neither the overlay nor input.
    push_key(SDL_SCANCODE_LCTRL, true);
    push_key(SDL_SCANCODE_RSHIFT, true);
    push_key(SDL_SCANCODE_G, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(hooked.count, 3u);
    CHECK_EQ(hooked.records[0].event.code, uint16_t{SDL_SCANCODE_LCTRL});
    CHECK_EQ(hooked.records[0].modifiers, SL_WINDOW_MOD_CTRL);
    const sl_window_input_record& g = hooked.records[2];
    CHECK_EQ(g.event.type, uint16_t{SL_INPUT_EVENT_KEY});
    CHECK_EQ(g.event.code, uint16_t{SDL_SCANCODE_G});
    CHECK(g.event.value != 0);
    CHECK_EQ(g.modifiers, SL_WINDOW_MOD_CTRL | SL_WINDOW_MOD_SHIFT);
    CHECK_EQ(g.kind, SL_INPUT_DEVICE_KEYBOARD);
    CHECK(g.device.id != 0);
    CHECK_EQ(g_fake.count, 2u);
    CHECK_EQ(gc_pad().buttons & SL_INPUT_GC_BUTTON_Y, 0u);

    // Its release goes on, whatever the hook says, to the overlay and input.
    push_key(SDL_SCANCODE_G, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(hooked.count, 4u);
    CHECK_EQ(hooked.records[3].event.value, 0);
    CHECK_EQ(g_fake.count, 3u);
    CHECK_EQ(gc_pad().buttons & SL_INPUT_GC_BUTTON_Y, 0u);

    // The modifiers follow the releases, and either side's keys: the right Alt and the left GUI.
    push_key(SDL_SCANCODE_LCTRL, false);
    push_key(SDL_SCANCODE_RSHIFT, false);
    push_key(SDL_SCANCODE_RALT, true);
    push_key(SDL_SCANCODE_LGUI, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(hooked.count, 8u);
    CHECK_EQ(hooked.records[4].modifiers, SL_WINDOW_MOD_SHIFT);
    CHECK_EQ(hooked.records[5].modifiers, 0u);
    CHECK_EQ(hooked.records[7].modifiers, SL_WINDOW_MOD_ALT | SL_WINDOW_MOD_GUI);
    // They are forgotten when a window loses focus.
    push_focus_lost(SDL_GetWindowID(sdl_window()));
    push_key(SDL_SCANCODE_H, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    REQUIRE_EQ(hooked.count, 9u);
    CHECK_EQ(hooked.records[8].modifiers, 0u);
    push_key(SDL_SCANCODE_H, false);
    push_key(SDL_SCANCODE_RALT, false);
    push_key(SDL_SCANCODE_LGUI, false);
    CHECK_EQ(sl_window_pump(), SL_OK);

    // A mouse button it leaves reaches input.
    push_button(1, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    const sl_window_input_record* mouse = last_of(hooked, SL_INPUT_EVENT_MOUSE_BUTTON);
    REQUIRE(mouse != nullptr);
    CHECK_EQ(mouse->event.code, uint16_t{1});
    CHECK_EQ(mouse->kind, SL_INPUT_DEVICE_MOUSE);
    CHECK((gc_pad().buttons & SL_INPUT_GC_BUTTON_X) != 0);
    push_button(1, false);
    CHECK_EQ(sl_window_pump(), SL_OK);

    // A gamepad button it takes, as a port's chord would, never reaches input.
    hooked.take_type = SL_INPUT_EVENT_GAMEPAD_BUTTON;
    hooked.take = SL_INPUT_GAMEPAD_SOUTH;
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    const sl_window_input_record* button = last_of(hooked, SL_INPUT_EVENT_GAMEPAD_BUTTON);
    REQUIRE(button != nullptr);
    CHECK_EQ(button->event.code, uint16_t{SL_INPUT_GAMEPAD_SOUTH});
    CHECK_EQ(button->kind, SL_INPUT_DEVICE_GAMEPAD);
    CHECK(button->device.id != 0);
    CHECK_EQ(gc_pad().buttons & SL_INPUT_GC_BUTTON_A, 0u);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
    CHECK_EQ(sl_window_pump(), SL_OK);

    // Removed, it sees nothing more, and G reaches input.
    REQUIRE_EQ(sl_window_set_input_hook(nullptr, &hooked), SL_OK);
    const uint32_t seen = hooked.count;
    push_key(SDL_SCANCODE_G, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(hooked.count, seen);
    CHECK((gc_pad().buttons & SL_INPUT_GC_BUTTON_Y) != 0);
    push_key(SDL_SCANCODE_G, false);
    CHECK_EQ(sl_window_pump(), SL_OK);

    // The window system forgets it when it stops.
    REQUIRE_EQ(sl_window_set_input_hook(hook, &hooked), SL_OK);
    detach_pad(pad);
    sl_window_shutdown();
    CHECK_EQ(sl_window_set_input_hook(hook, &hooked), SL_ERROR_NOT_INITIALIZED);
    sl_window_init_desc init{};
    init.video_driver = "dummy";
    REQUIRE_EQ(sl_window_init(&init), SL_OK);
    sl_window_desc desc{};
    desc.width = 320;
    REQUIRE(sl_window_create(&desc).id != 0);
    CHECK_EQ(sl_window_pump(), SL_OK);
    (void)gc_pad();
    push_key(SDL_SCANCODE_G, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK((gc_pad().buttons & SL_INPUT_GC_BUTTON_Y) != 0);
    CHECK_EQ(hooked.count, seen);
    sl_shutdown();
}

TEST_CASE("window: the hook takes a fullscreen key's press first, and a port switches fullscreen itself") {
    const sl_window window = start_with_window();
    CHECK_EQ(sl_window_toggle_fullscreen(), SL_ERROR_NOT_FOUND);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    REQUIRE(mode.id != 0);

    // The hook takes F11's press before the fullscreen keys see it.
    Hooked hooked;
    hooked.take = SDL_SCANCODE_F11;
    REQUIRE_EQ(sl_window_set_input_hook(hook, &hooked), SL_OK);
    push_key(SDL_SCANCODE_F11, true);
    push_key(SDL_SCANCODE_F11, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(hooked.count, 2u);
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_WINDOWED});

    // A port's own fullscreen key, F10, through its hook.
    hooked.take = SDL_SCANCODE_F10;
    hooked.toggle = true;
    push_key(SDL_SCANCODE_F10, true);
    push_key(SDL_SCANCODE_F10, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_BORDERLESS});
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);

    // And from anywhere on the main thread, as a menu's item would: windowed again.
    CHECK_EQ(sl_window_toggle_fullscreen(), SL_OK);
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    // With the bound window gone, nothing is bound.
    sl_window_destroy(window);
    CHECK_EQ(sl_window_toggle_fullscreen(), SL_ERROR_NOT_FOUND);
    sl_shutdown();
}

TEST_CASE("window: without the fullscreen keys, F11 and Alt+Return are keys like any other") {
    const sl_window window = start_with_window(SL_WINDOW_INIT_NO_FULLSCREEN_KEYS);
    bind_button(SL_INPUT_SOURCE_KEY, SDL_SCANCODE_F11, SL_INPUT_GC_BIT_Y);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    REQUIRE(mode.id != 0);

    push_key(SDL_SCANCODE_F11, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_Y});
    push_key(SDL_SCANCODE_F11, false);
    push_key(SDL_SCANCODE_LALT, true);
    push_key(SDL_SCANCODE_RETURN, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_pad().buttons, uint16_t{SL_INPUT_GC_BUTTON_START});
    push_key(SDL_SCANCODE_RETURN, false);
    push_key(SDL_SCANCODE_LALT, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    present_frame(window);
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_WINDOWED});
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);

    // The port switches by its own means.
    CHECK_EQ(sl_window_toggle_fullscreen(), SL_OK);
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    sl_window_destroy(window);
    sl_shutdown();
}

TEST_CASE("window: F11 acts when the setting already holds its mode") {
    const sl_window window = start_with_window();
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    REQUIRE(mode.id != 0);
    const uint32_t id = SDL_GetWindowID(sdl_window());
    REQUIRE(id != 0);
    const auto press_f11 = [] {
        push_key(SDL_SCANCODE_F11, true);
        push_key(SDL_SCANCODE_F11, false);
        CHECK_EQ(sl_window_pump(), SL_OK);
    };

    // The platform leaves fullscreen on its own while the setting holds borderless: F11 enters it again, at once.
    REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_BORDERLESS), SL_OK);
    present_frame(window);
    REQUIRE_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    REQUIRE_EQ(sonar::platform::set_window_mode(id, sonar::platform::WindowMode::windowed, 0), SL_OK);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    press_f11();
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    CHECK_EQ(sl_settings_get_choice(mode), uint32_t{SL_WINDOW_BORDERLESS});

    // The platform enters fullscreen on its own while the setting holds windowed: F11 leaves it, at once.
    press_f11();
    present_frame(window);
    REQUIRE_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    REQUIRE_EQ(sl_settings_get_choice(mode), uint32_t{SL_WINDOW_WINDOWED});
    REQUIRE_EQ(sonar::platform::set_window_mode(id, sonar::platform::WindowMode::borderless, 0), SL_OK);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    press_f11();
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    CHECK_EQ(sl_settings_get_choice(mode), uint32_t{SL_WINDOW_WINDOWED});

    // Exclusive, refused by the platform from windowed: F11 enters borderless, which the platform took last, and
    // the setting holds borderless.
    {
        Refusals refusals;
        REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_EXCLUSIVE), SL_OK);
        present_frame(window);
        CHECK_EQ(refusals.count(), 1);
    }
    REQUIRE_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    press_f11();
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_BORDERLESS});
    present_frame(window);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    CHECK_EQ(sl_settings_get_choice(mode), uint32_t{SL_WINDOW_BORDERLESS});

    // A platform that took exclusive, which the dummy driver never does: from windowed, F11 asks for exclusive.
    press_f11();
    present_frame(window);
    REQUIRE_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    REQUIRE(sonar::window_system() != nullptr);
    sonar::window_system()->fullscreen_taken(SL_WINDOW_EXCLUSIVE);
    press_f11();
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_EXCLUSIVE});
    {
        Refusals refusals;
        present_frame(window);
        CHECK_EQ(refusals.count(), 1);
    }
    REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_WINDOWED), SL_OK);
    present_frame(window);

    // After the window system shuts down and starts again, F11 from windowed enters borderless: the last run's
    // exclusive is forgotten.
    sl_window_shutdown();
    sl_window_init_desc desc{};
    desc.video_driver = "dummy";
    REQUIRE_EQ(sl_window_init(&desc), SL_OK);
    sl_window_desc window_desc{};
    window_desc.width = 320;
    const sl_window again = sl_window_create(&window_desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    REQUIRE_EQ(window_info(again).mode, SL_WINDOW_WINDOWED);
    press_f11();
    CHECK_EQ(target(mode), int64_t{SL_WINDOW_BORDERLESS});
    present_frame(again);
    CHECK_EQ(window_info(again).mode, SL_WINDOW_BORDERLESS);
    sl_shutdown();
}

TEST_CASE("window: the video settings apply at the next presented frame") {
    start();
    sl_window_desc desc{};
    desc.width = 320;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    const sl_setting pacing = sl_settings_find("sonar.video.pacing");
    const sl_setting limit = sl_settings_find("sonar.video.frame_limit");
    REQUIRE(mode.id != 0);
    REQUIRE(pacing.id != 0);
    REQUIRE(limit.id != 0);
    // The defaults are the window's: VSync, with no limiter rate asked.
    CHECK_EQ(sl_settings_get_choice(pacing), uint32_t{SL_WINDOW_PACING_VSYNC});
    CHECK_EQ(sl_settings_get_int(limit), int64_t{0});
    CHECK_EQ(sl_settings_set_int(limit, 1001), SL_ERROR_INVALID_ARGUMENT);

    REQUIRE_EQ(sl_settings_set_choice(pacing, SL_WINDOW_PACING_LIMITER), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(limit, 90), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(window_info(window).pacing, SL_WINDOW_PACING_VSYNC);
    CHECK(sl_window_frame_begin(window) != 0);
    sl_window_info info = window_info(window);
    CHECK_EQ(info.pacing, SL_WINDOW_PACING_LIMITER);
    CHECK_EQ(info.frame_limit.num, 90u);
    CHECK_EQ(info.frame_limit.den, 1u);
    CHECK_EQ(sl_window_present(window, 1.0f), SL_OK);

    // Exclusive fullscreen: the dummy driver lists no display modes, so the platform refuses it and says so, once:
    // it is the only warning. The window stays as it was, and the setting keeps the choice.
    {
        Refusals refusals;
        REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_EXCLUSIVE), SL_OK);
        present_frame(window);
        CHECK_EQ(refusals.count(), 1);
        CHECK_EQ(refusals.warnings(), 1);
    }
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);

    // So is a window created exclusive: one warning, and it opens windowed.
    {
        Refusals refusals;
        sl_window_desc exclusive_desc{};
        exclusive_desc.width = 320;
        exclusive_desc.mode = SL_WINDOW_EXCLUSIVE;
        const sl_window exclusive = sl_window_create(&exclusive_desc);
        REQUIRE(exclusive.id != 0);
        CHECK_EQ(refusals.count(), 1);
        CHECK_EQ(refusals.warnings(), 1);
        CHECK_EQ(window_info(exclusive).mode, SL_WINDOW_WINDOWED);
        sl_window_destroy(exclusive);
    }
    CHECK_EQ(sl_settings_get_choice(mode), uint32_t{SL_WINDOW_EXCLUSIVE});

    // A virtual window takes no fullscreen mode: bound, the window system refuses it and says so, and it stays
    // windowed.
    sl_window_desc virtual_desc{};
    virtual_desc.flags = SL_WINDOW_VIRTUAL;
    virtual_desc.width = 16;
    virtual_desc.height = 9;
    const sl_window virtual_window = sl_window_create(&virtual_desc);
    REQUIRE(virtual_window.id != 0);
    {
        Refusals refusals("window", "cannot take sonar.video.mode exclusive");
        REQUIRE_EQ(sl_window_settings_bind(virtual_window), SL_OK);
        CHECK_EQ(refusals.count(), 1);
        CHECK_EQ(refusals.warnings(), 1);
    }
    CHECK_EQ(window_info(virtual_window).mode, SL_WINDOW_WINDOWED);
    sl_shutdown();
}

TEST_CASE("window: the bind adopts stored values") {
    start();
    const char text[] = "sonar.video.pacing = \"immediate\"\n";
    REQUIRE_EQ(sl_settings_load_text(text, sizeof text - 1, nullptr), SL_OK);
    sl_window_desc desc{};
    desc.width = 320;
    desc.frame_limit = {120000, 1001}; // asked, not in use: the window paces by VSync
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(window_info(window).pacing, SL_WINDOW_PACING_VSYNC);

    // The stored pacing applies at once; the limiter's default is the window's asked rate in whole Hz.
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    CHECK_EQ(window_info(window).pacing, SL_WINDOW_PACING_IMMEDIATE);
    CHECK_EQ(sl_settings_get_choice(sl_settings_find("sonar.video.pacing")), uint32_t{SL_WINDOW_PACING_IMMEDIATE});
    CHECK_EQ(sl_settings_get_int(sl_settings_find("sonar.video.frame_limit")), int64_t{120});

    sl_window_destroy(window);
    CHECK_EQ(sl_window_settings_bind(window), SL_ERROR_INVALID_ARGUMENT);
    sl_window_shutdown();
    CHECK_EQ(sl_window_settings_bind(window), SL_ERROR_NOT_INITIALIZED);
    sl_shutdown();
}

TEST_CASE("window: sonarlib's settings carry the table's labels, units and costs") {
    start();
    sl_window_desc desc{};
    desc.width = 320;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const auto find = [](const char* key) {
        const sl_setting setting = sl_settings_find(key);
        REQUIRE(setting.id != 0);
        return setting;
    };
    const auto label = [](sl_setting setting, uint32_t index) {
        const char* text = sl_settings_get_choice_label(setting, index);
        return std::string(text ? text : "(null)");
    };

    const sl_setting antialiasing = find("sonar.video.antialiasing");
    CHECK_EQ(label(antialiasing, 0), std::string("Off"));
    CHECK_EQ(label(antialiasing, 1), std::string("SMAA"));
    CHECK_EQ(label(antialiasing, 2), std::string("SMAA ultra"));
    CHECK_EQ(sl_settings_get_cost(antialiasing, 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(antialiasing, 1), SL_SETTING_COST_HEAVY);

    const sl_setting msaa = find("sonar.video.msaa");
    CHECK_EQ(label(msaa, 2), std::string("4×"));
    CHECK_EQ(sl_settings_get_cost(msaa, 2), SL_SETTING_COST_HEAVY);

    const sl_setting upscale = find("sonar.video.upscale");
    CHECK_EQ(label(upscale, 5), std::string("FSR 1"));
    CHECK_EQ(sl_settings_get_cost(upscale, 1), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(upscale, 5), SL_SETTING_COST_MODERATE);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.sharpen"), 1), SL_SETTING_COST_MODERATE);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.widescreen"), 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.interpolation"), 0), SL_SETTING_COST_UNKNOWN);

    const sl_setting render_scale = find("sonar.video.render_scale");
    CHECK_EQ(std::string(sl_settings_get_unit(render_scale)), std::string("×"));
    CHECK_EQ(std::string(sl_settings_get_zero_label(render_scale)), std::string("Window"));
    CHECK_EQ(sl_settings_get_cost(render_scale, 0), SL_SETTING_COST_HEAVY);

    const sl_setting frame_limit = find("sonar.video.frame_limit");
    CHECK_EQ(std::string(sl_settings_get_unit(frame_limit)), std::string(" Hz"));
    CHECK_EQ(std::string(sl_settings_get_zero_label(frame_limit)), std::string("Display"));
    CHECK_EQ(std::string(sl_settings_get_unit(find("sonar.video.ui_scale"))), std::string("%"));

    CHECK_EQ(sl_settings_get_cost(find("sonar.video.anisotropy"), 4), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.dynamic_resolution"), 0), SL_SETTING_COST_SAVES);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.ambient_occlusion"), 0), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.smooth_text"), 0), SL_SETTING_COST_LIGHT);
    // Smoothed cutouts are on from the start: they act only while multisampling is on.
    const sl_setting smooth_cutouts = find("sonar.video.smooth_cutouts");
    CHECK_EQ(sl_settings_get_cost(smooth_cutouts, 0), SL_SETTING_COST_LIGHT);
    CHECK_EQ(sl_settings_get_bool(smooth_cutouts), 1);
    const sl_setting bloom = find("sonar.video.bloom");
    CHECK_EQ(sl_settings_get_cost(bloom, 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(bloom, 3), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.vibrancy"), 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_bool(find("sonar.video.vibrancy")), 0);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.added_lights"), 0), SL_SETTING_COST_MODERATE);
    CHECK_EQ(sl_settings_get_bool(find("sonar.video.added_lights")), 0);
    CHECK_EQ(sl_settings_get_cost(find("sonar.video.improved_effects"), 0), SL_SETTING_COST_MODERATE);
    CHECK_EQ(sl_settings_get_bool(find("sonar.video.improved_effects")), 0);
    CHECK_EQ(sl_settings_get_bool(find("sonar.video.hdr")), 0);
    const sl_setting shadows = find("sonar.video.shadows");
    CHECK_EQ(sl_settings_get_cost(shadows, 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(shadows, 1), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(shadows, 3), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(shadows, 4), SL_SETTING_COST_HEAVY);
    const sl_setting draw_distance = find("sonar.video.draw_distance");
    CHECK_EQ(label(draw_distance, 0), std::string("Game's"));
    CHECK_EQ(label(draw_distance, 1), std::string("Far plane"));
    CHECK_EQ(sl_settings_get_cost(draw_distance, 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(draw_distance, 1), SL_SETTING_COST_UNKNOWN);
    CHECK_EQ(sl_settings_get_choice(draw_distance), 0u);
    const sl_setting preset = find("sonar.video.preset");
    CHECK_EQ(sl_settings_get_cost(preset, 0), SL_SETTING_COST_SAVES);
    CHECK_EQ(sl_settings_get_cost(preset, 1), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(preset, 3), SL_SETTING_COST_MODERATE);
    CHECK_EQ(sl_settings_get_cost(preset, 4), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(preset, 5), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(preset, 6), SL_SETTING_COST_UNKNOWN);

    // The system menu's settings give no cost and no presentation.
    const sl_setting mode = find("sonar.video.mode");
    CHECK_EQ(sl_settings_get_cost(mode, 0), SL_SETTING_COST_UNKNOWN);
    CHECK(sl_settings_get_choice_label(mode, 0) == nullptr);

    sl_window_destroy(window);
    sl_window_shutdown();
    sl_shutdown();
}

// The culling hooks' input: the game's distances until the bound window's frame begins with far_plane chosen, and
// again once that window is gone.
TEST_CASE("window: sonar.video.draw_distance reaches the hooks at the bound window's frame_begin") {
    start();
    CHECK_EQ(sl_render_get_draw_distance(), 1.0f);
    sl_window_desc desc{};
    desc.width = 320;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    CHECK_EQ(sl_render_get_draw_distance(), 1.0f);
    const sl_setting setting = sl_settings_find("sonar.video.draw_distance");
    REQUIRE(setting.id != 0);
    REQUIRE_EQ(sl_settings_set_choice(setting, 1), SL_OK);
    CHECK_EQ(sl_render_get_draw_distance(), 1.0f); // applies with the frame
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK(std::isinf(sl_render_get_draw_distance()));
    REQUIRE_EQ(sl_settings_set_choice(setting, 0), SL_OK);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_render_get_draw_distance(), 1.0f);
    REQUIRE_EQ(sl_settings_set_choice(setting, 1), SL_OK);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK(std::isinf(sl_render_get_draw_distance()));
    sl_window_destroy(window);
    CHECK_EQ(sl_render_get_draw_distance(), 1.0f);
    sl_window_shutdown();
    sl_shutdown();
    CHECK_EQ(sl_render_get_draw_distance(), 1.0f);
}

TEST_CASE("window: a bind after a failed one finishes it, with one watch") {
    // The watch cannot be installed, as every slot is taken; the settings are registered meanwhile.
    start();
    sl_window_desc desc{};
    desc.width = 320;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    int slots[SL_SETTINGS_MAX_WATCHES] = {};
    uint32_t taken = 0;
    while (taken < SL_SETTINGS_MAX_WATCHES && sl_settings_add_watch(ignore_change, &slots[taken]) == SL_OK)
        ++taken;
    REQUIRE(taken > 0);
    REQUIRE_EQ(sl_settings_add_watch(ignore_change, nullptr), SL_ERROR_BUSY);
    CHECK_EQ(sl_window_settings_bind(window), SL_ERROR_BUSY);
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    REQUIRE(mode.id != 0);
    CHECK(sl_settings_find("sonar.video.pacing").id != 0);
    CHECK(sl_settings_find("sonar.video.frame_limit").id != 0);

    // With a slot free, the next bind installs the watch, and a bind after it leaves that watch the only one: the
    // slots are full again, and a change applies once, so the refused mode is tried and logged once.
    REQUIRE_EQ(sl_settings_remove_watch(ignore_change, &slots[0]), SL_OK);
    CHECK_EQ(sl_window_settings_bind(window), SL_OK);
    CHECK_EQ(sl_window_settings_bind(window), SL_OK);
    CHECK_EQ(sl_settings_add_watch(ignore_change, nullptr), SL_ERROR_BUSY);
    {
        Refusals refusals;
        REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_EXCLUSIVE), SL_OK);
        present_frame(window);
        CHECK_EQ(refusals.count(), 1);
        CHECK_EQ(refusals.warnings(), 1);
    }
    sl_shutdown();

    // A setting cannot be registered, as a key under sonar.video.pacing leaves it no leaf. Settings are never
    // unregistered, so the next bind fails the same way; it keeps the mode the first registered, registers
    // nothing twice, and does not report the bind done without the rest.
    start();
    const sl_window second = sl_window_create(&desc);
    REQUIRE(second.id != 0);
    sl_setting_desc blocker{};
    blocker.key = "sonar.video.pacing.blocked";
    blocker.type = SL_SETTING_BOOL;
    sl_setting blocked;
    REQUIRE_EQ(sl_settings_register(&blocker, &blocked), SL_OK);
    CHECK_EQ(sl_window_settings_bind(second), SL_ERROR_INVALID_ARGUMENT);
    CHECK(sl_settings_find("sonar.video.mode").id != 0);
    CHECK_EQ(sl_settings_find("sonar.video.pacing").id, 0u);
    const uint32_t count = sl_settings_count();
    CHECK_EQ(sl_window_settings_bind(second), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_count(), count);
    sl_shutdown();
}

TEST_CASE("window: the pointer hides over a fullscreen bound window") {
    start();
    sl_window_desc desc{};
    desc.width = 320;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting mode = sl_settings_find("sonar.video.mode");
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(SDL_CursorVisible());

    REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_BORDERLESS), SL_OK);
    present_frame(window);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(!SDL_CursorVisible());
    {
        // A route that wants nothing leaves it hidden; one that wants the mouse or the keyboard shows it.
        Route route;
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK(!SDL_CursorVisible());
        g_fake.wants = SL_UI_WANTS_MOUSE;
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK(SDL_CursorVisible());
        g_fake.wants = SL_UI_WANTS_KEYBOARD;
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK(SDL_CursorVisible());
        g_fake.wants = 0;
        CHECK_EQ(sl_window_pump(), SL_OK);
        CHECK(!SDL_CursorVisible());
    }
    // Windowed, it shows.
    REQUIRE_EQ(sl_settings_set_choice(mode, SL_WINDOW_WINDOWED), SL_OK);
    present_frame(window);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK(SDL_CursorVisible());
    sl_shutdown();
}

// ---- Interpolation off ----------------------------------------------------------------------------------------------

namespace {

// A window on the dummy driver at a 240 Hz limiter, bound to the video settings with interpolation off, which its
// first presented frame applies.
sl_window bound_without_interpolation() {
    sl_window_desc desc{};
    desc.width = 320;
    desc.pacing = SL_WINDOW_PACING_LIMITER;
    desc.frame_limit = {240, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.interpolation"), 0), SL_OK);
    present_frame(window);
    return window;
}

// A game thread in real time, which starts the runtime at `rate` and so is its tick thread, as a port's is. Each
// tick it begins calls `tick` with its count from 1, and it stops ticking once `tick` returns false, until stop.
class GameThread {
  public:
    using TickFn = bool (*)(void* user, uint32_t count);

    GameThread(sl_rate rate, TickFn tick, void* user)
        : thread_([this, rate, tick, user] {
              sl_runtime_desc rd{};
              rd.tick_rate = rate;
              started_.store(sl_runtime_start(&rd) == SL_OK ? 1 : -1);
              started_.notify_all();
              for (uint32_t count = 1; started_.load() == 1 && sl_tick_wait(nullptr) == SL_OK; ++count)
                  if (!tick(user, count))
                      break;
              stop_.wait(false);
              sl_runtime_stop();
          }) {
        started_.wait(0);
    }
    ~GameThread() {
        stop_.store(true);
        stop_.notify_all();
        thread_.join();
    }
    GameThread(const GameThread&) = delete;
    GameThread& operator=(const GameThread&) = delete;

    bool started() const { return started_.load() == 1; }

  private:
    std::atomic<int> started_{0};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// Ticks forever, drawing nothing.
bool tick_without_frames(void*, uint32_t) { return true; }

// The game of "interpolation off waits for each frame": a frame in each of the first 30 ticks and none in the 5
// after, then it stops ticking as the 36th begins, so the 35th has ended.
struct FrameGame {
    static constexpr uint32_t frame_ticks = 30;
    static constexpr uint32_t empty_ticks = 5;
    std::atomic<bool> failed{false}; // a frame was not begun or submitted, on the game thread
};

bool frame_game_tick(void* user, uint32_t count) {
    auto& game = *static_cast<FrameGame*>(user);
    if (count <= FrameGame::frame_ticks) {
        sl_frame* frame = sl_frame_begin();
        if (!frame || sl_frame_submit(frame) != SL_OK)
            game.failed.store(true);
        return true;
    }
    return count <= FrameGame::frame_ticks + FrameGame::empty_ticks;
}

// The host time sl_window_frame_begin and its present take.
uint64_t timed_present(sl_window window) {
    const uint64_t before = sl_time_now_ns();
    present_frame(window);
    return sl_time_now_ns() - before;
}

} // namespace

TEST_CASE("window: the interpolation setting") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 16;
    desc.height = 9;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    const sl_window other = sl_window_create(&desc);
    const sl_window stale = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE(other.id != 0);
    REQUIRE(stale.id != 0);
    sl_window_destroy(stale);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting interpolation = sl_settings_find("sonar.video.interpolation");
    REQUIRE(interpolation.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(interpolation, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Frame interpolation"), 0);
    CHECK_EQ(sl_settings_get_bool(interpolation), 1);

    // A quarter of the way through a tick, so the clock's alpha is neither end.
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK);
    const uint64_t at = sl_runtime_time_ns() + sl_rate_period_ns(sl_clock_get_rate()) / 4;
    const float clock = sl_clock_alpha(at);
    REQUIRE(clock > 0.0f);
    REQUIRE(clock < 1.0f);
    CHECK_EQ(sl_window_alpha(window, at), clock);
    CHECK_EQ(sl_window_alpha(other, at), clock);
    CHECK_EQ(sl_window_alpha(stale, at), 1.0f);

    // Off: 1 for the bound window from the presented frame that applies it, and the clock's for the other.
    REQUIRE_EQ(sl_settings_set_bool(interpolation, 0), SL_OK);
    CHECK_EQ(sl_window_alpha(window, at), clock);
    present_frame(window);
    CHECK_EQ(sl_window_alpha(window, at), 1.0f);
    CHECK_EQ(sl_window_alpha(other, at), clock);
    CHECK_EQ(sl_window_alpha(stale, at), 1.0f);

    // Bound instead, the other window takes the setting, and the first interpolates again.
    REQUIRE_EQ(sl_window_settings_bind(other), SL_OK);
    CHECK_EQ(sl_window_alpha(other, at), 1.0f);
    CHECK_EQ(sl_window_alpha(window, at), clock);

    // On again, from the next presented frame.
    REQUIRE_EQ(sl_settings_set_bool(interpolation, 1), SL_OK);
    present_frame(other);
    CHECK_EQ(sl_window_alpha(other, at), clock);
    sl_runtime_stop();
    sl_shutdown();
}

TEST_CASE("window: interpolation off without frames") {
    start();
    const sl_window window = bound_without_interpolation();
    // The runtime ticks on its own thread and no render module runs: there are no frames to wait for, so the
    // window presents at its limiter, as fast as 240 Hz, and never waits out the longest wait for a frame, 100 ms.
    GameThread game(sl_rate{60, 1}, tick_without_frames, nullptr);
    REQUIRE(game.started());
    REQUIRE(!sl_render_is_initialized());
    uint64_t longest = 0;
    for (int i = 0; i < 20; ++i)
        longest = std::max(longest, timed_present(window));
    CHECK(longest < 50'000'000ull);
    sl_window_destroy(window);
    sl_shutdown();
}

TEST_CASE("window: interpolation off waits for each frame") {
    start();
    const sl_window window = bound_without_interpolation();
    REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    FrameGame game_state;
    GameThread game(sl_rate{30, 1}, frame_game_tick, &game_state);
    REQUIRE(game.started());
    const uint64_t period = sl_rate_period_ns(sl_rate{30, 1});

    // The main loop, as a port's: pump, begin the frame, resolve the latest at the window's alpha, present. It ends
    // at the fifth present of the held frame, or after 10 s.
    constexpr uint32_t capacity = 128;
    uint64_t serial[capacity] = {};
    float alpha[capacity] = {};
    uint64_t at[capacity] = {};
    uint32_t resolved = 0;
    uint32_t repeats = 0;
    const uint64_t deadline = sl_time_now_ns() + 10'000'000'000ull;
    while (repeats < FrameGame::empty_ticks && resolved < capacity && sl_time_now_ns() < deadline) {
        CHECK_EQ(sl_window_pump(), SL_OK);
        const uint64_t ns = sl_window_frame_begin(window);
        REQUIRE(ns != 0);
        const float a = sl_window_alpha(window, ns);
        CHECK_EQ(a, 1.0f);
        sl_resolved_frame r{};
        if (sl_render_present_resolved(a, &r) == SL_OK) {
            if (resolved > 0 && r.serial == serial[resolved - 1])
                ++repeats;
            serial[resolved] = r.serial;
            alpha[resolved] = r.alpha;
            at[resolved] = sl_time_now_ns();
            ++resolved;
        }
        CHECK_EQ(sl_window_present(window, a), SL_OK);
    }

    // Each frame once, in order, at alpha 1; then the held frame once for each tick that ended without one.
    CHECK(!game_state.failed.load());
    REQUIRE_EQ(resolved, FrameGame::frame_ticks + FrameGame::empty_ticks);
    for (uint32_t i = 0; i < resolved; ++i) {
        CHECK_EQ(serial[i], std::min<uint64_t>(i + 1, FrameGame::frame_ticks));
        CHECK_EQ(alpha[i], 1.0f);
    }
    // The 31st tick ends as the 32nd begins, two periods after the 30th, and the 35th as the 36th begins, six
    // after: a held frame presented without its tick's end would come far sooner.
    const uint64_t last_frame = at[FrameGame::frame_ticks - 1];
    CHECK(at[FrameGame::frame_ticks] - last_frame >= period);
    CHECK(at[resolved - 1] - last_frame >= 4 * period);

#if SONAR_WITH_UI
    // With the overlay shown the window presents at its limiter, with no new frame; hidden, it waits again, here
    // for the longest wait, as the game ticks no more.
    REQUIRE_EQ(sl_ui_init(nullptr), SL_OK);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    uint64_t longest = 0;
    for (int i = 0; i < 10; ++i)
        longest = std::max(longest, timed_present(window));
    CHECK(longest < 50'000'000ull);
    REQUIRE_EQ(sl_ui_hide(), SL_OK);
    CHECK(timed_present(window) >= 50'000'000ull);
    sl_ui_shutdown();
#endif
    sl_window_destroy(window);
    sl_shutdown();
}

namespace {

// The game of "the presentation delay": each tick's frame comes at least 5 ms into its tick, as a game's that runs its
// tick before it submits, until it is told to stop.
struct LateGame {
    std::atomic<bool> stop{false};
    std::atomic<bool> stopped{false};
    std::atomic<bool> failed{false}; // a frame was not begun or submitted, on the game thread
};

bool late_frame_tick(void* user, uint32_t) {
    auto& game = *static_cast<LateGame*>(user);
    if (game.stop.load()) {
        game.stopped.store(true);
        return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    sl_frame* frame = sl_frame_begin();
    if (!frame || sl_frame_submit(frame) != SL_OK)
        game.failed.store(true);
    return true;
}

// The window's presents over `ms` of host time, as a port's main loop off the tick thread: the presents held, and
// in *lagged those whose alpha was not the clock's (a tick begun between two reads of the clock's counts as neither).
uint64_t held_presents(sl_window window, uint64_t ms, uint32_t* lagged, uint32_t* presents) {
    sl_render_stats before{};
    before.struct_size = sizeof before;
    REQUIRE_EQ(sl_render_get_stats(&before), SL_OK);
    *lagged = *presents = 0;
    const uint64_t deadline = sl_time_now_ns() + ms * 1'000'000ull;
    while (sl_time_now_ns() < deadline) {
        CHECK_EQ(sl_window_pump(), SL_OK);
        const uint64_t ns = sl_window_frame_begin(window);
        const float clock = sl_clock_alpha(ns);
        const float a = sl_window_alpha(window, ns);
        if (clock == sl_clock_alpha(ns) && a != clock)
            ++*lagged;
        ++*presents;
        (void)sl_render_present(a);
        CHECK_EQ(sl_window_present(window, a), SL_OK);
    }
    sl_render_stats after{};
    after.struct_size = sizeof after;
    REQUIRE_EQ(sl_render_get_stats(&after), SL_OK);
    return after.presents_held - before.presents_held;
}

} // namespace

TEST_CASE("window: the presentation delay") {
    start();
    sl_window_desc desc{};
    desc.width = 320;
    desc.pacing = SL_WINDOW_PACING_LIMITER;
    desc.frame_limit = {240, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting delay = sl_settings_find("sonar.video.present_delay");
    REQUIRE(delay.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(delay, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Presentation delay"), 0);
    CHECK_EQ(sl_settings_get_bool(delay), 1);
    CHECK_EQ(sl_settings_get_cost(delay, 0), SL_SETTING_COST_UNKNOWN);

    // A game thread at 30 Hz whose frames come at least 5 ms, 0.15 of a tick, into their ticks.
    REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    LateGame game_state;
    GameThread game(sl_rate{30, 1}, late_frame_tick, &game_state);
    REQUIRE(game.started());

    // On: after a few ticks to measure, the window shows the game late, and its presents find their frames. At 240
    // Hz a present falls in each frame's first 5 ms, which held each of them before.
    uint32_t lagged = 0, presents = 0;
    (void)held_presents(window, 150, &lagged, &presents);
    const uint64_t held_on = held_presents(window, 700, &lagged, &presents);
    CHECK(presents > 0u);
    CHECK(lagged > presents / 2);

    // Off, from the presented frame that applies it: the clock's alpha, and a present held in each tick.
    REQUIRE_EQ(sl_settings_set_bool(delay, 0), SL_OK);
    present_frame(window);
    const uint64_t held_off = held_presents(window, 700, &lagged, &presents);
    CHECK_EQ(lagged, 0u);
    CHECK(held_off >= 10u);
    CHECK(held_on < held_off);

    // The game stops ticking before the library shuts down; the window presents meanwhile, so no wait is long.
    game_state.stop.store(true);
    const uint64_t deadline = sl_time_now_ns() + 2'000'000'000ull;
    while (!game_state.stopped.load() && sl_time_now_ns() < deadline)
        present_frame(window);
    CHECK(game_state.stopped.load());
    CHECK(!game_state.failed.load());
    sl_window_destroy(window);
    sl_shutdown();
}

TEST_CASE("window: smooth motion") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting smooth = sl_settings_find("sonar.video.smooth_motion");
    REQUIRE(smooth.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(smooth, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Smooth motion"), 0);
    CHECK_EQ(sl_settings_get_bool(smooth), 1);

    // On by default; a change reaches the renderer from the next frame's begin, not before.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    bool on = false;
    CHECK(!windows->followed_smooth_motion(&on)); // no frame begun yet
    present_frame(window);
    REQUIRE(windows->followed_smooth_motion(&on));
    CHECK(on);
    REQUIRE_EQ(sl_settings_set_bool(smooth, 0), SL_OK);
    REQUIRE(windows->followed_smooth_motion(&on));
    CHECK(on);
    present_frame(window);
    REQUIRE(windows->followed_smooth_motion(&on));
    CHECK(!on);

    // While the window decides it, the renderer's own call is refused; with no window followed it is the renderer's.
    REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    CHECK_EQ(sl_render_set_smooth_motion(1), SL_ERROR_BUSY);
    sl_window_destroy(window);
    CHECK_EQ(sl_render_set_smooth_motion(1), SL_OK);
    sl_shutdown();
}

namespace {

// "a window's loop with interpolation off": interpolation on again in the 6th tick, and a quit in the 12th.
struct OffLoop {
    uint32_t ticks = 0;
    uint32_t images = 0;
    float alpha[128] = {};
    uint32_t ticks_before[128] = {};
};

void off_loop_tick(void* user, const sl_tick_info*) {
    auto& t = *static_cast<OffLoop*>(user);
    ++t.ticks;
    if (t.ticks == 6)
        REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.interpolation"), 1), SL_OK);
    if (t.ticks == 12)
        sl_runtime_quit();
}

void off_loop_present(void* user, float alpha, uint64_t) {
    auto& t = *static_cast<OffLoop*>(user);
    if (t.images < 128) {
        t.alpha[t.images] = alpha;
        t.ticks_before[t.images] = t.ticks;
    }
    ++t.images;
}

} // namespace

TEST_CASE("window: a window's loop with interpolation off") {
    start();
    const sl_window window = bound_without_interpolation();
    sl_runtime_desc rd{};
    rd.tick_rate = {100, 1};
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    OffLoop t;
    sl_loop_desc loop{};
    loop.tick = off_loop_tick;
    loop.present = off_loop_present;
    loop.window = window;
    loop.user = &t;
    REQUIRE_EQ(sl_runtime_run(&loop), SL_OK);
    CHECK_EQ(t.ticks, 12u);
    REQUIRE(t.images <= 128u);

    // One image after each tick, at alpha 1, through the tick that set interpolation on, which applies at that
    // image's frame.
    REQUIRE(t.images > 6u);
    for (uint32_t i = 0; i < 6; ++i) {
        CHECK_EQ(t.ticks_before[i], i + 1);
        CHECK_EQ(t.alpha[i], 1.0f);
    }
    // Then at the limiter's 240 Hz again, more than one image a tick.
    CHECK(t.images - 6 > t.ticks - 6);
    sl_window_frame_record records[SL_WINDOW_FRAME_RECORDS];
    const uint32_t count = sl_window_frame_records(window, records, SL_WINDOW_FRAME_RECORDS);
    // The records after the one that applied the setting off, one an image.
    REQUIRE_EQ(count, t.images + 1);
    for (uint32_t i = 0; i < t.images; ++i)
        CHECK_EQ(records[i + 1].alpha, t.alpha[i]);
    for (uint32_t i = 0; i < 6; ++i)
        CHECK_EQ(records[i + 1].alpha, 1.0f);
    sl_runtime_stop();
    sl_window_destroy(window);
    sl_shutdown();
}

// ---- Resolution and size --------------------------------------------------------------------------------------------

TEST_CASE("window: the resolution settings") {
    start();
    sl_window_desc desc{};
    desc.width = 320;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting widescreen = sl_settings_find("sonar.video.widescreen");
    const sl_setting scale = sl_settings_find("sonar.video.render_scale");
    REQUIRE(widescreen.id != 0);
    REQUIRE(scale.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(widescreen, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Widescreen"), 0);
    CHECK_EQ(sl_settings_get_bool(widescreen), 1);
    REQUIRE_EQ(sl_settings_get_info(scale, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_INT);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Render scale"), 0);
    CHECK_EQ(info.min_int, int64_t{0});
    CHECK_EQ(info.max_int, int64_t{16});
    CHECK_EQ(sl_settings_get_int(scale), int64_t{0});
    CHECK_EQ(sl_settings_set_int(scale, 17), SL_ERROR_INVALID_ARGUMENT);

    // What the GPU sink's target follows: nothing before the bound window's first frame, then its size in pixels
    // and the two settings as each frame's begin read them.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    CHECK(!windows->followed(&followed));
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.width, window_info(window).pixel_width);
    CHECK_EQ(followed.height, window_info(window).pixel_height);
    CHECK_EQ(followed.width, 320u);
    CHECK_EQ(followed.height, 240u);
    CHECK(followed.widescreen);
    CHECK_EQ(followed.render_scale, 0u);

    REQUIRE_EQ(sl_settings_set_bool(widescreen, 0), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(scale, 3), SL_OK);
    REQUIRE_EQ(sl_window_set_size(window, 400, 300), SL_OK);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.width, 320u);
    CHECK(followed.widescreen);
    CHECK_EQ(followed.render_scale, 0u);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.width, 400u);
    CHECK_EQ(followed.height, 300u);
    CHECK(!followed.widescreen);
    CHECK_EQ(followed.render_scale, 3u);

    // Another window's frames record nothing, and binding it stops the following until its own first frame.
    sl_window_desc other_desc{};
    other_desc.flags = SL_WINDOW_VIRTUAL;
    other_desc.width = 64;
    other_desc.height = 36;
    other_desc.refresh_rate = {1000, 1};
    const sl_window other = sl_window_create(&other_desc);
    REQUIRE(other.id != 0);
    present_frame(other);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.width, 400u);
    REQUIRE_EQ(sl_window_settings_bind(other), SL_OK);
    CHECK(!windows->followed(&followed));
    present_frame(window);
    CHECK(!windows->followed(&followed));
    present_frame(other);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.width, 64u);
    CHECK_EQ(followed.height, 36u);
    CHECK(!followed.widescreen);
    CHECK_EQ(followed.render_scale, 3u);
    // Bound again, a window that is bound already keeps being followed.
    REQUIRE_EQ(sl_window_settings_bind(other), SL_OK);
    CHECK(windows->followed(nullptr));
    sl_window_destroy(other);
    CHECK(!windows->followed(nullptr));
    sl_shutdown();

    // A port that registered either first keeps its own: its type's range and its default.
    start();
    sl_setting_desc mine{};
    mine.key = "sonar.video.render_scale";
    mine.type = SL_SETTING_INT;
    mine.apply = SL_SETTING_APPLY_FRAME;
    mine.label = "Scale";
    mine.default_int = 2;
    mine.min_int = 1;
    mine.max_int = 4;
    sl_setting registered{};
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    mine = sl_setting_desc{};
    mine.key = "sonar.video.widescreen";
    mine.type = SL_SETTING_BOOL;
    mine.apply = SL_SETTING_APPLY_FRAME;
    mine.label = "Wide";
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    const sl_window again = sl_window_create(&desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.video.render_scale"), &info), SL_OK);
    CHECK_EQ(std::strcmp(info.label, "Scale"), 0);
    CHECK_EQ(info.min_int, int64_t{1});
    CHECK_EQ(info.max_int, int64_t{4});
    REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.video.widescreen"), &info), SL_OK);
    CHECK_EQ(std::strcmp(info.label, "Wide"), 0);
    // The other four are registered beside them.
    CHECK(sl_settings_find("sonar.video.mode").id != 0);
    CHECK(sl_settings_find("sonar.video.interpolation").id != 0);
    present_frame(again);
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    REQUIRE(windows->followed(&followed));
    CHECK(!followed.widescreen);
    CHECK_EQ(followed.render_scale, 2u);
    sl_shutdown();
}

TEST_CASE("window: the 2D settings") {
    start();
    // A settings file may hold a setting that nothing registers, such as the safe area: it is kept as it is, read by
    // nothing, and written back.
    const char text[] = "sonar.video.safe_area = \"21x9\"\n";
    REQUIRE_EQ(sl_settings_load_text(text, sizeof text - 1, nullptr), SL_OK);
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting scale = sl_settings_find("sonar.video.ui_scale");
    REQUIRE(scale.id != 0);
    CHECK(sl_settings_find("sonar.video.safe_area").id == 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(scale, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_INT);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "UI scale"), 0);
    CHECK_EQ(std::strcmp(info.help, "The size of menus, text and HUD, in percent of the game's own; above 100 only "
                                    "the HUD in the corners grows"),
             0);
    CHECK_EQ(info.min_int, int64_t{50});
    CHECK_EQ(info.max_int, int64_t{150});
    CHECK_EQ(sl_settings_get_int(scale), int64_t{100});

    // What the bound window's frames record of it for the GPU sink.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.ui_scale, 100u);
    // A change is recorded by the next frame's begin, not before.
    REQUIRE_EQ(sl_settings_set_int(scale, 75), SL_OK);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.ui_scale, 100u);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.ui_scale, 75u);
    // Up to 150, for the HUD at the corners, and no further.
    REQUIRE_EQ(sl_settings_set_int(scale, 150), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.ui_scale, 150u);
    CHECK_EQ(sl_settings_set_int(scale, 151), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_get_int(scale), int64_t{150});
    REQUIRE_EQ(sl_settings_set_int(scale, 75), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.ui_scale, 75u);
    std::string saved(64 * 1024, '\0');
    size_t length = 0;
    REQUIRE_EQ(sl_settings_save_text(saved.data(), saved.size(), &length), SL_OK);
    saved.resize(length);
    const size_t table = saved.find("[sonar.video]\n");
    REQUIRE(table != std::string::npos);
    CHECK(saved.find("\nsafe_area = \"21x9\"\n", table) != std::string::npos);
    sl_shutdown();

    // A port that registered the scale first keeps its own, kept to what the 2D can be drawn at.
    start();
    sl_setting_desc mine{};
    mine.key = "sonar.video.ui_scale";
    mine.type = SL_SETTING_INT;
    mine.apply = SL_SETTING_APPLY_FRAME;
    mine.label = "Size";
    mine.default_int = 25;
    mine.min_int = 25;
    mine.max_int = 400;
    sl_setting registered{};
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    const sl_window again = sl_window_create(&desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.video.ui_scale"), &info), SL_OK);
    CHECK_EQ(std::strcmp(info.label, "Size"), 0);
    CHECK_EQ(info.min_int, int64_t{25});
    present_frame(again);
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.ui_scale, 50u);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.ui_scale"), 400), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.ui_scale, 150u);
    sl_shutdown();
}

TEST_CASE("window: the picture settings") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // The three choices, each with its first name its default, and the two numbers.
    const char* const antialiasing_names[] = {"off", "smaa", "smaa_ultra"};
    const char* const upscale_names[] = {"bilinear", "point", "sharp_bilinear", "area", "bicubic", "fsr1"};
    const char* const sharpen_names[] = {"off", "rcas"};
    const auto choice = [](const char* key, const char* label, const char* help, const char* const* names,
                           uint32_t count) {
        const sl_setting setting = sl_settings_find(key);
        REQUIRE(setting.id != 0);
        sl_setting_info info{};
        REQUIRE_EQ(sl_settings_get_info(setting, &info), SL_OK);
        CHECK_EQ(info.type, SL_SETTING_CHOICE);
        CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
        CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
        CHECK_EQ(std::strcmp(info.label, label), 0);
        CHECK_EQ(std::strcmp(info.help, help), 0);
        REQUIRE_EQ(info.choice_count, count);
        for (uint32_t i = 0; i < count; ++i)
            CHECK_EQ(std::strcmp(sl_settings_get_choice_name(setting, i), names[i]), 0);
        CHECK_EQ(sl_settings_get_choice(setting), 0u);
        return setting;
    };
    const auto number = [](const char* key, const char* label, const char* help, int64_t least, int64_t most,
                           int64_t initial) {
        const sl_setting setting = sl_settings_find(key);
        REQUIRE(setting.id != 0);
        sl_setting_info info{};
        REQUIRE_EQ(sl_settings_get_info(setting, &info), SL_OK);
        CHECK_EQ(info.type, SL_SETTING_INT);
        CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
        CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
        CHECK_EQ(std::strcmp(info.label, label), 0);
        CHECK_EQ(std::strcmp(info.help, help), 0);
        CHECK_EQ(info.min_int, least);
        CHECK_EQ(info.max_int, most);
        CHECK_EQ(sl_settings_get_int(setting), initial);
        CHECK_EQ(sl_settings_set_int(setting, least - 1), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_settings_set_int(setting, most + 1), SL_ERROR_INVALID_ARGUMENT);
        return setting;
    };
    const sl_setting antialiasing = choice("sonar.video.antialiasing", "Anti-aliasing",
                                           "Smooths edges after the frame is drawn", antialiasing_names, 3);
    const sl_setting upscale = choice("sonar.video.upscale", "Scaling filter",
                                      "How the frame is scaled to the window's size", upscale_names, 6);
    const sl_setting sharpen =
        choice("sonar.video.sharpen", "Sharpening", "Sharpens the frame after it is scaled", sharpen_names, 2);
    const sl_setting sharpness =
        number("sonar.video.sharpness", "Sharpness", "The strength of sharpening, in percent", 1, 100, 87);
    const sl_setting supersampling = number(
        "sonar.video.supersampling", "Supersampling",
        "Draws the game at this many times the window's resolution a side and averages it down; 1 is off", 1, 4, 1);

    // What the bound window's frames record of them for the GPU sink: by default no anti-aliasing, a bilinear
    // upscale, no sharpening and no supersampling.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.post.antialias, SL_ANTIALIAS_NONE);
    CHECK_EQ(followed.post.upscale, SL_UPSCALE_BILINEAR);
    CHECK_EQ(followed.post.sharpen, SL_SHARPEN_NONE);
    CHECK_EQ(followed.post.sharpness, 0.87f);
    CHECK_EQ(followed.supersampling, 1u);

    // A change is recorded by the next frame's begin, not before.
    REQUIRE_EQ(sl_settings_set_text(antialiasing, "smaa"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(upscale, "fsr1"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sharpen, "rcas"), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sharpness, 50), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(supersampling, 3), SL_OK);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.post.antialias, SL_ANTIALIAS_NONE);
    CHECK_EQ(followed.post.upscale, SL_UPSCALE_BILINEAR);
    CHECK_EQ(followed.post.sharpen, SL_SHARPEN_NONE);
    CHECK_EQ(followed.post.sharpness, 0.87f);
    CHECK_EQ(followed.supersampling, 1u);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.post.antialias, SL_ANTIALIAS_SMAA);
    CHECK_EQ(followed.post.upscale, SL_UPSCALE_FSR1);
    CHECK_EQ(followed.post.sharpen, SL_SHARPEN_RCAS);
    CHECK_EQ(followed.post.sharpness, 0.5f);
    CHECK_EQ(followed.supersampling, 3u);

    // Each name is its mode.
    const sl_antialias antialias_modes[] = {SL_ANTIALIAS_NONE, SL_ANTIALIAS_SMAA, SL_ANTIALIAS_SMAA_ULTRA};
    for (uint32_t i = 0; i < 3; ++i) {
        REQUIRE_EQ(sl_settings_set_text(antialiasing, antialiasing_names[i]), SL_OK);
        present_frame(window);
        REQUIRE(windows->followed(&followed));
        CHECK_EQ(followed.post.antialias, antialias_modes[i]);
    }
    const sl_upscale upscale_modes[] = {SL_UPSCALE_BILINEAR, SL_UPSCALE_POINT,   SL_UPSCALE_SHARP_BILINEAR,
                                        SL_UPSCALE_AREA,     SL_UPSCALE_BICUBIC, SL_UPSCALE_FSR1};
    for (uint32_t i = 0; i < 6; ++i) {
        REQUIRE_EQ(sl_settings_set_text(upscale, upscale_names[i]), SL_OK);
        present_frame(window);
        REQUIRE(windows->followed(&followed));
        CHECK_EQ(followed.post.upscale, upscale_modes[i]);
    }
    const sl_sharpen sharpen_modes[] = {SL_SHARPEN_NONE, SL_SHARPEN_RCAS};
    for (uint32_t i = 0; i < 2; ++i) {
        REQUIRE_EQ(sl_settings_set_text(sharpen, sharpen_names[i]), SL_OK);
        present_frame(window);
        REQUIRE(windows->followed(&followed));
        CHECK_EQ(followed.post.sharpen, sharpen_modes[i]);
    }
    for (const int64_t factor : {1, 2, 4}) {
        REQUIRE_EQ(sl_settings_set_int(supersampling, factor), SL_OK);
        present_frame(window);
        REQUIRE(windows->followed(&followed));
        CHECK_EQ(followed.supersampling, static_cast<uint32_t>(factor));
    }
    sl_shutdown();

    // A port that registered them first keeps its own. Its modes are read by their names, in whatever order it
    // lists them, a name of no mode as off, and as bilinear for the filter; its sharpness and its factor are held to
    // what the chain and the target take.
    start();
    const auto register_choice = [](const char* key, const char* const* names, uint32_t count) {
        sl_setting_desc mine{};
        mine.key = key;
        mine.type = SL_SETTING_CHOICE;
        mine.apply = SL_SETTING_APPLY_FRAME;
        mine.label = "Mine";
        mine.choices = names;
        mine.choice_count = count;
        sl_setting registered{};
        REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    };
    const auto register_number = [](const char* key, int64_t most) {
        sl_setting_desc mine{};
        mine.key = key;
        mine.type = SL_SETTING_INT;
        mine.apply = SL_SETTING_APPLY_FRAME;
        mine.label = "Mine";
        mine.min_int = 0;
        mine.max_int = most;
        sl_setting registered{};
        REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    };
    const char* const my_antialiasing[] = {"smaa_ultra", "fxaa", "off"};
    const char* const my_upscale[] = {"fsr1", "lanczos", "point"};
    const char* const my_sharpen[] = {"rcas", "cas"};
    register_choice("sonar.video.antialiasing", my_antialiasing, 3);
    register_choice("sonar.video.upscale", my_upscale, 3);
    register_choice("sonar.video.sharpen", my_sharpen, 2);
    register_number("sonar.video.sharpness", 400);
    register_number("sonar.video.supersampling", 9);
    const sl_window again = sl_window_create(&desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    for (const char* key : {"sonar.video.antialiasing", "sonar.video.upscale", "sonar.video.sharpen",
                            "sonar.video.sharpness", "sonar.video.supersampling"}) {
        sl_setting_info info{};
        REQUIRE_EQ(sl_settings_get_info(sl_settings_find(key), &info), SL_OK);
        CHECK_EQ(std::strcmp(info.label, "Mine"), 0);
    }
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.video.upscale"), &info), SL_OK);
    CHECK_EQ(info.choice_count, 3u);
    REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.video.sharpness"), &info), SL_OK);
    CHECK_EQ(info.max_int, int64_t{400});
    // The others are registered beside them.
    CHECK(sl_settings_find("sonar.video.render_scale").id != 0);
    CHECK(sl_settings_find("sonar.video.ui_scale").id != 0);

    // Its defaults: each list's first name, a sharpness of 0 and a factor of 0.
    present_frame(again);
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.post.antialias, SL_ANTIALIAS_SMAA_ULTRA);
    CHECK_EQ(followed.post.upscale, SL_UPSCALE_FSR1);
    CHECK_EQ(followed.post.sharpen, SL_SHARPEN_RCAS);
    CHECK_EQ(followed.post.sharpness, 0.01f);
    CHECK_EQ(followed.supersampling, 1u);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.antialiasing"), "fxaa"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.upscale"), "lanczos"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.sharpen"), "cas"), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.sharpness"), 400), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.supersampling"), 9), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.post.antialias, SL_ANTIALIAS_NONE);
    CHECK_EQ(followed.post.upscale, SL_UPSCALE_BILINEAR);
    CHECK_EQ(followed.post.sharpen, SL_SHARPEN_NONE);
    CHECK_EQ(followed.post.sharpness, 1.0f);
    CHECK_EQ(followed.supersampling, 4u);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.antialiasing"), "off"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.upscale"), "point"), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.post.antialias, SL_ANTIALIAS_NONE);
    CHECK_EQ(followed.post.upscale, SL_UPSCALE_POINT);
    sl_shutdown();
}

TEST_CASE("window: the msaa setting") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // A choice of the four counts, off its default.
    const char* const names[] = {"off", "2x", "4x", "8x"};
    const uint32_t counts[] = {1, 2, 4, 8};
    const sl_setting msaa = sl_settings_find("sonar.video.msaa");
    REQUIRE(msaa.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(msaa, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_CHOICE);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Multisampling"), 0);
    CHECK_EQ(std::strcmp(info.help, "Smooths the edges of shapes as they are drawn, with this many samples a pixel"),
             0);
    REQUIRE_EQ(info.choice_count, 4u);
    for (uint32_t i = 0; i < 4; ++i)
        CHECK_EQ(std::strcmp(sl_settings_get_choice_name(msaa, i), names[i]), 0);
    CHECK_EQ(sl_settings_get_choice(msaa), 0u);

    // What the bound window's frames record of it for the GPU sink: one sample by default, and a change by the next
    // frame's begin, not before.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.samples, 1u);
    REQUIRE_EQ(sl_settings_set_text(msaa, "4x"), SL_OK);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.samples, 1u);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.samples, 4u);
    for (uint32_t i = 0; i < 4; ++i) {
        REQUIRE_EQ(sl_settings_set_text(msaa, names[i]), SL_OK);
        present_frame(window);
        REQUIRE(windows->followed(&followed));
        CHECK_EQ(followed.samples, counts[i]);
    }
    sl_shutdown();

    // A port that registered it first keeps its own: fewer counts, in another order and with another default, each
    // read by its name.
    const auto port = [&](const char* const* mine_names, uint32_t count) {
        start();
        sl_setting_desc mine{};
        mine.key = "sonar.video.msaa";
        mine.type = SL_SETTING_CHOICE;
        mine.apply = SL_SETTING_APPLY_FRAME;
        mine.label = "Mine";
        mine.choices = mine_names;
        mine.choice_count = count;
        sl_setting registered{};
        REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
        const sl_window again = sl_window_create(&desc);
        REQUIRE(again.id != 0);
        REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
        REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.video.msaa"), &info), SL_OK);
        CHECK_EQ(std::strcmp(info.label, "Mine"), 0);
        CHECK_EQ(info.choice_count, count);
        CHECK(sl_settings_find("sonar.video.supersampling").id != 0); // the others are registered beside it
        windows = sonar::window_system();
        REQUIRE(windows != nullptr);
        return again;
    };
    const auto samples_at = [&](sl_window shown, const char* name) {
        REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.msaa"), name), SL_OK);
        present_frame(shown);
        REQUIRE(windows->followed(&followed));
        return followed.samples;
    };
    const char* const two[] = {"4x", "off"};
    sl_window again = port(two, 2);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.samples, 4u); // its default, the first name it lists
    CHECK_EQ(samples_at(again, "off"), 1u);
    CHECK_EQ(samples_at(again, "4x"), 4u);
    sl_shutdown();

    // A name that is no count is read as off.
    const char* const odd[] = {"16x", "2x", "on"};
    again = port(odd, 3);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.samples, 1u);
    CHECK_EQ(samples_at(again, "2x"), 2u);
    CHECK_EQ(samples_at(again, "on"), 1u);
    CHECK_EQ(samples_at(again, "16x"), 1u);
    sl_shutdown();
}

TEST_CASE("window: the specialized shaders setting") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // A bool, on.
    const sl_setting specialized = sl_settings_find("sonar.video.specialized_shaders");
    REQUIRE(specialized.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(specialized, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME); // not the simulation's: a recording holds none
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Specialized shaders"), 0);
    CHECK_EQ(std::strcmp(info.help, "Draws each material with a shader made for it, compiled in the background; off "
                                    "is a temporary fallback, to be removed, that draws them all with one general "
                                    "shader"),
             0);
    CHECK_EQ(sl_settings_get_bool(specialized), 1);

    // What the bound window's frames record of it for the GPU sink: on by default, and a change by the next frame's
    // begin, not before.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK(followed.specialized_shaders);
    REQUIRE_EQ(sl_settings_set_bool(specialized, 0), SL_OK);
    REQUIRE(windows->followed(&followed));
    CHECK(followed.specialized_shaders);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK(!followed.specialized_shaders);
    REQUIRE_EQ(sl_settings_set_bool(specialized, 1), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK(followed.specialized_shaders);
    sl_shutdown();

    // A port that registered it first keeps its own, off by default here.
    start();
    sl_setting_desc mine{};
    mine.key = "sonar.video.specialized_shaders";
    mine.type = SL_SETTING_BOOL;
    mine.apply = SL_SETTING_APPLY_FRAME;
    mine.label = "Mine";
    sl_setting registered{};
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    const sl_window again = sl_window_create(&desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.video.specialized_shaders"), &info), SL_OK);
    CHECK_EQ(std::strcmp(info.label, "Mine"), 0);
    CHECK(sl_settings_find("sonar.video.msaa").id != 0); // the others are registered beside it
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK(!followed.specialized_shaders);
    REQUIRE_EQ(sl_settings_set_bool(registered, 1), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK(followed.specialized_shaders);
    sl_shutdown();
}

TEST_CASE("window: the texture settings") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // Two bools, a choice and a number, each off by default.
    const auto info_of = [](const char* key, sl_setting_type type, const char* label, const char* help) {
        const sl_setting setting = sl_settings_find(key);
        REQUIRE(setting.id != 0);
        sl_setting_info info{};
        REQUIRE_EQ(sl_settings_get_info(setting, &info), SL_OK);
        CHECK_EQ(info.type, type);
        CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
        CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
        CHECK_EQ(std::strcmp(info.label, label), 0);
        CHECK_EQ(std::strcmp(info.help, help), 0);
        return info;
    };
    info_of("sonar.video.texture_packs", SL_SETTING_BOOL, "Texture packs",
            "Draws the game's textures from Dolphin texture packs in the textures folder, where one holds them; off "
            "draws the original textures");
    info_of("sonar.video.mipmaps", SL_SETTING_BOOL, "Generated mipmaps",
            "Gives each texture made without smaller levels, the game's or a pack's, the rest of them, which far and "
            "slanted surfaces are drawn from: less shimmer, and less for the GPU to read; off draws them as they are");
    const sl_setting_info anisotropy_info =
        info_of("sonar.video.anisotropy", SL_SETTING_CHOICE, "Anisotropic filtering",
                "Keeps textures sharp on surfaces seen at a slant, with up to this many samples a pixel");
    const sl_setting_info bias_info = info_of("sonar.video.lod_bias", SL_SETTING_INT, "LOD bias",
                                              "Moves which of a texture's levels is drawn, in hundredths of a level: "
                                              "below 0 sharper, above 0 softer");
    const sl_setting packs = sl_settings_find("sonar.video.texture_packs");
    const sl_setting mipmaps = sl_settings_find("sonar.video.mipmaps");
    const sl_setting anisotropy = sl_settings_find("sonar.video.anisotropy");
    const sl_setting bias = sl_settings_find("sonar.video.lod_bias");
    const char* const names[] = {"off", "2x", "4x", "8x", "16x"};
    const uint32_t samples[] = {0, 2, 4, 8, 16};
    REQUIRE_EQ(anisotropy_info.choice_count, 5u);
    for (uint32_t i = 0; i < 5; ++i)
        CHECK_EQ(std::strcmp(sl_settings_get_choice_name(anisotropy, i), names[i]), 0);
    CHECK_EQ(bias_info.min_int, int64_t{-200});
    CHECK_EQ(bias_info.max_int, int64_t{200});
    CHECK_EQ(sl_settings_get_bool(packs), 0);
    CHECK_EQ(sl_settings_get_bool(mipmaps), 0);
    CHECK_EQ(sl_settings_get_choice(anisotropy), 0u);
    CHECK_EQ(sl_settings_get_int(bias), int64_t{0});
    CHECK_EQ(sl_settings_set_int(bias, 201), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_int(bias, -201), SL_ERROR_INVALID_ARGUMENT);

    // What the bound window's frames record of them for the renderer: all off by default, and a change by the next
    // frame's begin, not before.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    bool on = true, mipmapped = true;
    uint32_t samples_now = 99;
    int32_t hundredths = 99;
    CHECK(!windows->followed_texture_detail(&mipmapped, &samples_now, &hundredths)); // no frame begun yet
    present_frame(window);
    sonar::WindowSystem::Followed followed{};
    REQUIRE(windows->followed(&followed));
    CHECK(!followed.texture_packs);
    CHECK(!followed.mipmaps);
    CHECK_EQ(followed.anisotropy, 0u);
    CHECK_EQ(followed.lod_bias, 0);
    REQUIRE_EQ(sl_settings_set_bool(packs, 1), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(mipmaps, 1), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(anisotropy, "8x"), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(bias, -75), SL_OK);
    REQUIRE(windows->followed_texture_detail(&mipmapped, &samples_now, &hundredths));
    CHECK(!mipmapped);
    CHECK_EQ(samples_now, 0u);
    CHECK_EQ(hundredths, 0);
    present_frame(window);
    REQUIRE(windows->followed_texture_packs(&on));
    CHECK(on);
    REQUIRE(windows->followed_texture_detail(&mipmapped, &samples_now, &hundredths));
    CHECK(mipmapped);
    CHECK_EQ(samples_now, 8u);
    CHECK_EQ(hundredths, -75);
    REQUIRE(windows->followed(&followed));
    CHECK(followed.texture_packs);
    CHECK(followed.mipmaps);
    CHECK_EQ(followed.anisotropy, 8u);
    CHECK_EQ(followed.lod_bias, -75);
    for (uint32_t i = 0; i < 5; ++i) {
        REQUIRE_EQ(sl_settings_set_text(anisotropy, names[i]), SL_OK);
        present_frame(window);
        REQUIRE(windows->followed_texture_detail(&mipmapped, &samples_now, &hundredths));
        CHECK_EQ(samples_now, samples[i]);
    }

    // While the window decides them, the renderer's own calls are refused, a bad value first.
    REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    CHECK_EQ(sl_render_set_texture_packs(0), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_mipmaps(0), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_anisotropy(4), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_anisotropy(3), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_render_set_lod_bias(0.5f), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_lod_bias(3.0f), SL_ERROR_INVALID_ARGUMENT);
    sl_window_destroy(window); // no window followed: they are the renderer's again
    CHECK_EQ(sl_render_set_mipmaps(1), SL_OK);
    CHECK_EQ(sl_render_set_anisotropy(4), SL_OK);
    CHECK_EQ(sl_render_set_lod_bias(0.5f), SL_OK);
    sl_shutdown();

    // A port that registered them first keeps its own: its anisotropy read by name, a name of no count as off, and
    // its bias held to +-2 levels.
    start();
    const char* const mine_names[] = {"16x", "trilinear", "2x"};
    sl_setting_desc mine{};
    mine.key = "sonar.video.anisotropy";
    mine.type = SL_SETTING_CHOICE;
    mine.apply = SL_SETTING_APPLY_FRAME;
    mine.label = "Mine";
    mine.choices = mine_names;
    mine.choice_count = 3;
    sl_setting registered{};
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    sl_setting_desc my_bias{};
    my_bias.key = "sonar.video.lod_bias";
    my_bias.type = SL_SETTING_INT;
    my_bias.apply = SL_SETTING_APPLY_FRAME;
    my_bias.label = "Mine";
    my_bias.min_int = -1000;
    my_bias.max_int = 1000;
    my_bias.default_int = 900;
    sl_setting registered_bias{};
    REQUIRE_EQ(sl_settings_register(&my_bias, &registered_bias), SL_OK);
    const sl_window again = sl_window_create(&desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    CHECK(sl_settings_find("sonar.video.mipmaps").id != 0); // the others are registered beside them
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    present_frame(again);
    REQUIRE(windows->followed_texture_detail(&mipmapped, &samples_now, &hundredths));
    CHECK_EQ(samples_now, 16u);
    CHECK_EQ(hundredths, 200);
    REQUIRE_EQ(sl_settings_set_text(registered, "trilinear"), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(registered_bias, -1000), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed_texture_detail(&mipmapped, &samples_now, &hundredths));
    CHECK_EQ(samples_now, 0u);
    CHECK_EQ(hundredths, -200);
    REQUIRE_EQ(sl_settings_set_text(registered, "2x"), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed_texture_detail(&mipmapped, &samples_now, &hundredths));
    CHECK_EQ(samples_now, 2u);
    sl_shutdown();
}

TEST_CASE("window: the lighting settings") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // Four independent bools, each off by default and applied at a frame.
    const sl_setting pixels = sl_settings_find("sonar.video.pixel_lighting");
    const sl_setting made = sl_settings_find("sonar.video.made_normals");
    const sl_setting added = sl_settings_find("sonar.video.added_lights");
    const sl_setting improved = sl_settings_find("sonar.video.improved_effects");
    REQUIRE(pixels.id != 0);
    REQUIRE(made.id != 0);
    REQUIRE(added.id != 0);
    REQUIRE(improved.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(pixels, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Per-pixel lighting"), 0);
    REQUIRE_EQ(sl_settings_get_info(made, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Made normals"), 0);
    REQUIRE_EQ(sl_settings_get_info(added, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Added lights"), 0);
    REQUIRE_EQ(sl_settings_get_info(improved, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Improved effects (Experimental WIP)"), 0);
    CHECK_EQ(info.unavailable, 1);
    CHECK(std::strncmp(info.unavailable_note, "Experimental WIP", 16) == 0);
    CHECK_EQ(sl_settings_get_bool(pixels), 0);
    CHECK_EQ(sl_settings_get_bool(made), 0);
    CHECK_EQ(sl_settings_get_bool(added), 0);
    CHECK_EQ(sl_settings_get_bool(improved), 0);

    // What the bound window's frames record of them: no flag by default, each its own by the next frame's begin.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, 0u);
    REQUIRE_EQ(sl_settings_set_bool(made, 1), SL_OK);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, 0u);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_MADE_NORMALS);
    REQUIRE_EQ(sl_settings_set_bool(pixels, 1), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_MADE_NORMALS);
    REQUIRE_EQ(sl_settings_set_bool(made, 0), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_PER_PIXEL);
    // added_lights propagates live per frame, while parked improved_effects stays forced off even when stored true.
    REQUIRE_EQ(sl_settings_set_bool(added, 1), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED);
    REQUIRE_EQ(sl_settings_set_bool(improved, 1), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED);
    REQUIRE_EQ(sl_settings_set_bool(added, 0), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_PER_PIXEL);
    REQUIRE_EQ(sl_settings_set_bool(improved, 0), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_PER_PIXEL);
    // Hidden Stage 3 effect tunables stay registered and parseable while improved_effects is parked off.
    const sl_setting bias_s = sl_settings_find("sonar.video.effect_scatter_bias");
    const sl_setting exp_s = sl_settings_find("sonar.video.effect_emission_exposure");
    const sl_setting floor_s = sl_settings_find("sonar.video.effect_ambient_floor");
    const sl_setting dbg_s = sl_settings_find("sonar.video.effect_debug_view");
    const sl_setting nodith_s = sl_settings_find("sonar.video.effect_no_dither");
    REQUIRE(bias_s.id != 0 && exp_s.id != 0 && floor_s.id != 0 && dbg_s.id != 0 && nodith_s.id != 0);
    REQUIRE_EQ(sl_settings_set_float(bias_s, 0.35), SL_OK);
    REQUIRE_EQ(sl_settings_set_float(exp_s, 0.50), SL_OK);
    REQUIRE_EQ(sl_settings_set_float(floor_s, 0.08), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(dbg_s, 4), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(nodith_s, 1), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.lighting, SL_LIGHTING_PER_PIXEL);
    CHECK(std::fabs(followed.effect_scatter_bias - 0.35f) < 1e-4f);
    CHECK(std::fabs(followed.effect_emission_exposure - 0.50f) < 1e-4f);
    CHECK(std::fabs(followed.effect_ambient_floor - 0.08f) < 1e-4f);
    CHECK_EQ(followed.effect_debug_view, 4u);
    CHECK(followed.effect_no_dither);
    // Presets tier lighting: original/standard leave it off, performance turns on per-pixel lighting, and
    // enhanced/ultra/rays enable per-pixel lighting, made normals, and added lights while keeping improved_effects off.
    const sl_setting preset = sl_settings_find("sonar.video.preset");
    REQUIRE(preset.id != 0);
    for (uint32_t level = 0; level < 6; ++level) {
        REQUIRE_EQ(sl_settings_set_choice(preset, level), SL_OK);
        present_frame(window);
        CHECK_EQ(sl_settings_get_bool(pixels), level >= 2 ? 1 : 0);
        CHECK_EQ(sl_settings_get_bool(made), level >= 3 ? 1 : 0);
        CHECK_EQ(sl_settings_get_bool(added), level >= 3 ? 1 : 0);
        CHECK_EQ(sl_settings_get_bool(improved), 0);
    }
    sl_shutdown();

    // CLI / file overrides set added_lights cleanly, while improved_effects stays forced off at runtime.
    start();
    REQUIRE_EQ(sl_settings_override("sonar.video.added_lights=true"), SL_OK);
    const sl_window added_only_win = sl_window_create(&desc);
    REQUIRE(added_only_win.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(added_only_win), SL_OK);
    CHECK_EQ(sl_settings_get_bool(sl_settings_find("sonar.video.added_lights")), 1);
    CHECK_EQ(sl_settings_get_bool(sl_settings_find("sonar.video.improved_effects")), 0);
    CHECK_EQ(sonar::window_lighting_chosen(), SL_LIGHTING_ADDED);
    sl_shutdown();

    start();
    REQUIRE_EQ(sl_settings_override("sonar.video.improved_effects=true"), SL_OK);
    const sl_window fx_only_win = sl_window_create(&desc);
    REQUIRE(fx_only_win.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(fx_only_win), SL_OK);
    CHECK_EQ(sl_settings_get_bool(sl_settings_find("sonar.video.added_lights")), 0);
    CHECK_EQ(sl_settings_get_bool(sl_settings_find("sonar.video.improved_effects")), 1);
    CHECK_EQ(sonar::window_lighting_chosen(), 0u);
    sl_shutdown();
}

TEST_CASE("window: the shadows setting") {
    // sonar.video.shadows, a choice of off, low, medium, high and rays, off by default, read by its chosen name,
    // applied at a frame, which the preset never sets. Rays are known as chosen before the window registers it.
    start();
    CHECK(!sonar::window_shadows_rays_chosen());
    REQUIRE_EQ(sl_settings_override("sonar.video.shadows=rays"), SL_OK);
    CHECK(sonar::window_shadows_rays_chosen());
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting shadows = sl_settings_find("sonar.video.shadows");
    REQUIRE(shadows.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(shadows, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_CHOICE);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Shadows"), 0);
    const char* const names[] = {"off", "low", "medium", "high", "rays"};
    REQUIRE_EQ(info.choice_count, 5u);
    for (uint32_t i = 0; i < 5; ++i)
        CHECK_EQ(std::strcmp(sl_settings_get_choice_name(shadows, i), names[i]), 0);
    CHECK(sonar::window_shadows_rays_chosen());
    CHECK_EQ(sl_settings_get_choice(shadows), 4u);
    REQUIRE_EQ(sl_settings_reset(shadows), SL_OK); // back to off from the next frame

    // What the bound window's frames record: off by default, each level by the next frame's begin.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.shadows, SL_SHADOWS_OFF);
    const sl_shadows levels[] = {SL_SHADOWS_HIGH, SL_SHADOWS_RAYS, SL_SHADOWS_LOW, SL_SHADOWS_MEDIUM, SL_SHADOWS_OFF};
    const char* const chosen[] = {"high", "rays", "low", "medium", "off"};
    for (uint32_t i = 0; i < 5; ++i) {
        REQUIRE_EQ(sl_settings_set_text(shadows, chosen[i]), SL_OK);
        present_frame(window);
        REQUIRE(windows->followed(&followed));
        CHECK_EQ(followed.shadows, levels[i]);
    }
    // Presets tier shadows: off for original/standard, low for performance, medium for enhanced, high for ultra,
    // rays for rays.
    const sl_setting preset = sl_settings_find("sonar.video.preset");
    REQUIRE(preset.id != 0);
    const int64_t want_shadows[] = {0, 0, 1, 2, 3, 4};
    for (uint32_t level = 0; level < 6; ++level) {
        REQUIRE_EQ(sl_settings_set_choice(preset, level), SL_OK);
        CHECK_EQ(target(shadows), want_shadows[level]);
    }
    sl_shutdown();

    // A port that registered it first keeps its own list, read by name, a name of no level as off.
    start();
    const char* const mine_names[] = {"high", "soft", "off"};
    sl_setting_desc mine{};
    mine.key = "sonar.video.shadows";
    mine.type = SL_SETTING_CHOICE;
    mine.apply = SL_SETTING_APPLY_FRAME;
    mine.label = "Mine";
    mine.choices = mine_names;
    mine.choice_count = 3;
    sl_setting registered{};
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    const sl_window again = sl_window_create(&desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.shadows, SL_SHADOWS_HIGH);
    REQUIRE_EQ(sl_settings_set_text(registered, "soft"), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.shadows, SL_SHADOWS_OFF);
    sl_shutdown();
}

TEST_CASE("window: the reflections setting") {
    // sonar.video.reflections, a choice of off, planar, screen and rays, off by default, read by its chosen name,
    // applied at a frame, which only the original preset sets. Rays are known as chosen before the window registers
    // it.
    start();
    CHECK(!sonar::window_reflections_rays_chosen());
    REQUIRE_EQ(sl_settings_override("sonar.video.reflections=rays"), SL_OK);
    CHECK(sonar::window_reflections_rays_chosen());
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting reflections = sl_settings_find("sonar.video.reflections");
    REQUIRE(reflections.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(reflections, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_CHOICE);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Reflections"), 0);
    REQUIRE_EQ(info.choice_count, 4u);
    CHECK_EQ(std::strcmp(sl_settings_get_choice_name(reflections, 0), "off"), 0);
    CHECK_EQ(std::strcmp(sl_settings_get_choice_name(reflections, 1), "planar"), 0);
    CHECK_EQ(std::strcmp(sl_settings_get_choice_name(reflections, 2), "screen"), 0);
    CHECK_EQ(std::strcmp(sl_settings_get_choice_name(reflections, 3), "rays"), 0);
    CHECK(sonar::window_reflections_rays_chosen());
    CHECK_EQ(sl_settings_get_choice(reflections), 3u);
    CHECK_EQ(sl_settings_get_cost(reflections, 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(reflections, 1), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(reflections, 2), SL_SETTING_COST_MODERATE);
    CHECK_EQ(sl_settings_get_cost(reflections, 3), SL_SETTING_COST_HEAVY);
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.reflections, SL_REFLECTIONS_RAYS);
    REQUIRE_EQ(sl_settings_reset(reflections), SL_OK); // back to off from the next frame
    CHECK(!sonar::window_reflections_rays_chosen());

    // What the bound window's frames record: off by default, planar by the next frame's begin, then off again.
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.reflections, SL_REFLECTIONS_OFF);
    REQUIRE_EQ(sl_settings_set_text(reflections, "planar"), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.reflections, SL_REFLECTIONS_PLANAR);
    // Presets tier reflections: off for original/standard/performance, screen for enhanced, planar for ultra, rays for
    // rays.
    const sl_setting preset = sl_settings_find("sonar.video.preset");
    REQUIRE(preset.id != 0);
    const int64_t want_reflections[] = {0, 0, 0, 2, 1, 3};
    for (uint32_t level = 0; level < 6; ++level) {
        REQUIRE_EQ(sl_settings_set_choice(preset, level), SL_OK);
        CHECK_EQ(target(reflections), want_reflections[level]);
    }
    REQUIRE_EQ(sl_settings_set_choice(preset, 0), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.reflections, SL_REFLECTIONS_OFF);
    sl_shutdown();
}

TEST_CASE("window: the effect settings") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // A choice and a bool, each off by default.
    const sl_setting bloom = sl_settings_find("sonar.video.bloom");
    const sl_setting occlusion = sl_settings_find("sonar.video.ambient_occlusion");
    REQUIRE(bloom.id != 0);
    REQUIRE(occlusion.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(bloom, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_CHOICE);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Bloom"), 0);
    CHECK_EQ(std::strcmp(info.help, "Makes the scene's bright parts glow into what is around them, by this much"), 0);
    const char* const names[] = {"off", "faint", "subtle", "strong"};
    REQUIRE_EQ(info.choice_count, 4u);
    for (uint32_t i = 0; i < 4; ++i)
        CHECK_EQ(std::strcmp(sl_settings_get_choice_name(bloom, i), names[i]), 0);
    REQUIRE_EQ(sl_settings_get_info(occlusion, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(std::strcmp(info.label, "Ambient occlusion"), 0);
    CHECK_EQ(std::strcmp(info.help, "Darkens the scene's corners and creases and the ground under things, where less "
                                    "light would reach"),
             0);
    CHECK_EQ(sl_settings_get_choice(bloom), 0u);
    CHECK_EQ(sl_settings_get_bool(occlusion), 0);

    // What the bound window's frames record of them: off by default, and a change by the next frame's begin.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sl_bloom bloom_now = SL_BLOOM_STRONG;
    bool occlusion_now = true;
    CHECK(!windows->followed_effects(&bloom_now, &occlusion_now)); // no frame begun yet
    REQUIRE(windows->bound_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_OFF);
    CHECK(!occlusion_now);
    present_frame(window);
    REQUIRE(windows->followed_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_OFF);
    CHECK(!occlusion_now);
    REQUIRE_EQ(sl_settings_set_text(bloom, "strong"), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(occlusion, 1), SL_OK);
    REQUIRE(windows->followed_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_OFF);
    present_frame(window);
    REQUIRE(windows->followed_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_STRONG);
    CHECK(occlusion_now);
    sonar::WindowSystem::Followed followed{};
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.bloom, SL_BLOOM_STRONG);
    CHECK(followed.occlusion);
    REQUIRE_EQ(sl_settings_set_text(bloom, "faint"), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_FAINT);
    REQUIRE_EQ(sl_settings_set_text(bloom, "subtle"), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_SUBTLE);
    // Presets tier bloom and ambient occlusion: off for original/standard/performance, faint/on for enhanced,
    // faint/off for ultra and rays.
    const sl_setting preset = sl_settings_find("sonar.video.preset");
    REQUIRE(preset.id != 0);
    const uint32_t want_bloom[] = {0u, 0u, 0u, 1u, 1u, 1u};
    for (uint32_t level = 0; level < 6; ++level) {
        REQUIRE_EQ(sl_settings_set_choice(preset, level), SL_OK);
        present_frame(window);
        CHECK_EQ(sl_settings_get_choice(bloom), want_bloom[level]);
        CHECK_EQ(sl_settings_get_bool(occlusion), level == 3 ? 1 : 0);
    }
    sl_shutdown();

    // A port that registered bloom first keeps its own list, read by name, a name of no strength as off.
    start();
    const char* const mine_names[] = {"strong", "dreamy", "off"};
    sl_setting_desc mine{};
    mine.key = "sonar.video.bloom";
    mine.type = SL_SETTING_CHOICE;
    mine.apply = SL_SETTING_APPLY_FRAME;
    mine.label = "Mine";
    mine.choices = mine_names;
    mine.choice_count = 3;
    sl_setting registered{};
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    const sl_window again = sl_window_create(&desc);
    REQUIRE(again.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(again), SL_OK);
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    present_frame(again);
    REQUIRE(windows->followed_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_STRONG);
    REQUIRE_EQ(sl_settings_set_text(registered, "dreamy"), SL_OK);
    present_frame(again);
    REQUIRE(windows->followed_effects(&bloom_now, &occlusion_now));
    CHECK_EQ(bloom_now, SL_BLOOM_OFF);
    sl_shutdown();
}

namespace {

// sonar.video.preset's settings every level sets, as each level sets them with every default the window system's.
struct PresetValues {
    int64_t render_scale, dynamic_resolution, supersampling;
    const char* msaa;
    int64_t smooth_cutouts;
    const char* antialiasing;
    const char* upscale;
    const char* sharpen;
    int64_t sharpness, mipmaps;
    const char* anisotropy;
    int64_t lod_bias, widescreen, interpolation, smooth_motion, smooth_text;
    const char* draw_distance;
    const char* bloom;
    int64_t ambient_occlusion, bounce_lighting, vibrancy, pixel_lighting, made_normals, added_lights, improved_effects;
    const char* shadows;
    const char* reflections;
};
constexpr PresetValues preset_standard{0, 0, 1,      "off", 1, "off", "bilinear", "off", 87, 0, "off", 0,     1,    1,
                                       1, 0, "game", "off", 0, 0,     0,          0,     0,  0, 0,     "off", "off"};
// The console's: its resolution, 4:3, no frames blended, all effects off.
constexpr PresetValues preset_original{1, 0, 1,      "off", 0, "off", "bilinear", "off", 87, 0, "off", 0,     0,    0,
                                       0, 0, "game", "off", 0, 0,     0,          0,     0,  0, 0,     "off", "off"};
// The settings original alone sets, and the text of each one's console value.
constexpr const char* original_alone[][2] = {
    {"sonar.video.ui_scale", "100"},
    {"sonar.video.texture_packs", "false"},
};
// Their values that are not the console's, each a value the setting can take.
constexpr const char* original_alone_not[] = {"80", "true"};

// The text of a setting's target, as sl_settings_set_text reads it.
std::string target_text(const char* key) {
    const sl_setting setting = sl_settings_find(key);
    sl_setting_info info{};
    if (!setting.id || sl_settings_get_info(setting, &info) != SL_OK)
        return "?";
    if (info.type == SL_SETTING_CHOICE)
        return sl_settings_get_choice_name(setting, static_cast<uint32_t>(info.target_int));
    return std::to_string(info.target_int);
}

// The text of a setting's target as a settings file writes it: a bool as true or false.
std::string setting_text(const char* key) {
    const sl_setting setting = sl_settings_find(key);
    sl_setting_info info{};
    if (setting.id && sl_settings_get_info(setting, &info) == SL_OK && info.type == SL_SETTING_BOOL)
        return info.target_int ? "true" : "false";
    return target_text(key);
}

void check_preset_values(const PresetValues& v) {
    CHECK_EQ(target_text("sonar.video.render_scale"), std::to_string(v.render_scale));
    CHECK_EQ(target_text("sonar.video.dynamic_resolution"), std::to_string(v.dynamic_resolution));
    CHECK_EQ(target_text("sonar.video.supersampling"), std::to_string(v.supersampling));
    CHECK_EQ(target_text("sonar.video.msaa"), std::string(v.msaa));
    CHECK_EQ(target_text("sonar.video.smooth_cutouts"), std::to_string(v.smooth_cutouts));
    CHECK_EQ(target_text("sonar.video.antialiasing"), std::string(v.antialiasing));
    CHECK_EQ(target_text("sonar.video.upscale"), std::string(v.upscale));
    CHECK_EQ(target_text("sonar.video.sharpen"), std::string(v.sharpen));
    CHECK_EQ(target_text("sonar.video.sharpness"), std::to_string(v.sharpness));
    CHECK_EQ(target_text("sonar.video.mipmaps"), std::to_string(v.mipmaps));
    CHECK_EQ(target_text("sonar.video.anisotropy"), std::string(v.anisotropy));
    CHECK_EQ(target_text("sonar.video.lod_bias"), std::to_string(v.lod_bias));
    CHECK_EQ(target_text("sonar.video.widescreen"), std::to_string(v.widescreen));
    CHECK_EQ(target_text("sonar.video.interpolation"), std::to_string(v.interpolation));
    CHECK_EQ(target_text("sonar.video.smooth_motion"), std::to_string(v.smooth_motion));
    CHECK_EQ(target_text("sonar.video.smooth_text"), std::to_string(v.smooth_text));
    CHECK_EQ(target_text("sonar.video.draw_distance"), std::string(v.draw_distance));
    CHECK_EQ(target_text("sonar.video.bloom"), std::string(v.bloom));
    CHECK_EQ(target_text("sonar.video.ambient_occlusion"), std::to_string(v.ambient_occlusion));
    CHECK_EQ(target_text("sonar.video.bounce_lighting"), std::to_string(v.bounce_lighting));
    CHECK_EQ(target_text("sonar.video.vibrancy"), std::to_string(v.vibrancy));
    CHECK_EQ(target_text("sonar.video.pixel_lighting"), std::to_string(v.pixel_lighting));
    CHECK_EQ(target_text("sonar.video.made_normals"), std::to_string(v.made_normals));
    CHECK_EQ(target_text("sonar.video.added_lights"), std::to_string(v.added_lights));
    CHECK_EQ(target_text("sonar.video.improved_effects"), std::to_string(v.improved_effects));
    CHECK_EQ(target_text("sonar.video.shadows"), std::string(v.shadows));
    CHECK_EQ(target_text("sonar.video.reflections"), std::string(v.reflections));
}

// Sets each setting original alone sets to a value not the console's.
void set_original_alone_not() {
    for (size_t i = 0; i < std::size(original_alone); ++i)
        CHECK_EQ(
            std::string(original_alone[i][0]) + " " +
                std::to_string(sl_settings_set_text(sl_settings_find(original_alone[i][0]), original_alone_not[i])),
            std::string(original_alone[i][0]) + " 0");
}

// Whether each setting original alone sets is at the console's value, or else at set_original_alone_not's.
void check_original_alone(bool console) {
    for (size_t i = 0; i < std::size(original_alone); ++i) {
        const std::string key = original_alone[i][0];
        CHECK_EQ(key + "=" + setting_text(original_alone[i][0]),
                 key + "=" + (console ? original_alone[i][1] : original_alone_not[i]));
    }
}

// The settings file's text: what sl_settings_save_text writes.
std::string saved_settings() {
    std::string text(64 * 1024, '\0');
    size_t length = 0;
    if (sl_settings_save_text(text.data(), text.size(), &length) != SL_OK)
        return "?";
    text.resize(length);
    return text;
}

sl_window preset_window() {
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    return sl_window_create(&desc);
}

} // namespace

TEST_CASE("window: the preset") {
    start();
    const sl_window window = preset_window();
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting preset = sl_settings_find("sonar.video.preset");
    REQUIRE(preset.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(preset, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_CHOICE);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_NOW);
    CHECK_EQ(info.flags & SL_SETTING_TRANSIENT, SL_SETTING_TRANSIENT);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Preset"), 0);
    const char* const levels[] = {"original", "standard", "performance", "enhanced", "ultra", "rays", "custom"};
    REQUIRE_EQ(info.choice_count, 7u);
    for (uint32_t i = 0; i < 7; ++i)
        CHECK_EQ(std::strcmp(sl_settings_get_choice_name(preset, i), levels[i]), 0);
    // Every setting at its default: standard.
    CHECK_EQ(sl_settings_get_choice(preset), 1u);
    check_preset_values(preset_standard);

    // Each level sets its settings, applied together at the next present.
    PresetValues performance = preset_standard;
    performance.dynamic_resolution = 1;
    performance.antialiasing = "smaa";
    performance.mipmaps = 1;
    performance.anisotropy = "4x";
    performance.smooth_text = 1;
    performance.draw_distance = "far_plane";
    performance.pixel_lighting = 1;
    performance.shadows = "low";
    PresetValues enhanced = preset_standard;
    enhanced.msaa = "2x";
    enhanced.smooth_cutouts = 1;
    enhanced.mipmaps = 1;
    enhanced.anisotropy = "8x";
    enhanced.smooth_text = 1;
    enhanced.draw_distance = "far_plane";
    enhanced.bloom = "faint";
    enhanced.ambient_occlusion = 1;
    enhanced.bounce_lighting = 1;
    enhanced.vibrancy = 1;
    enhanced.pixel_lighting = 1;
    enhanced.made_normals = 1;
    enhanced.added_lights = 1;
    enhanced.shadows = "medium";
    enhanced.reflections = "screen";
    PresetValues ultra = preset_standard;
    ultra.msaa = "2x";
    ultra.smooth_cutouts = 1;
    ultra.antialiasing = "smaa_ultra";
    ultra.upscale = "fsr1";
    ultra.sharpen = "rcas";
    ultra.mipmaps = 1;
    ultra.anisotropy = "4x";
    ultra.smooth_text = 1;
    ultra.draw_distance = "far_plane";
    ultra.bloom = "faint";
    ultra.bounce_lighting = 1;
    ultra.vibrancy = 1;
    ultra.pixel_lighting = 1;
    ultra.made_normals = 1;
    ultra.added_lights = 1;
    ultra.shadows = "high";
    ultra.reflections = "planar";
    PresetValues rays = ultra;
    rays.shadows = "rays";
    rays.reflections = "rays";
    const PresetValues* values[] = {&preset_original, &preset_standard, &performance, &enhanced, &ultra, &rays};
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    present_frame(window);
    sonar::WindowSystem::Followed followed{};
    for (const uint32_t level : {3u, 0u, 4u, 5u, 2u, 1u, 3u}) {
        REQUIRE_EQ(sl_settings_set_choice(preset, level), SL_OK);
        CHECK_EQ(sl_settings_get_choice(preset), level);
        check_preset_values(*values[level]);
        present_frame(window);
        REQUIRE(windows->followed(&followed));
        CHECK_EQ(followed.samples, level >= 3 ? 2u : 1u);
        CHECK_EQ(followed.supersampling, 1u);
        CHECK_EQ(followed.mipmaps, level >= 2);
        CHECK_EQ(followed.anisotropy, level == 3 ? 8u : level >= 2 ? 4u : 0u);
        CHECK_EQ(followed.dynamic_resolution_ns != 0, level == 2);
        CHECK_EQ(followed.vibrancy, level >= 3);
    }
    CHECK_EQ(sl_settings_get_choice(preset), 3u); // enhanced

    // Original alone resets UI scale and texture packs; the other levels leave them.
    set_original_alone_not();
    present_frame(window);
    CHECK_EQ(sl_settings_get_choice(preset), 3u);
    for (const uint32_t level : {1u, 2u, 4u, 5u, 3u}) {
        REQUIRE_EQ(sl_settings_set_choice(preset, level), SL_OK);
        check_original_alone(false);
    }
    REQUIRE_EQ(sl_settings_set_choice(preset, 0), SL_OK);
    check_preset_values(preset_original);
    check_original_alone(true);
    present_frame(window);
    CHECK_EQ(sl_settings_get_choice(preset), 0u);
    // One of them away from the console's reads custom; back, original.
    const sl_setting occlusion = sl_settings_find("sonar.video.ambient_occlusion");
    REQUIRE_EQ(sl_settings_set_bool(occlusion, 1), SL_OK);
    present_frame(window);
    CHECK_EQ(sl_settings_get_choice(preset), 6u);
    REQUIRE_EQ(sl_settings_set_bool(occlusion, 0), SL_OK);
    present_frame(window);
    CHECK_EQ(sl_settings_get_choice(preset), 0u);
    // A level after it brings the enhanced settings back while leaving original-only settings as set.
    REQUIRE_EQ(sl_settings_set_choice(preset, 3), SL_OK);
    check_preset_values(enhanced);
    check_original_alone(true);
    // A reset of the preset, as a settings page's "reset to defaults", is standard's, not original's.
    REQUIRE_EQ(sl_settings_reset(preset), SL_OK);
    CHECK_EQ(sl_settings_get_choice(preset), 1u);
    check_preset_values(preset_standard);
    check_original_alone(true);
    REQUIRE_EQ(sl_settings_set_choice(preset, 3), SL_OK);

    // A change of one of its settings reads custom, and back to a level's values reads that level.
    const sl_setting anisotropy = sl_settings_find("sonar.video.anisotropy");
    REQUIRE_EQ(sl_settings_set_text(anisotropy, "16x"), SL_OK);
    present_frame(window);
    CHECK_EQ(sl_settings_get_choice(preset), 6u);
    REQUIRE_EQ(sl_settings_set_text(anisotropy, "8x"), SL_OK);
    present_frame(window);
    CHECK_EQ(sl_settings_get_choice(preset), 3u);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.msaa"), "2x"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(anisotropy, "4x"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.antialiasing"), "smaa_ultra"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.upscale"), "fsr1"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.sharpen"), "rcas"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.bloom"), "faint"), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.ambient_occlusion"), 0), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.bounce_lighting"), 1), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.shadows"), "high"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.reflections"), "planar"), SL_OK);
    present_frame(window);
    CHECK_EQ(sl_settings_get_choice(preset), 4u); // ultra's values, set by hand
    // Choosing custom changes nothing, and reads custom only while the settings match no level.
    REQUIRE_EQ(sl_settings_set_choice(preset, 6), SL_OK);
    check_preset_values(ultra);
    // The settings a level sets are stored and saved; the preset never is.
    REQUIRE_EQ(sl_settings_set_choice(preset, 3), SL_OK);
    present_frame(window);
    const std::string saved = saved_settings(); // in its [sonar.video] table
    CHECK(saved.find("[sonar.video]") != std::string::npos);
    CHECK(saved.find("\nmsaa = \"2x\"") != std::string::npos);
    CHECK(saved.find("\nanisotropy = \"8x\"") != std::string::npos);
    CHECK(saved.find("\ndraw_distance = \"far_plane\"") != std::string::npos);
    CHECK(saved.find("preset") == std::string::npos);
    sl_shutdown();

    // On the command line it overrides its settings for the session, but not one the command line names itself,
    // and then reads custom; nothing it set is saved.
    start();
    REQUIRE_EQ(sl_settings_override("sonar.video.preset=ultra"), SL_OK);
    REQUIRE_EQ(sl_settings_override("sonar.video.msaa=4x"), SL_OK);
    const sl_window overridden = preset_window();
    REQUIRE(overridden.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(overridden), SL_OK);
    const sl_setting preset_now = sl_settings_find("sonar.video.preset");
    PresetValues ultra_but_msaa = ultra;
    ultra_but_msaa.msaa = "4x";
    check_preset_values(ultra_but_msaa);
    CHECK(sl_settings_is_overridden(sl_settings_find("sonar.video.shadows")));
    CHECK(sl_settings_is_overridden(sl_settings_find("sonar.video.anisotropy")));
    CHECK_EQ(std::string(sl_settings_get_choice_name(preset_now, sl_settings_get_choice(preset_now))), "custom");
    windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    present_frame(overridden);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.supersampling, 1u);
    CHECK_EQ(followed.samples, 4u);
    CHECK_EQ(followed.anisotropy, 4u);
    const std::string session = saved_settings();
    CHECK(session.find("shadows") == std::string::npos);
    CHECK(session.find("anisotropy") == std::string::npos);
    CHECK(session.find("preset") == std::string::npos);
    sl_shutdown();

    // Original on the command line overrides the look settings too, for the session, and saves none of them.
    start();
    REQUIRE_EQ(sl_settings_override("sonar.video.preset=original"), SL_OK);
    REQUIRE_EQ(sl_settings_override("sonar.video.bloom=strong"), SL_OK);
    const sl_window console = preset_window();
    REQUIRE(console.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(console), SL_OK);
    PresetValues original_with_bloom = preset_original;
    original_with_bloom.bloom = "strong";
    check_preset_values(original_with_bloom);
    CHECK(sl_settings_is_overridden(sl_settings_find("sonar.video.widescreen")));
    CHECK(sl_settings_is_overridden(sl_settings_find("sonar.video.shadows")));
    CHECK_EQ(target_text("sonar.video.bloom"), std::string("strong"));
    CHECK_EQ(target_text("sonar.video.ambient_occlusion"), std::string("0"));
    const sl_setting preset_console = sl_settings_find("sonar.video.preset");
    CHECK_EQ(std::string(sl_settings_get_choice_name(preset_console, sl_settings_get_choice(preset_console))),
             "custom");
    const std::string console_session = saved_settings();
    CHECK(console_session.find("widescreen") == std::string::npos);
    CHECK(console_session.find("render_scale") == std::string::npos);
    sl_shutdown();

    // A port's own default for a setting counts in standard and the levels on it, never in original.
    start();
    const char* const msaa_names[] = {"off", "2x", "4x", "8x"};
    sl_setting_desc msaa{};
    msaa.key = "sonar.video.msaa";
    msaa.type = SL_SETTING_CHOICE;
    msaa.apply = SL_SETTING_APPLY_FRAME;
    msaa.label = "Mine";
    msaa.choices = msaa_names;
    msaa.choice_count = 4;
    msaa.default_int = 2; // 4x
    sl_setting port_msaa{};
    REQUIRE_EQ(sl_settings_register(&msaa, &port_msaa), SL_OK);
    const sl_window ported = preset_window();
    REQUIRE(ported.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(ported), SL_OK);
    const sl_setting port_preset = sl_settings_find("sonar.video.preset");
    CHECK_EQ(sl_settings_get_choice(port_preset), 1u); // standard, with 4x
    REQUIRE_EQ(sl_settings_set_choice(port_preset, 4), SL_OK);
    CHECK_EQ(target_text("sonar.video.msaa"), std::string("2x"));
    REQUIRE_EQ(sl_settings_set_choice(port_preset, 1), SL_OK);
    CHECK_EQ(target_text("sonar.video.msaa"), std::string("4x"));
    REQUIRE_EQ(sl_settings_set_choice(port_preset, 0), SL_OK);
    CHECK_EQ(target_text("sonar.video.msaa"), std::string("off"));
    sl_shutdown();

    // A port that registers the preset first may list fewer levels, read by name; one the window system does not
    // know changes nothing.
    start();
    const char* const port_levels[] = {"custom", "mine", "standard", "enhanced"};
    sl_setting_desc mine{};
    mine.key = "sonar.video.preset";
    mine.type = SL_SETTING_CHOICE;
    mine.apply = SL_SETTING_APPLY_NOW;
    mine.flags = SL_SETTING_TRANSIENT;
    mine.label = "Mine";
    mine.choices = port_levels;
    mine.choice_count = 4;
    sl_setting registered{};
    REQUIRE_EQ(sl_settings_register(&mine, &registered), SL_OK);
    const sl_window own = preset_window();
    REQUIRE(own.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(own), SL_OK);
    CHECK_EQ(sl_settings_get_choice(registered), 2u); // standard, by name
    REQUIRE_EQ(sl_settings_set_choice(registered, 3), SL_OK);
    check_preset_values(enhanced);
    REQUIRE_EQ(sl_settings_set_choice(registered, 1), SL_OK); // mine: unknown, changes nothing
    check_preset_values(enhanced);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.anisotropy"), "2x"), SL_OK);
    present_frame(own);
    CHECK_EQ(sl_settings_get_choice(registered), 0u); // custom, by name
    sl_shutdown();
}

TEST_CASE("window: the dynamic resolution setting") {
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 64;
    desc.height = 36;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    // A bool, off, registered right after the render scale.
    const sl_setting dynamic = sl_settings_find("sonar.video.dynamic_resolution");
    REQUIRE(dynamic.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(dynamic, &info), SL_OK);
    CHECK_EQ(info.type, SL_SETTING_BOOL);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_FRAME);
    CHECK_EQ(info.flags & SL_SETTING_HIDDEN, 0u);
    CHECK_EQ(std::strcmp(info.label, "Dynamic resolution"), 0);
    CHECK_EQ(std::strcmp(info.help, "Lowers the resolution while the GPU cannot keep up with the display, and raises "
                                    "it back as it can, never above the render scale"),
             0);
    CHECK_EQ(sl_settings_get_bool(dynamic), 0);
    const sl_setting scale = sl_settings_find("sonar.video.render_scale");
    uint32_t scale_at = ~0u, dynamic_at = ~0u;
    for (uint32_t i = 0; i < sl_settings_count(); ++i) {
        if (sl_settings_at(i).id == scale.id)
            scale_at = i;
        if (sl_settings_at(i).id == dynamic.id)
            dynamic_at = i;
    }
    REQUIRE(scale_at != ~0u);
    CHECK_EQ(dynamic_at, scale_at + 1);

    // What the bound window's frames record of it: 0 while off; on, the window's frame period, from the next
    // frame's begin, following its pacing: the 1000 Hz refresh, then a 144 Hz limiter, then the refresh again.
    sonar::WindowSystem* windows = sonar::window_system();
    REQUIRE(windows != nullptr);
    sonar::WindowSystem::Followed followed{};
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.dynamic_resolution_ns, uint64_t{0});
    REQUIRE_EQ(sl_settings_set_bool(dynamic, 1), SL_OK);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.dynamic_resolution_ns, uint64_t{0});
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.dynamic_resolution_ns, uint64_t{1000000});
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.pacing"), "limiter"), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.frame_limit"), 144), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.dynamic_resolution_ns, uint64_t{6944444});
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.pacing"), "vsync"), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.frame_limit"), 0), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.dynamic_resolution_ns, uint64_t{1000000});
    REQUIRE_EQ(sl_settings_set_bool(dynamic, 0), SL_OK);
    present_frame(window);
    REQUIRE(windows->followed(&followed));
    CHECK_EQ(followed.dynamic_resolution_ns, uint64_t{0});
    sl_shutdown();
}

TEST_CASE("window: the program's desktop name, a window's place and its icon") {
    CHECK_EQ(sl_window_set_position(sl_window{1}, 0, 0), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_window_set_icon(sl_window{1}, 1, 1, "", 0), SL_ERROR_NOT_INITIALIZED);
    // sl_init names the program to SDL: its name, its version and its desktop ID, or none for an invalid ID.
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    init.app_name = "place-test";
    init.port_version = "1.2.3";
    init.app_id = "org.example.PlaceTest";
    REQUIRE_EQ(sl_init(&init), SL_OK);
    CHECK_EQ(std::string{SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING)}, "place-test");
    CHECK_EQ(std::string{SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING)}, "1.2.3");
    CHECK_EQ(std::string{SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING)}, "org.example.PlaceTest");
    sl_shutdown();
    init.app_id = "PlaceTest";
    REQUIRE_EQ(sl_init(&init), SL_OK);
    const char* id = SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING);
    CHECK((!id || !*id));
    sl_window_init_desc window_init{};
    window_init.video_driver = "dummy";
    REQUIRE_EQ(sl_window_init(&window_init), SL_OK);

    // Placed at its desc's corner, and moved; a corner too far out is refused, at create and after.
    sl_window_desc desc{};
    desc.width = 320;
    desc.flags = SL_WINDOW_AT_POSITION;
    desc.x = 16777217;
    CHECK_EQ(sl_window_create(&desc).id, 0u);
    desc.x = 40;
    desc.y = -30;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(sl_window_pump(), SL_OK);
    sl_window_info info = window_info(window);
    CHECK_EQ(info.x, 40);
    CHECK_EQ(info.y, -30);
    REQUIRE_EQ(sl_window_set_position(window, -16777216, 16777216), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    info = window_info(window);
    CHECK_EQ(info.x, -16777216);
    CHECK_EQ(info.y, 16777216);
    CHECK_EQ(sl_window_set_position(window, 0, -16777217), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(info.maximized, 0);

    // Opened maximized: the dummy driver has no desktop to fill, so it says whatever it says, 0 or 1.
    desc.flags = SL_WINDOW_MAXIMIZED;
    const sl_window maximized = sl_window_create(&desc);
    REQUIRE(maximized.id != 0);
    CHECK_EQ(sl_window_pump(), SL_OK);
    info = window_info(maximized);
    CHECK((info.maximized == 0 || info.maximized == 1));
    sl_window_destroy(maximized);

    // An icon: the dummy driver has no icons to show, so the platform refuses it after the checks.
    uint8_t pixels[2][3 * 4 + 4] = {};
    CHECK_EQ(sl_window_set_icon(window, 3, 2, pixels, 0), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(sl_window_set_icon(window, 3, 2, pixels, sizeof pixels[0]), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(sl_window_set_icon(window, 3, 2, pixels, 3 * 4 - 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_icon(window, 0, 2, pixels, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_icon(window, 3, 0, pixels, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_icon(window, 16385, 2, pixels, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_icon(window, 3, 2, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);

    // A virtual window is at 0, 0 and has no place or icon to change; a stale window is refused.
    sl_window_desc virtual_desc{};
    virtual_desc.flags = SL_WINDOW_VIRTUAL | SL_WINDOW_AT_POSITION | SL_WINDOW_MAXIMIZED;
    virtual_desc.width = 16;
    virtual_desc.x = 5;
    const sl_window shown = sl_window_create(&virtual_desc);
    REQUIRE(shown.id != 0);
    info = window_info(shown);
    CHECK_EQ(info.x, 0);
    CHECK_EQ(info.y, 0);
    CHECK_EQ(info.maximized, 0);
    CHECK_EQ(sl_window_set_position(shown, 1, 1), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(sl_window_set_icon(shown, 3, 2, pixels, 0), SL_ERROR_UNSUPPORTED);
    sl_window_destroy(window);
    CHECK_EQ(sl_window_set_position(window, 1, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_icon(window, 3, 2, pixels, 0), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

TEST_CASE("window: a window's size") {
    CHECK_EQ(sl_window_set_size(sl_window{1}, 16, 9), SL_ERROR_NOT_INITIALIZED);
    start();
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = 16;
    desc.height = 9;
    desc.refresh_rate = {1000, 1};
    const sl_window window = sl_window_create(&desc);
    const sl_window stale = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE(stale.id != 0);
    sl_window_destroy(stale);

    // A virtual window takes the size at once, in pixels, and reads back black at it.
    REQUIRE_EQ(sl_window_set_size(window, 20, 12), SL_OK);
    sl_window_info info = window_info(window);
    CHECK_EQ(info.width, 20u);
    CHECK_EQ(info.height, 12u);
    CHECK_EQ(info.pixel_width, 20u);
    CHECK_EQ(info.pixel_height, 12u);
    uint8_t pixels[12][20 * 4];
    std::memset(pixels, 0x55, sizeof(pixels));
    CHECK_EQ(sl_window_read_pixels(window, pixels, sizeof pixels, 20 * 4 - 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_read_pixels(window, pixels, sizeof pixels - 1, 0), SL_ERROR_INVALID_ARGUMENT);
    REQUIRE_EQ(sl_window_read_pixels(window, pixels, sizeof pixels, 0), SL_OK);
    bool black = true;
    for (const auto& row : pixels)
        for (uint32_t x = 0; x < 20; ++x)
            black = black && row[x * 4] == 0 && row[x * 4 + 1] == 0 && row[x * 4 + 2] == 0 && row[x * 4 + 3] == 0xff;
    CHECK(black);
    present_frame(window);
    // The size it has is no change.
    CHECK_EQ(sl_window_set_size(window, 20, 12), SL_OK);

    // Refused, the window unchanged: a stale window, a side of 0, and a side no image can have.
    CHECK_EQ(sl_window_set_size(stale, 20, 12), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_size(window, 0, 12), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_size(window, 20, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_size(window, 16385, 12), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_set_size(window, 20, 16385), SL_ERROR_INVALID_ARGUMENT);
    info = window_info(window);
    CHECK_EQ(info.pixel_width, 20u);
    CHECK_EQ(info.pixel_height, 12u);
    CHECK_EQ(sl_window_set_size(window, 16384, 1), SL_OK);
    CHECK_EQ(window_info(window).pixel_width, 16384u);

    // A platform window: SDL's dummy driver applies the size at once.
    sl_window_desc platform_desc{};
    platform_desc.width = 320;
    const sl_window shown = sl_window_create(&platform_desc);
    REQUIRE(shown.id != 0);
    CHECK_EQ(window_info(shown).width, 320u);
    CHECK_EQ(window_info(shown).height, 240u);
    REQUIRE_EQ(sl_window_set_size(shown, 400, 300), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    info = window_info(shown);
    CHECK_EQ(info.width, 400u);
    CHECK_EQ(info.height, 300u);
    CHECK_EQ(info.pixel_width, 400u);
    CHECK_EQ(info.pixel_height, 300u);
    CHECK_EQ(sl_window_set_size(shown, 0, 225), SL_ERROR_INVALID_ARGUMENT);
    // Never below 320 x 240, each side on its own.
    REQUIRE_EQ(sl_window_set_size(shown, 10, 10), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    info = window_info(shown);
    CHECK_EQ(info.width, 320u);
    CHECK_EQ(info.height, 240u);
    REQUIRE_EQ(sl_window_set_size(shown, 400, 1), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    info = window_info(shown);
    CHECK_EQ(info.width, 400u);
    CHECK_EQ(info.height, 240u);
    // Opened smaller, never below its own size.
    platform_desc.width = 200;
    platform_desc.height = 100;
    const sl_window small = sl_window_create(&platform_desc);
    REQUIRE(small.id != 0);
    REQUIRE_EQ(sl_window_set_size(small, 1, 1), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    info = window_info(small);
    CHECK_EQ(info.width, 200u);
    CHECK_EQ(info.height, 100u);
    sl_shutdown();
}

// What remembered_place chose, and why, as one line to compare: x and y only where it places the corner.
std::string place_text(const sonar::WindowPlace& p, const char* why) {
    char text[160];
    std::snprintf(text, sizeof text, "display %u, %u x %u, at %s%d, %d, maximized %d: %s", p.display, p.width, p.height,
                  p.positioned ? "" : "(centered) ", p.positioned ? p.x : 0, p.positioned ? p.y : 0,
                  p.maximized ? 1 : 0, why ? why : "as remembered or asked");
    return text;
}

TEST_CASE("window: where a remembering window opens") {
    using sonar::DisplayArea;
    using sonar::RememberedPlace;
    using sonar::WindowPlace;
    const DisplayArea displays[] = {{1, "Primary", 0, 0, 1920, 1080}, {2, "Side", 1920, -100, 1280, 1024}};
    const WindowPlace asked{1, 1280, 960, false, 0, 0, false};
    const auto place = [&](int line, const RememberedPlace& saved, const char* reason, const WindowPlace& want,
                           const WindowPlace& from = WindowPlace{1, 1280, 960, false, 0, 0, false},
                           const DisplayArea* list = nullptr, uint32_t count = 0) {
        const char* why = "unset";
        const WindowPlace got = sonar::remembered_place(saved, list ? list : displays, list ? count : 2, from, &why);
        const std::string got_text = place_text(got, why), want_text = place_text(want, reason);
        (void)::sonar::test::check_eq(got_text.c_str(), want_text.c_str(), "remembered_place", "wanted", __FILE__,
                                      line);
    };
    // Nothing remembered: as asked, a corner it asked for too.
    place(__LINE__, RememberedPlace{}, nullptr, asked);
    place(__LINE__, RememberedPlace{}, nullptr, WindowPlace{1, 1280, 960, true, 50, 60, false},
          WindowPlace{1, 1280, 960, true, 50, 60, false});
    // Whole on the side display: there, at its size and corner, maximized as it was left.
    place(__LINE__, RememberedPlace{1000, 700, 2000, 100, true, true, "Side"}, nullptr,
          WindowPlace{2, 1000, 700, true, 2000, 100, true});
    // The corner is the display's whatever the name says, as with two displays of one model.
    place(__LINE__, RememberedPlace{1000, 700, 2000, 100, true, false, "Primary"}, nullptr,
          WindowPlace{2, 1000, 700, true, 2000, 100, false});
    // Near the edges: moved as little as keeps the window whole on its display; partly off one, its middle on it,
    // the same; across two, whole on the one its middle is on.
    place(__LINE__, RememberedPlace{1000, 700, 2500, 500, true, false, "Side"}, nullptr,
          WindowPlace{2, 1000, 700, true, 2200, 224, false});
    place(__LINE__, RememberedPlace{1000, 700, -300, -50, true, false, "Primary"}, nullptr,
          WindowPlace{1, 1000, 700, true, 0, 0, false});
    place(__LINE__, RememberedPlace{1000, 700, 1500, 300, true, false, "Primary"}, nullptr,
          WindowPlace{2, 1000, 700, true, 1920, 224, false});
    // Off every display: centered on the remembered display, at its size; with that display gone, on the asked one.
    place(__LINE__, RememberedPlace{1000, 700, 9000, 9000, true, false, "Side"}, "its place is off every display",
          WindowPlace{2, 1000, 700, false, 0, 0, false});
    place(__LINE__, RememberedPlace{1000, 700, -5000, 0, true, false, "Gone"}, "its place is off every display",
          WindowPlace{1, 1000, 700, false, 0, 0, false});
    // No place, as on Wayland: centered on the remembered display.
    place(__LINE__, RememberedPlace{1000, 700, 0, 0, false, true, "Side"}, nullptr,
          WindowPlace{2, 1000, 700, false, 0, 0, true});
    // A display not connected: the asked one, at the remembered size, the asked corner kept.
    place(__LINE__, RememberedPlace{1000, 700, 0, 0, false, false, "Gone"}, "its display is not connected",
          WindowPlace{1, 1000, 700, true, 50, 60, false}, WindowPlace{1, 1280, 960, true, 50, 60, false});
    // Another display than asked: centered there, the asked corner being the asked display's.
    place(__LINE__, RememberedPlace{0, 0, 0, 0, false, false, "Side"}, nullptr,
          WindowPlace{2, 1280, 960, false, 0, 0, false}, WindowPlace{1, 1280, 960, true, 50, 60, false});
    // Bigger than its display: the asked size, at the remembered corner.
    place(__LINE__, RememberedPlace{1600, 1200, 1920, 0, true, false, "Side"}, "its size is bigger than its display",
          WindowPlace{2, 1280, 960, true, 1920, -36, false});
    // And the asked size too: nine tenths of the display, its shape kept.
    const DisplayArea small[] = {{3, "Small", 0, 0, 800, 600}};
    place(__LINE__, RememberedPlace{1600, 1200, 0, 0, false, false, "Small"}, "its size is bigger than its display",
          WindowPlace{3, 720, 540, false, 0, 0, false}, WindowPlace{3, 1280, 960, false, 0, 0, false}, small, 1);
    // No displays known: the remembered size, on the asked display.
    place(__LINE__, RememberedPlace{1000, 700, 0, 0, false, false, ""}, nullptr,
          WindowPlace{1, 1000, 700, false, 0, 0, false}, asked, small, 0);
}

TEST_CASE("window: a remembering window opens where it was left") {
    start();
    sl_display display{};
    REQUIRE(sl_display_list(&display, 1) >= 1);
    sl_display_info d{};
    REQUIRE_EQ(sl_display_get_info(display, &d), SL_OK);
    REQUIRE(d.width >= 500);
    REQUIRE(d.height >= 400);
    const auto save = [] {
        char text[2048];
        size_t length = 0;
        REQUIRE_EQ(sl_settings_save_text(text, sizeof text, &length), SL_OK);
        return std::string(text, length);
    };
    sl_window_desc desc{};
    desc.width = 320;
    desc.flags = SL_WINDOW_REMEMBER;
    sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    // Nothing remembered: as asked, and the settings hidden from the overlay. Its first frame records it.
    CHECK_EQ(window_info(window).width, 320u);
    sl_setting_info setting{};
    REQUIRE_EQ(sl_settings_get_info(sl_settings_find("sonar.window.width"), &setting), SL_OK);
    CHECK_EQ(setting.flags, SL_SETTING_HIDDEN);
    present_frame(window);
    CHECK_EQ(sl_settings_get_int(sl_settings_find("sonar.window.width")), int64_t{320});
    CHECK_EQ(sl_settings_get_int(sl_settings_find("sonar.window.height")), int64_t{240});
    CHECK_EQ(sl_settings_get_bool(sl_settings_find("sonar.window.placed")), 1);
    char name[64] = {};
    REQUIRE_EQ(sl_settings_get_string(sl_settings_find("sonar.window.display"), name, sizeof name, nullptr), SL_OK);
    CHECK_EQ(std::string{name}, std::string{d.name});
    // The player moves and resizes it; the next frame records that.
    REQUIRE_EQ(sl_window_set_size(window, 400, 300), SL_OK);
    REQUIRE_EQ(sl_window_set_position(window, d.x + 30, d.y + 20), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    present_frame(window);
    const std::string saved = save();
    CHECK(saved.find("[sonar.window]") != std::string::npos);
    CHECK(saved.find("width = 400") != std::string::npos);
    CHECK(saved.find("height = 300") != std::string::npos);
    CHECK(saved.find("x = " + std::to_string(d.x + 30)) != std::string::npos);
    CHECK(saved.find("y = " + std::to_string(d.y + 20)) != std::string::npos);
    sl_shutdown();

    // The next run, the file loaded before the create: there again, and its frames store nothing new but the
    // display's name, which on SDL's dummy driver is its id, new at each start.
    start();
    REQUIRE_EQ(sl_display_list(&display, 1), 1u);
    sl_display_info again{};
    REQUIRE_EQ(sl_display_get_info(display, &again), SL_OK);
    std::string kept = saved;
    const std::string named = std::string{"display = \""} + d.name + "\"";
    REQUIRE(kept.find(named) != std::string::npos);
    kept.replace(kept.find(named), named.size(), std::string{"display = \""} + again.name + "\"");
    REQUIRE_EQ(sl_settings_load_text(saved.data(), saved.size(), nullptr), SL_OK);
    window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    sl_window_info info = window_info(window);
    CHECK_EQ(info.width, 400u);
    CHECK_EQ(info.height, 300u);
    CHECK_EQ(info.x, d.x + 30);
    CHECK_EQ(info.y, d.y + 20);
    present_frame(window);
    present_frame(window);
    CHECK_EQ(save().c_str(), kept.c_str());
    // A window without the flag neither opens there nor records; nor does a virtual window with it.
    sl_window_desc plain{};
    plain.width = 320;
    const sl_window other = sl_window_create(&plain);
    REQUIRE(other.id != 0);
    CHECK_EQ(window_info(other).width, 320u);
    REQUIRE_EQ(sl_window_set_size(other, 500, 400), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    present_frame(other);
    sl_window_desc virtual_desc{};
    virtual_desc.width = 64;
    virtual_desc.flags = SL_WINDOW_VIRTUAL | SL_WINDOW_REMEMBER;
    const sl_window shown = sl_window_create(&virtual_desc);
    REQUIRE(shown.id != 0);
    CHECK_EQ(window_info(shown).width, 64u);
    present_frame(shown);
    CHECK_EQ(save().c_str(), kept.c_str());
    sl_shutdown();

    // A place off every display: centered on the display at the remembered size. A size bigger than the display:
    // the asked size. A command-line override: taken for the run.
    const std::string off = "[sonar.window]\nwidth = 400\nheight = 300\nx = 16000000\ny = -16000000\nplaced = true\n";
    start();
    REQUIRE_EQ(sl_settings_load_text(off.data(), off.size(), nullptr), SL_OK);
    window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    info = window_info(window);
    CHECK_EQ(info.width, 400u);
    CHECK_EQ(info.height, 300u);
    CHECK(info.x >= d.x);
    CHECK(info.x + 400 <= d.x + static_cast<int32_t>(d.width));
    CHECK(info.y >= d.y);
    CHECK(info.y + 300 <= d.y + static_cast<int32_t>(d.height));
    sl_shutdown();
    const std::string big = "[sonar.window]\nwidth = " + std::to_string(d.width + 1) + "\nheight = 300\n";
    start();
    REQUIRE_EQ(sl_settings_load_text(big.data(), big.size(), nullptr), SL_OK);
    window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(window_info(window).width, 320u);
    CHECK_EQ(window_info(window).height, 240u);
    sl_shutdown();
    start();
    REQUIRE_EQ(sl_settings_load_text(saved.data(), saved.size(), nullptr), SL_OK);
    REQUIRE_EQ(sl_settings_override("sonar.window.width=480"), SL_OK);
    window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(window_info(window).width, 480u);
    CHECK_EQ(window_info(window).height, 300u);
    sl_shutdown();
}

TEST_CASE("window: a remembering window opens in the chosen mode") {
    // sonar.video.mode chooses it before the window shows, where a window without the flag opens as its descriptor
    // asks until a bound window's frames apply the setting.
    start();
    const char text[] = "sonar.video.mode = \"borderless\"\n";
    REQUIRE_EQ(sl_settings_load_text(text, sizeof text - 1, nullptr), SL_OK);
    sl_window_desc desc{};
    desc.width = 320;
    sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_WINDOWED);
    sl_window_destroy(window);
    desc.flags = SL_WINDOW_REMEMBER;
    window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    CHECK_EQ(window_info(window).mode, SL_WINDOW_BORDERLESS);
    sl_shutdown();
}

TEST_CASE("window: bound desktop input applies controller-type default layouts without dirtying settings") {
    start();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    REQUIRE_EQ(sl_input_settings_bind(), SL_OK);
    const Pad pad = attach_pad();
    CHECK_EQ(sl_window_pump(), SL_OK);

    // Find the attached gamepad handle.
    sl_input_device devs[8]{};
    const uint32_t count = sl_input_device_list(devs, 8);
    sl_input_device pad_dev{};
    for (uint32_t i = 0; i < count; ++i) {
        sl_input_device_info info{};
        REQUIRE_EQ(sl_input_device_get_info(devs[i], &info), SL_OK);
        if (info.kind == SL_INPUT_DEVICE_GAMEPAD) {
            pad_dev = devs[i];
            break;
        }
    }
    REQUIRE(pad_dev.id != 0);

    // Modern layout by default for Generic / Xbox / PS pads: East=B, South=A, West=X.
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_EAST, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_B});
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_EAST, false));
    CHECK_EQ(sl_window_pump(), SL_OK);

    // No custom layout was persisted, so settings stay completely clean.
    sl_input_profile own = SL_INPUT_PROFILE_GAMECUBE;
    CHECK_EQ(sl_input_device_get_bindings(pad_dev, &own, nullptr, 0), 0u);
    CHECK_EQ(own, SL_INPUT_PROFILE_NONE);
    char saved[4096];
    size_t saved_len = 0;
    REQUIRE_EQ(sl_settings_save_text(saved, sizeof saved, &saved_len), SL_OK);
    CHECK(std::string(saved, saved_len).find("sonar.input.layout.") == std::string::npos);

    // Switching controller type to Nintendo Switch updates automatic defaults to Switch labels (East=A, South=B).
    REQUIRE_EQ(sl_input_device_set_controller_type(pad_dev, SL_INPUT_CONTROLLER_NINTENDO_SWITCH), SL_OK);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_EAST, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_A});
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_EAST, false));
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_B});
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
    CHECK_EQ(sl_window_pump(), SL_OK);

    // Switching controller type to GameCube restores authentic GameCube positional layout (West=B, East=X).
    REQUIRE_EQ(sl_input_device_set_controller_type(pad_dev, SL_INPUT_CONTROLLER_GAMECUBE), SL_OK);
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_WEST, true));
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_INPUT_GC_BUTTON_B});
    REQUIRE(SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_WEST, false));
    CHECK_EQ(sl_window_pump(), SL_OK);

    detach_pad(pad);
    sl_shutdown();
}
