// SPDX-License-Identifier: GPL-3.0-or-later
// The timestamp tool's analysis (tools/gpu_timestamps/gpu_timestamps.py): analyze on the fixed rows and fps lines in
// tests/data/gpu_timestamps/ gives the figures worked out by hand below.
//
// The rows start at T0 = 1794000000000000077 ns, a stamp of NVIDIA's Unix-epoch clock that a double would round to
// 256 ns, so each figure holds only if the analysis keeps exact integers. Twenty frames' rows, a millisecond apart:
//   - ac_port: 110 us each, but the 13th and the 20th (k = 12, 19), 1 ms;
//   - sonar-job-0: 4 us each, but the 20th, 1 ms;
//   - OSThread: one row of 0.4 us at T0 + 10.5 ms;
//   - and rows that are not counted: a start of 0, an end before its start, a duration of 10^8 ns, five fields and a
//     field that is not a number.
// Every thread's span is T0 to T0 + 20 ms, so the window is the rows starting from T0 + 8 ms up to T0 + 19 ms: k = 8
// to 18, 11 rows of each of the two threads, and OSThread's. Alone, OSThread's one row starts before its own window.
//   - ac_port alone: 10 of 110 us and one of 1 ms. The longest 2/5 (from index 11 * 3 / 5 = 6) has the median 110,
//     so the limit is 330 us and the 1 ms row is dropped: 1.1 ms over 11 ms is 10.00%, 1000.0 us a frame at 100 fps.
//   - sonar-job-0 alone: 11 of 4 us, the limit 12 us: 44 us over 11 ms is 0.40%, 40.0 us a frame.
//   - every thread: 23 rows, the longest 2/5 from index 13, median 110 again, so the same row is dropped:
//     1144.4 us over 11 ms is 10.40%, 1040.4 us a frame.
// The fps lines from tick 700 are 100, 101 and 99, so fps is 100; from tick 0, 90 too, so 99.5. By frames, every row
// counts: of all 41 the limit is again 330 us, the three of 1 ms are dropped, and 2056.4 us over 200 frames is
// 10.3 us a frame. scales runs measured_run.py beside them in place of the port, which writes the same rows and prints
// a play line holding "refused-frames 0" before its measure line's "frames 200", so every run gives those figures.
#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <cstdlib>
#include <string>

#ifndef SL_TEST_PYTHON
#error "SL_TEST_PYTHON must name Python 3"
#endif
#ifndef SL_TEST_GPU_TIMESTAMPS
#error "SL_TEST_GPU_TIMESTAMPS must name tools/gpu_timestamps/gpu_timestamps.py"
#endif
#ifndef SL_TEST_DATA_DIR
#error "SL_TEST_DATA_DIR must name tests/data/gpu_timestamps"
#endif

using sonar::test::read_host_file;
using sonar::test::TempDir;

namespace {

std::string quoted(const std::string& text) { return "\"" + text + "\""; }

struct Run {
    int status = 0;
    std::string out;
    std::string err;
};

// analyze on the fixture's rows with the given options.
Run analyze(const TempDir& tmp, const std::string& options) {
    const std::string data = SL_TEST_DATA_DIR;
    const std::string out = tmp / "analyze.out";
    const std::string err = tmp / "analyze.err";
    const std::string command = quoted(SL_TEST_PYTHON) + " -I " + quoted(SL_TEST_GPU_TIMESTAMPS) + " analyze " +
                                quoted(data + "/rows.txt") + " " + options + " > " + quoted(out) + " 2> " + quoted(err);
    Run run;
    run.status = std::system(command.c_str());
    run.out = read_host_file(out);
    run.err = read_host_file(err);
    return run;
}

// scales at render scales 1 and 3, a run each, of measured_run.py.
Run scales(const TempDir& tmp) {
    const std::string data = SL_TEST_DATA_DIR;
    const std::string out = tmp / "scales.out";
    const std::string err = tmp / "scales.err";
    const std::string command = quoted(SL_TEST_PYTHON) + " -I " + quoted(SL_TEST_GPU_TIMESTAMPS) +
                                " scales --scales 1,3 --runs 1 --work " + quoted(tmp / "work") + " -- " +
                                quoted(SL_TEST_PYTHON) + " -I " + quoted(data + "/measured_run.py") + " {scale} > " +
                                quoted(out) + " 2> " + quoted(err);
    Run run;
    run.status = std::system(command.c_str());
    run.out = read_host_file(out);
    run.err = read_host_file(err);
    return run;
}

std::string fps_lines() { return "--fps-lines " + quoted(std::string(SL_TEST_DATA_DIR) + "/fps.txt"); }

} // namespace

TEST_CASE("every thread counted, then each thread alone, by the window and fps from a tick") {
    TempDir tmp("every");
    const Run run = analyze(tmp, fps_lines() + " --from-tick 700");
    CHECK_EQ(run.status, 0);
    CHECK_EQ(
        run.out,
        std::string("fps 100.0\n"
                    "  all threads  rows 41  window 23  GPU/frame 1040.4 us  GPU share 10.40%  dropped 1 > 330.0 us\n"
                    "    OSThread  rows 1  window 0\n"
                    "    ac_port  rows 20  window 11  GPU/frame 1000.0 us  GPU share 10.00%  dropped 1 > 330.0 us\n"
                    "    sonar-job-0  rows 20  window 11  GPU/frame 40.0 us  GPU share 0.40%  dropped 0 > 12.0 us\n"));
}

TEST_CASE("fps lines from tick 0 count the first second's too") {
    TempDir tmp("from_zero");
    const Run run = analyze(tmp, fps_lines());
    CHECK_EQ(run.status, 0);
    CHECK_EQ(
        run.out,
        std::string("fps 99.5\n"
                    "  all threads  rows 41  window 23  GPU/frame 1045.6 us  GPU share 10.40%  dropped 1 > 330.0 us\n"
                    "    OSThread  rows 1  window 0\n"
                    "    ac_port  rows 20  window 11  GPU/frame 1005.0 us  GPU share 10.00%  dropped 1 > 330.0 us\n"
                    "    sonar-job-0  rows 20  window 11  GPU/frame 40.2 us  GPU share 0.40%  dropped 0 > 12.0 us\n"));
}

TEST_CASE("--threads counts the threads a prefix names, and one thread's figures are its line alone") {
    TempDir tmp("threads");
    Run run = analyze(tmp, fps_lines() + " --from-tick 700 --threads ac_port");
    CHECK_EQ(run.status, 0);
    CHECK_EQ(run.out, std::string("fps 100.0\n"
                                  "  threads ac_port  rows 20  window 11  GPU/frame 1000.0 us  GPU share 10.00%  "
                                  "dropped 1 > 330.0 us\n"));
    run = analyze(tmp, fps_lines() + " --from-tick 700 --threads sonar-job,ac_port");
    CHECK_EQ(run.status, 0);
    CHECK_EQ(
        run.out,
        std::string("fps 100.0\n"
                    "  threads sonar-job,ac_port  rows 40  window 22  GPU/frame 1040.0 us  GPU share 10.40%  "
                    "dropped 1 > 330.0 us\n"
                    "    ac_port  rows 20  window 11  GPU/frame 1000.0 us  GPU share 10.00%  dropped 1 > 330.0 us\n"
                    "    sonar-job-0  rows 20  window 11  GPU/frame 40.0 us  GPU share 0.40%  dropped 0 > 12.0 us\n"));
}

TEST_CASE("a measured run's figures count every row over its frames") {
    TempDir tmp("frames");
    const Run run = analyze(tmp, "--frames 200");
    CHECK_EQ(run.status, 0);
    CHECK_EQ(run.out, std::string("frames 200\n"
                                  "  all threads  rows 41  GPU/frame 10.3 us  dropped 3 > 330.0 us\n"
                                  "    OSThread  rows 1  GPU/frame 0.0 us  dropped 0 > 1.2 us\n"
                                  "    ac_port  rows 20  GPU/frame 9.9 us  dropped 2 > 330.0 us\n"
                                  "    sonar-job-0  rows 20  GPU/frame 0.4 us  dropped 1 > 12.0 us\n"));
}

TEST_CASE("analyze refuses without fps lines or frames, and fps lines with none from the tick") {
    TempDir tmp("refused");
    Run run = analyze(tmp, "");
    CHECK(run.status != 0);
    CHECK_EQ(run.err, std::string("gpu_timestamps: analyze needs --fps-lines or --frames\n"));
    run = analyze(tmp, fps_lines() + " --from-tick 901");
    CHECK(run.status != 0);
    CHECK_EQ(run.err,
             "gpu_timestamps: " + std::string(SL_TEST_DATA_DIR) + "/fps.txt holds no fps line from tick 901\n");
}

TEST_CASE("scales reads a measured run's frames from its measure line, not from a word that ends in frames") {
    TempDir tmp("scales");
    const Run run = scales(tmp);
    CHECK_EQ(run.status, 0);
    CHECK_EQ(run.err, std::string());
    CHECK_EQ(run.out.rfind("scale 1  0.307 Mpx  frames 200  ", 0), size_t{0});
    CHECK(run.out.find("\nscale 3  2.765 Mpx  frames 200  ") != std::string::npos);
    const size_t summary = run.out.find("\nall threads:\n");
    CHECK(summary != std::string::npos);
    if (summary == std::string::npos)
        return;
    CHECK_EQ(run.out.substr(summary), std::string("\nall threads:\n"
                                                  "  scale 1  0.307 Mpx  GPU/frame 10.3 us, mean 10.3\n"
                                                  "  scale 3  2.765 Mpx  GPU/frame 10.3 us, mean 10.3\n"
                                                  "  per million pixels 0.0 us, fixed 10.3 us (scale to scale: 0.0)\n"
                                                  "\nOSThread:\n"
                                                  "  scale 1  0.307 Mpx  GPU/frame 0.0 us, mean 0.0\n"
                                                  "  scale 3  2.765 Mpx  GPU/frame 0.0 us, mean 0.0\n"
                                                  "  per million pixels 0.0 us, fixed 0.0 us (scale to scale: 0.0)\n"
                                                  "\nac_port:\n"
                                                  "  scale 1  0.307 Mpx  GPU/frame 9.9 us, mean 9.9\n"
                                                  "  scale 3  2.765 Mpx  GPU/frame 9.9 us, mean 9.9\n"
                                                  "  per million pixels 0.0 us, fixed 9.9 us (scale to scale: 0.0)\n"
                                                  "\nsonar-job-0:\n"
                                                  "  scale 1  0.307 Mpx  GPU/frame 0.4 us, mean 0.4\n"
                                                  "  scale 3  2.765 Mpx  GPU/frame 0.4 us, mean 0.4\n"
                                                  "  per million pixels 0.0 us, fixed 0.4 us (scale to scale: 0.0)\n"));
}
