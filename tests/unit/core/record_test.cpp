// SPDX-License-Identifier: GPL-3.0-or-later
// Recording live input with the runtime, input, settings and os (input.h): a device script recorded and replayed
// to the same partitions and settings, two players seated by press replayed to the same ports, when a set step is seen,
// a stop at a boundary or at the runtime's stop, the runtime's check of a script, the record status, the replay's
// settings layer and a replayed game's system settings, the recording's start checked against the packages mounted and
// the program, and the saves it started from.
#include "fs/file_system.hpp"

#include <sonar/fs.h>
#include <sonar/save.h>
#include <sonar/input.h>
#include <sonar/dev/input_script.h>
#include <sonar/os.h>
#include <sonar/runtime.h>
#include <sonar/settings.h>

#include <sonar/log.h>

#include "sl_test.hpp"

#include <cstring>
#include <string>
#include <vector>

namespace {

// CHECK with what the case was doing, for checks in loops.
#define CHECK_AT(expr, context)                                                                                        \
    ((expr) ? (void)0 : ::sonar::test::fail(__FILE__, __LINE__, (std::string(#expr) + ": " + (context)).c_str()))

constexpr sl_rate video = {60000, 1001};

struct Sink {
    std::vector<uint8_t> bytes;
    bool fail = false;
    static int write(void* user, const void* data, size_t size) {
        auto* self = static_cast<Sink*>(user);
        if (self->fail)
            return 0;
        const auto* p = static_cast<const uint8_t*>(data);
        self->bytes.insert(self->bytes.end(), p, p + size);
        return 1;
    }
    sl_input_record_desc desc() {
        return {.write = &Sink::write, .user = this, .port_data = nullptr, .port_data_size = 0, .saves = {}};
    }
};

// The library with input and one TICK setting of the test's, port.test.speed, from 1.
struct Session {
    // Shuts down even when the constructor's checks fail, so the next case starts clean.
    struct Down {
        ~Down() {
            sl_runtime_stop();
            sl_shutdown();
        }
    } down;
    sl_setting speed{};

    explicit Session(const char* app = "record-test") {
        sl_init_desc init{};
        init.app_name = app;
        init.log_level = SL_LOG_WARN; // the other program's warning
        REQUIRE_EQ(sl_init(&init), SL_OK);
        REQUIRE_EQ(sl_input_init(nullptr), SL_OK);
        sl_setting_desc desc{};
        desc.key = "port.test.speed";
        desc.type = SL_SETTING_INT;
        desc.apply = SL_SETTING_APPLY_TICK;
        desc.default_int = 1;
        REQUIRE_EQ(sl_settings_register(&desc, &speed), SL_OK);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    int64_t get() const { return sl_settings_get_int(speed); }
};

sl_result load_script(const char* text) {
    const sl_input_script_desc desc{text, std::strlen(text), {}};
    return sl_input_script_load(&desc, nullptr);
}

sl_result start_runtime(uint32_t retraces_a_tick) {
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    rd.tick_rate = sl_rate_divide(video, retraces_a_tick);
    return sl_runtime_start(&rd);
}

uint64_t wait_tick() {
    sl_tick_info info{};
    REQUIRE_EQ(sl_tick_wait(&info), SL_OK);
    return info.index;
}

// Port 0's views, port 1's in ticks2 and retraces2 when `second`, and port.test.speed, by tick and by retrace from
// 0; the run takes tick 0's and retrace 0's itself.
struct Views {
    const Session* session = nullptr;
    bool second = false;
    std::vector<sl_input_state> ticks, retraces, ticks2, retraces2;
    std::vector<int64_t> tick_speed, retrace_speed;

    static sl_input_state read(uint32_t port, sl_input_view view) {
        sl_input_state s{};
        CHECK_EQ(sl_input_read(port, view, &s), SL_OK);
        return s;
    }
    void take_tick() {
        ticks.push_back(read(0, SL_INPUT_VIEW_TICK));
        if (second)
            ticks2.push_back(read(1, SL_INPUT_VIEW_TICK));
        tick_speed.push_back(session->get());
    }
    void take_retrace() {
        retraces.push_back(read(0, SL_INPUT_VIEW_RETRACE));
        if (second)
            retraces2.push_back(read(1, SL_INPUT_VIEW_RETRACE));
        retrace_speed.push_back(session->get());
    }
    static void on_retrace(void* user, uint64_t retrace) {
        auto* views = static_cast<Views*>(user);
        CHECK_EQ(retrace, uint64_t{views->retraces.size()});
        views->take_retrace();
    }
    // Takes tick 0's and retrace 0's views, which began inside sl_runtime_start, and every later retrace's.
    void begin(const Session& s) {
        session = &s;
        take_tick();
        take_retrace();
        REQUIRE_EQ(sl_retrace_add_callback(&Views::on_retrace, this), SL_OK);
    }
    void run_to(uint64_t tick) {
        while (ticks.size() <= tick) {
            CHECK_EQ(wait_tick(), uint64_t{ticks.size()});
            take_tick();
        }
    }
};

bool same(const sl_input_state& a, const sl_input_state& b) {
    if (a.connected != b.connected || a.profile != b.profile || a.axis_count != b.axis_count ||
        a.buttons != b.buttons || a.pressed != b.pressed || a.released != b.released)
        return false;
    for (uint32_t i = 0; i < a.axis_count && i < SL_INPUT_MAX_AXES; ++i)
        if (a.axes[i] != b.axes[i])
            return false;
    return true;
}

constexpr char play_script[] = "0 0 add gamepad\n"
                               "3 0 press south\n"
                               "5 set port.test.speed=7\n"
                               "6 0 axis left-x 20000\n"
                               "9 0 release south\n"
                               "11 0 axis left-x -20000\n"
                               "14 0 press start\n"
                               "15 set port.test.speed=9\n"
                               "17 0 release start\n";

} // namespace

TEST_CASE("a scripted recording replays to the same partitions and settings") {
    constexpr uint64_t last = 12;
    Sink sink;
    Views live;
    {
        Session session;
        REQUIRE_EQ(load_script(play_script), SL_OK);
        REQUIRE_EQ(start_runtime(2), SL_OK);
        live.begin(session);
        const sl_input_record_desc record = sink.desc();
        REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
        live.run_to(last);
        REQUIRE_EQ(sl_input_record_stop(), SL_OK); // at the next boundary
        CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_ENDING);
        CHECK_EQ(wait_tick(), last + 1);
        CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
    }
    // The script did what it says, at two retraces a tick: A down in tick 2 (retrace 3) and up in tick 5 (retrace
    // 9); the speed 7 from tick 3 (retrace 5) and 9 from tick 8 (retrace 15).
    REQUIRE(live.ticks.size() > last);
    CHECK(live.ticks[1].connected);
    CHECK_EQ(live.ticks[2].pressed, uint64_t{1} << SL_INPUT_GC_BIT_A);
    CHECK_EQ(live.ticks[5].released, uint64_t{1} << SL_INPUT_GC_BIT_A);
    CHECK_EQ(live.tick_speed[2], int64_t{1});
    CHECK_EQ(live.tick_speed[3], int64_t{7});
    CHECK_EQ(live.tick_speed[7], int64_t{7});
    CHECK_EQ(live.tick_speed[8], int64_t{9});

    Views replayed;
    {
        Session session;
        REQUIRE_EQ(start_runtime(2), SL_OK);
        replayed.begin(session);
        REQUIRE_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_OK);
        replayed.run_to(last);
        CHECK_EQ(sl_input_replay_is_active(), 1);
    }
    for (uint64_t t = 1; t <= last; ++t) {
        CHECK_AT(same(replayed.ticks[t], live.ticks[t]), "tick " + std::to_string(t));
        CHECK_AT(replayed.tick_speed[t] == live.tick_speed[t], "tick " + std::to_string(t));
    }
    REQUIRE(replayed.retraces.size() > 2 * last);
    for (uint64_t r = 1; r <= 2 * last; ++r) {
        CHECK_AT(same(replayed.retraces[r], live.retraces[r]), "retrace " + std::to_string(r));
        CHECK_AT(replayed.retrace_speed[r] == live.retrace_speed[r], "retrace " + std::to_string(r));
    }
}

// Two pads seated by press: the second presses Start first and is player 1; the first's A then takes nothing, and
// its Start makes it player 2.
constexpr char seats_script[] = "seats press\n"
                                "0 0 add gamepad\n"
                                "0 1 add gamepad\n"
                                "3 1 press start\n"
                                "4 0 press south\n"
                                "5 1 release start\n"
                                "7 0 press start\n"
                                "9 0 release start\n"
                                "11 1 press east\n"
                                "13 0 release south\n"
                                "15 1 release east\n";

TEST_CASE("two players seated by press replay to the same ports with the seating plug") {
    constexpr uint64_t last = 10;
    Sink sink;
    Views live;
    live.second = true;
    {
        Session session;
        REQUIRE_EQ(load_script(seats_script), SL_OK);
        REQUIRE_EQ(start_runtime(2), SL_OK);
        live.begin(session);
        const sl_input_record_desc record = sink.desc();
        REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
        live.run_to(last);
        REQUIRE_EQ(sl_input_record_stop(), SL_OK);
        CHECK_EQ(wait_tick(), last + 1);
        CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
    }
    // Nothing is connected until a press; the second pad's Start in tick 1 (retrace 3) makes it player 1, and the
    // first pad's in tick 3 (retrace 7) player 2, holding the A it pressed before it had a port.
    REQUIRE(live.retraces.size() > 2 * last);
    CHECK(!live.retraces[2].connected);
    CHECK(!live.retraces2[2].connected);
    CHECK(live.retraces[3].connected);
    CHECK_EQ(live.retraces[3].pressed, uint64_t{1} << SL_INPUT_GC_BIT_START);
    CHECK(!live.retraces2[6].connected);
    CHECK(live.retraces2[7].connected);
    CHECK_EQ(live.retraces2[7].buttons, (uint64_t{1} << SL_INPUT_GC_BIT_A) | (uint64_t{1} << SL_INPUT_GC_BIT_START));
    CHECK_EQ(live.retraces[11].pressed, uint64_t{1} << SL_INPUT_GC_BIT_X);
    CHECK_EQ(live.retraces2[13].released, uint64_t{1} << SL_INPUT_GC_BIT_A);

    // The replay's input is plugged by default and has no devices: the recording's ports alone say who is who.
    Views replayed;
    replayed.second = true;
    {
        Session session;
        CHECK_EQ(sl_input_get_seating(), SL_INPUT_SEATING_PLUG);
        REQUIRE_EQ(start_runtime(2), SL_OK);
        replayed.begin(session);
        REQUIRE_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_OK);
        replayed.run_to(last);
    }
    REQUIRE(replayed.retraces.size() > 2 * last);
    for (uint64_t t = 1; t <= last; ++t) {
        CHECK_AT(same(replayed.ticks[t], live.ticks[t]), "port 0 tick " + std::to_string(t));
        CHECK_AT(same(replayed.ticks2[t], live.ticks2[t]), "port 1 tick " + std::to_string(t));
    }
    for (uint64_t r = 1; r <= 2 * last; ++r) {
        CHECK_AT(same(replayed.retraces[r], live.retraces[r]), "port 0 retrace " + std::to_string(r));
        CHECK_AT(same(replayed.retraces2[r], live.retraces2[r]), "port 1 retrace " + std::to_string(r));
    }
}

TEST_CASE("a set step is seen after its tick's retrace callbacks") {
    for (const uint32_t per_tick : {1u, 2u}) {
        // Retrace 6 is tick 6's at one retrace a tick and tick 3's at two. The step is made at that tick's boundary,
        // after the tick's retrace callbacks and before the game's code for the tick.
        const uint64_t tick = per_tick == 1 ? 6 : 3;
        Session session;
        REQUIRE_EQ(load_script("6 set port.test.speed=7\n"), SL_OK);
        REQUIRE_EQ(start_runtime(per_tick), SL_OK);
        Views views;
        views.begin(session);
        views.run_to(tick + 2);
        const std::string at = std::to_string(per_tick) + " retraces a tick";
        for (uint64_t t = 0; t < views.ticks.size(); ++t)
            CHECK_AT(views.tick_speed[t] == (t < tick ? 1 : 7), at + ", tick " + std::to_string(t));
        // Tick n's retraces are those after tick n-1's, up to retrace n * per_tick: up to the step's tick, they read
        // the old value.
        for (uint64_t r = 0; r < views.retraces.size(); ++r)
            CHECK_AT(views.retrace_speed[r] == (r <= tick * per_tick ? 1 : 7), at + ", retrace " + std::to_string(r));
    }
}

namespace {

struct StopAt {
    uint64_t retrace;
    sl_result result = SL_ERROR_NOT_FOUND;
    static void on_retrace(void* user, uint64_t retrace) {
        auto* stop = static_cast<StopAt*>(user);
        if (retrace == stop->retrace)
            stop->result = sl_input_record_stop();
    }
};

} // namespace

TEST_CASE("a stop in a retrace callback keeps that boundary's settings") {
    Session session;
    REQUIRE_EQ(load_script("0 0 add gamepad\n5 set port.test.speed=7\n"), SL_OK);
    REQUIRE_EQ(start_runtime(1), SL_OK);
    Sink sink;
    const sl_input_record_desc record = sink.desc();
    REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
    StopAt stop{5};
    REQUIRE_EQ(sl_retrace_add_callback(&StopAt::on_retrace, &stop), SL_OK);
    // Retrace 5's callback runs in tick 5, before boundary 5: the set step, its SETTINGS record, then END.
    while (wait_tick() < 5) {}
    CHECK_EQ(stop.result, SL_OK);
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
    CHECK_EQ(session.get(), int64_t{7});
    const uint8_t tail[] = {0x03, 1,   15,  'p', 'o', 'r', 't', '.', 't', 'e', 's',
                            't',  '.', 's', 'p', 'e', 'e', 'd', 1,   '7', 0x00};
    REQUIRE(sink.bytes.size() > sizeof tail);
    CHECK(std::memcmp(sink.bytes.data() + sink.bytes.size() - sizeof tail, tail, sizeof tail) == 0);
}

TEST_CASE("a stop the runtime's stop overtakes ends the recording") {
    Session session;
    REQUIRE_EQ(start_runtime(1), SL_OK);
    Sink sink;
    const sl_input_record_desc record = sink.desc();
    REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
    CHECK_EQ(wait_tick(), uint64_t{1});
    REQUIRE_EQ(sl_input_record_stop(), SL_OK);
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_ENDING);
    sl_runtime_stop(); // no boundary comes: the recording ends with the runtime, after tick 1's markers
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
    const uint8_t tail[] = {0x01, 0, 0x02, 0, 0x00};
    REQUIRE(sink.bytes.size() > sizeof tail);
    CHECK(std::memcmp(sink.bytes.data() + sink.bytes.size() - sizeof tail, tail, sizeof tail) == 0);
    CHECK_EQ(sl_input_record_stop(), SL_ERROR_NOT_FOUND);
}

TEST_CASE("the runtime refuses a script") {
    Session session;
    REQUIRE_EQ(load_script("0 0 add gamepad\n"), SL_OK);
    sl_runtime_desc rd{};
    rd.tick_rate = video;
    CHECK_EQ(sl_runtime_start(&rd), SL_ERROR_INVALID_ARGUMENT); // real time
    rd.deterministic = 1;
    rd.video_rate = {50, 1};
    CHECK_EQ(sl_runtime_start(&rd), SL_ERROR_INVALID_ARGUMENT); // another video rate
    CHECK(!sl_runtime_is_running());
    rd.video_rate = video;
    CHECK_EQ(sl_runtime_start(&rd), SL_OK);
}

TEST_CASE("sl_input_record_get_state") {
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_NONE); // input stopped
    Session session;
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_NONE);
    REQUIRE_EQ(start_runtime(1), SL_OK);
    Sink sink;
    const sl_input_record_desc record = sink.desc();
    REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_RECORDING);
    CHECK_EQ(wait_tick(), uint64_t{1});
    REQUIRE_EQ(sl_input_record_stop(), SL_OK);
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_ENDING);
    CHECK_EQ(wait_tick(), uint64_t{2});
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
    sl_runtime_stop();

    // A failed write, with the runtime stopped: the stop ends it at once and says so.
    Sink failing;
    failing.fail = true;
    const sl_input_record_desc broken = failing.desc();
    REQUIRE_EQ(sl_input_record_start(&broken), SL_OK);
    CHECK_EQ(sl_input_record_stop(), SL_ERROR_IO);
    CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_FAILED);
}

TEST_CASE("a replay holds settings and lets them go") {
    Sink sink;
    {
        Session session;
        REQUIRE_EQ(sl_settings_set_int(session.speed, 4), SL_OK);
        REQUIRE_EQ(start_runtime(1), SL_OK);
        CHECK_EQ(wait_tick(), uint64_t{1});
        REQUIRE_EQ(session.get(), int64_t{4});
        const sl_input_record_desc record = sink.desc();
        REQUIRE_EQ(sl_input_record_start(&record), SL_OK); // SETS holds port.test.speed=4
        for (uint64_t t = 2; t <= 5; ++t)
            CHECK_EQ(wait_tick(), t);
        REQUIRE_EQ(sl_input_record_stop(), SL_OK);
        CHECK_EQ(wait_tick(), uint64_t{6});
        REQUIRE_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
    }

    Session session;
    REQUIRE_EQ(start_runtime(1), SL_OK);
    REQUIRE_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_OK);
    CHECK_EQ(wait_tick(), uint64_t{1});
    CHECK_EQ(session.get(), int64_t{4}); // the recording's, over the default
    REQUIRE_EQ(sl_settings_set_int(session.speed, 5), SL_OK);
    uint64_t tick = 1;
    while (sl_input_replay_is_active()) {
        CHECK_AT(session.get() == 4, "tick " + std::to_string(tick)); // the player's 5 waits
        tick = wait_tick();
        REQUIRE(tick < 20);
    }
    // The replay ended as this tick began, and the boundary after dropped the layer: the player's value applies.
    CHECK_EQ(session.get(), int64_t{5});
}

// The game's read-modify-write of the system settings, as a kit makes it: every field goes back.
void game_turns_on_progressive_scan() {
    sl_os_settings os{};
    sl_os_settings_get(&os);
    os.progressive_scan = SL_OS_TOGGLE_ON;
    os.clock_offset_ticks = 1000;
    REQUIRE_EQ(sl_os_settings_set(&os), SL_OK);
}

bool progressive_scan() { return sl_settings_get_bool(sl_settings_find("sonar.system.progressive_scan")); }
int64_t clock_offset() { return sl_settings_get_int(sl_settings_find("sonar.system.clock_offset")); }

TEST_CASE("a replayed game's system settings change os and store nothing") {
    Sink sink;
    {
        Session session;
        REQUIRE_EQ(sl_os_settings_bind(), SL_OK);
        REQUIRE_EQ(start_runtime(1), SL_OK);
        CHECK_EQ(wait_tick(), uint64_t{1});
        const sl_input_record_desc record = sink.desc();
        REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
        CHECK_EQ(wait_tick(), uint64_t{2});
        game_turns_on_progressive_scan(); // stored, so the recording holds it
        CHECK(progressive_scan() == false);
        CHECK_EQ(wait_tick(), uint64_t{3});
        CHECK(progressive_scan());
        CHECK_EQ(clock_offset(), int64_t{1000});
        REQUIRE_EQ(sl_input_record_stop(), SL_OK);
        CHECK_EQ(wait_tick(), uint64_t{4});
        REQUIRE_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
    }

    Session session;
    REQUIRE_EQ(sl_os_settings_bind(), SL_OK);
    REQUIRE_EQ(start_runtime(1), SL_OK);
    REQUIRE_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_OK);
    CHECK_EQ(wait_tick(), uint64_t{1});
    game_turns_on_progressive_scan();
    sl_os_settings os{};
    sl_os_settings_get(&os);
    CHECK_EQ(os.progressive_scan, SL_OS_TOGGLE_ON); // at once, as in the recorded run
    CHECK_EQ(wait_tick(), uint64_t{2});
    CHECK(progressive_scan()); // from the recording
    CHECK_EQ(clock_offset(), int64_t{1000});
    uint64_t tick = 2;
    while (sl_input_replay_is_active()) {
        tick = wait_tick();
        REQUIRE(tick < 20);
    }
    // The player's values return, unchanged by the game's read-modify-write, and os follows them.
    CHECK(progressive_scan() == false);
    CHECK_EQ(clock_offset(), int64_t{0});
    sl_os_settings_get(&os);
    CHECK_EQ(os.progressive_scan, SL_OS_TOGGLE_OFF);
    CHECK_EQ(os.clock_offset_ticks, int64_t{0});
}

namespace {

// A mounted package as recordings see it: only its identity.
class FakePackage final : public sonar::fs::MountBackend {
  public:
    explicit FakePackage(uint64_t hash) : hash_(hash) {}
    sl_result open(const char*, uint32_t, sonar::fs::BackendFile**) override { return SL_ERROR_NOT_FOUND; }
    sl_result stat(const char*, sl_file_info*) override { return SL_ERROR_NOT_FOUND; }
    sl_result list(const char*, sonar::fs::BackendListFn, void*) override { return SL_ERROR_NOT_FOUND; }
    sl_result remove(const char*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result create_directory(const char*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result write_atomic(const char*, const void*, size_t) override { return SL_ERROR_UNSUPPORTED; }
    sl_result host_path(const char*, sonar::fs::PathBuf&) override { return SL_ERROR_UNSUPPORTED; }
    bool package_info(sonar::fs::PackageInfo& out) const override {
        out = {"test-importer", 3, hash_};
        return true;
    }
    void destroy() override { delete this; }

  private:
    uint64_t hash_;
};

void start_fs() {
    sl_fs_desc fs{};
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
}

sl_mount mount_package(uint64_t hash) {
    sl_mount mount{};
    REQUIRE_EQ(sonar::fs::global_file_system().mount_backend("game", new FakePackage(hash), 0, &mount), SL_OK);
    return mount;
}

struct Warnings {
    std::vector<std::string> lines;
    static void sink(void* user, const sl_log_record* record) {
        if (record->level == SL_LOG_WARN)
            static_cast<Warnings*>(user)->lines.push_back(record->message);
    }
    bool any(const char* text) const {
        for (const std::string& line : lines)
            if (line.find(text) != std::string::npos)
                return true;
        return false;
    }
};

} // namespace

TEST_CASE("a package mismatch is refused") {
    Sink sink;
    {
        Session session("one");
        start_fs();
        mount_package(0x1111);
        const sl_input_record_desc record = sink.desc();
        REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
        REQUIRE_EQ(sl_input_record_stop(), SL_OK);
    }
    {
        Session session("one");
        start_fs();
        const sl_mount other = mount_package(0x2222);
        CHECK_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_ERROR_VERSION_MISMATCH);
        CHECK_EQ(sl_input_replay_is_active(), 0);
        REQUIRE_EQ(sonar::fs::global_file_system().unmount(other), SL_OK);
        CHECK_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_ERROR_VERSION_MISMATCH); // none
        mount_package(0x1111);
        Warnings warnings;
        sl_log_sink logged{};
        REQUIRE_EQ(sl_log_add_sink(&Warnings::sink, &warnings, &logged), SL_OK);
        CHECK_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_OK);
        sl_log_remove_sink(logged);
        CHECK(!warnings.any("recorded by"));
        sl_input_replay_stop();
    }
    {
        // Another program: a warning, and the replay plays.
        Session session("two");
        start_fs();
        mount_package(0x1111);
        Warnings warnings;
        sl_log_sink logged{};
        REQUIRE_EQ(sl_log_add_sink(&Warnings::sink, &warnings, &logged), SL_OK);
        CHECK_EQ(sl_input_replay_start(sink.bytes.data(), sink.bytes.size()), SL_OK);
        sl_log_remove_sink(logged);
        CHECK(warnings.any("recorded by one"));
        sl_input_replay_stop();
    }
}

namespace {

void write_save(sl_save_store store, const char* name, const char* data) {
    const sl_save_section section{"game", 1, data, std::strlen(data)};
    sl_save_write_desc desc{};
    desc.name = name;
    desc.sections = &section;
    desc.section_count = 1;
    REQUIRE_EQ(sl_save_write(store, &desc), SL_OK);
}

std::vector<uint8_t> exported(sl_save_store store, const char* name) {
    size_t size = 0;
    REQUIRE_EQ(sl_save_export(store, name, nullptr, 0, &size), SL_OK);
    std::vector<uint8_t> bytes(size);
    REQUIRE_EQ(sl_save_export(store, name, bytes.data(), bytes.size(), &size), SL_OK);
    return bytes;
}

sl_save_store memory_store() {
    sl_save_store_desc desc{};
    desc.flags = SL_SAVE_STORE_MEMORY;
    sl_save_store store{};
    REQUIRE_EQ(sl_save_store_open(&desc, &store), SL_OK);
    return store;
}

} // namespace

TEST_CASE("a recording carries the saves it started from") {
    Sink sink;
    std::vector<uint8_t> at_start;
    {
        Session session;
        const sl_save_store store = memory_store();
        write_save(store, "town", "before");
        at_start = exported(store, "town");
        REQUIRE_EQ(start_runtime(1), SL_OK);
        sl_input_record_desc record = sink.desc();
        record.saves = store;
        REQUIRE_EQ(sl_input_record_start(&record), SL_OK);
        // The game saves while it records: neither the new save nor the town's new copy is in the recording.
        CHECK_EQ(wait_tick(), uint64_t{1});
        write_save(store, "town", "after");
        write_save(store, "letter", "new");
        CHECK_EQ(wait_tick(), uint64_t{2});
        REQUIRE_EQ(sl_input_record_stop(), SL_OK);
        CHECK_EQ(wait_tick(), uint64_t{3});
        CHECK_EQ(sl_input_record_get_state(), SL_INPUT_RECORD_DONE);
        CHECK(exported(store, "town") != at_start);
        sl_save_store_close(store);
    }
    Session session;
    sl_input_replay_info info{};
    REQUIRE_EQ(sl_input_replay_read_info(sink.bytes.data(), sink.bytes.size(), &info), SL_OK);
    CHECK_EQ(info.has_saves, 1);
    CHECK_EQ(info.save_count, 1u);
    const sl_save_store seeded = memory_store();
    REQUIRE_EQ(sl_input_replay_import_saves(sink.bytes.data(), sink.bytes.size(), seeded), SL_OK);
    CHECK(exported(seeded, "town") == at_start);
    size_t size = 0;
    CHECK_EQ(sl_save_export(seeded, "letter", nullptr, 0, &size), SL_ERROR_NOT_FOUND);
    sl_save_store_close(seeded);
}
