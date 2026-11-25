// SPDX-License-Identifier: GPL-3.0-or-later
// Dynamic resolution's numbers: the drawn size, the clock's polls, spans and reports, and the controller against
// reports of the tests' own, with its two cases worked by hand.
#include "render/dynamic_resolution.hpp"

#include "sl_test.hpp"

#include <cstdint>

using sonar::render::ResolutionController;

namespace {

constexpr uint64_t target = 16000; // H 15000, A 13000, L 11000

// Feeds `count` reports of `ns` at the controller's own scale and ceiling; returns how many changed it.
uint32_t feed(ResolutionController& c, uint64_t ns, uint32_t count, uint64_t t = target) {
    uint32_t changes = 0;
    for (uint32_t i = 0; i < count; ++i)
        changes += c.report(ns, t, c.scale(), c.ceiling(), false);
    return changes;
}

} // namespace

TEST_CASE("dynamic resolution: the drawn size, nearest pixel, halves up") {
    using sonar::render::drawn_pixels;
    CHECK_EQ(drawn_pixels(640, 24), 960u);
    CHECK_EQ(drawn_pixels(480, 24), 720u);
    CHECK_EQ(drawn_pixels(640, 20), 800u);
    CHECK_EQ(drawn_pixels(854, 20), 1068u); // 1067.5
    CHECK_EQ(drawn_pixels(640, 16), 640u);
    CHECK_EQ(drawn_pixels(640, 32), 1280u);
    CHECK_EQ(drawn_pixels(1, 17), 1u); // 1.0625
    CHECK_EQ(drawn_pixels(8, 17), 9u); // 8.5
    CHECK_EQ(drawn_pixels(7, 17), 7u); // 7.4375
}

TEST_CASE("dynamic resolution: the clock polls a 32nd of the target apart, and waits after 8 targets") {
    using sonar::render::poll_interval_ns;
    using sonar::render::poll_span_ns;
    using sonar::render::resolution_target_most;
    CHECK_EQ(poll_interval_ns(16'000'000), uint64_t{500'000});
    CHECK_EQ(poll_interval_ns(1'000), uint64_t{50'000});            // at least 50 us
    CHECK_EQ(poll_interval_ns(1'000'000'000), uint64_t{1'000'000}); // at most 1 ms
    CHECK_EQ(poll_span_ns(16'000'000), uint64_t{128'000'000});
    CHECK_EQ(poll_span_ns(1'000), uint64_t{100'000'000}); // at least 100 ms
    CHECK_EQ(poll_span_ns(resolution_target_most), uint64_t{80'000'000'000});
    CHECK_EQ(poll_span_ns(UINT64_MAX), uint64_t{80'000'000'000}); // the target taken as at most 10 s
}

TEST_CASE("dynamic resolution: a fence signaled midway between the polls that found it not done and done") {
    using sonar::render::signaled_ns;
    CHECK_EQ(signaled_ns(1000, 3000), uint64_t{2000});
    CHECK_EQ(signaled_ns(1000, 1001), uint64_t{1000});
    CHECK_EQ(signaled_ns(7, 7), uint64_t{7});
}

TEST_CASE("dynamic resolution: spans start at the later of their start and the span before's end") {
    using sonar::render::span_ns;
    CHECK_EQ(span_ns(100, 50, 300), uint64_t{200});  // the GPU idle before the start is not counted
    CHECK_EQ(span_ns(100, 180, 300), uint64_t{120}); // overlapping the span before: from its end
    CHECK_EQ(span_ns(100, 300, 300), uint64_t{0});
    CHECK_EQ(span_ns(100, 400, 300), uint64_t{0});
    CHECK_EQ(span_ns(0, 0, 0), uint64_t{0});
}

TEST_CASE("dynamic resolution: a present's time counts the window's present to an eighth of the target") {
    using sonar::render::present_ns;
    CHECK_EQ(present_ns(5000, 1000, 16000), uint64_t{6000});
    CHECK_EQ(present_ns(5000, 2000, 16000), uint64_t{7000});
    CHECK_EQ(present_ns(5000, 9000, 16000), uint64_t{7000});
    CHECK_EQ(present_ns(5000, 0, 16000), uint64_t{5000});
}

TEST_CASE("dynamic resolution: the largest fitting scale") {
    using sonar::render::fitting_scale;
    CHECK_EQ(fitting_scale(64, 13000, 20000, 64), 51u);
    CHECK_EQ(fitting_scale(32, 13000, 8000, 64), 40u);
    CHECK_EQ(fitting_scale(32, 13000, 0, 64), 64u); // a report of 0 fits anything
    CHECK_EQ(fitting_scale(32, 13000, 13000, 64), 32u);
}

TEST_CASE("dynamic resolution: the hand-worked lowering, 20000 and 18000 at 64 give 51") {
    ResolutionController c;
    c.start(64);
    CHECK_EQ(c.scale(), 64u);
    CHECK(!c.report(20000, target, 64, 64, false));
    CHECK(c.report(18000, target, 64, 64, false));
    CHECK_EQ(c.scale(), 51u);
}

TEST_CASE("dynamic resolution: the hand-worked raising, 32 reports with a most of 8000 at 32 give 40") {
    ResolutionController c;
    c.start(64);
    // Down to 32 first: 32^2 * m <= 64^2 * 13000 for m up to 52000, so two of 52000 land there.
    CHECK_EQ(feed(c, 52000, 2), 1u);
    REQUIRE_EQ(c.scale(), 32u);
    for (uint32_t i = 0; i < 31; ++i)
        CHECK(!c.report(i == 17 ? 8000 : 4000, target, 32, 64, false));
    CHECK_EQ(c.scale(), 32u);
    CHECK(c.report(6000, target, 32, 64, false));
    CHECK_EQ(c.scale(), 40u);
}

TEST_CASE("dynamic resolution: one report over H is not enough, and one between resets the run") {
    ResolutionController c;
    c.start(32);
    CHECK_EQ(feed(c, 15001, 1), 0u);
    CHECK_EQ(feed(c, 15000, 1), 0u); // H itself is between: resets
    CHECK_EQ(feed(c, 15001, 1), 0u);
    CHECK_EQ(c.scale(), 32u);
    CHECK_EQ(feed(c, 15001, 1), 1u);
    CHECK_EQ(c.scale(), 29u); // 29^2 * 15001 = 12615841 <= 1024 * 13000 = 13312000 < 30^2 * 15001
    // A report under L ends the run over H.
    CHECK_EQ(feed(c, 20000, 1), 0u);
    CHECK_EQ(feed(c, 100, 1), 0u);
    CHECK_EQ(feed(c, 20000, 1), 0u);
    CHECK_EQ(c.scale(), 29u);
}

TEST_CASE("dynamic resolution: 31 reports under L do not raise, and one between or over resets the run") {
    ResolutionController c;
    c.start(64);
    CHECK_EQ(feed(c, 100000, 2), 1u);
    REQUIRE_EQ(c.scale(), 23u); // 23^2 * 100000 = 52900000 <= 53248000 < 24^2 * 100000
    CHECK_EQ(feed(c, 10999, 31), 0u);
    CHECK_EQ(feed(c, 11000, 1), 0u); // L itself is between: resets
    CHECK_EQ(feed(c, 10999, 31), 0u);
    CHECK_EQ(feed(c, 15001, 1), 0u); // over H: resets the run under L
    CHECK_EQ(feed(c, 10999, 31), 0u);
    CHECK_EQ(c.scale(), 23u);
    // The 32nd: n' = 25 (625 * 10999 = 6874375 <= 529 * 13000 = 6877000 < 676 * 10999 = 7435324).
    CHECK_EQ(feed(c, 10999, 1), 1u);
    CHECK_EQ(c.scale(), 25u);
}

TEST_CASE("dynamic resolution: the floor at 16 and the ceiling held") {
    ResolutionController c;
    c.start(32);
    CHECK_EQ(feed(c, 1'000'000, 2), 1u);
    CHECK_EQ(c.scale(), 16u);
    CHECK_EQ(feed(c, 1'000'000, 10), 0u);
    CHECK_EQ(c.scale(), 16u);
    // Reports of 0 fit anything: the raise is held to the ceiling.
    CHECK_EQ(feed(c, 0, 32), 1u);
    CHECK_EQ(c.scale(), 32u);
    CHECK_EQ(feed(c, 0, 64), 0u);
    CHECK_EQ(c.scale(), 32u);
    // At a ceiling of 1x there is nothing to move.
    c.start(16);
    CHECK_EQ(feed(c, 1'000'000, 4), 0u);
    CHECK_EQ(feed(c, 0, 64), 0u);
    CHECK_EQ(c.scale(), 16u);
}

TEST_CASE("dynamic resolution: a run under L always fits at least one sixteenth more") {
    // The claim that n' >= n + 1 when M < L, over every target to 4096 ns and every scale below 16x, at the largest M
    // under L. (n + 1)^2 / n^2 is at most 1.129, and (L - 1) / A under 11/13 at any T.
    using sonar::render::fitting_scale;
    uint32_t short_of = 0;
    for (uint64_t t = 2; t <= 4096; ++t) {
        const uint64_t aim = t * 13 / 16, low = t * 11 / 16;
        if (!low)
            continue;
        for (uint32_t n = 16; n < 256; ++n)
            short_of += fitting_scale(n, aim, low - 1, 256) < n + 1;
    }
    CHECK_EQ(short_of, 0u);
    // Small targets round their thresholds down: T = 3 has A 2, L 2 and H 2, and a report of 1 at 16 gives 22
    // (22^2 * 1 = 484 <= 256 * 2 = 512 < 23^2).
    ResolutionController c;
    c.start(256);
    CHECK_EQ(feed(c, 1'000'000, 2, 3), 1u);
    REQUIRE_EQ(c.scale(), 16u);
    CHECK_EQ(feed(c, 1, 32, 3), 1u);
    CHECK_EQ(c.scale(), 22u);
}

TEST_CASE("dynamic resolution: reports at another scale or ceiling, and gaps, are passed over") {
    ResolutionController c;
    c.start(64);
    CHECK(!c.report(20000, target, 64, 64, false));
    CHECK(!c.report(20000, target, 63, 64, false)); // drawn at another scale
    CHECK(!c.report(20000, target, 64, 48, false)); // under another ceiling
    CHECK(!c.report(20000, target, 64, 64, true));  // a gap
    CHECK_EQ(c.scale(), 64u);
    // None of them ended the run: the next report at the scale is its second.
    CHECK(c.report(20000, target, 64, 64, false));
    CHECK_EQ(c.scale(), 51u);
    // Nor do they end a run under L.
    for (uint32_t i = 0; i < 31; ++i)
        CHECK(!c.report(5000, target, 51, 64, false));
    CHECK(!c.report(5000, target, 64, 64, false));
    CHECK(!c.report(5000, target, 51, 64, true));
    CHECK(c.report(5000, target, 51, 64, false));
    CHECK_EQ(c.scale(), 64u);
}

TEST_CASE("dynamic resolution: a change of ceiling restarts at it, its runs empty") {
    ResolutionController c;
    c.start(64);
    CHECK_EQ(feed(c, 20000, 2), 1u);
    CHECK_EQ(c.scale(), 51u);
    CHECK_EQ(feed(c, 20000, 1), 0u);
    c.start(48);
    CHECK_EQ(c.scale(), 48u);
    CHECK_EQ(c.ceiling(), 48u);
    CHECK_EQ(feed(c, 20000, 1), 0u); // the run before the restart is gone
    CHECK_EQ(c.scale(), 48u);
}

TEST_CASE("dynamic resolution: the bounds' largest values do not overflow") {
    using sonar::render::report_most;
    using sonar::render::resolution_target_most;
    ResolutionController c;
    c.start(256);
    // The most target and a report past the most: 256^2 * A = 65536 * 8125000000 < 2^64, and n'^2 * 2^40 too.
    CHECK_EQ(feed(c, ~uint64_t{0}, 2, resolution_target_most), 1u);
    // 256^2 * 8125000000 / 2^40 = 484.2..., so n' = 22.
    CHECK_EQ(c.scale(), 22u);
    // A target past the most is taken as the most.
    c.start(256);
    CHECK_EQ(feed(c, report_most, 2, ~uint64_t{0}), 1u);
    CHECK_EQ(c.scale(), 22u);
    // Reports of 1 ns under the most target raise from the floor to the ceiling in one step.
    c.start(256);
    CHECK_EQ(feed(c, report_most, 2, 1), 1u);
    CHECK_EQ(c.scale(), 16u);
    CHECK_EQ(feed(c, 1, 32, resolution_target_most), 1u);
    CHECK_EQ(c.scale(), 256u);
}
