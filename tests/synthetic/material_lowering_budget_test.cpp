// SPDX-License-Identifier: GPL-3.0-or-later
// material_lowering_budget: lowering and writing both modules of the largest record
// in the lowering tests' corpus (material_records.hpp), the record whose programs have the most instructions, takes
// at most 1 ms on the reference host. Every build prints the median and the instruction counts; only a build
// configured with SONAR_PERF_BUDGETS fails when the median is over.
#include "material_records.hpp"

#include "sl_test.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

#ifndef SL_TEST_ENFORCE_BUDGETS
#define SL_TEST_ENFORCE_BUDGETS 0
#endif

namespace {

using namespace sonar::render;
using namespace sonar::render::test;
using Clock = std::chrono::steady_clock;

constexpr uint32_t warm_up = 8;
constexpr uint32_t samples = 101;
constexpr double budget_ms = 1.0;

TEST_CASE("lowering and writing the largest record") {
    const std::vector<Lowered> cases = corpus();
    size_t largest = 0, most = 0, vertex_count = 0, fragment_count = 0;
    for (size_t i = 0; i < cases.size(); ++i) {
        LoweredPrograms programs;
        REQUIRE_EQ(lower_programs(cases[i].special, cases[i].variant, &programs, nullptr), SL_OK);
        const size_t count = programs.vertex.instructions().size() + programs.fragment.instructions().size();
        if (count > most) {
            most = count;
            largest = i;
            vertex_count = programs.vertex.instructions().size();
            fragment_count = programs.fragment.instructions().size();
        }
    }
    const Lowered& c = cases[largest];
    std::vector<double> times;
    size_t words = 0;
    for (uint32_t k = 0; k < warm_up + samples; ++k) {
        LoweredShaders shaders;
        const Clock::time_point start = Clock::now();
        const sl_result result = lower_material(c.special, c.variant, &shaders, nullptr);
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        REQUIRE_EQ(result, SL_OK);
        words = shaders.vertex.words.size() + shaders.fragment.words.size();
        if (k >= warm_up) {
            times.push_back(ms);
        }
    }
    std::sort(times.begin(), times.end());
    const double median = times[times.size() / 2];
    std::printf("  largest of %zu: %s, vertex %zu and fragment %zu instructions, %zu words\n", cases.size(),
                c.name.c_str(), vertex_count, fragment_count, words);
    std::printf("  lowering and writing: median %.3f ms, fastest %.3f, slowest %.3f (budget %.1f%s)\n", median,
                times.front(), times.back(), budget_ms, SL_TEST_ENFORCE_BUDGETS ? "" : ", not enforced");
    if constexpr (SL_TEST_ENFORCE_BUDGETS != 0) {
        CHECK(median <= budget_ms);
    }
}

} // namespace
