// SPDX-License-Identifier: GPL-3.0-or-later
// sl-capture: `dolphin` on a stand-in Dolphin (capture_standin.cpp) that plays a script of MemoryWatcher fields and
// frame dumps — the frames' keys and lag, differences of locations, scenes on each side, --check-counter, the SIGINT
// and the timeout, each failure and the cache — `trace` on it with its pipe pad, and `compare` and `compare-trace` on
// files the test writes. Every case runs in its own directory below the build directory, with relative paths, as a
// Unix socket's path is short.
#include "capture.hpp"

#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifndef SL_TEST_STANDIN
#error "SL_TEST_STANDIN must name the stand-in Dolphin"
#endif

using sonar::test::host_exists;
using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;

namespace {

struct Result {
    int status = -1;
    std::string out, err;
};

Result capture(const std::vector<std::string>& args) {
    std::vector<const char*> argv;
    for (const std::string& arg : args)
        argv.push_back(arg.c_str());
    Result r;
    r.status = sonar::capture::run(static_cast<int>(argv.size()), argv.data(), r.out, r.err);
    return r;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// The working directory a case runs in, restored when it ends.
class InDir {
  public:
    explicit InDir(const TempDir& dir) : old_(std::filesystem::current_path()) {
        std::filesystem::current_path(dir.path());
    }
    ~InDir() {
        std::error_code ec;
        std::filesystem::current_path(old_, ec);
    }
    InDir(const InDir&) = delete;
    InDir& operator=(const InDir&) = delete;

  private:
    std::filesystem::path old_;
};

std::string hex(uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof text, "%X", value);
    return text;
}

// A script whose change d of the frame location (802083DC) sets the counter (800E2698) to counters[d - 1], with an
// empty field after each and dump d. With await, the last change waits for the SIGINT before its dump; with
// last_dump false, that dump is never written.
std::string counter_script(const std::vector<uint32_t>& counters, bool await = true, bool last_dump = true) {
    std::string script = "fields 2\n";
    for (size_t i = 0; i < counters.size(); ++i) {
        const uint32_t d = static_cast<uint32_t>(i + 1);
        script += "send 802083DC=" + hex(d) + ";800E2698=" + hex(counters[i]) + "\n";
        const bool last = i + 1 == counters.size();
        if (last && await)
            script += "await_sigint\n";
        if (!last || last_dump)
            script += "dump " + std::to_string(d) + "\n";
        script += "send\n";
    }
    return script + "exit 0\n";
}

// sl-capture dolphin on the stand-in, with the script as the boot file, the frame at 802083DC and the counter
// watched, into o.
std::vector<std::string> counter_args(const std::string& lag, const std::string& out = "o") {
    return {"dolphin", "--dolphin", SL_TEST_STANDIN, "--boot", "script.txt", "--scenes", "scenes.txt",      "--out",
            out,       "--frame",   "802083DC",      "--lag",  lag,          "--watch",  "counter=800E2698"};
}

std::vector<std::string> plus(std::vector<std::string> args, const std::vector<std::string>& more) {
    args.insert(args.end(), more.begin(), more.end());
    return args;
}

// The stand-in's report: its SIGINTs and its errors.
std::string standin_report(const std::string& out) { return read_host_file(out + "/user/standin.txt"); }

} // namespace

TEST_CASE("dolphin: keys behind by the lag, differences of locations, scenes on each side and one SIGINT") {
    TempDir dir("main");
    InDir in(dir);
    // The counter reads d + 2 at change d, as initial_menu's frame_count does, so with lag 2 frame n's key is n. The
    // fader (a pointer chain) is 1 from change 5; diff, 80001000 less 80002000, is 3 at change 4 and wraps at 5.
    write_host_file("game.iso", "fields 2\n"
                                "send 800E2698=1\n"
                                "send 800E2698=2\n"
                                "send 802083DC=1;800E2698=3\n"
                                "dump 1\n"
                                "send\n"
                                "send 802083DC=2;800E2698=4\n"
                                "dump 2\n"
                                "send\n"
                                "send 802083DC=3;800E2698=5\n"
                                "dump 3\n"
                                "send\n"
                                "send 802083DC=4;800E2698=6;80001000=3\n"
                                "dump 4\n"
                                "send\n"
                                "send 802083DC=5;800E2698=7;800E2608 8=1;80002000=6\n"
                                "dump 5\n"
                                "send\n"
                                "send 802083DC=6;800E2698=8\n"
                                "dump 6\n"
                                "send\n"
                                "send 802083DC=7;800E2698=9\n"
                                "dump 7\n"
                                "send\n"
                                // Every scene has its frame (7): no SIGINT until the frame buffer changes once more.
                                "quiet_ms 300\n"
                                "send 802083DC=8;800E2698=a\n"
                                "await_sigint\n"
                                // After the SIGINT: not recorded.
                                "send 802083DC=9;800E2698=b\n"
                                "dump 8\n"
                                "exit 0\n");
    write_host_file("scenes.txt", "# the main run's scenes\n"
                                  "first counter=0x3\n"
                                  "\n"
                                  "wrap   diff=3 port:counter=99   # the port's key is not the reference's\n"
                                  "both\tcounter=7 ref:fader=1 port:fader=9\n");
    const Result r = capture({"dolphin",
                              "--dolphin",
                              SL_TEST_STANDIN,
                              "--boot",
                              "game.iso",
                              "--scenes",
                              "scenes.txt",
                              "--out",
                              "o",
                              "--frame",
                              "802083dc",
                              "--lag",
                              "2",
                              "--watch",
                              "counter=800E2698",
                              "fader=0x800E2608 0x8",
                              "diff=80001000-80002000",
                              "--set",
                              "Dolphin.Core.CPUThread=True",
                              "--game-ini",
                              "GAFE01",
                              "Video_Settings.SafeTextureCacheColorSamples=0",
                              "Video_Hacks.EFBToTextureEnable=False",
                              "Video_Settings.X=1",
                              "--check-counter",
                              "counter",
                              "--timeout",
                              "30"});
    CHECK_EQ(r.err.c_str(), "");
    REQUIRE_EQ(r.status, 0);
    CHECK_EQ(r.out.c_str(), "");

    CHECK_EQ(read_host_file("o/frames.tsv").c_str(), "frame\tfield\tcounter\tfader\tdiff\n"
                                                     "1\t5\t-\t-\t-\n"
                                                     "2\t7\t-\t-\t-\n"
                                                     "3\t9\t3\t0\t0\n"
                                                     "4\t11\t4\t0\t0\n"
                                                     "5\t13\t5\t0\t0\n"
                                                     "6\t15\t6\t0\t3\n"
                                                     "7\t17\t7\t1\tfffffffd\n"
                                                     "8\t19\t8\t1\tfffffffd\n");
    CHECK_EQ(read_host_file("o/watch.tsv").c_str(), "3\tcounter\t1\n"
                                                    "4\tcounter\t2\n"
                                                    "5\tcounter\t3\n"
                                                    "7\tcounter\t4\n"
                                                    "9\tcounter\t5\n"
                                                    "11\tcounter\t6\n"
                                                    "11\tdiff\t3\n"
                                                    "13\tcounter\t7\n"
                                                    "13\tfader\t1\n"
                                                    "13\tdiff\tfffffffd\n"
                                                    "15\tcounter\t8\n"
                                                    "17\tcounter\t9\n"
                                                    "19\tcounter\ta\n");
    // Each location once, the frame's first, as MemoryWatcher names them back.
    CHECK_EQ(read_host_file("o/user/MemoryWatcher/Locations.txt").c_str(),
             "802083DC\n800E2698\n800E2608 8\n80001000\n80002000\n");
    CHECK_EQ(read_host_file("o/user/GameSettings/GAFE01.ini").c_str(),
             "[Video_Settings]\nSafeTextureCacheColorSamples = 0\nX = 1\n[Video_Hacks]\nEFBToTextureEnable = False\n");
    const std::string args = read_host_file("o/user/standin_args.txt");
    CHECK(args.rfind("-u\no/user\n-p\nheadless\n-v\nVulkan\n-C\nDolphin.DSP.Backend=No Audio Output\n-C\n", 0) == 0);
    CHECK(contains(args, "-C\nGraphics.Enhancements.DisableCopyFilter=True\n"));
    CHECK(contains(args, "-C\nGraphics.Settings.FrameDumpsResolutionType=2\n"));
    CHECK(contains(args, "-C\nGraphics.Hacks.FastTextureSampling=False\n-C\nDolphin.Movie.DumpFrames=True\n"));
    CHECK(contains(args, "-C\nGraphics.Settings.FrameDumpsResolutionType=2\n-C\nDolphin.Core.CPUThread=True\n"
                         "-e\ngame.iso\n"));
    CHECK_EQ(args.size() - args.rfind("-e\n"), size_t{12});
    // Each scene's dump: first at frame 3, wrap at 6 and both at 7, by the reference's keys.
    CHECK_EQ(read_host_file("o/first.png").c_str(), "dump 3\n");
    CHECK_EQ(read_host_file("o/wrap.png").c_str(), "dump 6\n");
    CHECK_EQ(read_host_file("o/both.png").c_str(), "dump 7\n");
    CHECK(host_exists("o/done"));
    CHECK_EQ(standin_report("o").c_str(), "sigint 1\n");
}

TEST_CASE("dolphin: --check-counter proves the lag") {
    TempDir dir("check_counter");
    InDir in(dir);
    // The counter is d at change d. With lag 0, frame n's key is n.
    write_host_file("script.txt", counter_script({1, 2, 3, 4}));
    write_host_file("scenes.txt", "s counter=3\n");
    Result r = capture(plus(counter_args("0"), {"--check-counter", "counter"}));
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 0);
    CHECK(host_exists("o/done"));

    // The same with lag 2: frame 3's key is 1, the lag is wrong.
    write_host_file("scenes.txt", "s counter=1\n");
    r = capture(plus(counter_args("2", "o2"), {"--check-counter", "counter"}));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: --check-counter counter: frame 3 has 1, not its number\n");
    CHECK(!host_exists("o2/done"));
    CHECK(host_exists("o2/frames.tsv"));

    // From the first frame with keys, whatever its value: with lag 2, frame 3's key 5 is not 3.
    write_host_file("script.txt", counter_script({5, 6, 7, 8}));
    write_host_file("scenes.txt", "s counter=5\n");
    r = capture(plus(counter_args("2", "o4"), {"--check-counter", "counter"}));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: --check-counter counter: frame 3 has 5, not its number\n");

    // With lag 2 and the counter 2 ahead, as Dolphin's, frame 3's key is 3: the lag is right.
    write_host_file("script.txt", counter_script({3, 4, 5, 6}));
    write_host_file("scenes.txt", "s counter=3\n");
    r = capture(plus(counter_args("2", "o5"), {"--check-counter", "counter"}));
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 0);

    // Checked only while it grows by 1: frame 4's 7 ends the check.
    write_host_file("script.txt", counter_script({1, 2, 3, 7, 8, 9}));
    write_host_file("scenes.txt", "s counter=8\n");
    r = capture(plus(counter_args("0", "o3"), {"--check-counter", "counter"}));
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(read_host_file("o3/frames.tsv").c_str(),
             "frame\tfield\tcounter\n1\t3\t1\n2\t5\t2\n3\t7\t3\n4\t9\t7\n5\t11\t8\n6\t13\t9\n");
    CHECK_EQ(read_host_file("o3/s.png").c_str(), "dump 5\n");
}

TEST_CASE("dolphin: each failure is named") {
    TempDir dir("failures");
    InDir in(dir);
    write_host_file("scenes.txt", "s counter=9\nt counter=3\n");

    // Dolphin exits before every scene has a frame.
    write_host_file("script.txt", counter_script({3, 4, 5}, false));
    Result r = capture(counter_args("0", "o1"));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: Dolphin exited before every scene had a frame, with status 0\n"
                            "sl-capture: scene s has no frame\n");
    CHECK_EQ(read_host_file("o1/frames.tsv").c_str(), "frame\tfield\tcounter\n1\t3\t3\n2\t5\t4\n3\t7\t5\n");
    CHECK(!host_exists("o1/done"));
    CHECK(!host_exists("o1/t.png"));

    // The last dump, which Dolphin writes on the SIGINT, missing.
    write_host_file("script.txt", counter_script({3, 9, 10}, true, false));
    r = capture(counter_args("0", "o2"));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: dump framedump_3.png is missing (1 of 3 dumps)\n");
    CHECK(!host_exists("o2/done"));

    // Dolphin does not start.
    r = capture(plus({"dolphin", "--dolphin", "no-such-dolphin", "--boot", "script.txt", "--scenes", "scenes.txt",
                      "--out", "o3", "--frame", "802083DC", "--lag", "0"},
                     {"--watch", "counter=800E2698"}));
    CHECK_EQ(r.status, 1);
    CHECK(contains(r.err, "sl-capture: Dolphin did not start: no-such-dolphin: "));

    // Dolphin runs past the timeout, SIGINT or not: killed.
    write_host_file("script.txt", "send 802083DC=1;800E2698=3\nhang\n");
    r = capture(plus(counter_args("0", "o4"), {"--timeout", "1"}));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: Dolphin ran past --timeout's 1 s and was killed\n"
                            "sl-capture: scene s has no frame\n");
    CHECK(!host_exists("o4/done"));

    // A field that is not MemoryWatcher's: a location it was not given.
    write_host_file("script.txt", "send 81234567=1\nawait_sigint\nexit 0\n");
    r = capture(counter_args("0", "o5"));
    CHECK_EQ(r.status, 1);
    CHECK(contains(r.err, "sl-capture: MemoryWatcher sent field 1: '81234567' '1' is not a watched location"));
    CHECK_EQ(standin_report("o5").c_str(), "sigint 1\n");
}

TEST_CASE("dolphin: arguments and inputs it refuses") {
    TempDir dir("arguments");
    InDir in(dir);
    write_host_file("script.txt", counter_script({3, 4}));
    write_host_file("scenes.txt", "s counter=3\n");

    write_host_file("full/file", "x");
    Result r = capture(counter_args("0", "full"));
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: full exists and is not empty\n");

    write_host_file("scenes.txt", "s counter=3 other=1\n");
    r = capture(counter_args("0"));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: scene s has no frame: no --watch gives its key other\n");
    CHECK(!host_exists("o/user/standin_args.txt"));

    write_host_file("scenes.txt", "s counter=3\n\nt counter\n");
    r = capture(counter_args("0"));
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: scenes.txt: line 3: 'counter' is not [ref:|port:]<key>=<hex>\n");
    write_host_file("scenes.txt", "s counter=3\ns counter=4\n");
    r = capture(counter_args("0"));
    CHECK_EQ(r.err.c_str(), "sl-capture: scenes.txt: line 2: scene s is named twice\n");
    // sides=any is a compare's note, not a key: a scene needs a key besides, and gives it once.
    write_host_file("scenes.txt", "s counter=3\nt sides=any\n");
    r = capture(counter_args("0"));
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: scenes.txt: line 2: scene t gives no key\n");
    write_host_file("scenes.txt", "s counter=3 sides=any sides=any\n");
    r = capture(counter_args("0"));
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: scenes.txt: line 1: scene s gives sides=any twice\n");
    write_host_file("scenes.txt", "# none\n");
    r = capture(counter_args("0"));
    CHECK_EQ(r.err.c_str(), "sl-capture: scenes.txt: no scenes\n");
    write_host_file("scenes.txt", "s counter=3\n");

    r = capture({"dolphin", "--dolphin", SL_TEST_STANDIN, "--boot", "script.txt", "--scenes", "scenes.txt", "--out",
                 "o", "--frame", "802083DC", "--watch", "counter=800E2698"});
    CHECK_EQ(r.status, 2);
    CHECK(contains(r.err, "dolphin needs --dolphin, --boot, --scenes, --frame, --lag and --watch"));
    r = capture(plus(counter_args("0"), {"--cache", "c"}));
    CHECK_EQ(r.status, 2);
    CHECK(contains(r.err, "dolphin needs one of --out and --cache"));
    r = capture(plus(counter_args("0"), {"--watch", "frame=80000000"}));
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: --watch 'frame=80000000' is not <name>[:<bits>]=<location>[-<location>]\n");
    r = capture(plus(counter_args("0"), {"--watch", "x=8000000g"}));
    CHECK_EQ(r.status, 2);
    r = capture(plus(counter_args("0"), {"--check-counter", "nothing"}));
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: --check-counter nothing is not watched\n");
    r = capture({"replay"});
    CHECK_EQ(r.status, 2);

    // MemoryWatcher's socket under a path longer than a Unix socket's.
    r = capture(counter_args("0", std::string(90, 'p')));
    CHECK_EQ(r.status, 2);
    CHECK(contains(r.err, "longer than a Unix socket's 107 bytes"));
}

TEST_CASE("dolphin: the cache, keyed by the version, the disc, the scenes and the command line") {
    TempDir dir("cache");
    InDir in(dir);
    const std::string runs = (dir.path() / "runs.txt").string();
    setenv("SL_STANDIN_RUNS", runs.c_str(), 1);
    unsetenv("SL_STANDIN_VERSION");
    auto count_runs = [&] {
        const std::string text = read_host_file(runs);
        return static_cast<size_t>(std::count(text.begin(), text.end(), '\n'));
    };
    write_host_file("scenes.txt", "s counter=3\n");
    auto cache_args = [](const std::string& boot) {
        return std::vector<std::string>{
            "dolphin", "--dolphin", SL_TEST_STANDIN, "--boot", boot, "--scenes", "scenes.txt",      "--cache",
            "c",       "--frame",   "802083DC",      "--lag",  "0",  "--watch",  "counter=800E2698"};
    };

    // An extracted disc: every file under the directory above sys/.
    const std::string script = counter_script({3, 4});
    write_host_file("disc/sys/main.dol", script);
    write_host_file("disc/files/a.bin", "a");
    const std::vector<std::string> disc = cache_args("disc/sys/main.dol");
    Result r = capture(disc);
    CHECK_EQ(r.err.c_str(), "");
    REQUIRE_EQ(r.status, 0);
    const std::string first = r.out;
    REQUIRE_EQ(first.size(), size_t{2 + 40 + 1});
    CHECK_EQ(first.substr(0, 2).c_str(), "c/");
    const std::string entry = first.substr(0, first.size() - 1);
    CHECK(host_exists(entry + "/done"));
    CHECK_EQ(read_host_file(entry + "/s.png").c_str(), "dump 1\n");
    CHECK_EQ(count_runs(), size_t{1});

    // Again: nothing run, the same directory.
    r = capture(disc);
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out.c_str(), first.c_str());
    CHECK_EQ(count_runs(), size_t{1});

    // A capture that did not finish runs again.
    std::filesystem::remove(entry + "/done");
    r = capture(disc);
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out.c_str(), first.c_str());
    CHECK_EQ(count_runs(), size_t{2});

    // A file of the disc's, the scenes, the command line or Dolphin's version: each a new key.
    std::vector<std::string> keys = {first};
    auto new_key = [&](const std::vector<std::string>& args) {
        const size_t before = count_runs();
        const Result again = capture(args);
        CHECK_EQ(again.status, 0);
        CHECK_EQ(count_runs(), before + 1);
        CHECK(std::find(keys.begin(), keys.end(), again.out) == keys.end());
        keys.push_back(again.out);
    };
    write_host_file("disc/files/a.bin", "b");
    new_key(disc);
    write_host_file("disc/files/b.bin", "");
    new_key(disc);
    write_host_file("scenes.txt", "s counter=3 # again\n");
    new_key(disc);
    new_key(plus(disc, {"--timeout", "299"}));
    setenv("SL_STANDIN_VERSION", "2", 1);
    new_key(disc);
    unsetenv("SL_STANDIN_VERSION");

    // A disc image: the file itself, not the files beside it.
    write_host_file("images/game.iso", script);
    const std::vector<std::string> image = cache_args("images/game.iso");
    new_key(image);
    write_host_file("images/other.iso", "x");
    r = capture(image);
    CHECK_EQ(r.out.c_str(), keys.back().c_str());
    CHECK_EQ(count_runs(), size_t{2 + 6});
    write_host_file("images/game.iso", script + "# changed\n");
    new_key(image);
    unsetenv("SL_STANDIN_RUNS");
}

// sl-capture trace on the stand-in: the watches of the trace test, and its pad file, ticks 0 to 5: A with the L
// trigger at half from tick 2, the main stick at (40, -42) at 3, START alone at 4, nothing at 5.
constexpr const char* trace_watches = "# the tick first\n"
                                      "tick=805D53A4\n"
                                      "phase=0x804FE120   # the main phase\n"
                                      "\n"
                                      "pad=8058D880\n"
                                      "pad_c=8058D884\n"
                                      "  hp:16=80001000 2C\n";
constexpr const char* trace_pad = "tick\tpad\tpad_c\n"
                                  "0\t0\t0\n"
                                  "1\t0\t0\n"
                                  "2\t1000000\t8000\n"
                                  "3\t10028d6\t0\n"
                                  "4\t10000000\t0\n"
                                  "5\t0\t0\n";

std::vector<std::string> trace_args(const std::string& out) {
    return {"trace",     "--dolphin", SL_TEST_STANDIN, "--boot",  "script.txt", "--out", out,
            "--watches", "w.txt",     "--pad",         "pad.tsv", "--timeout",  "30"};
}

TEST_CASE("trace: a row at each tick's last field, the pad played a tick ahead and the game's read of it checked") {
    TempDir dir("trace");
    InDir in(dir);
    write_host_file("w.txt", trace_watches);
    write_host_file("pad.tsv", trace_pad);
    // Each tick's first field after the pipe has had its time; the pad's origin bit (80 of the buttons) is not
    // compared.
    write_host_file("script.txt", "send 805D53A4=0;804FE120=1;80001000 2C=1234ABCD\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=1\n"
                                  "read_pipe 300\n"
                                  "send 80001000 2C=1235ABCD\n"
                                  "send 805D53A4=2;8058D880=1000000;8058D884=8000\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=3;8058D880=10028D6;8058D884=0\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=4;8058D880=10800000\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=5;8058D880=0\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=6\n"
                                  "await_sigint\n"
                                  "send 805D53A4=7\n"
                                  "exit 0\n");
    const Result r = capture(trace_args("o"));
    CHECK_EQ(r.err.c_str(), "");
    REQUIRE_EQ(r.status, 0);
    CHECK_EQ(read_host_file("o/trace.tsv").c_str(), "tick\tphase\tpad\tpad_c\thp\n"
                                                    "0\t1\t0\t0\t1234\n"
                                                    "1\t1\t0\t0\t1235\n"
                                                    "2\t1\t1000000\t8000\t1235\n"
                                                    "3\t1\t10028d6\t0\t1235\n"
                                                    "4\t1\t10800000\t0\t1235\n"
                                                    "5\t1\t0\t0\t1235\n");
    // Row T's pad as the tick turns T - 1: the sticks at 0.5 + v / 254 and the triggers at t / 255.
    CHECK_EQ(read_host_file("o/user/standin_pipe.txt").c_str(), "--\n"
                                                                "PRESS A\nSET L 0.501960784\n--\n"
                                                                "SET MAIN 0.657480315 0.334645669\nSET L 0\n--\n"
                                                                "RELEASE A\nPRESS START\nSET MAIN 0.5 0.5\n--\n"
                                                                "RELEASE START\n--\n"
                                                                "--\n");
    CHECK_EQ(read_host_file("o/user/MemoryWatcher/Locations.txt").c_str(),
             "805D53A4\n804FE120\n8058D880\n8058D884\n80001000 2C\n");
    CHECK(contains(read_host_file("o/user/Config/GCPadNew.ini"), "[GCPad1]\nDevice = Pipe/0/pad\n"));
    const std::string args = read_host_file("o/user/standin_args.txt");
    CHECK(contains(args, "-C\nGraphics.Hacks.FastTextureSampling=False\n-C\nDolphin.Core.SIDevice0=6\n-C\n"
                         "Dolphin.Input.BackgroundInput=True\n-e\nscript.txt\n"));
    CHECK(!contains(args, "DumpFrames"));
    CHECK_EQ(standin_report("o").c_str(), "sigint 1\n");
}

TEST_CASE("trace: a tick set back begins a part, whose first pad goes as the tick holds the row before it") {
    TempDir dir("trace_parts");
    InDir in(dir);
    write_host_file("w.txt", trace_watches);
    // The game sets its tick back to 0 after tick 2 (PSO as the game proper starts): part 1's tick 0 holds A, which
    // the game reads at the end of part 0's tick 2.
    write_host_file("pad.tsv", "tick\tpad\tpad_c\n"
                               "0\t0\t0\n"
                               "1\t0\t0\n"
                               "2\t0\t0\n"
                               "0\t1000000\t0\n"
                               "1\t0\t0\n");
    write_host_file("script.txt", "send 805D53A4=0\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=1\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=2\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=0;8058D880=1000000\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=1;8058D880=0\n"
                                  "read_pipe 300\n"
                                  "send\n"
                                  "send 805D53A4=2\n"
                                  "await_sigint\n"
                                  "exit 0\n");
    Result r = capture(trace_args("o"));
    CHECK_EQ(r.err.c_str(), "");
    REQUIRE_EQ(r.status, 0);
    CHECK_EQ(read_host_file("o/trace.tsv").c_str(), "tick\tphase\tpad\tpad_c\thp\n"
                                                    "0\t0\t0\t0\t0\n"
                                                    "1\t0\t0\t0\t0\n"
                                                    "2\t0\t0\t0\t0\n"
                                                    "0\t0\t1000000\t0\t0\n"
                                                    "1\t0\t0\t0\t0\n");
    CHECK_EQ(read_host_file("o/user/standin_pipe.txt").c_str(), "--\n"
                                                                "--\n"
                                                                "PRESS A\n--\n"
                                                                "RELEASE A\n--\n"
                                                                "--\n");
    CHECK_EQ(standin_report("o").c_str(), "sigint 1\n");

    // --last names a later part's tick as PART:TICK, and the failures name it so.
    write_host_file("script.txt", "send 805D53A4=0\nsend 805D53A4=1\nsend 805D53A4=0\nexit 0\n");
    r = capture({"trace", "--dolphin", SL_TEST_STANDIN, "--boot", "script.txt", "--out", "o2", "--watches", "w.txt",
                 "--last", "1:1"});
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: Dolphin exited before tick 1:1's row, with status 0\n");
    CHECK_EQ(read_host_file("o2/trace.tsv").c_str(), "tick\tphase\tpad\tpad_c\thp\n0\t0\t0\t0\t0\n1\t0\t0\t0\t0\n");
}

TEST_CASE("trace: each failure is named, and arguments and inputs it refuses") {
    TempDir dir("trace_failures");
    InDir in(dir);
    write_host_file("w.txt", trace_watches);
    write_host_file("pad.tsv", trace_pad);

    // The game read tick 2's pad without A: the press came late. The rows up to it are written.
    write_host_file("script.txt", "send 805D53A4=0\nsend 805D53A4=1\nsend 805D53A4=2\nsend 805D53A4=3\n"
                                  "await_sigint\nexit 0\n");
    Result r = capture(trace_args("o1"));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: tick 2: the game read pad 0 0, not --pad's 1000000 8000: the press came "
                            "late\n");
    CHECK_EQ(read_host_file("o1/trace.tsv").c_str(),
             "tick\tphase\tpad\tpad_c\thp\n0\t0\t0\t0\t0\n1\t0\t0\t0\t0\n2\t0\t0\t0\t0\n");
    CHECK_EQ(standin_report("o1").c_str(), "sigint 1\n");

    // Dolphin exits before --last's row; without --pad nothing is played.
    write_host_file("script.txt", "send 805D53A4=0\nsend 805D53A4=1\nexit 0\n");
    r = capture({"trace", "--dolphin", SL_TEST_STANDIN, "--boot", "script.txt", "--out", "o2", "--watches", "w.txt",
                 "--last", "a"});
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: Dolphin exited before tick a's row, with status 0\n");
    CHECK_EQ(read_host_file("o2/trace.tsv").c_str(), "tick\tphase\tpad\tpad_c\thp\n0\t0\t0\t0\t0\n");
    CHECK(!host_exists("o2/user/Config/GCPadNew.ini"));
    CHECK(!contains(read_host_file("o2/user/standin_args.txt"), "SIDevice0=6"));

    // A field that is not MemoryWatcher's.
    write_host_file("script.txt", "send 81234567=1\nawait_sigint\nexit 0\n");
    r = capture(trace_args("o3"));
    CHECK_EQ(r.status, 1);
    CHECK(contains(r.err, "sl-capture: MemoryWatcher sent field 1: '81234567' '1' is not a watched location"));

    // Arguments: no --watches, neither --pad nor --last, a --last that is not a place, a flag of dolphin's, a watch
    // line that is not one, a name twice, a pad file without its column or with a tick twice in a row.
    write_host_file("bad.txt", "tick=805D53A4\nhp:12=80001000\n");
    write_host_file("twice.txt", "tick=805D53A4\ntick=80001000\n");
    write_host_file("nopad.tsv", "tick\tx\n0\t0\n");
    write_host_file("order.tsv", "tick\tpad\n1\t0\n1\t0\n");
    const std::vector<std::string> base = {"trace", "--dolphin", SL_TEST_STANDIN, "--boot", "script.txt"};
    const std::vector<std::pair<std::vector<std::string>, std::string>> refused = {
        {{"--out", "o4", "--last", "1"}, "trace needs --dolphin, --boot, --out and --watches"},
        {{"--out", "o4", "--watches", "w.txt"}, "trace needs --last or --pad"},
        {{"--out", "o4", "--watches", "w.txt", "--last", "1:"}, "--last needs a tick in hex, after its part"},
        {{"--out", "o4", "--watches", "w.txt", "--last", "1", "--lag", "2"}, "unknown argument '--lag'"},
        {{"--out", "o4", "--watches", "bad.txt", "--last", "1"}, "bad.txt: line 2 is not"},
        {{"--out", "o4", "--watches", "twice.txt", "--last", "1"}, "twice.txt: tick is named twice"},
        {{"--out", "o4", "--watches", "w.txt", "--pad", "nopad.tsv"}, "--pad nopad.tsv has no column pad"},
        {{"--out", "o4", "--watches", "w.txt", "--pad", "order.tsv"},
         "order.tsv: line 3 has the tick of the row before"}};
    for (const auto& [more, message] : refused) {
        r = capture(plus(base, more));
        CHECK_EQ(r.status, 2);
        if (!contains(r.err, message))
            CHECK_EQ(r.err.c_str(), message.c_str());
    }
    CHECK(!host_exists("o4"));
}

TEST_CASE("compare-trace: each column's first difference on the ticks both have in each part, hex as numbers, - "
          "as any") {
    TempDir dir("compare_trace");
    InDir in(dir);
    write_host_file("ref.tsv", "tick\tphase\tpad\thp\tx\n"
                               "0\t1\t0\t1234\t5\n"
                               "1\t1\t0\t1235\t6\n"
                               "2\t1\t1000000\t1235\t7\n"
                               "3\t1\t10028d6\t-\t8\n");
    write_host_file("port.tsv", "tick\tphase\tpad\thp\ty\n"
                                "1\t1\t00000000\t1235\t9\n"
                                "2\t2\t1000000\t1236\t9\n"
                                "3\t3\t10028D6\t1\t9\n"
                                "4\t3\t0\t1\t9\n");
    Result r = capture({"compare-trace", "--reference", "ref.tsv", "--port", "port.tsv"});
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(), "sl-capture: ticks 1 to 3, 3 of them, columns 3, differing 2\n"
                            "sl-capture: phase differs from tick 2: reference 1 port 2\n"
                            "sl-capture: hp differs from tick 2: reference 1235 port 1236\n");

    r = capture({"compare-trace", "--reference", "ref.tsv", "--port", "ref.tsv"});
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out.c_str(), "sl-capture: ticks 0 to 3, 4 of them, columns 4, differing 0\n");

    // A tick set back begins a part: rows match by part and tick, a later part's written PART:TICK.
    write_host_file("parts.tsv", "tick\thp\n0\t5\n1\t5\n0\t6\n1\t7\n");
    write_host_file("parts_port.tsv", "tick\thp\n1\t5\n0\t6\n1\t8\n2\t8\n");
    r = capture({"compare-trace", "--reference", "parts.tsv", "--port", "parts_port.tsv"});
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(), "sl-capture: ticks 1 to 1:1, 3 of them, columns 1, differing 1\n"
                            "sl-capture: hp differs from tick 1:1: reference 7 port 8\n");

    // Ticks by other names, none in common, a row short of the header, and a missing argument.
    write_host_file("frame.tsv", "frame\tphase\n1\t1\n");
    write_host_file("late.tsv", "tick\tphase\n9\t1\n");
    write_host_file("short.tsv", "tick\tphase\n1\n");
    r = capture({"compare-trace", "--reference", "ref.tsv", "--port", "frame.tsv"});
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: the traces' ticks are named tick and frame\n");
    r = capture({"compare-trace", "--reference", "ref.tsv", "--port", "late.tsv"});
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.err.c_str(), "sl-capture: the traces have no tick in common\n");
    r = capture({"compare-trace", "--reference", "ref.tsv", "--port", "short.tsv"});
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: short.tsv: line 2 is not a row of 2 values, a tick first\n");
    r = capture({"compare-trace", "--reference", "ref.tsv"});
    CHECK_EQ(r.status, 2);
    CHECK(contains(r.err, "compare-trace needs --reference and --port"));
}

namespace {

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgb;
    uint8_t* at(int x, int y) {
        return rgb.data() + (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 3;
    }
};

// A pattern no two neighbors share, each channel within 32 to 223, so a difference of 32 either way fits.
Image pattern(int width, int height) {
    Image image{width, height, std::vector<uint8_t>(static_cast<size_t>(width) * static_cast<size_t>(height) * 3)};
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            uint8_t* p = image.at(x, y);
            p[0] = static_cast<uint8_t>(32 + (x * 7 + y * 3) % 192);
            p[1] = static_cast<uint8_t>(32 + (x * 5 + y * 11) % 192);
            p[2] = static_cast<uint8_t>(32 + (x + y * 13) % 192);
        }
    return image;
}

void save_png(const std::string& path, Image& image) {
    SDL_Surface* surface =
        SDL_CreateSurfaceFrom(image.width, image.height, SDL_PIXELFORMAT_RGB24, image.rgb.data(), image.width * 3);
    REQUIRE(surface != nullptr);
    const bool saved = SDL_SavePNG(surface, path.c_str());
    SDL_DestroySurface(surface);
    REQUIRE(saved);
}

void save_ppm(const std::string& path, const Image& image) {
    write_host_file(path, "P6\n# the port\n" + std::to_string(image.width) + " " + std::to_string(image.height) +
                              "\n255\n" + std::string(image.rgb.begin(), image.rgb.end()));
}

Image load_png(const std::string& path) {
    Image image;
    SDL_Surface* loaded = SDL_LoadPNG(path.c_str());
    REQUIRE(loaded != nullptr);
    SDL_Surface* rgb = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGB24);
    SDL_DestroySurface(loaded);
    REQUIRE(rgb != nullptr);
    image.width = rgb->w;
    image.height = rgb->h;
    image.rgb.resize(static_cast<size_t>(rgb->w) * static_cast<size_t>(rgb->h) * 3);
    for (int y = 0; y < rgb->h; ++y)
        std::memcpy(image.at(0, y), static_cast<const uint8_t*>(rgb->pixels) + y * rgb->pitch,
                    static_cast<size_t>(rgb->w) * 3);
    SDL_DestroySurface(rgb);
    return image;
}

} // namespace

TEST_CASE("compare: equal, at the threshold and the share and past them, the crop, and sizes that fail") {
    TempDir dir("compare");
    InDir in(dir);
    // The reference's frame for k = v is v + 1; frame 1 has no keys.
    write_host_file("ref/frames.tsv", "frame\tfield\tk\n1\t5\t-\n2\t7\t1\n3\t9\t2\n4\t11\t3\n5\t13\t4\n6\t15\t5\n"
                                      "7\t17\t6\n8\t19\t7\n9\t21\t8\n10\t23\t9\n");
    write_host_file("scenes.txt", "equal k=1\nat_threshold k=2\nat_share k=3\npast port:x=1 k=4\ncrop k=5\n"
                                  "short k=6\nnarrow k=7\noffset k=8\nmissing k=9\nnever k=10\n");
    std::string port_scenes;
    auto scene = [&](const std::string& name, int frame, int x, Image& ref, const Image& port) {
        save_png("ref/" + name + ".png", ref);
        save_ppm("port/" + name + ".ppm", port);
        // As sonar/dev/goldens.h writes it: TAB-separated, decimal, no header.
        port_scenes += name + "\t" + std::to_string(frame) + "\t" + std::to_string(x) + "\t6\t" +
                       std::to_string(port.width) + "\t" + std::to_string(port.height) + "\n";
    };

    Image base = pattern(100, 100);
    scene("equal", 11, 0, base, base);
    // Every pixel 16 off in one channel: none differs.
    Image sixteen = base;
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 100; ++x)
            sixteen.at(x, y)[(x + y) % 3] = static_cast<uint8_t>(sixteen.at(x, y)[(x + y) % 3] + ((x & 1) ? 16 : -16));
    scene("at_threshold", 12, 0, base, sixteen);
    // 100 pixels of 10000 (1%) 17 off: passes; 101: fails.
    Image hundred = base;
    for (int i = 0; i < 100; ++i)
        hundred.at(i, i)[1] = static_cast<uint8_t>(hundred.at(i, i)[1] + 17);
    scene("at_share", 13, 0, base, hundred);
    Image past = hundred;
    past.at(5, 50)[2] = static_cast<uint8_t>(past.at(5, 50)[2] - 40);
    scene("past", 14, 0, base, past);
    // A reference 36 wide, the frame buffer's words, for a port's 16 x 10 shown from x 20: from column 4.
    Image wide = pattern(36, 10);
    Image shown{16, 10, std::vector<uint8_t>(16 * 10 * 3)};
    for (int y = 0; y < 10; ++y)
        for (int x = 0; x < 16; ++x)
            std::memcpy(shown.at(x, y), wide.at(x + 4, y), 3);
    scene("crop", 15, 20, wide, shown);
    // Sizes that fail: another height, a reference narrower than the port, and one too narrow for x mod 16.
    Image tall = pattern(16, 11);
    scene("short", 16, 20, tall, shown);
    Image narrow = pattern(15, 10);
    scene("narrow", 17, 0, narrow, shown);
    Image thirty = pattern(30, 10);
    scene("offset", 18, 31, thirty, shown);
    // A scene the port did not write, and one neither side has.
    save_png("ref/missing.png", base);
    port_scenes += "missing\t19\t0\t0\t100\t100\n";
    write_host_file("port/scenes.tsv", port_scenes);

    Result r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "scenes.txt"});
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(), "sl-capture: scene equal port 11 reference 2 largest 0 differing 0.000000\n"
                            "sl-capture: scene at_threshold port 12 reference 3 largest 16 differing 0.000000\n"
                            "sl-capture: scene at_share port 13 reference 4 largest 17 differing 0.010000\n"
                            "sl-capture: scene past port 14 reference 5 largest 40 differing 0.010100\n"
                            "sl-capture: scene crop port 15 reference 6 largest 0 differing 0.000000\n"
                            "sl-capture: scene short reference 16 x 11 does not hold port 16 x 10 from column 4\n"
                            "sl-capture: scene narrow reference 15 x 10 does not hold port 16 x 10 from column 0\n"
                            "sl-capture: scene offset reference 30 x 10 does not hold port 16 x 10 from column 15\n"
                            "sl-capture: scene missing cannot read port/missing.ppm\n"
                            "sl-capture: scene never has no frame in the reference\n"
                            "sl-capture: scenes 10 passed 4 failed 6\n");
    // The failing scene's difference: red where pixels differ, the difference in gray elsewhere.
    CHECK(!host_exists("port/equal_diff.png"));
    CHECK(!host_exists("port/at_share_diff.png"));
    REQUIRE(host_exists("port/past_diff.png"));
    Image diff = load_png("port/past_diff.png");
    REQUIRE_EQ(diff.width, 100);
    REQUIRE_EQ(diff.height, 100);
    CHECK_EQ(diff.at(5, 50)[0], uint8_t{255});
    CHECK_EQ(diff.at(5, 50)[1], uint8_t{0});
    CHECK_EQ(diff.at(7, 7)[0], uint8_t{255});
    CHECK_EQ(diff.at(1, 0)[0], uint8_t{0});
    CHECK_EQ(diff.at(1, 0)[2], uint8_t{0});

    // The threshold and the share given: past passes at --share 0.02 or --threshold 40.
    write_host_file("pass.txt", "past k=4\nequal k=1\n");
    r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "pass.txt", "--share", "0.02"});
    CHECK_EQ(r.status, 0);
    CHECK(contains(r.out, "sl-capture: scenes 2 passed 2 failed 0\n"));
    r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "pass.txt", "--threshold", "40"});
    CHECK_EQ(r.status, 0);
    CHECK(contains(r.out, "sl-capture: scene past port 14 reference 5 largest 40 differing 0.000000\n"));

    r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "pass.txt", "--share", "2"});
    CHECK_EQ(r.status, 2);
    r = capture({"compare", "--reference", "nowhere", "--port", "port", "--scenes", "pass.txt"});
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: nowhere/frames.tsv: cannot read\n");
}

TEST_CASE("compare takes the columns a display adds") {
    TempDir dir("compare_added");
    InDir in(dir);
    write_host_file("ref/frames.tsv", "frame\tfield\tk\n1\t5\t1\n2\t7\t2\n3\t9\t3\n4\t11\t4\n");
    std::string port_scenes;
    // A scene's line holds the rectangle shown, whatever the display adds beside it (sonar/dev/goldens.h).
    auto scene = [&](const std::string& name, int frame, int x, int width, int height, Image& ref, const Image& port) {
        save_png("ref/" + name + ".png", ref);
        save_ppm("port/" + name + ".ppm", port);
        port_scenes += name + "\t" + std::to_string(frame) + "\t" + std::to_string(x) + "\t6\t" +
                       std::to_string(width) + "\t" + std::to_string(height) + "\n";
    };
    // The reference in the middle of a frame `added` columns wider, and pixels no reference has beside it.
    auto widened = [](Image& ref, int from, int width, int added) {
        Image image{width + added, ref.height,
                    std::vector<uint8_t>(static_cast<size_t>(width + added) * static_cast<size_t>(ref.height) * 3)};
        for (int y = 0; y < image.height; ++y)
            for (int x = 0; x < image.width; ++x) {
                uint8_t* p = image.at(x, y);
                if (x >= added / 2 && x < added / 2 + width) {
                    std::memcpy(p, ref.at(from + x - added / 2, y), 3);
                } else {
                    p[0] = 255;
                    p[1] = static_cast<uint8_t>(x);
                    p[2] = static_cast<uint8_t>(y);
                }
            }
        return image;
    };

    // Eight columns wider than its line: the reference its middle.
    Image base = pattern(40, 10);
    const Image wide = widened(base, 0, 40, 8);
    scene("wide", 11, 0, 40, 10, base, wide);
    // The same of Dolphin's frame buffer words: a line 16 wide from x 20, in a reference 36 wide from column 4.
    Image words = pattern(36, 10);
    const Image cropped = widened(words, 4, 16, 8);
    scene("crop", 12, 20, 16, 10, words, cropped);
    // A frame of its line's width, and one eight wider and of another height.
    scene("plain", 13, 0, 40, 10, base, base);
    Image tall_ref = pattern(40, 11);
    const Image tall = widened(tall_ref, 0, 40, 8);
    scene("tall", 14, 0, 40, 10, base, tall);
    write_host_file("port/scenes.tsv", port_scenes);

    // With the columns given, the widened frames pass, whatever is beside the middle.
    write_host_file("widened.txt", "wide k=1\ncrop k=2\n");
    Result r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "widened.txt", "--added", "8"});
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out.c_str(), "sl-capture: scene wide port 11 reference 1 largest 0 differing 0.000000\n"
                            "sl-capture: scene crop port 12 reference 2 largest 0 differing 0.000000\n"
                            "sl-capture: scenes 2 passed 2 failed 0\n");
    // The middle is what is compared: a pixel of it changed is found, at its place in the middle.
    Image off = wide;
    off.at(4 + 7, 3)[0] = static_cast<uint8_t>(off.at(4 + 7, 3)[0] + 40);
    save_ppm("port/wide.ppm", off);
    write_host_file("wide.txt", "wide k=1\n");
    r = capture(
        {"compare", "--reference", "ref", "--port", "port", "--scenes", "wide.txt", "--added", "8", "--share", "0"});
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(), "sl-capture: scene wide port 11 reference 1 largest 40 differing 0.002500\n"
                            "sl-capture: scenes 1 passed 0 failed 1\n");
    REQUIRE(host_exists("port/wide_diff.png"));
    Image diff = load_png("port/wide_diff.png");
    REQUIRE_EQ(diff.width, 40);
    REQUIRE_EQ(diff.height, 10);
    CHECK_EQ(diff.at(7, 3)[0], uint8_t{255});
    CHECK_EQ(diff.at(7, 3)[1], uint8_t{0});
    CHECK_EQ(diff.at(11, 3)[0], uint8_t{0});
    save_ppm("port/wide.ppm", wide);

    // With none given, a widened frame is not its line's, and with them a frame of its line's width is not either;
    // nor is one of another height.
    write_host_file("all.txt", "wide k=1\ncrop k=2\nplain k=3\ntall k=4\n");
    r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "all.txt"});
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(), "sl-capture: scene wide port 48 x 10 is not its line's 40 x 10 and 0 added columns\n"
                            "sl-capture: scene crop port 24 x 10 is not its line's 16 x 10 and 0 added columns\n"
                            "sl-capture: scene plain port 13 reference 3 largest 0 differing 0.000000\n"
                            "sl-capture: scene tall port 48 x 11 is not its line's 40 x 10 and 0 added columns\n"
                            "sl-capture: scenes 4 passed 1 failed 3\n");
    r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "all.txt", "--added", "8"});
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(), "sl-capture: scene wide port 11 reference 1 largest 0 differing 0.000000\n"
                            "sl-capture: scene crop port 12 reference 2 largest 0 differing 0.000000\n"
                            "sl-capture: scene plain port 40 x 10 is not its line's 40 x 10 and 8 added columns\n"
                            "sl-capture: scene tall port 48 x 11 is not its line's 40 x 10 and 8 added columns\n"
                            "sl-capture: scenes 4 passed 2 failed 2\n");

    // An odd count cannot be halved, and a count must be a number: both are refused with the usage.
    for (const char* count : {"7", "eight", "-8"}) {
        r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "all.txt", "--added", count});
        CHECK_EQ(r.status, 2);
        CHECK_EQ(r.out.c_str(), "");
        CHECK(contains(r.err, "usage: sl-capture dolphin"));
    }
    r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "all.txt", "--added", "7"});
    CHECK(contains(r.err, "sl-capture: --added needs an even count of columns"));
    r = capture({"compare", "--reference", "ref", "--port", "port", "--scenes", "all.txt", "--added"});
    CHECK_EQ(r.status, 2);
}

TEST_CASE("compare: a wider run of the port against its run at the console's size, and sides of one color") {
    TempDir dir("compare_port");
    InDir in(dir);
    // The reference run's scenes, its lines 40 x 10 unless given, and the wider run's, 8 columns added and its sides
    // black.
    std::string reference_scenes, port_scenes;
    auto scene = [&](const std::string& name, int reference_frame, int frame, const Image& ref, const Image& port,
                     int line_width = 40) {
        save_ppm("ref/" + name + ".ppm", ref);
        save_ppm("port/" + name + ".ppm", port);
        reference_scenes +=
            name + "\t" + std::to_string(reference_frame) + "\t0\t0\t" + std::to_string(line_width) + "\t10\n";
        port_scenes += name + "\t" + std::to_string(frame) + "\t0\t0\t40\t10\n";
    };
    auto sided = [](const Image& middle, int added) {
        Image image{
            middle.width + added, middle.height,
            std::vector<uint8_t>(static_cast<size_t>(middle.width + added) * static_cast<size_t>(middle.height) * 3)};
        for (int y = 0; y < middle.height; ++y)
            std::memcpy(image.at(added / 2, y), middle.rgb.data() + static_cast<size_t>(y * middle.width) * 3,
                        static_cast<size_t>(middle.width) * 3);
        return image;
    };
    const Image base = pattern(40, 10);
    const Image wide = sided(base, 8);
    scene("same", 3, 4, base, wide);
    // Within the threshold: every middle pixel 8 off, as core's column mapping leaves edges.
    Image eight = wide;
    for (int y = 0; y < 10; ++y)
        for (int x = 4; x < 44; ++x)
            eight.at(x, y)[0] = static_cast<uint8_t>(eight.at(x, y)[0] + 8);
    scene("near", 5, 6, base, eight);
    // A side pixel of another color: the middle matches, the sides do not.
    Image spot = wide;
    spot.at(45, 7)[2] = 1;
    scene("spot", 7, 8, base, spot);
    // A reference with columns added itself, and one of another size than the wider run's line.
    scene("widened", 9, 10, wide, wide);
    const Image small = pattern(39, 10);
    scene("small", 11, 12, small, wide, 39);
    write_host_file("ref/scenes.tsv", reference_scenes);
    write_host_file("port/scenes.tsv", port_scenes + "gone\t13\t0\t0\t40\t10\n");
    save_ppm("port/gone.ppm", wide);
    // A scene's reference key is not read: another run's scenes are found by name.
    write_host_file("scenes.txt", "same k=1\nnear k=1\nspot k=1\nwidened k=1\nsmall k=1\ngone k=1\n");

    Result r = capture({"compare", "--port-reference", "ref", "--port", "port", "--scenes", "scenes.txt", "--added",
                        "8", "--threshold", "8", "--share", "0", "--uniform-sides"});
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(), "sl-capture: scene same port 4 reference 3 largest 0 differing 0.000000\n"
                            "sl-capture: scene near port 6 reference 5 largest 8 differing 0.000000\n"
                            "sl-capture: scene spot port 8 reference 7 largest 0 differing 0.000000\n"
                            "sl-capture: scene spot added columns are not one color: 45 7 is 000001, not 000000\n"
                            "sl-capture: scene widened reference 48 x 10 is not its line's 40 x 10\n"
                            "sl-capture: scene small reference 39 x 10 is not port 40 x 10\n"
                            "sl-capture: scene gone has no frame in the reference\n"
                            "sl-capture: scenes 6 passed 2 failed 4\n");
    // Without --uniform-sides, the side pixel is not looked at.
    write_host_file("spot.txt", "spot k=1\n");
    r = capture({"compare", "--port-reference", "ref", "--port", "port", "--scenes", "spot.txt", "--added", "8"});
    CHECK_EQ(r.status, 0);

    // One reference, not both or none; --uniform-sides with no added columns; a reference with no scenes.
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {"compare", "--port-reference", "ref", "--reference", "ref", "--port", "port", "--scenes", "spot.txt"},
             {"compare", "--port", "port", "--scenes", "spot.txt"},
             {"compare", "--port-reference", "ref", "--port", "port", "--scenes", "spot.txt", "--uniform-sides"}}) {
        r = capture(args);
        CHECK_EQ(r.status, 2);
        CHECK(contains(r.err, "usage: sl-capture dolphin"));
    }
    r = capture({"compare", "--port-reference", "nowhere", "--port", "port", "--scenes", "spot.txt"});
    CHECK_EQ(r.status, 2);
    CHECK_EQ(r.err.c_str(), "sl-capture: nowhere/scenes.tsv: cannot read\n");
}

TEST_CASE("compare: a wider run's sides one color along each row, and a scene whose sides are any") {
    TempDir dir("compare_rows");
    InDir in(dir);
    // The reference run's scenes, 40 x 10, and the wider run's, 8 columns added: in its sides a rule of one color along
    // row 3 on the left, one along rows 6 and 7 on the right, and black elsewhere.
    const Image base = pattern(40, 10);
    Image ruled{48, 10, std::vector<uint8_t>(48 * 10 * 3)};
    for (int y = 0; y < 10; ++y) {
        std::memcpy(ruled.at(4, y), base.rgb.data() + static_cast<size_t>(y * 40) * 3, 40 * 3);
        for (int x = 0; x < 4; ++x) {
            if (y == 3)
                ruled.at(x, y)[0] = 200;
            if (y == 6 || y == 7)
                ruled.at(44 + x, y)[1] = 100;
        }
    }
    // The same with one pixel along a rule's row of another color, and with a picture in the sides.
    Image broken = ruled;
    broken.at(2, 3)[0] = 199;
    Image pictured = ruled;
    for (int y = 0; y < 10; ++y)
        for (int x = 44; x < 48; ++x)
            pictured.at(x, y)[2] = static_cast<uint8_t>((x - 44) * 10 + y);
    std::string reference_scenes, port_scenes, scenes;
    auto scene = [&](const std::string& name, int frame, const Image& ref, const Image& port, const char* more) {
        save_ppm("ref/" + name + ".ppm", ref);
        save_ppm("port/" + name + ".ppm", port);
        reference_scenes += name + "\t" + std::to_string(frame) + "\t0\t0\t40\t10\n";
        port_scenes += name + "\t" + std::to_string(frame + 1) + "\t0\t0\t40\t10\n";
        scenes += name + " k=1" + more + "\n";
    };
    scene("ruled", 1, base, ruled, "");
    scene("broken", 3, base, broken, "");
    scene("pictured", 5, base, pictured, "");
    scene("sparkles", 7, base, pictured, " sides=any");
    write_host_file("ref/scenes.tsv", reference_scenes);
    write_host_file("port/scenes.tsv", port_scenes);
    write_host_file("scenes.txt", scenes);
    const std::vector<std::string> base_args = {"compare",    "--port-reference", "ref", "--port",  "port", "--scenes",
                                                "scenes.txt", "--added",          "8",   "--share", "0"};

    // Each row of each side one color passes; a row with another color in it fails, and a picture fails; a scene of
    // sides=any has its middle compared alone.
    Result r = capture(plus(base_args, {"--uniform-rows"}));
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out.c_str(),
             "sl-capture: scene ruled port 2 reference 1 largest 0 differing 0.000000\n"
             "sl-capture: scene broken port 4 reference 3 largest 0 differing 0.000000\n"
             "sl-capture: scene broken added columns are not one color along a row: 2 3 is c70000, not c80000\n"
             "sl-capture: scene pictured port 6 reference 5 largest 0 differing 0.000000\n"
             "sl-capture: scene pictured added columns are not one color along a row: 45 0 is 00000a, not 000000\n"
             "sl-capture: scene sparkles port 8 reference 7 largest 0 differing 0.000000\n"
             "sl-capture: scene sparkles added columns not checked: sides=any\n"
             "sl-capture: scenes 4 passed 2 failed 2\n");
    // --uniform-sides fails the rules, which are not the first pixel's color, but not the scene of sides=any.
    r = capture(plus(base_args, {"--uniform-sides"}));
    CHECK_EQ(r.status, 1);
    CHECK(contains(r.out, "sl-capture: scene ruled added columns are not one color: 0 3 is c80000, not 000000\n"));
    CHECK(contains(r.out, "sl-capture: scene sparkles added columns not checked: sides=any\n"));
    CHECK(contains(r.out, "sl-capture: scenes 4 passed 1 failed 3\n"));

    // --uniform-rows needs added columns, and goes with neither --uniform-sides nor --region.
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {"compare", "--port-reference", "ref", "--port", "port", "--scenes", "scenes.txt", "--uniform-rows"},
             plus(base_args, {"--uniform-rows", "--uniform-sides"}),
             plus(base_args, {"--uniform-rows", "--region", "status,2,1,6,3,left"})}) {
        r = capture(args);
        CHECK_EQ(r.status, 2);
        CHECK_EQ(r.out.c_str(), "");
        CHECK(contains(r.err, "usage: sl-capture dolphin"));
    }
}

TEST_CASE("compare: regions of the game's picture, each at its anchor's place in a wider frame") {
    TempDir dir("compare_regions");
    InDir in(dir);
    // The reference, 40 x 10, black but for three patches: one the game anchors left, one right and one centered. The
    // wider run, 8 columns added, has each patch where a draw of that anchor lands: none, all and half of the 8 to its
    // right.
    const Image patch = pattern(6, 3);
    auto put = [&](Image& image, int left, int top) {
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 6; ++x)
                std::memcpy(image.at(left + x, top + y), patch.rgb.data() + static_cast<size_t>(y * 6 + x) * 3, 3);
    };
    Image ref{40, 10, std::vector<uint8_t>(40 * 10 * 3)};
    Image wide{48, 10, std::vector<uint8_t>(48 * 10 * 3)};
    put(ref, 2, 1);
    put(wide, 2, 1);
    put(ref, 30, 6);
    put(wide, 38, 6);
    put(ref, 16, 2);
    put(wide, 20, 2);
    save_ppm("ref/hud.ppm", ref);
    save_ppm("port/hud.ppm", wide);
    write_host_file("ref/scenes.tsv", "hud\t3\t0\t0\t40\t10\n");
    write_host_file("port/scenes.tsv", "hud\t4\t0\t0\t40\t10\n");
    write_host_file("scenes.txt", "hud k=1\n");
    const std::vector<std::string> base = {"compare",    "--port-reference", "ref", "--port",  "port", "--scenes",
                                           "scenes.txt", "--added",          "8",   "--share", "0"};

    Result r = capture(plus(base, {"--region", "status,2,1,6,3,left", "--region", "palette,30,6,6,3,right", "--region",
                                   "name,16,2,6,3,center"}));
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out.c_str(), "sl-capture: scene hud region status port 4 reference 3 at 2 largest 0 differing 0.000000\n"
                            "sl-capture: scene hud region palette port 4 reference 3 at 38 largest 0 differing "
                            "0.000000\n"
                            "sl-capture: scene hud region name port 4 reference 3 at 20 largest 0 differing 0.000000\n"
                            "sl-capture: scenes 1 passed 1 failed 0\n");

    // A region at another anchor than its draw's, one the reference shows in one color, and one past the game's
    // picture each fail; only the first writes a picture of its difference.
    r = capture(plus(base, {"--region", "palette,30,6,6,3,center", "--region", "clear,0,8,4,2,left", "--region",
                            "past,38,0,6,3,left"}));
    CHECK_EQ(r.err.c_str(), "");
    CHECK_EQ(r.status, 1);
    CHECK(contains(r.out, "sl-capture: scene hud region palette port 4 reference 3 at 34 largest "));
    CHECK(contains(r.out, "sl-capture: scene hud region clear is one color in the reference, so it shows nothing to "
                          "find\n"));
    CHECK(contains(r.out, "sl-capture: scene hud region past is not inside the game's 40 x 10\n"));
    CHECK(contains(r.out, "sl-capture: scenes 1 passed 0 failed 1\n"));
    CHECK(std::filesystem::exists("port/hud_palette_diff.png"));
    CHECK(!std::filesystem::exists("port/hud_clear_diff.png"));

    // A region with fields missing, of no size or an anchor not known, and regions with --uniform-sides.
    for (const std::vector<std::string>& more :
         std::vector<std::vector<std::string>>{{"--region", "status,2,1,6"},
                                               {"--region", "status,2,1,0,3,left"},
                                               {"--region", "status,2,1,6,3,up"},
                                               {"--region", "bad/name,2,1,6,3,left"},
                                               {"--region", "status,2,1,6,3,left", "--uniform-sides"}}) {
        r = capture(plus(base, more));
        CHECK_EQ(r.status, 2);
        CHECK(contains(r.err, "usage: sl-capture dolphin"));
    }
}
