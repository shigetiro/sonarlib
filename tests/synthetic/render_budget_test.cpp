// The render module's CPU budgets (validation.md, Performance budgets): recording and submitting a tick of 5,000
// draws, and presenting it blended with the tick before, which first waits for a worker to finish preparing it;
// once with every draw in order and once with every draw order-independent, which sinks may batch. Built twice: on
// the null sink, and as gpu_render_budget on the GPU sink, headless, where presenting also encodes and submits the
// frame. Every build measures and prints the medians; only a build configured with SONAR_PERF_BUDGETS, the
// reference machine profile, fails when one is exceeded.
#include <sonar/base/math.hpp>
#include <sonar/render.h>

#include "sl_test.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

#ifndef SL_TEST_ENFORCE_BUDGETS
#define SL_TEST_ENFORCE_BUDGETS 0
#endif
#ifndef SL_TEST_SINK
#define SL_TEST_SINK SL_RENDER_SINK_NULL
#endif

namespace {

using sonar::Mat34;
using Clock = std::chrono::steady_clock;

constexpr uint32_t draws = 5000;
constexpr uint32_t views = 4;
constexpr uint32_t meshes = 64;
constexpr uint32_t materials = 32;
constexpr uint32_t warm_up = 16;
constexpr uint32_t samples = 101;

constexpr double record_budget_ms = 2.0;
constexpr double present_budget_ms = 1.5;

const sl_vertex_attribute attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
    {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
};

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double median(double* values, uint32_t count) {
    std::nth_element(values, values + count / 2, values + count);
    return values[count / 2];
}

// One tick of a busy scene: every object moves and turns a little, so each transform matches and blends. Computed
// before the clock starts: the budget is the library's, not the game's.
void place(uint32_t tick, Mat34* world) {
    const float t = static_cast<float>(tick);
    for (uint32_t i = 0; i < draws; ++i) {
        world[i] = Mat34::from_axis_angle({0.0f, 1.0f, 0.0f}, 0.01f * t + 0.001f * static_cast<float>(i));
        world[i].set_column(3, {static_cast<float>(i % 100) + 0.05f * t, 0.0f, static_cast<float>(i / 100)});
    }
}

void record(const Mat34* world, const sl_mesh* mesh, const sl_material* material, uint32_t flags) {
    sl_frame* f = sl_frame_begin();
    REQUIRE(f);
    sl_view view[views];
    for (uint32_t v = 0; v < views; ++v) {
        sl_view_desc desc{};
        desc.camera.view = Mat34{};
        desc.camera.projection = sonar::Mat44{};
        desc.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
        desc.id = v + 1;
        view[v] = sl_frame_view(f, &desc);
    }
    for (uint32_t i = 0; i < draws; ++i) {
        sl_owner_begin(f, i + 1);
        const sl_xform x = sl_xform_set(f, 0, &world[i], 0);
        sl_draw_desc desc{};
        desc.mesh = mesh[i % meshes];
        desc.material = material[(i / 7) % materials];
        desc.xforms = &x;
        desc.xform_count = 1;
        desc.color = {1.0f, 1.0f, 1.0f, 1.0f};
        desc.flags = flags;
        CHECK_EQ(sl_frame_draw(f, view[i % views], &desc), SL_OK);
        sl_owner_end(f);
    }
    CHECK_EQ(sl_frame_submit(f), SL_OK);
}

} // namespace

TEST_CASE("recording a tick and presenting a blended frame of 5,000 draws stay within budget") {
    sl_init_desc init{};
    init.api_version = SL_API_VERSION;
    init.app_name = "render-budget";
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_TEST_SINK;
    desc.max_draws = draws;
    desc.max_xforms = draws;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);

    sl_mesh mesh[meshes];
    for (sl_mesh& m : mesh) {
        sl_mesh_desc md{};
        md.vertex_count = 24;
        md.vertex_stride = 24;
        md.attributes = attributes;
        md.attribute_count = 2;
        md.index_count = 36;
        md.index_format = SL_INDEX_U16;
        m = sl_mesh_create(&md);
        REQUIRE(m.id != 0);
    }
    sl_material material[materials];
    for (sl_material& m : material) {
        const sl_material_desc md{};
        m = sl_material_create(&md);
        REQUIRE(m.id != 0);
    }

    static Mat34 world[draws];
    uint32_t tick = 0;
    for (const uint32_t flags : {0u, uint32_t{SL_DRAW_ORDER_INDEPENDENT}}) {
        for (uint32_t n = 0; n < warm_up; ++n, ++tick) {
            place(tick, world);
            record(world, mesh, material, flags);
            CHECK_EQ(sl_render_present(0.5f, nullptr), SL_OK);
        }
        double record_ms[samples], present_ms[samples];
        for (uint32_t n = 0; n < samples; ++n, ++tick) {
            place(tick, world);
            Clock::time_point start = Clock::now();
            record(world, mesh, material, flags);
            record_ms[n] = ms_since(start);
            // The first present after a submit is the costly one: it matches the new frame against the one before.
            sl_resolved_frame out;
            start = Clock::now();
            CHECK_EQ(sl_render_present(0.5f, &out), SL_OK);
            present_ms[n] = ms_since(start);
            CHECK_EQ(out.previous_serial + 1, out.serial);
        }

        const double recorded = median(record_ms, samples);
        const double presented = median(present_ms, samples);
        const char* kind = flags ? "order-independent" : "in order";
        std::printf("  record and submit, %u draws %s: %.3f ms median (budget %.1f ms)\n", draws, kind, recorded,
                    record_budget_ms);
        std::printf("  present and blend, %u draws %s: %.3f ms median (budget %.1f ms)\n", draws, kind, presented,
                    present_budget_ms);
        if (SL_TEST_ENFORCE_BUDGETS) {
            CHECK(recorded < record_budget_ms);
            CHECK(presented < present_budget_ms);
        }
    }

    sl_render_stats stats;
    sl_render_get_stats(&stats);
    CHECK_EQ(stats.problems, uint64_t{0});
    CHECK_EQ(stats.overflows, uint64_t{0});

    sl_shutdown();
}
