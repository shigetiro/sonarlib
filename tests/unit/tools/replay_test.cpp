// SPDX-License-Identifier: GPL-3.0-or-later
// sl-replay (tools/replay/script.hpp): a script's recording byte for byte, its replay through an input module of the
// test's own at each partition, the order of events at one retrace, every refusal with its line, a recording shown,
// and the binary's exit statuses. Files are written below the build directory.
#include "input/input.hpp"
#include "script.hpp"

#include <sonar/hash.h>
#include <sonar/base/config.h>
#include <sonar/input.h>

#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <vector>

#if !defined(SL_PLATFORM_WINDOWS)
#include <sys/wait.h>
#endif

using namespace sonar;
using namespace sonar::input;

// CHECK with what the case was doing, for checks in loops and on strings the harness cannot print.
#define CHECK_AT(expr, context)                                                                                        \
    ((expr) ? (void)0 : ::sonar::test::fail(__FILE__, __LINE__, (std::string(#expr) + ": " + (context)).c_str()))

namespace {

using sonar::test::host_exists;
using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;

replay_script::Recording build_ok(const std::string& script) {
    replay_script::Recording r;
    replay_script::Refusal refusal;
    const bool ok = replay_script::build(script, r, refusal);
    CHECK_AT(ok, std::to_string(refusal.line) + ": " + refusal.reason);
    return r;
}

// The header of a recording whose ports are all disconnected GameCube controllers at rest, version 2, and its empty
// start block.
std::vector<uint8_t> rest_header(uint8_t ports) {
    std::vector<uint8_t> h = {'S', 'L', 'I', 'R', 2, 0, ports, 0};
    for (int view = 0; view < 2; ++view)
        for (uint8_t p = 0; p < ports; ++p)
            h.insert(h.end(), {0, 1, 6, 0, 0, 0, 0, 0, 0, 0}); // disconnected, GameCube, 6 axes, no buttons
    for (uint8_t p = 0; p < ports; ++p)
        h.insert(h.end(), {0, 0}); // no retrace edges pending
    h.push_back(0);                // lead
    h.push_back(0);                // no start chunks
    return h;
}

// A port's state and edges, as the script says each view sees it.
struct Expected {
    sl_input_state ports[2] = {};

    Expected() {
        for (sl_input_state& s : ports) {
            s.profile = SL_INPUT_PROFILE_GAMECUBE;
            s.axis_count = SL_INPUT_GC_AXIS_COUNT;
        }
    }
    void edges_published() {
        for (sl_input_state& s : ports)
            s.pressed = s.released = 0;
    }
};

// What a script line does at a retrace: a button down or up, an axis to a value, or a connection.
struct Change {
    uint64_t retrace;
    uint8_t port;
    uint8_t kind;
    uint8_t index;
    int32_t value;
};

void apply(Expected& v, const Change& c) {
    sl_input_state& s = v.ports[c.port];
    if (c.kind == event_button) {
        const uint64_t bit = uint64_t{1} << c.index;
        if (c.value) {
            s.buttons |= bit;
            s.pressed |= bit;
        } else {
            s.buttons &= ~bit;
            s.released |= bit;
        }
    } else if (c.kind == event_axis) {
        s.axes[c.index] = c.value;
    } else {
        s.released |= s.buttons;
        s.buttons = 0;
        for (int32_t& a : s.axes)
            a = 0;
        s.connected = c.index;
    }
}

bool same(const sl_input_state& a, const sl_input_state& b) {
    if (a.connected != b.connected || a.profile != b.profile || a.axis_count != b.axis_count ||
        a.buttons != b.buttons || a.pressed != b.pressed || a.released != b.released)
        return false;
    for (uint32_t i = 0; i < SL_INPUT_MAX_AXES; ++i)
        if (a.axes[i] != b.axes[i])
            return false;
    return true;
}

void check_view(const Input& in, sl_input_view view, const Expected& want, const std::string& at) {
    for (uint32_t p = 0; p < 2; ++p) {
        sl_input_state got{};
        REQUIRE_EQ(in.read(p, view, &got), SL_OK);
        CHECK_AT(same(got, want.ports[p]), at + ", port " + std::to_string(p));
    }
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

struct Run {
    int status = -1;
    std::string out;
    std::string err;
};

Run run_tool(const TempDir& tmp, const std::string& args) {
    const std::string out = tmp / "run.out";
    const std::string err = tmp / "run.err";
    const std::string command = quoted(SL_TEST_REPLAY_TOOL) + " " + args + " > " + quoted(out) + " 2> " + quoted(err);
    Run r;
    const int status = sonar::test::run_shell_command(command);
#if defined(SL_PLATFORM_WINDOWS)
    r.status = status;
#else
    r.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    r.out = sonar::test::strip_cr(read_host_file(out));
    r.err = sonar::test::strip_cr(read_host_file(err));
    return r;
}

} // namespace

TEST_CASE("a script's recording has the documented bytes") {
    {
        const replay_script::Recording r = build_ok("ticks 2\n"
                                                    "retraces-per-tick 2\n"
                                                    "ports 1\n"
                                                    "0 0 connect\n"
                                                    "1 0 press a 2\n");
        std::vector<uint8_t> want = rest_header(1);
        want.insert(want.end(), {
                                    0xC8, 1, // retrace 0: CONNECTION port 0 connected, GameCube
                                    0x01, 1, // TICK 1 after 1 event
                                    0x02, 1, // RETRACE 1
                                    0x48, 8, // retrace 1: BUTTON port 0 down, bit 8 (A)
                                    0x02, 1, // RETRACE 1
                                    0x01, 1, // retrace 2: TICK 1
                                    0x02, 0, // RETRACE 0
                                    0x40, 8, // retrace 3: BUTTON port 0 up, A
                                    0x02, 1, // RETRACE 1
                                    0x00,    // END
                                });
        CHECK(r.bytes == want);
        CHECK_EQ(r.ticks, 2u);
        CHECK_EQ(r.retraces, 4u);
        CHECK_EQ(r.events, 3u);
    }
    { // two ports and a move
        const replay_script::Recording r = build_ok("# a move on the second port\n"
                                                    "ticks 3\n"
                                                    "ports 2\n"
                                                    "\n"
                                                    "0 1 connect\n"
                                                    "1\t1  move stick-x=-101 trigger-r=255 1  # both axes\n");
        std::vector<uint8_t> want = rest_header(2);
        want.insert(want.end(), {
                                    0xC9, 1,             // retrace 0: CONNECTION port 1 connected, GameCube
                                    0x01, 1, 0x02, 1,    // TICK 1, RETRACE 1
                                    0x81, 0, 0xC9, 0x01, // retrace 1: AXIS port 1, axis 0, zigzag(-101) = 201
                                    0x81, 5, 0xFE, 0x03, // AXIS port 1, axis 5, zigzag(255) = 510
                                    0x01, 2, 0x02, 2,    // TICK 2, RETRACE 2
                                    0x81, 0, 0x00,       // retrace 2: AXIS port 1, axis 0 back to 0
                                    0x81, 5, 0x00,       // AXIS port 1, axis 5 back to 0
                                    0x01, 2, 0x02, 2,    // TICK 2, RETRACE 2
                                    0x00,                // END
                                });
        CHECK(r.bytes == want);
        CHECK_EQ(r.ticks, 3u);
        CHECK_EQ(r.retraces, 3u);
        CHECK_EQ(r.events, 5u);
    }
}

TEST_CASE("a script's recording replays as the script says") {
    // The same twelve retraces at one and at two retraces a tick.
    const std::vector<Change> changes = {
        {0, 0, event_connection, 1, 0},
        {1, 0, event_button, SL_INPUT_GC_BIT_A, 1},
        {1, 0, event_button, SL_INPUT_GC_BIT_B, 1},
        {1, 1, event_connection, 1, 0},
        {2, 1, event_axis, SL_INPUT_GC_AXIS_STICK_X, 50},
        {2, 1, event_axis, SL_INPUT_GC_AXIS_SUBSTICK_Y, -20},
        {3, 0, event_button, SL_INPUT_GC_BIT_A, 0},
        {3, 0, event_button, SL_INPUT_GC_BIT_B, 0},
        {3, 0, event_button, SL_INPUT_GC_BIT_A, 1},
        {4, 0, event_button, SL_INPUT_GC_BIT_A, 0},
        {4, 0, event_axis, SL_INPUT_GC_AXIS_TRIGGER_L, 255},
        {4, 0, event_button, SL_INPUT_GC_BIT_L, 1},
        {5, 1, event_axis, SL_INPUT_GC_AXIS_STICK_X, 0},
        {5, 1, event_axis, SL_INPUT_GC_AXIS_SUBSTICK_Y, 0},
        {5, 0, event_axis, SL_INPUT_GC_AXIS_TRIGGER_L, 0},
        {5, 0, event_button, SL_INPUT_GC_BIT_L, 0},
        {5, 1, event_button, SL_INPUT_GC_BIT_START, 1},
        {6, 1, event_button, SL_INPUT_GC_BIT_START, 0},
        {6, 1, event_connection, 0, 0},
        {10, 0, event_button, SL_INPUT_GC_BIT_X, 1},
        {11, 0, event_button, SL_INPUT_GC_BIT_X, 0},
    };
    for (const uint64_t per_tick : {uint64_t{1}, uint64_t{2}}) {
        const std::string at = "retraces-per-tick " + std::to_string(per_tick) + ", ";
        const std::string script = "ticks " + std::to_string(12 / per_tick) + "\nretraces-per-tick " +
                                   std::to_string(per_tick) +
                                   "\nports 2\n"
                                   "0 0 connect\n"
                                   "1 0 press a b 2\n"
                                   "1 1 connect\n"
                                   "2 1 move stick-x=50 substick-y=-20 3\n"
                                   "3 0 press a 1\n"
                                   "4 0 move trigger-l=255 1\n"
                                   "4 0 press l 1\n"
                                   "5 1 press start 1\n"
                                   "6 1 disconnect\n"
                                   "7 0 move stick-y=0 2\n"
                                   "10 0 press x 1\n";
        const replay_script::Recording r = build_ok(script);
        CHECK_EQ(r.events, changes.size());

        Input in;
        sl_input_desc desc{};
        desc.port_count = 2;
        REQUIRE_EQ(in.init(&desc), SL_OK);
        REQUIRE_EQ(in.replay_start(r.bytes.data(), r.bytes.size()), SL_OK);

        Expected tick_view, retrace_view;
        size_t tick_next = 0, retrace_next = 0;
        uint64_t retrace = 0;
        for (uint64_t tick = 0; tick < 12 / per_tick; ++tick) {
            in.begin_tick(0);
            REQUIRE(in.replay_active());
            tick_view.edges_published();
            while (tick_next < changes.size() && changes[tick_next].retrace <= tick * per_tick)
                apply(tick_view, changes[tick_next++]);
            check_view(in, SL_INPUT_VIEW_TICK, tick_view, at + "tick " + std::to_string(tick));
            for (uint64_t i = 0; i < per_tick; ++i, ++retrace) {
                in.begin_retrace(0);
                retrace_view.edges_published();
                while (retrace_next < changes.size() && changes[retrace_next].retrace <= retrace)
                    apply(retrace_view, changes[retrace_next++]);
                check_view(in, SL_INPUT_VIEW_RETRACE, retrace_view, at + "retrace " + std::to_string(retrace));
            }
        }
        CHECK_EQ(retrace_next, changes.size());
        in.begin_tick(0);
        CHECK(!in.replay_active());
    }
}

TEST_CASE("events at one retrace keep their order") {
    const replay_script::Recording r = build_ok("ticks 4\n"
                                                "ports 1\n"
                                                "0 0 connect\n"
                                                "1 0 press a 1\n"
                                                "2 0 press a 1\n"
                                                "2 0 move stick-x=0 1\n");
    std::vector<uint8_t> want = rest_header(1);
    want.insert(want.end(), {
                                0xC8, 1, 0x01, 1, 0x02, 1, // retrace 0: the connection
                                0x48, 8, 0x01, 1, 0x02, 1, // retrace 1: A down
                                0x40, 8, 0x48, 8,          // retrace 2: the hold's end, then the press
                                0x01, 2, 0x02, 2,          // the move to 0 writes nothing
                                0x40, 8, 0x01, 1, 0x02, 1, // retrace 3: A up; stick-x back to 0 writes nothing
                                0x00,
                            });
    CHECK(r.bytes == want);
    CHECK_EQ(r.events, 5u);

    Input in;
    sl_input_desc desc{};
    desc.port_count = 1;
    REQUIRE_EQ(in.init(&desc), SL_OK);
    REQUIRE_EQ(in.replay_start(r.bytes.data(), r.bytes.size()), SL_OK);
    for (int t = 0; t < 3; ++t) {
        in.begin_tick(0);
        in.begin_retrace(0);
    }
    for (const sl_input_view view : {SL_INPUT_VIEW_TICK, SL_INPUT_VIEW_RETRACE}) {
        sl_input_state s{};
        REQUIRE_EQ(in.read(0, view, &s), SL_OK);
        CHECK_EQ(s.buttons, uint64_t{SL_INPUT_GC_BUTTON_A});
        CHECK_EQ(s.pressed, uint64_t{SL_INPUT_GC_BUTTON_A});
        CHECK_EQ(s.released, uint64_t{SL_INPUT_GC_BUTTON_A});
    }
}

TEST_CASE("each refusal names its line") {
    struct Case {
        const char* script;
        uint32_t line;
        const char* reason;
    };
    const Case cases[] = {
        {"ticks 4\nspeed 2\n", 2, "unknown directive 'speed'"},
        {"ticks 4\n0 0 connect\n0 0 jump\n", 3, "unknown action 'jump'"},
        {"ticks 4\n0 0 connect\n1 0 press q 1\n", 3, "unknown button 'q'"},
        {"ticks 4\n0 0 connect\n1 0 move stick-z=1 1\n", 3, "unknown axis 'stick-z'"},
        {"ticks 4\nprofile wii\n", 2, "unknown profile 'wii'"},
        {"ticks 4\nprofile GameCube\n", 2, "unknown profile 'GameCube'"},
        {"ticks 4\n0 0 connect\nports 2\n", 3, "'ports' after the first timed line"},
        {"ticks 4\nticks 5\n", 2, "'ticks' given twice"},
        {"ports 1\n# nothing timed\n", 2, "no 'ticks' directive"},
        {"ports 1\n0 0 connect\n", 2, "no 'ticks' directive"},
        {"ticks four\n", 1, "'four' is not a number"},
        {"ticks 4\n0 x connect\n", 2, "'x' is not a number"},
        {"ticks 4\n0 0 connect\n1 0 move stick-x=+5 1\n", 3, "'+5' is not a number"},
        {"ticks 4\n0 0 connect\n1 0 press a 1x\n", 3, "'1x' is not a number"},
        {"ticks 4\n0 0 connect\n1 0 press a\n", 3, "a press is press <button>... <hold>"},
        {"ticks 4\nports 2\n0 2 connect\n", 3, "port 2 is not below the port count, 2"},
        {"ticks 4\nports 9\n", 2, "ports 9 is not 1 to 8"},
        {"ticks 0\n", 1, "ticks is 0"},
        {"ticks 4\nretraces-per-tick 0\n", 2, "retraces-per-tick is 0"},
        {"ticks 2147483648\nretraces-per-tick 2\n", 2, "ticks times retraces-per-tick is 2^32 or more"},
        {"ticks 4294967296\n", 1, "ticks times retraces-per-tick is 2^32 or more"},
        {"ticks 4\n2 0 connect\n1 0 press a 1\n", 3, "retrace 1 comes before the line before's, 2"},
        {"ticks 4\nretraces-per-tick 2\n8 0 connect\n", 3, "retrace 8 is past the last, 7"},
        {"ticks 4\n0 0 connect\n1 0 press a 3\n", 3, "the hold ends past the last retrace, 3"},
        {"ticks 4\n0 0 connect\n1 0 press a 0\n", 3, "hold 0 is below 1"},
        {"ticks 4\n0 0 connect\n0 0 press a 2\n1 0 press b a 1\n", 4, "button 'a' is held"},
        {"ticks 4\n0 0 connect\n0 0 move stick-x=0 2\n1 0 move stick-x=5 1\n", 4, "axis 'stick-x' is held"},
        {"ticks 4\n0 0 press a 1\n", 2, "port 0 is disconnected"},
        {"ticks 4\n0 0 move trigger-l=10 1\n", 2, "port 0 is disconnected"},
        {"ticks 4\n0 0 connect\n1 0 connect\n", 3, "port 0 is connected"},
        {"ticks 4\n0 1 disconnect\n", 2, "port 1 is disconnected"},
        {"ticks 4\n0 0 connect\n0 0 press a 2\n1 0 disconnect\n", 4, "a hold on port 0 runs until retrace 2"},
        {"ticks 4\n0 0 connect\n0 0 move stick-y=1 1\n0 0 connect\n", 4, "port 0 is connected"},
        {"ticks 4\n0 0 connect\n1 0 move stick-x=128 1\n", 3, "value 128 is outside stick-x's range, -128 to 127"},
        {"ticks 4\n0 0 connect\n1 0 move trigger-r=-1 1\n", 3, "value -1 is outside trigger-r's range, 0 to 255"},
        {"ticks 4\n0 0 connect\n1 0 move stick-x 1\n", 3, "axis 'stick-x' has no =<value>"},
        {"ticks 4\n0 0 connect now\n", 2, "'connect' takes nothing after it"},
    };
    for (const Case& c : cases) {
        replay_script::Recording r;
        replay_script::Refusal refusal;
        const bool built = replay_script::build(c.script, r, refusal);
        CHECK_AT(!built && refusal.line == c.line && refusal.reason == c.reason,
                 std::string(c.script) + "gave " + std::to_string(refusal.line) + ": " + refusal.reason);
    }
    // A hold ending at the last retrace, and a disconnect at a hold's end, are not refused.
    build_ok("ticks 4\n0 0 connect\n1 0 press a 2\n3 0 disconnect\n");
}

TEST_CASE("show prints a recording worked by hand") {
    std::vector<uint8_t> bytes;
    const auto put = [&bytes](std::initializer_list<uint8_t> part) { bytes.insert(bytes.end(), part); };
    put({'S', 'L', 'I', 'R', 2, 0, 1, 0}); // version 2, one port
    put({0, 1, 6, 0, 0, 0, 0, 0, 0, 0});   // the tick view: disconnected, GameCube, at rest
    put({1, 1, 6, 0, 0, 0, 0, 0, 0, 0});   // the retrace view: the lead's connection applied
    put({0, 0, 1, 6});                     // no retrace edges pending, a lead of one event, six start chunks
    // API 4096, app "app", port "1.0", package "", build id ab cd
    put({'P', 'R', 'O', 'G', 13, 0x80, 0x20, 3, 'a', 'p', 'p', 3, '1', '.', '0', 0, 0xAB, 0xCD});
    // one package: game, importer acgc 3, its tables hash
    put({'P', 'K', 'G', 'S', 20, 1, 4, 'g', 'a', 'm', 'e', 4, 'a', 'c', 'g', 'c', 3});
    put({0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0x01});
    // 2001-12-14 12:00, weekday 5, year day 347
    put({'C', 'L', 'O', 'K', 12, 0xA2, 0x1F, 12, 14, 12, 0, 0, 0, 0, 5, 0xDB, 0x02});
    put({'S', 'E', 'T', 'S', 7, 1, 3, 'a', '.', 'b', 1, '1'}); // a.b=1
    put({'P', 'O', 'R', 'T', 2, 1, 0});                        // the port's bytes
    // two saves: "a", its container 01 02 03, and "bc", an empty one, which show does not check
    put({'S', 'A', 'V', 'E', 11, 2, 1, 'a', 3, 1, 2, 3, 2, 'b', 'c', 0});
    put({0x03, 1, 3, 'a', '.', 'b', 1, '2'}); // SETTINGS before the first TICK
    put({0xC8, 1});                           // event 0, the lead: CONNECTION port 0 connected, GameCube
    put({0x01, 1, 0x02, 1});                  // TICK 0, RETRACE 0
    put({0x03, 1, 3, 'a', '.', 'b', 1, '3'}); // SETTINGS of tick 0
    put({0x48, 8});                           // event 1: A down
    put({0x80, 0, 9});                        // event 2: stick-x -5
    put({0x01, 2, 0x02, 2});                  // TICK 1, RETRACE 1
    put({0x40, 8});                           // event 3: A up, after the last markers
    put({0x00});                              // END
    const uint8_t container[] = {1, 2, 3};
    char a_hash[17], bc_hash[17];
    std::snprintf(a_hash, sizeof a_hash, "%016llx",
                  static_cast<unsigned long long>(sl_hash_xxh3(container, sizeof container, 0)));
    std::snprintf(bc_hash, sizeof bc_hash, "%016llx", static_cast<unsigned long long>(sl_hash_xxh3(nullptr, 0, 0)));
    std::string out, reason;
    REQUIRE(replay_script::show(bytes, out, reason));
    CHECK_AT(out == "version 2\n"
                    "ports 1\n"
                    "ticks 2 retraces 2 events 4\n"
                    "program library 0.1.0 app app port-version 1.0 package-version - build-id abcd\n"
                    "packages 1\n"
                    "package game importer acgc 3 hash 0123456789abcdef\n"
                    "calendar year 2001 month 12 day 14 hour 12 minute 0 second 0 millisecond 0 microsecond 0 "
                    "weekday 5 year-day 347\n"
                    "sets 1\n"
                    "set a.b=1\n"
                    "port-data 2 0100\n"
                    "saves 2\n"
                    "save a 3 hash " +
                        std::string(a_hash) + "\n" + "save bc 0 hash " + bc_hash + "\n" +
                        "settings tick - a.b=2\n"
                        "event 0 tick 0 retrace - port 0 connected gamecube\n"
                        "settings tick 0 a.b=3\n"
                        "event 1 tick 1 retrace 1 port 0 a down\n"
                        "event 2 tick 1 retrace 1 port 0 stick-x -5\n"
                        "event 3 tick - retrace - port 0 a up\n",
             out);

    // A version 1 recording has no start block.
    const replay_script::Recording r = build_ok("ticks 1\n0 0 connect\n");
    std::vector<uint8_t> v1 = r.bytes;
    v1[4] = 1;
    v1.erase(v1.begin() + static_cast<ptrdiff_t>(rest_header(4).size()) - 1); // the start block's chunk count
    out.clear();
    REQUIRE(replay_script::show(v1, out, reason));
    CHECK_AT(out == "version 1\n"
                    "ports 4\n"
                    "ticks 1 retraces 1 events 1\n"
                    "event 0 tick 0 retrace 0 port 0 connected gamecube\n",
             out);

    // A recording cut short, here within its last event: shown to its last whole record, with a line that says so.
    std::vector<uint8_t> cut = bytes;
    cut.resize(cut.size() - 2);
    out.clear();
    REQUIRE(replay_script::show(cut, out, reason));
    CHECK_AT(out.starts_with("version 2\nports 1\nticks 2 retraces 2 events 3\n"
                             "cut short: the run that wrote it did not end it\nprogram library "),
             out);
    CHECK_AT(out.ends_with("event 2 tick 1 retrace 1 port 0 stick-x -5\n"), out);

    // Bytes that are no recording, a record past what the header allows, and another version.
    std::vector<uint8_t> bad = bytes;
    bad.back() = 0x07;
    CHECK(!replay_script::show(bad, out, reason));
    CHECK_AT(reason == "not a valid recording", reason);
    bad = bytes;
    bad[4] = 3;
    CHECK(!replay_script::show(bad, out, reason));
    CHECK_AT(reason == "not a recording version this sl-replay reads", reason);
}

TEST_CASE("sl-replay builds, refuses and reports usage") {
    const TempDir tmp("replay_tool");
    const std::string script = tmp / "town.txt";
    const std::string recording = tmp / "town.slir";
    write_host_file(script, "ticks 3\n0 0 connect\n1 0 press start 1\n");
    Run r = run_tool(tmp, "build " + quoted(script) + " " + quoted(recording));
    CHECK_EQ(r.status, 0);
    CHECK_AT(r.out == "sl-replay: " + recording + ": 3 ticks, 3 retraces, 3 events\n", r.out);
    CHECK_AT(r.err.empty(), r.err);
    const std::vector<uint8_t> bytes = build_ok(read_host_file(script)).bytes;
    CHECK(read_host_file(recording) == std::string(bytes.begin(), bytes.end()));

    const std::string refused = tmp / "refused.txt";
    const std::string none = tmp / "none.slir";
    write_host_file(refused, "ticks 3\n0 0 press a 1\n");
    r = run_tool(tmp, "build " + quoted(refused) + " " + quoted(none));
    CHECK_EQ(r.status, 1);
    CHECK_AT(r.out.empty(), r.out);
    CHECK_AT(r.err == refused + ":2: port 0 is disconnected\n", r.err);
    CHECK(!host_exists(none));

    r = run_tool(tmp, "build " + quoted(tmp / "missing.txt") + " " + quoted(none));
    CHECK_EQ(r.status, 1);
    CHECK_AT(r.err == "sl-replay: " + (tmp / "missing.txt") + ": cannot be read\n", r.err);
    CHECK(!host_exists(none));

    r = run_tool(tmp, "build " + quoted(script) + " " + quoted(tmp / "no/such/dir/x.slir"));
    CHECK_EQ(r.status, 1);
    CHECK_AT(r.err == "sl-replay: " + (tmp / "no/such/dir/x.slir") + ": cannot be written\n", r.err);

    r = run_tool(tmp, "show " + quoted(recording));
    CHECK_EQ(r.status, 0);
    CHECK_AT(r.out == "version 2\nports 4\nticks 3 retraces 3 events 3\n"
                      "event 0 tick 0 retrace 0 port 0 connected gamecube\n"
                      "event 1 tick 1 retrace 1 port 0 start down\n"
                      "event 2 tick 2 retrace 2 port 0 start up\n",
             r.out);
    CHECK_AT(r.err.empty(), r.err);
    r = run_tool(tmp, "show " + quoted(script));
    CHECK_EQ(r.status, 1);
    CHECK_AT(r.err == "sl-replay: " + script + ": not a valid recording\n", r.err);
    r = run_tool(tmp, "show " + quoted(tmp / "missing.slir"));
    CHECK_EQ(r.status, 1);
    CHECK_AT(r.err == "sl-replay: " + (tmp / "missing.slir") + ": cannot be read\n", r.err);

    r = run_tool(tmp, "");
    CHECK_EQ(r.status, 2);
    CHECK_AT(r.err.find("usage: sl-replay build SCRIPT RECORDING") == 0, r.err);
    r = run_tool(tmp, "make " + quoted(script) + " " + quoted(recording));
    CHECK_EQ(r.status, 2);
    r = run_tool(tmp, "show");
    CHECK_EQ(r.status, 2);
    r = run_tool(tmp, "show " + quoted(recording) + " " + quoted(recording));
    CHECK_EQ(r.status, 2);
}
