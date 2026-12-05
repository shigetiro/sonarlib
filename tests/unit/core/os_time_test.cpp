// SPDX-License-Identifier: GPL-3.0-or-later
// The time base's conversions, the calendar, system settings and reset state.
#include "os/cpu.hpp"
#include "os/time_source.hpp"
#include "fs_test_util.hpp"
#include "os_test_util.hpp"
#include "runtime/settings.hpp"

#include <sonar/dev/input_script.h>
#include <sonar/fs.h>
#include <sonar/input.h>
#include <sonar/rate.h>
#include <sonar/runtime.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#endif

using namespace os_test;

extern "C" int sl_test_os_c(void);

TEST_CASE("os.h compiles and works as C") { CHECK_EQ(sl_test_os_c(), 0); }

TEST_CASE("time base conversions are exact at the GameCube and Wii rates") {
    CHECK_EQ(sl_os_time_base_hz(), SL_OS_TIME_BASE_GAMECUBE); // before start
    for (uint32_t hz : {SL_OS_TIME_BASE_GAMECUBE, SL_OS_TIME_BASE_WII}) {
        sl_os_desc desc{};
        desc.time_base_hz = hz;
        desc.deterministic = 1;
        Os os(&desc);
        REQUIRE(os.started);
        CHECK_EQ(sl_os_time_base_hz(), hz);
        CHECK_EQ(sl_os_ns_to_ticks(1'000'000'000), uint64_t{hz});
        CHECK_EQ(sl_os_ticks_to_ns(hz), uint64_t{1'000'000'000});
        CHECK_EQ(sl_os_ticks_to_ns(0), uint64_t{0});
        // One tick is a fraction of a nanosecond over a whole number: rounded down one way, up the other.
        const uint64_t one = sl_os_ticks_to_ns(1);
        CHECK_EQ(sl_os_ns_to_ticks(one), uint64_t{1});
        CHECK_EQ(sl_os_ns_to_ticks(one - 1), uint64_t{0});
        // A day of ticks, thirty years, and values near the most nanoseconds 64 bits hold (about 584 years), with
        // no overflow in between.
        const uint64_t top = UINT64_MAX / SL_NS_PER_SECOND * hz - 5000;
        uint64_t mismatches = 0;
        for (uint64_t t : {uint64_t{1}, uint64_t{7}, uint64_t{hz} - 1, uint64_t{hz} * 86400 + 12345,
                           uint64_t{hz} * 86400 * 366 * 30 + 999, uint64_t{1} << 58, top})
            for (uint64_t k = 0; k < 2000; ++k)
                mismatches += sl_os_ns_to_ticks(sl_os_ticks_to_ns(t + k)) == t + k ? 0 : 1;
        CHECK_EQ(mismatches, uint64_t{0});
        CHECK(sl_os_ticks_to_ns(top) < UINT64_MAX);
        // floor(ns * hz / 1e9) for every ns in a window around a second boundary.
        for (uint64_t ns = 999'999'000; ns < 1'000'001'000; ++ns)
            mismatches +=
                sl_os_ns_to_ticks(ns) == (ns / 1'000'000'000) * hz + (ns % 1'000'000'000) * hz / 1'000'000'000 ? 0 : 1;
        CHECK_EQ(mismatches, uint64_t{0});
        CHECK_EQ(sl_os_ticks_to_ns(UINT64_MAX), UINT64_MAX);
        CHECK_EQ(sl_os_ns_to_ticks(UINT64_MAX),
                 UINT64_MAX / 1'000'000'000 * hz + (UINT64_MAX % 1'000'000'000) * hz / 1'000'000'000);
    }
}

TEST_CASE("the time base starts at the given local date and counts virtual time") {
    sonar::ManualTime time(5'000'000'000);
    const sonar::TimeSource source = time.source();
    sl_os_calendar start{};
    start.year = 2004;
    start.month = 6;
    start.day = 15;
    start.hour = 12;
    start.minute = 34;
    start.second = 56;
    start.millisecond = 789;
    start.microsecond = 12;
    sl_os_desc desc{};
    desc.deterministic = 1;
    desc.time_fn = source.now_ns;
    desc.time_user = source.user;
    desc.start_calendar = &start;
    Os os(&desc);
    uint64_t expected = 0;
    CHECK_EQ(sl_os_calendar_to_ticks(&start, &expected), SL_OK);
    CHECK_EQ(sl_os_get_ticks(), expected);
    sl_os_calendar now{};
    sl_os_ticks_to_calendar(sl_os_get_ticks(), &now);
    CHECK_EQ(now.year, 2004);
    CHECK_EQ(now.month, 6);
    CHECK_EQ(now.day, 15);
    CHECK_EQ(now.hour, 12);
    CHECK_EQ(now.minute, 34);
    CHECK_EQ(now.second, 56);
    CHECK_EQ(now.millisecond, 789);
    CHECK_EQ(now.microsecond, 12);
    CHECK_EQ(now.weekday, 2); // a Tuesday
    CHECK_EQ(now.year_day, 166);
    time.advance(1'000'000'000);
    CHECK_EQ(sl_os_get_ticks(), expected + SL_OS_TIME_BASE_GAMECUBE);
}

TEST_CASE("calendar conversion round-trips and rejects dates it cannot name") {
    struct Date {
        int32_t year, month, day, hour, minute, second, ms, us, weekday, year_day;
    };
    const Date dates[] = {
        {2000, 1, 1, 0, 0, 0, 0, 0, 6, 0},        {2000, 2, 29, 23, 59, 59, 999, 999, 2, 59},
        {2000, 12, 31, 12, 0, 0, 500, 0, 0, 365}, {2001, 9, 9, 1, 46, 40, 0, 1, 0, 251},
        {2038, 1, 19, 3, 14, 8, 0, 0, 2, 18},     {2100, 3, 1, 0, 0, 0, 0, 0, 1, 59},
        {2400, 2, 29, 6, 7, 8, 9, 10, 2, 59},
    };
    sl_os_desc desc{};
    desc.deterministic = 1;
    for (uint32_t hz : {SL_OS_TIME_BASE_GAMECUBE, SL_OS_TIME_BASE_WII}) {
        desc.time_base_hz = hz;
        Os os(&desc);
        for (const Date& d : dates) {
            const sl_os_calendar in{d.year, d.month, d.day, d.hour, d.minute, d.second, d.ms, d.us, 0, 0};
            uint64_t ticks = 0;
            CHECK_EQ(sl_os_calendar_to_ticks(&in, &ticks), SL_OK);
            sl_os_calendar out{};
            sl_os_ticks_to_calendar(ticks, &out);
            CHECK_EQ(out.year, d.year);
            CHECK_EQ(out.month, d.month);
            CHECK_EQ(out.day, d.day);
            CHECK_EQ(out.hour, d.hour);
            CHECK_EQ(out.minute, d.minute);
            CHECK_EQ(out.second, d.second);
            CHECK_EQ(out.millisecond, d.ms);
            CHECK_EQ(out.microsecond, d.us);
            CHECK_EQ(out.weekday, d.weekday);
            CHECK_EQ(out.year_day, d.year_day);
            // The tick before belongs to the previous microsecond.
            if (ticks) {
                sl_os_ticks_to_calendar(ticks - 1, &out);
                CHECK(out.microsecond != d.us || out.millisecond != d.ms || out.second != d.second);
            }
        }
        sl_os_calendar day{2000, 1, 2, 0, 0, 0, 0, 0, 0, 0};
        uint64_t ticks = 0;
        sl_os_calendar_to_ticks(&day, &ticks);
        CHECK_EQ(ticks, uint64_t{86400} * hz);
        const sl_os_calendar bad[] = {
            {1999, 12, 31, 23, 59, 59, 0, 0, 0, 0}, {2001, 2, 29, 0, 0, 0, 0, 0, 0, 0},
            {2000, 13, 1, 0, 0, 0, 0, 0, 0, 0},     {2000, 4, 31, 0, 0, 0, 0, 0, 0, 0},
            {2000, 1, 1, 24, 0, 0, 0, 0, 0, 0},     {2000, 1, 1, 0, 0, 60, 0, 0, 0, 0},
            {2000, 1, 1, 0, 0, 0, 1000, 0, 0, 0},   {2000, 1, 1, 0, 0, 0, 0, -1, 0, 0},
            {99999, 1, 1, 0, 0, 0, 0, 0, 0, 0},
        };
        for (const sl_os_calendar& b : bad)
            CHECK_EQ(sl_os_calendar_to_ticks(&b, &ticks), SL_ERROR_INVALID_ARGUMENT);
    }
}

TEST_CASE("system settings resolve defaults, validate, and outlive the CPU model") {
    sl_os_settings settings{};
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.language, SL_OS_LANGUAGE_ENGLISH);
    CHECK_EQ(settings.sound_mode, SL_OS_SOUND_STEREO);
    CHECK_EQ(settings.progressive_scan, SL_OS_TOGGLE_OFF);
    CHECK_EQ(settings.component_cable, SL_OS_TOGGLE_ON);
    CHECK_EQ(settings.pal60, SL_OS_TOGGLE_OFF);
    CHECK_EQ(settings.font_encoding, SL_OS_FONT_ANSI);
    CHECK_EQ(settings.clock_offset_ticks, int64_t{0});

    sl_os_settings changed{};
    changed.language = SL_OS_LANGUAGE_GERMAN;
    changed.sound_mode = SL_OS_SOUND_MONO;
    changed.progressive_scan = SL_OS_TOGGLE_ON;
    CHECK_EQ(sl_os_settings_set(&changed), SL_OK);
    {
        Os os;
        sl_os_settings_get(&settings);
        CHECK_EQ(settings.language, SL_OS_LANGUAGE_GERMAN);
    }
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.sound_mode, SL_OS_SOUND_MONO);
    CHECK_EQ(settings.progressive_scan, SL_OS_TOGGLE_ON);
    CHECK_EQ(settings.component_cable, SL_OS_TOGGLE_ON);

    sl_os_settings invalid{};
    const int out_of_range = 99; // as a C caller could pass
    std::memcpy(&invalid.language, &out_of_range, sizeof out_of_range);
    CHECK_EQ(sl_os_settings_set(&invalid), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_os_settings_set(nullptr), SL_ERROR_INVALID_ARGUMENT);
    const sl_os_settings defaults{};
    CHECK_EQ(sl_os_settings_set(&defaults), SL_OK);
}

TEST_CASE("bound system settings follow the settings file and store the game's changes") {
    sl_init_desc init{};
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    CHECK_EQ(sl_os_settings_bind(), SL_OK); // before the file: defaults until it loads
    const char* file = "sonar.system.language = \"french\"\n"
                       "sonar.system.component_cable = false\n"
                       "sonar.system.clock_offset = 405000\n";
    REQUIRE_EQ(sl_settings_load_text(file, std::strlen(file), nullptr), SL_OK);
    CHECK_EQ(sl_os_settings_bind(), SL_ERROR_ALREADY_INITIALIZED);

    sl_os_settings settings{};
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.language, SL_OS_LANGUAGE_FRENCH);
    CHECK_EQ(settings.sound_mode, SL_OS_SOUND_STEREO);
    CHECK_EQ(settings.component_cable, SL_OS_TOGGLE_OFF);
    CHECK_EQ(settings.clock_offset_ticks, int64_t{405000});

    // A player's change takes effect at the next tick boundary.
    const sl_setting language = sl_settings_find("sonar.system.language");
    REQUIRE(language.id != 0);
    CHECK_EQ(sl_settings_set_text(language, "japanese"), SL_OK);
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.language, SL_OS_LANGUAGE_FRENCH);
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.language, SL_OS_LANGUAGE_JAPANESE);

    // The game's changes take effect at once and reach the file; a zero field resets its setting.
    settings.sound_mode = SL_OS_SOUND_MONO;
    settings.language = SL_OS_LANGUAGE_DEFAULT;
    CHECK_EQ(sl_os_settings_set(&settings), SL_OK);
    {
        Os os;
        Attach attach;
        uint64_t at = 0;
        sl_os_calendar date{};
        date.year = 2001;
        date.month = 1;
        date.day = 1;
        REQUIRE_EQ(sl_os_calendar_to_ticks(&date, &at), SL_OK);
        CHECK_EQ(sl_os_set_ticks(at), SL_OK);
        sl_os_settings_get(&settings);
        CHECK_EQ(settings.sound_mode, SL_OS_SOUND_MONO);
        CHECK(settings.clock_offset_ticks != 405000);
    }
    char text[1024];
    REQUIRE_EQ(sl_settings_save_text(text, sizeof text, nullptr), SL_OK);
    CHECK(std::strstr(text, "sound_mode = \"mono\"") != nullptr);
    CHECK(std::strstr(text, "language") == nullptr);
    CHECK(std::strstr(text, "component_cable = false") != nullptr);
    CHECK(std::strstr(text, "clock_offset = 405000") == nullptr);
    // The stored offset takes effect as a setting at the next tick boundary; os already runs at it.
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK_EQ(sl_settings_get_int(sl_settings_find("sonar.system.clock_offset")), settings.clock_offset_ticks);

    sl_shutdown();
    // Unbound: the values stay, and the next session binds again.
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.sound_mode, SL_OS_SOUND_MONO);
    CHECK_EQ(sl_os_settings_bind(), SL_ERROR_NOT_INITIALIZED);
    const sl_os_settings defaults{};
    CHECK_EQ(sl_os_settings_set(&defaults), SL_OK);
}

TEST_CASE("a read-modify-write stores only the field it changes") {
    sl_init_desc init{};
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    REQUIRE_EQ(sl_settings_override("sonar.system.progressive_scan=true"), SL_OK);
    REQUIRE_EQ(sl_os_settings_bind(), SL_OK);
    const sl_setting progressive = sl_settings_find("sonar.system.progressive_scan");
    REQUIRE(sl_settings_is_overridden(progressive));
    sl_os_settings settings{};
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.progressive_scan, SL_OS_TOGGLE_ON);

    // A kit setting the sound mode for the game writes the override's value back as it is in effect.
    settings.sound_mode = SL_OS_SOUND_MONO;
    CHECK_EQ(sl_os_settings_set(&settings), SL_OK);
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK(sl_settings_is_overridden(progressive));
    char text[1024];
    REQUIRE_EQ(sl_settings_save_text(text, sizeof text, nullptr), SL_OK);
    CHECK(std::strstr(text, "sound_mode = \"mono\"") != nullptr);
    CHECK(std::strstr(text, "progressive_scan") == nullptr);
    CHECK(std::strstr(text, "language") == nullptr);
    CHECK(std::strstr(text, "clock_offset") == nullptr);

    // Changing the field itself stores it, in place of the override.
    settings.progressive_scan = SL_OS_TOGGLE_OFF;
    CHECK_EQ(sl_os_settings_set(&settings), SL_OK);
    CHECK(!sl_settings_is_overridden(progressive));
    REQUIRE_EQ(sl_settings_save_text(text, sizeof text, nullptr), SL_OK);
    CHECK(std::strstr(text, "progressive_scan = false") != nullptr);
    sl_shutdown();
    const sl_os_settings defaults{};
    CHECK_EQ(sl_os_settings_set(&defaults), SL_OK);
}

TEST_CASE("the clock offset applies at the boundary") {
    sl_init_desc init{};
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    REQUIRE_EQ(sl_os_settings_bind(), SL_OK);
    {
        sonar::ManualTime time(0);
        const sonar::TimeSource source = time.source();
        sl_os_desc desc{};
        desc.deterministic = 1;
        desc.time_fn = source.now_ns;
        desc.time_user = source.user;
        Os os(&desc);
        REQUIRE(os.started);
        Attach attach;
        const uint64_t at = sl_os_get_ticks();

        // A change from the main thread mid-tick: os's time moves at the next tick boundary, not before.
        const sl_setting offset = sl_settings_find("sonar.system.clock_offset");
        REQUIRE(offset.id != 0);
        REQUIRE_EQ(sl_settings_set_int(offset, 405000), SL_OK);
        CHECK_EQ(sl_os_get_ticks(), at);
        sl_os_settings settings{};
        sl_os_settings_get(&settings);
        CHECK_EQ(settings.clock_offset_ticks, int64_t{0});
        sonar::settings_apply(SL_SETTING_APPLY_TICK);
        CHECK_EQ(sl_os_get_ticks(), at + 405000);

        // The game's own change acts at once, and the boundary after it leaves it alone.
        REQUIRE_EQ(sl_os_set_ticks(at + 1000), SL_OK);
        CHECK_EQ(sl_os_get_ticks(), at + 1000);
        sonar::settings_apply(SL_SETTING_APPLY_TICK);
        CHECK_EQ(sl_os_get_ticks(), at + 1000);
        CHECK_EQ(sl_settings_get_int(offset), int64_t{1000});
    }
    sl_shutdown();
    const sl_os_settings defaults{};
    CHECK_EQ(sl_os_settings_set(&defaults), SL_OK);
}

TEST_CASE("the start calendar") {
    sl_os_calendar got{};
    CHECK(!sonar::os::start_calendar(got)); // os not started
    sl_os_calendar start{};
    start.year = 2001;
    start.month = 12;
    start.day = 14;
    start.hour = 12;
    start.minute = 30;
    start.second = 5;
    start.millisecond = 6;
    start.microsecond = 7;
    sl_os_desc desc{};
    desc.deterministic = 1;
    desc.start_calendar = &start;
    {
        Os os(&desc);
        REQUIRE(os.started);
        REQUIRE(sonar::os::start_calendar(got));
        CHECK_EQ(got.year, 2001);
        CHECK_EQ(got.month, 12);
        CHECK_EQ(got.day, 14);
        CHECK_EQ(got.hour, 12);
        CHECK_EQ(got.minute, 30);
        CHECK_EQ(got.second, 5);
        CHECK_EQ(got.millisecond, 6);
        CHECK_EQ(got.microsecond, 7);
        CHECK_EQ(got.weekday, 5); // a Friday
        CHECK_EQ(got.year_day, 347);
    }
    // A date before 2000 resolves to 2000-01-01, and the accessor gives what os started at.
    start.year = 1999;
    {
        Os os(&desc);
        REQUIRE(os.started);
        REQUIRE(sonar::os::start_calendar(got));
        CHECK_EQ(got.year, 2000);
        CHECK_EQ(got.month, 1);
        CHECK_EQ(got.day, 1);
        CHECK_EQ(got.hour, 0);
    }
    // The host's local time when none is given: a date os can name.
    desc.start_calendar = nullptr;
    {
        Os os(&desc);
        REQUIRE(os.started);
        REQUIRE(sonar::os::start_calendar(got));
        uint64_t ticks = 0;
        CHECK_EQ(sl_os_calendar_to_ticks(&got, &ticks), SL_OK);
    }
    CHECK(!sonar::os::start_calendar(got));
}

namespace {

struct Captured {
    unsigned char state[128];
    size_t size = 0;
    int calls = 0;
};

sl_result capture_reset(void* user, const void* state, size_t size) {
    auto* c = static_cast<Captured*>(user);
    ++c->calls;
    if (size > sizeof c->state)
        return SL_ERROR_OUT_OF_MEMORY;
    std::memcpy(c->state, state, size);
    c->size = size;
    return SL_ERROR_UNSUPPORTED; // a handler that returns did not reset
}

} // namespace

TEST_CASE("reset carries a code and a region to the next boot") {
    CHECK_EQ(sl_os_boot_reset(nullptr, nullptr, 0, nullptr), 0);
    Captured captured;
    sl_os_set_reset_handler(capture_reset, &captured);
    const char region[] = "kept across reset";
    sl_os_reset_desc desc{};
    desc.code = 0x80000001u;
    desc.region = region;
    desc.region_size = sizeof region;
    CHECK_EQ(sl_os_reset(&desc), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(captured.calls, 1);
    sl_os_set_reset_handler(nullptr, nullptr);

    CHECK_EQ(sl_os_reset_state_parse(captured.state, captured.size - 1), SL_ERROR_INVALID_ARGUMENT);
    unsigned char damaged[128];
    std::memcpy(damaged, captured.state, captured.size);
    damaged[0] ^= 0xFF;
    CHECK_EQ(sl_os_reset_state_parse(damaged, captured.size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_os_boot_reset(nullptr, nullptr, 0, nullptr), 0);

    CHECK_EQ(sl_os_reset_state_parse(captured.state, captured.size), SL_OK);
    uint32_t code = 0;
    char kept[64] = {};
    size_t kept_size = 0;
    CHECK_EQ(sl_os_boot_reset(&code, kept, sizeof kept, &kept_size), 1);
    CHECK_EQ(code, 0x80000001u);
    CHECK_EQ(kept_size, sizeof region);
    CHECK_EQ(static_cast<const char*>(kept), static_cast<const char*>(region));
    char small[4] = {};
    CHECK_EQ(sl_os_boot_reset(nullptr, small, sizeof small, &kept_size), 1);
    CHECK(std::memcmp(small, region, sizeof small) == 0);

    sl_os_reset_desc too_big{};
    too_big.region = region;
    too_big.region_size = SL_OS_RESET_REGION_MAX + 1;
    CHECK_EQ(sl_os_reset(&too_big), SL_ERROR_INVALID_ARGUMENT);
}

#if !defined(_WIN32)
namespace {

// A handler that stands for a re-launch: the program would boot again.
sl_result relaunch_reset(void*, const void*, size_t) { _Exit(3); }

// Who drives the run that resets.
enum class Driver { player, script, headless, paced };

// Resets in a child whose run the driver drives, and reports how the child ended: 3 for the handler's re-launch, 10
// when the run did not start. With `user_root`, the child logs its info lines to a file in its logs directory, saves
// its settings under it as they change, and resets with a change that would hold an hour first.
int reset_in_child(Driver driver, const char* user_root = nullptr) {
    std::fflush(nullptr);
    const std::string logs = user_root ? std::string(user_root) + "/logs" : std::string();
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        sl_init_desc init{};
        init.log_level = user_root ? SL_LOG_INFO : SL_LOG_WARN;
        init.log_dir = user_root ? logs.c_str() : nullptr;
        if (sl_init(&init) != SL_OK)
            _Exit(10);
        if (user_root) {
            sl_fs_desc fs{};
            fs.user_root = user_root;
            fs.io_threads = 1;
            sl_setting_desc desc{};
            desc.key = "sonar.audio.volume";
            desc.type = SL_SETTING_INT;
            desc.default_int = 100;
            desc.max_int = 100;
            sl_setting volume{};
            if (sl_fs_init(&fs) != SL_OK || sl_settings_register(&desc, &volume) != SL_OK ||
                sl_settings_autosave(nullptr, uint64_t{3600} * 1000000000u) != SL_OK ||
                sl_settings_set_int(volume, 30) != SL_OK)
                _Exit(10);
        }
        if (driver == Driver::script) {
            sl_input_desc input{};
            const char text[] = "0 0 add gamepad\n";
            const sl_input_script_desc script{text, sizeof text - 1, {}};
            if (sl_input_init(&input) != SL_OK || sl_input_script_load(&script, nullptr) != SL_OK)
                _Exit(10);
        }
        if (driver == Driver::headless || driver == Driver::paced) {
            sl_runtime_desc runtime{};
            runtime.deterministic = 1;
            runtime.paced = driver == Driver::paced;
            if (sl_runtime_start(&runtime) != SL_OK)
                _Exit(10);
        }
        sl_os_set_reset_handler(relaunch_reset, nullptr);
        sl_os_reset_desc desc{};
        desc.code = 0x80000000u;
        sl_os_reset(&desc);
        _Exit(11); // a reset never returns
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return status;
}

} // namespace

TEST_CASE("a run no player drives ends at its reset instead of booting again") {
    // Launched again, a scripted or headless run would play the same input from its first tick and reset again,
    // without end: it ends cleanly at the reset, before the handler runs.
    for (const Driver driver : {Driver::script, Driver::headless}) {
        const int ended = reset_in_child(driver);
        REQUIRE(WIFEXITED(ended));
        CHECK_EQ(WEXITSTATUS(ended), 0);
    }
    // A player's run, with no runtime yet or one paced by the host's clock, boots again through the handler.
    for (const Driver driver : {Driver::player, Driver::paced}) {
        const int relaunched = reset_in_child(driver);
        REQUIRE(WIFEXITED(relaunched));
        CHECK_EQ(WEXITSTATUS(relaunched), 3);
    }
}

TEST_CASE("a reset first writes a setting the player changed that still settles, and the log") {
    // The program ends or is launched again without sl_shutdown, so the autosave writes its change before either,
    // and the log file holds the reset's line.
    for (const Driver driver : {Driver::player, Driver::script}) {
        sonar::test::TempDir tmp("reset_settings");
        const std::string root = tmp.str();
        const int ended = reset_in_child(driver, root.c_str());
        REQUIRE(WIFEXITED(ended));
        CHECK_EQ(WEXITSTATUS(ended), driver == Driver::player ? 3 : 0);
        std::string settings;
        std::string log;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
            if (entry.path().filename() == "settings.toml")
                settings = sonar::test::read_host_file(entry.path().string());
            else if (entry.path().extension() == ".log")
                log += sonar::test::read_host_file(entry.path().string());
        }
        CHECK(settings.find("volume = 30\n") != std::string::npos);
        CHECK(log.find("reset with code 2147483648 and 0 bytes kept") != std::string::npos);
    }
}
#endif
