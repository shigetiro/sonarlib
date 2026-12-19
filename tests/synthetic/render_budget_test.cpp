// SPDX-License-Identifier: GPL-3.0-or-later
// The render module's CPU budgets for a tick of 5,000 draws: recording it,
// submitting it and the worker's preparation of it, and presenting it blended with the tick before; once with every
// draw in order and once with every draw order-independent, which sinks may batch; and each of those with plain
// materials and with classic ones, a combiner's, whose draws carry their combiner parameters as a port's do. The render
// stats split the costs by thread: the game thread's recording and submit, the worker's preparation and the present's
// own work, apart from any wait for the worker or, on the GPU sink, for the GPU. Then a paced run, the game thread
// ticking on a thread of its own while this thread presents faster, shows how often each side waits when the two
// overlap as in a game. Built twice: on the null sink, and as gpu_render_budget on the GPU sink, headless, where
// presenting also encodes and submits the frame, with the shader wait and specialized shaders on, as a player's run
// draws. Every build measures and prints the medians; only a build configured with SONAR_PERF_BUDGETS, the reference
// machine profile, fails when one is exceeded. gpu_render_budget also prints what the sink encodes a present, the
// draws, draw calls, bindings and uniform pushes in sl_render_stats, and checks the draws, draw calls, buffer and
// storage buffer bindings and uniform pushes; that every classic draw is drawn by the specialized shaders, none by
// the general one, and no pipeline is made over the timed presents, the ubershader and blocking-compile rows; and it
// prints the presents that waited for the GPU, and how long.
#include <sonar/base/math.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#ifndef SL_TEST_ENFORCE_BUDGETS
#define SL_TEST_ENFORCE_BUDGETS 0
#endif
#ifndef SL_TEST_SINK
#define SL_TEST_SINK SL_RENDER_SINK_NULL
#endif

namespace {

using sonar::Mat34;
using Clock = std::chrono::steady_clock;

// Draw i is in view i % 4 with mesh i % 64 and material (i / 7) % 32: the pair repeats every 448 draws and is
// different for each within them, each pair in one view, so order-independent draws make 448 batches of at most 12.
constexpr uint32_t draws = 5000;
constexpr uint32_t views = 4;
constexpr uint32_t meshes = 64;
constexpr uint32_t materials = 32;
constexpr uint32_t warm_up = 16;
constexpr uint32_t samples = 101;
constexpr uint32_t paced_ticks = 60;
constexpr auto tick_period = std::chrono::microseconds(16667);   // 60 Hz
constexpr auto present_period = std::chrono::microseconds(4167); // 240 Hz

constexpr double record_budget_ms = 2.0;
constexpr double present_budget_ms = 1.5;

const sl_vertex_attribute attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
    {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
};

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double ms_of(uint64_t ns) { return static_cast<double>(ns) / 1e6; }

double median(double* values, uint32_t count) {
    std::nth_element(values, values + count / 2, values + count);
    return values[count / 2];
}

sl_render_stats render_stats() {
    sl_render_stats s;
    sl_render_get_stats(&s);
    return s;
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

// A material set: plain, or classic with each material's draws given their own parameters.
struct Materials {
    sl_material material[materials];
    sl_combiner_params params[materials];
    bool classic;
};

void record(const Mat34* world, const sl_mesh* mesh, const Materials& set, uint32_t flags) {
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
        desc.material = set.material[(i / 7) % materials];
        if (set.classic)
            desc.combiner_params = &set.params[(i / 7) % materials];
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
    init.app_name = "render-budget";
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_TEST_SINK;
    desc.max_draws = draws;
    desc.max_xforms = draws;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    // Each classic draw by its specialized pipeline, made at the warm-up's first submit, as the GPU sink draws a
    // player's.
    if constexpr (SL_TEST_SINK == SL_RENDER_SINK_GPU) {
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    }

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
    // One stage: the konst color times the rasterized color.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.color = {SL_CC_ZERO, SL_CC_KONST,   SL_CC_RASC, SL_CC_ZERO, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.texture = SL_COMBINER_NO_TEXTURE;
    stage.channel = SL_COLOR0A0;
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    static Materials sets[2];
    for (uint32_t c = 0; c < 2; ++c) {
        sets[c].classic = c == 1;
        for (uint32_t m = 0; m < materials; ++m) {
            sl_material_desc md{};
            md.combiner = sets[c].classic ? &combiner : nullptr;
            sets[c].material[m] = sl_material_create(&md);
            REQUIRE(sets[c].material[m].id != 0);
            sets[c].params[m] = sl_combiner_params{};
            for (uint32_t ch = 0; ch < 4; ++ch)
                sets[c].params[m].konst[0][ch] = static_cast<int16_t>(8 * m + ch);
        }
    }

    static Mat34 world[draws];
    uint32_t tick = 0;
    for (uint32_t run = 0; run < 4; ++run) {
        const Materials& set = sets[run / 2];
        const uint32_t flags = run % 2 ? SL_DRAW_ORDER_INDEPENDENT : 0u;
        const char* kind = flags ? "order-independent" : "in order";
        const char* materials_kind = set.classic ? "classic" : "plain";
        for (uint32_t n = 0; n < warm_up; ++n, ++tick) {
            place(tick, world);
            record(world, mesh, set, flags);
            CHECK_EQ(sl_render_present(0.5f), SL_OK);
        }
        // Each present straight after its submit, so it waits for the worker almost every time; the stats tell the
        // wait apart from the present's own work.
        double record_ms[samples], prepare_ms[samples], total_ms[samples], own_ms[samples], wait_ms[samples];
        uint32_t waited = 0;
        uint64_t gpu_waits = 0, gpu_wait_ns = 0;
        // What the GPU sink encoded for the presents' draws: draws, draw calls, then pipeline, buffer, texture and
        // storage buffer bindings, and uniform pushes.
        uint64_t encoded[7] = {};
        for (uint32_t n = 0; n < samples; ++n, ++tick) {
            place(tick, world);
            const sl_render_stats before = render_stats();
            Clock::time_point start = Clock::now();
            record(world, mesh, set, flags);
            record_ms[n] = ms_since(start);
            // The first present after a submit is the costly one: it matches the new frame against the one before.
            sl_resolved_frame out;
            start = Clock::now();
            CHECK_EQ(sl_render_present_resolved(0.5f, &out), SL_OK);
            const double present_ms = ms_since(start);
            CHECK_EQ(out.previous_serial + 1, out.serial);
            const sl_render_stats after = render_stats();
            prepare_ms[n] = ms_of(after.prepare_ns - before.prepare_ns);
            wait_ms[n] = ms_of(after.present_wait_ns - before.present_wait_ns);
            own_ms[n] = present_ms - wait_ms[n] - ms_of(after.gpu_wait_ns - before.gpu_wait_ns);
            gpu_waits += after.gpu_waits - before.gpu_waits;
            gpu_wait_ns += after.gpu_wait_ns - before.gpu_wait_ns;
            total_ms[n] = record_ms[n] + prepare_ms[n];
            waited += static_cast<uint32_t>(after.present_waits - before.present_waits);
            const uint64_t counts[7] = {after.draws - before.draws,
                                        after.draw_calls - before.draw_calls,
                                        after.pipeline_binds - before.pipeline_binds,
                                        after.buffer_binds - before.buffer_binds,
                                        after.texture_binds - before.texture_binds,
                                        after.storage_binds - before.storage_binds,
                                        after.uniform_pushes - before.uniform_pushes};
            for (uint32_t c = 0; c < 7; ++c)
                encoded[c] += counts[c];
            // Each draw drawn once, each view's by one indirect call, in order and batched, since they share a
            // pipeline, the vertex and index buffers and, with classic materials, a texture; each view binding one
            // vertex and one index buffer, which its meshes share, and its records to both stages, with nothing
            // pushed.
            // Every classic draw by the specialized shaders, and no pipeline made: the ubershader and blocking-compile
            // rows.
            if constexpr (SL_TEST_SINK == SL_RENDER_SINK_GPU) {
                CHECK_EQ(counts[0], uint64_t{draws});
                CHECK_EQ(counts[1], uint64_t{views});
                CHECK_EQ(counts[3], uint64_t{8});
                CHECK_EQ(counts[5], uint64_t{8});
                CHECK_EQ(counts[6], uint64_t{0});
                CHECK_EQ(after.draws_specialized - before.draws_specialized, set.classic ? uint64_t{draws} : 0u);
                CHECK_EQ(after.draws_unspecialized, before.draws_unspecialized);
                CHECK_EQ(after.pipelines, before.pipelines);
                CHECK_EQ(after.pipelines_specialized, before.pipelines_specialized);
            }
        }
        const double recorded = median(record_ms, samples);
        const double total = median(total_ms, samples);
        const double own = median(own_ms, samples);
        std::printf("  %u draws %s, %s materials, present after each submit:\n", draws, kind, materials_kind);
        std::printf("    game thread, record and submit: %.3f ms median\n", recorded);
        std::printf("    worker, prepare: %.3f ms median\n", median(prepare_ms, samples));
        std::printf("    record, submit and prepare: %.3f ms median (budget %.1f ms)\n", total, record_budget_ms);
        std::printf("    present, its own work: %.3f ms median (budget %.1f ms)\n", own, present_budget_ms);
        std::printf("    present, waiting for the worker: %u of %u presents, %.3f ms median\n", waited, samples,
                    median(wait_ms, samples));
        if constexpr (SL_TEST_SINK == SL_RENDER_SINK_GPU) {
            const auto per_present = [&](uint32_t c) {
                return static_cast<double>(encoded[c]) / static_cast<double>(samples);
            };
            std::printf(
                "    present, encoded: %.1f draws in %.1f draw calls; bindings: %.1f pipeline, %.1f buffer, %.1f "
                "texture, %.1f storage; %.1f uniform pushes\n",
                per_present(0), per_present(1), per_present(2), per_present(3), per_present(4), per_present(5),
                per_present(6));
            std::printf("    present, waiting for the GPU: %llu of %u presents, %.3f ms in all\n",
                        static_cast<unsigned long long>(gpu_waits), samples, ms_of(gpu_wait_ns));
        }
        if constexpr (SL_TEST_ENFORCE_BUDGETS != 0) {
            CHECK(total < record_budget_ms);
            CHECK(own < present_budget_ms);
        }
    }
    // Each present waited for every frame before the next begin, so no begin found its slot's frame unprepared.
    CHECK_EQ(render_stats().begin_waits, uint64_t{0});

    // Paced: the game thread ticks at 60 Hz on a thread of its own, the presenter at 240 Hz on this one, blending
    // by the time since the last submit as a game's presenter does. Both threads and the worker sleep between their
    // bursts of work, so on a host that clocks idle cores down, the times here are its power management's as much
    // as the library's, and only the waits are held to anything.
    for (const uint32_t flags : {0u, uint32_t{SL_DRAW_ORDER_INDEPENDENT}}) {
        const char* kind = flags ? "order-independent" : "in order";
        const Materials& set = sets[1];
        const sl_render_stats before = render_stats();
        static double record_ms[paced_ticks];
        std::atomic<int64_t> submitted_at{0}; // steady clock ns of the last submit
        std::atomic<bool> running{true};
        std::thread game([&] {
            Clock::time_point next = Clock::now();
            for (uint32_t n = 0; n < paced_ticks; ++n, ++tick) {
                place(tick, world);
                const Clock::time_point start = Clock::now();
                record(world, mesh, set, flags);
                record_ms[n] = ms_since(start);
                submitted_at.store(Clock::now().time_since_epoch().count(), std::memory_order_release);
                next += tick_period;
                std::this_thread::sleep_until(next);
            }
            running.store(false, std::memory_order_release);
        });
        static double present_ms[paced_ticks * 8];
        uint32_t presents = 0;
        Clock::time_point next = Clock::now();
        while (running.load(std::memory_order_acquire) && presents < paced_ticks * 8) {
            next += present_period;
            std::this_thread::sleep_until(next);
            const Clock::duration since(Clock::now().time_since_epoch().count() -
                                        submitted_at.load(std::memory_order_acquire));
            const float alpha =
                std::min(1.0f, std::chrono::duration<float>(since) / std::chrono::duration<float>(tick_period));
            const Clock::time_point start = Clock::now();
            const sl_result r = sl_render_present(alpha);
            CHECK_EQ(r, SL_OK);
            present_ms[presents++] = ms_since(start);
        }
        game.join();
        const sl_render_stats after = render_stats();
        const uint64_t present_waits = after.present_waits - before.present_waits;
        const uint64_t begin_waits = after.begin_waits - before.begin_waits;
        std::printf("  %u draws %s, classic materials, paced at 60 Hz, presented at 240 Hz:\n", draws, kind);
        std::printf("    game thread, record and submit: %.3f ms median\n", median(record_ms, paced_ticks));
        std::printf("    worker, prepare: %.3f ms a frame\n",
                    ms_of(after.prepare_ns - before.prepare_ns) /
                        static_cast<double>(after.frames_submitted - before.frames_submitted));
        std::printf("    present: %.3f ms median, %u presents\n", median(present_ms, presents), presents);
        std::printf("    presents waiting for the worker: %llu, %.3f ms in all\n",
                    static_cast<unsigned long long>(present_waits),
                    ms_of(after.present_wait_ns - before.present_wait_ns));
        std::printf("    begins waiting for the worker: %llu, %.3f ms in all\n",
                    static_cast<unsigned long long>(begin_waits), ms_of(after.begin_wait_ns - before.begin_wait_ns));
        if constexpr (SL_TEST_SINK == SL_RENDER_SINK_GPU)
            std::printf("    presents waiting for the GPU: %llu, %.3f ms in all\n",
                        static_cast<unsigned long long>(after.gpu_waits - before.gpu_waits),
                        ms_of(after.gpu_wait_ns - before.gpu_wait_ns));
        // A begin takes a slot whose frame was submitted two ticks before or earlier.
        if constexpr (SL_TEST_ENFORCE_BUDGETS != 0)
            CHECK_EQ(begin_waits, uint64_t{0});
    }

    sl_render_stats stats;
    sl_render_get_stats(&stats);
    CHECK_EQ(stats.problems, uint64_t{0});
    CHECK_EQ(stats.overflows, uint64_t{0});

    sl_shutdown();
}
