// The window system on SDL's dummy video driver: displays, windows, pacing records, and SDL events reaching input,
// with a virtual gamepad for buttons and rumble. Needs no display server.
#include <sonar/input.h>
#include <sonar/runtime.h>
#include <sonar/window.h>

#include <sonar/base/time.h>

#include "sl_test.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstring>

namespace {

constexpr uint16_t test_vendor = 0x1234;
constexpr uint16_t test_product = 0x5678;

// The intensity SDL last asked the virtual pad's motors for, 0..65535.
uint16_t g_motor = 0;

bool on_rumble(void*, Uint16 low, Uint16) {
    g_motor = low;
    return true;
}

void start() {
    sl_init_desc init{};
    init.api_version = SL_API_VERSION;
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_window_init_desc desc{};
    desc.video_driver = "dummy";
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
    start();
    CHECK(sl_window_is_initialized());
    CHECK_EQ(sl_window_init(&desc), SL_ERROR_ALREADY_INITIALIZED);
    sl_window_shutdown();
    CHECK(!sl_window_is_initialized());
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
    CHECK(std::strlen(info.name) < SL_DISPLAY_NAME_MAX);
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
    CHECK_EQ(info.pacing, SL_PACING_VSYNC);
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
    CHECK_EQ(sl_window_read_pixels(window, pixels, 63), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_window_read_pixels(window, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_window_present(window, 0.25f), SL_OK);
    REQUIRE_EQ(sl_window_read_pixels(window, pixels, 80), SL_OK);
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
    sl_frame_record records[4];
    REQUIRE_EQ(sl_window_frame_records(window, records, 4), 2u);
    CHECK_EQ(records[1].alpha, 0.75f);
    CHECK_EQ(records[1].wait_ns, 0u);
    CHECK(records[1].present_ns >= records[1].start_ns);

    // A platform window has no pixels to read.
    sl_window_desc plain{};
    plain.width = 64;
    const sl_window other = sl_window_create(&plain);
    REQUIRE(other.id != 0);
    CHECK_EQ(sl_window_read_pixels(other, pixels, 0), SL_ERROR_UNSUPPORTED);
    sl_window_destroy(other);
    sl_window_destroy(window);
    CHECK_EQ(sl_window_read_pixels(window, pixels, 0), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

TEST_CASE("window: limited frames leave records") {
    start();
    sl_window_desc desc{};
    desc.width = 320;
    desc.pacing = SL_PACING_LIMITER;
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
    sl_frame_record records[8];
    REQUIRE_EQ(sl_window_frame_records(window, records, 8), 6u);
    for (uint32_t i = 1; i < 6; ++i) {
        CHECK_EQ(records[i].index, uint64_t{i});
        // The limiter never begins a frame before its time on the schedule; a loaded host may begin it late.
        CHECK(records[i].start_ns >= records[0].start_ns + i * 1'000'000ull);
        CHECK_EQ(records[i].gpu_ns, 0u);
        CHECK_EQ(records[i].alpha, 0.5f);
        CHECK(records[i].present_ns >= records[i].start_ns);
    }

    CHECK_EQ(sl_window_set_pacing(window, SL_PACING_IMMEDIATE, sl_rate{0, 0}), SL_OK);
    REQUIRE_EQ(sl_window_get_info(window, &info), SL_OK);
    CHECK_EQ(info.pacing, SL_PACING_IMMEDIATE);
    CHECK_EQ(info.frame_limit.num, 0u);
    CHECK_EQ(sl_window_set_pacing(window, SL_PACING_LIMITER, sl_rate{0, 1}), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

// Callback mode paced by a window: what each image was given, in loop order.
struct LoopTrace {
    sl_window window = {0};
    uint32_t pumps = 0;
    uint32_t ticks = 0;
    uint32_t images = 0;
    double alpha[64] = {};
    uint64_t time[64] = {};
    uint32_t pumps_before[64] = {};
};

void loop_pump(void* user, uint64_t) { ++static_cast<LoopTrace*>(user)->pumps; }

void loop_tick(void* user, const sl_tick_info* info) {
    ++static_cast<LoopTrace*>(user)->ticks;
    if (info->index >= 6)
        sl_runtime_quit();
}

void loop_present(void* user, double alpha, uint64_t present_ns) {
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
    desc.pacing = SL_PACING_LIMITER;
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
    sl_frame_record records[SL_WINDOW_FRAME_RECORDS];
    const uint32_t count = sl_window_frame_records(window, records, SL_WINDOW_FRAME_RECORDS);
    REQUIRE_EQ(count, t.images);
    for (uint32_t i = 0; i < count && i < 64; ++i) {
        // Each image is drawn for the time the window begins it, after a pump, and presented with its alpha.
        CHECK_EQ(t.time[i], records[i].start_ns);
        CHECK_EQ(records[i].alpha, static_cast<float>(t.alpha[i]));
        CHECK(t.alpha[i] >= 0.0);
        CHECK(t.alpha[i] <= 1.0);
        CHECK(t.pumps_before[i] > (i == 0 ? 0u : t.pumps_before[i - 1]));
        if (i > 0)
            CHECK(records[i].start_ns >= records[0].start_ns + i * 2'500'000ull);
    }

    sl_window_destroy(window);
    CHECK_EQ(sl_runtime_run(&loop), SL_ERROR_INVALID_ARGUMENT);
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
    CHECK_EQ(gc_buttons(), uint16_t{SL_GC_BUTTON_A});
    push_key(SDL_SCANCODE_SPACE, false);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), 0u);

    // Input restarted: the keyboard joins it again.
    sl_input_shutdown();
    REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
    CHECK_EQ(sl_window_pump(), SL_OK);
    push_key(SDL_SCANCODE_RETURN, true);
    CHECK_EQ(sl_window_pump(), SL_OK);
    CHECK_EQ(gc_buttons(), uint16_t{SL_GC_BUTTON_START});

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
    CHECK_EQ(gc_buttons(), uint16_t{SL_GC_BUTTON_A});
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
