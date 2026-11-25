// SPDX-License-Identifier: GPL-3.0-or-later
// Measured runs (measure.h) on the GPU sink, headless: a game thread submits frames and hands each over while the main
// thread presents and times it, then waits for the GPU to finish it. With no present rate each frame is presented once
// and its GPU work timed, none waiting in the present, render counts every present's draws, and the medians cover the
// first max_frames frames while counts, totals and maxima cover all. At a display's rate, on a deterministic runtime,
// each frame is presented at the display's times in its tick at the clock's alpha, the times passed are late, a frame
// from a tick before is held, a frame left no time is dropped, and snaps are counted once a pair. A frame waiting at a
// stop returns untimed, and each error of open, frame, serve and stats. Open turns the shader wait and specialized
// shaders on, so a classic draw measured is drawn specialized from its first present, and close leaves the switch on.
// Dynamic resolution holds a target the GPU misses at the render scale, counted in presents: it lowers the draw scale
// soon, holds it with few presents over, and raises it back once the target is loose. Needs a GPU, and for dynamic
// resolution one whose fence queries take no lock its submits take (gpu::Caps::query_beside_submit), as each of SDL
// 3.4's backends does.
#include <sonar/base/math.hpp>
#include <sonar/dev/measure.h>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

namespace {

using sonar::Mat34;
using sonar::Mat44;

constexpr uint32_t size = 64;
constexpr uint64_t ms = 1000000;
constexpr float pi = 3.14159265f;

class Library {
  public:
    explicit Library(sl_render_sink sink = SL_RENDER_SINK_GPU, uint32_t width = size, uint32_t height = size) {
        sl_init_desc init{};
        init.app_name = "gpu-measure-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = sink;
        desc.width = width;
        desc.height = height;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

sl_result open(uint32_t max_frames, sl_rate present_rate = {0, 0}) {
    const sl_measure_desc desc{max_frames, present_rate};
    return sl_measure_open(&desc);
}

sl_mesh make_rectangle(float half_width) {
    const float w = half_width;
    const float v[] = {-w, -1, 0.5f, w, -1, 0.5f, w, 1, 0.5f, -w, -1, 0.5f, w, 1, 0.5f, -w, 1, 0.5f};
    sl_mesh_desc mesh{};
    mesh.vertex_count = 6;
    mesh.vertex_stride = 12;
    static const sl_vertex_attribute position[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    mesh.attributes = position;
    mesh.attribute_count = 1;
    mesh.primitive = SL_PRIMITIVE_TRIANGLES;
    mesh.vertices = v;
    return sl_mesh_create(&mesh);
}

struct Resources {
    sl_mesh quad;  // the target
    sl_mesh strip; // 8 pixels wide and the target's height, about the origin
    sl_material opaque;
    sl_material classic; // one combiner stage, its output the konst color K0
    sl_combiner_params params{};
    Resources() {
        quad = make_rectangle(1.0f);
        REQUIRE(quad.id != 0);
        strip = make_rectangle(8.0f / static_cast<float>(size)); // 4 pixels each side
        REQUIRE(strip.id != 0);
        sl_material_desc material{};
        opaque = sl_material_create(&material);
        REQUIRE(opaque.id != 0);
        sl_combiner_desc combiner{};
        combiner.stage_count = 1;
        sl_combiner_stage& stage = combiner.stages[0];
        stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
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
        material.combiner = &combiner;
        classic = sl_material_create(&material);
        REQUIRE(classic.id != 0);
        const int16_t k0[4] = {255, 128, 0, 255};
        for (uint32_t c = 0; c < 4; ++c)
            params.konst[0][c] = k0[c];
    }
};

// A frame of three draws of the mesh in one view, by the transform when one is given, of the opaque material or the
// classic one. Game thread.
bool submit(const Resources& r, sl_mesh mesh, const Mat34* world = nullptr, uint32_t flags = 0, bool classic = false) {
    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return false;
    sl_view_desc desc{};
    desc.camera.view = Mat34{};
    desc.camera.projection = Mat44{};
    desc.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    desc.clear_depth = 1.0f;
    const sl_view view = sl_frame_view(frame, &desc);
    const sl_xform xform = world ? sl_xform_set(frame, SL_ID(1, 0), world, flags) : sl_xform{0};
    bool ok = !world || xform.id != 0;
    for (int i = 0; i < 3; ++i) {
        sl_draw_desc draw{};
        draw.mesh = mesh;
        draw.material = classic ? r.classic : r.opaque;
        draw.combiner_params = classic ? &r.params : nullptr;
        draw.color = {1.0f, 1.0f, 1.0f, 1.0f};
        draw.xforms = world ? &xform : nullptr;
        draw.xform_count = world ? 1 : 0;
        ok = sl_frame_draw(frame, view, &draw) == SL_OK && ok;
    }
    return sl_frame_submit(frame) == SL_OK && ok;
}

bool submit(const Resources& r) { return submit(r, r.quad); }

// A frame of the strip, its left edge at 4 * tick pixels, turned half a turn about z when turned: onto itself.
bool submit_strip(const Resources& r, uint64_t tick, bool turned = false, uint32_t flags = 0) {
    Mat34 world = turned ? Mat34::from_axis_angle({0.0f, 0.0f, 1.0f}, pi) : Mat34{};
    world.set_column(3, {-1.0f + static_cast<float>(4 * tick + 4) / (static_cast<float>(size) / 2), 0.0f, 0.0f});
    return submit(r, r.strip, &world, flags);
}

// Frames 1 to count on a game thread, each handed over after sleeping sleep_ms(n), the first excepted, then a stop.
// The results, checked on the main thread after the join.
struct Game {
    std::vector<int> submitted;
    std::vector<sl_result> results;
    std::thread thread;

    template <class Sleep>
    Game(const Resources& r, uint32_t count, Sleep sleep_ms) {
        thread = std::thread([this, &r, count, sleep_ms] {
            for (uint32_t n = 1; n <= count; ++n) {
                if (n > 1)
                    std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms(n)));
                submitted.push_back(submit(r));
                results.push_back(sl_measure_frame());
            }
            sl_measure_stop();
        });
    }
    void join() { thread.join(); }
};

// A game thread on a deterministic runtime, its tick rate and video rate 60 Hz: at the start of each of ticks 0 to
// last it calls each(*this, tick), then waits for the next tick. Then it stops measuring and the runtime. The results,
// checked on the main thread after the join.
struct TickedGame {
    bool ok = false; // the runtime started and every tick began
    bool submitted = true;
    std::vector<sl_result> results;
    std::thread thread;

    template <class Each>
    TickedGame(uint64_t last, Each each) {
        thread = std::thread([this, last, each] {
            sl_runtime_desc desc{};
            desc.tick_rate = desc.video_rate = {60, 1};
            desc.deterministic = 1;
            ok = sl_runtime_start(&desc) == SL_OK;
            for (uint64_t tick = 0; ok && tick <= last; ++tick) {
                if (tick > 0)
                    ok = sl_tick_wait(nullptr) == SL_OK;
                if (ok)
                    each(*this, tick);
            }
            sl_measure_stop();
            sl_runtime_stop();
        });
    }
    void submit(bool done) { submitted = done && submitted; }
    void frame() { results.push_back(sl_measure_frame()); }
    void join() {
        thread.join();
        CHECK(ok);
        CHECK(submitted);
        for (const sl_result result : results)
            CHECK_EQ(result, SL_OK);
    }
};

void check_time(const sl_measure_time& time, uint64_t count) {
    CHECK_EQ(time.count, count);
    CHECK(time.median_ns <= time.max_ns);
    CHECK(time.max_ns <= time.total_ns);
}

// Each frame presented once, at alpha 1.
void check_once(const sl_measure_stats& stats) {
    CHECK_EQ(stats.presents, stats.frames);
    CHECK_EQ(stats.held, uint64_t{0});
    CHECK_EQ(stats.late, uint64_t{0});
    CHECK_EQ(stats.dropped, uint64_t{0});
    CHECK_EQ(stats.backward, uint64_t{0});
}

// Full-target layers blended over each other: GPU time in proportion to the pixels drawn, with little else.
class Layers {
  public:
    Layers() : quad_(make_rectangle(1.0f)) {
        REQUIRE(quad_.id != 0);
        sl_material_desc desc{};
        desc.blend = SL_BLEND_ALPHA;
        material_ = sl_material_create(&desc);
        REQUIRE(material_.id != 0);
    }

    // A frame of `count` layers. Game thread.
    bool submit(uint32_t count) const {
        sl_frame* frame = sl_frame_begin();
        if (!frame)
            return false;
        sl_view_desc desc{};
        desc.camera.view = Mat34{};
        desc.camera.projection = Mat44{};
        desc.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        desc.clear_depth = 1.0f;
        const sl_view view = sl_frame_view(frame, &desc);
        bool ok = true;
        for (uint32_t i = 0; i < count; ++i) {
            sl_draw_desc draw{};
            draw.mesh = quad_;
            draw.material = material_;
            draw.color = {static_cast<float>(i % 3) / 2.0f, static_cast<float>(i % 5) / 4.0f, 1.0f, 0.5f};
            ok = sl_frame_draw(frame, view, &draw) == SL_OK && ok;
        }
        return sl_frame_submit(frame) == SL_OK && ok;
    }

  private:
    sl_mesh quad_;
    sl_material material_;
};

// The render stats after a measured frame's present.
struct Sample {
    uint32_t draw_scale;
    uint64_t timed, over, changes, gpu_ns;
};

// A measured run of `count` frames of `layers` layers, dynamic resolution's target `target_ns`, and the stats after
// each frame. The draw scale and the controller carry over from the run before: the target alone changes.
std::vector<Sample> run_layers(const Layers& scene, uint32_t layers, uint32_t count, uint64_t target_ns) {
    REQUIRE_EQ(open(count), SL_OK);
    REQUIRE_EQ(sl_render_set_dynamic_resolution(target_ns), SL_OK);
    std::vector<Sample> samples;
    bool ok = true;
    std::thread game([&] {
        for (uint32_t i = 0; i < count; ++i) {
            ok = scene.submit(layers) && ok;
            ok = sl_measure_frame() == SL_OK && ok;
            sl_render_stats st{};
            sl_render_get_stats(&st);
            samples.push_back(
                {st.draw_scale, st.presents_timed, st.presents_over, st.draw_scale_changes, st.gpu_present_ns});
        }
        sl_measure_stop();
    });
    CHECK_EQ(sl_measure_serve(), SL_OK);
    game.join();
    sl_measure_close();
    CHECK(ok);
    REQUIRE_EQ(samples.size(), size_t{count});
    return samples;
}

// The median of the reports taken in samples from `first` on, each once: those after which presents_timed grew.
uint64_t median_report(const std::vector<Sample>& samples, size_t first) {
    std::vector<uint64_t> reports;
    for (size_t i = std::max<size_t>(first, 1); i < samples.size(); ++i)
        if (samples[i].timed > samples[i - 1].timed)
            reports.push_back(samples[i].gpu_ns);
    if (reports.empty())
        return 0;
    std::sort(reports.begin(), reports.end());
    return reports[reports.size() / 2];
}

} // namespace

TEST_CASE("gpu measure: each frame presented once, timed and counted") {
    Library lib;
    const Resources resources;
    REQUIRE_EQ(open(100), SL_OK);
    Game game(resources, 10, [](uint32_t) { return 2; });
    CHECK_EQ(sl_measure_serve(), SL_OK);
    game.join();

    REQUIRE_EQ(game.results.size(), size_t{10});
    for (size_t i = 0; i < game.results.size(); ++i) {
        CHECK(game.submitted[i]);
        CHECK_EQ(game.results[i], SL_OK);
    }
    sl_measure_stats stats{};
    REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.frames, uint64_t{10});
    // The first frame has no game time and no prepare time of its own.
    check_time(stats.game, 9);
    check_time(stats.prepare, 9);
    check_time(stats.present, 10);
    check_time(stats.gpu, 10);
    CHECK(stats.game.median_ns >= 2 * ms);
    CHECK(stats.gpu.total_ns > 0);
    check_once(stats);

    sl_render_stats render{};
    sl_render_get_stats(&render);
    CHECK_EQ(render.frames_submitted, uint64_t{10});
    CHECK_EQ(render.frames_presented, uint64_t{10});
    CHECK_EQ(render.draws, uint64_t{30});
    // Each present begins with the GPU done with the last.
    CHECK_EQ(render.gpu_waits, uint64_t{0});
    CHECK_EQ(render.gpu_wait_ns, uint64_t{0});
    sl_measure_close();
}

TEST_CASE("gpu measure: medians of the first max_frames, the rest in counts, totals and maxima") {
    Library lib;
    const Resources resources;
    REQUIRE_EQ(open(4), SL_OK);
    // Frames 2 to 5, the first four timed, come 1 ms apart; frames 6 to 10, 50 ms.
    Game game(resources, 10, [](uint32_t n) { return n <= 5 ? 1 : 50; });
    CHECK_EQ(sl_measure_serve(), SL_OK);
    game.join();

    sl_measure_stats stats{};
    REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.frames, uint64_t{10});
    check_time(stats.game, 9);
    CHECK(stats.game.median_ns < 50 * ms);
    CHECK(stats.game.max_ns >= 50 * ms);
    CHECK(stats.game.total_ns >= 5 * 50 * ms);
    check_once(stats);
    // sl_shutdown closes it.
}

TEST_CASE("gpu measure: a frame waiting at the stop returns untimed, later ones at once, and close forgets") {
    Library lib;
    REQUIRE_EQ(open(8), SL_OK);
    // No serve: the frame waits for a present that never begins until the stop, or comes after it.
    sl_result waited = SL_ERROR_BUSY;
    std::thread game([&] { waited = sl_measure_frame(); });
    sl_measure_stop();
    game.join();
    CHECK_EQ(waited, SL_OK);
    CHECK_EQ(sl_measure_frame(), SL_OK);
    CHECK_EQ(sl_measure_serve(), SL_OK);
    sl_measure_stats stats{};
    REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.frames, uint64_t{0});
    CHECK_EQ(stats.game.count, uint64_t{0});
    CHECK_EQ(stats.present.count, uint64_t{0});
    CHECK_EQ(stats.present.median_ns, uint64_t{0});
    check_once(stats);

    sl_measure_close();
    CHECK_EQ(sl_measure_frame(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_get_stats(&stats), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_serve(), SL_ERROR_NOT_INITIALIZED);
    // Open again, from nothing.
    REQUIRE_EQ(open(8), SL_OK);
    REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.frames, uint64_t{0});
    sl_measure_close();
}

TEST_CASE("gpu measure: open turns specialized shaders on") {
    Library lib;
    const Resources resources;
    REQUIRE_EQ(open(8), SL_OK);
    // Two frames of the classic draws: under the shader wait each submit returns with its specialized pipeline made,
    // so the first present draws with it.
    bool submitted = true;
    std::vector<sl_result> results;
    std::thread game([&] {
        for (int n = 0; n < 2; ++n) {
            submitted = submit(resources, resources.quad, nullptr, 0, true) && submitted;
            results.push_back(sl_measure_frame());
        }
        sl_measure_stop();
    });
    CHECK_EQ(sl_measure_serve(), SL_OK);
    game.join();
    CHECK(submitted);
    REQUIRE_EQ(results.size(), size_t{2});
    for (const sl_result result : results)
        CHECK_EQ(result, SL_OK);
    sl_render_stats render{};
    sl_render_get_stats(&render);
    CHECK_EQ(render.frames_presented, uint64_t{2});
    CHECK_EQ(render.draws, uint64_t{6});
    CHECK_EQ(render.draws_specialized, uint64_t{6});
    CHECK_EQ(render.draws_unspecialized, uint64_t{0});
    CHECK_EQ(render.pipelines_specialized, 1u);
    CHECK_EQ(render.pipelines_specializing, 0u);
    CHECK_EQ(render.pipelines_specialized_warmed, 0u);
    sl_measure_close();

    // Close turns the wait off and leaves the switch: a frame after it is drawn specialized, by the pipeline made.
    REQUIRE(submit(resources, resources.quad, nullptr, 0, true));
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    sl_render_get_stats(&render);
    CHECK_EQ(render.draws, uint64_t{9});
    CHECK_EQ(render.draws_specialized, uint64_t{9});
    CHECK_EQ(render.draws_unspecialized, uint64_t{0});
    CHECK_EQ(render.pipelines_specialized, 1u);
    std::vector<uint8_t> pixels(size_t{size} * size * 4);
    REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
    const uint8_t* middle = &pixels[(size_t{size / 2} * size + size / 2) * 4];
    CHECK_EQ(middle[0], 255);
    CHECK_EQ(middle[1], 128);
    CHECK_EQ(middle[2], 0);
}

TEST_CASE("gpu measure: open, frame, serve and stats refuse what they cannot do") {
    sl_measure_stats stats{};
    // Render stopped, and not open.
    CHECK_EQ(open(8), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_frame(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_serve(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_get_stats(&stats), SL_ERROR_NOT_INITIALIZED);
    sl_measure_stop();
    sl_measure_close();

    {
        Library null_sink(SL_RENDER_SINK_NULL);
        CHECK_EQ(open(8), SL_ERROR_UNSUPPORTED);
    }

    Library lib;
    CHECK_EQ(open(0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_measure_open(nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(open(8, {144, 0}), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(open(8, {0, 1}), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_measure_get_stats(&stats), SL_ERROR_NOT_INITIALIZED);
    REQUIRE_EQ(open(8), SL_OK);
    CHECK_EQ(open(8), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_measure_get_stats(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_measure_close();
}

TEST_CASE("gpu measure: frames presented at the display's times in their ticks, at the clock's alpha") {
    Library lib;
    const Resources resources;
    REQUIRE_EQ(open(100, {144, 1}), SL_OK);
    // 2.4 display times a tick: 3, 2, 3, 2, 2, 3, 2, 3, 2 and 2 in ticks 0 to 9.
    TickedGame game(9, [&](TickedGame& g, uint64_t tick) {
        g.submit(submit_strip(resources, tick));
        g.frame();
    });
    CHECK_EQ(sl_measure_serve(), SL_OK);
    game.join();
    CHECK_EQ(game.results.size(), size_t{10});

    sl_measure_stats stats{};
    REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.frames, uint64_t{10});
    CHECK_EQ(stats.presents, uint64_t{24});
    CHECK_EQ(stats.held, uint64_t{0});
    CHECK_EQ(stats.late, uint64_t{0});
    CHECK_EQ(stats.dropped, uint64_t{0});
    CHECK_EQ(stats.backward, uint64_t{0});
    CHECK_EQ(stats.pairs, uint64_t{9});
    CHECK_EQ(stats.snaps[SL_SNAP_NONE], uint64_t{9});
    CHECK_EQ(stats.unexplained, uint64_t{0});
    check_time(stats.game, 9);
    check_time(stats.present, 10);
    check_time(stats.gpu, 10);
    sl_render_stats render{};
    sl_render_get_stats(&render);
    CHECK_EQ(render.frames_presented, uint64_t{24});
    CHECK_EQ(render.draws, uint64_t{72});

    // The last present, display time 23, is at alpha 7/12 of tick 9: the strip blended from 32 to 36 pixels has its
    // left edge at 34.33, so of its middle row pixel 33 is black, 34 and 41 lit, and 42 black.
    std::vector<uint8_t> pixels(size_t{size} * size * 4);
    REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
    const auto red = [&](uint32_t x) { return pixels[(size_t{size / 2} * size + x) * 4]; };
    CHECK_EQ(red(33), 0);
    CHECK(red(34) > 128);
    CHECK(red(41) > 128);
    CHECK_EQ(red(42), 0);
}

TEST_CASE("gpu measure: display times passed are late, a frame from a tick before is held, and a frame left no time "
          "is dropped") {
    Library lib;
    const Resources resources;
    REQUIRE_EQ(open(100, {144, 1}), SL_OK);
    TickedGame game(8, [&](TickedGame& g, uint64_t tick) {
        if (tick <= 3 || tick == 8) {
            g.submit(submit_strip(resources, tick));
            g.frame();
        } else if (tick == 5) {
            g.submit(submit_strip(resources, tick)); // handed over in tick 6
        } else if (tick == 6) {
            g.frame();
        } else if (tick == 7) {
            for (int i = 0; i < 2; ++i) {
                g.submit(submit_strip(resources, tick));
                g.frame();
            }
        }
    });
    CHECK_EQ(sl_measure_serve(), SL_OK);
    game.join();
    CHECK_EQ(game.results.size(), size_t{8});

    sl_measure_stats stats{};
    REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.presents, uint64_t{17});
    CHECK_EQ(stats.late, uint64_t{5});    // display times 10 to 14, of ticks 4 and 5
    CHECK_EQ(stats.held, uint64_t{2});    // tick 5's frame at 15 and 16, in tick 6
    CHECK_EQ(stats.dropped, uint64_t{1}); // tick 7's second frame: the first took 17 to 19
    CHECK_EQ(stats.frames, uint64_t{7});
    CHECK_EQ(stats.pairs, uint64_t{6});
    CHECK_EQ(stats.backward, uint64_t{0});
    check_time(stats.game, 7); // the dropped frame's included
    check_time(stats.present, 7);
    check_time(stats.gpu, 7);
}

TEST_CASE("gpu measure: snaps are counted once a pair, unexplained apart from marked") {
    for (const sl_rate rate : {sl_rate{144, 1}, sl_rate{0, 0}}) {
        Library lib;
        const Resources resources;
        REQUIRE_EQ(open(100, rate), SL_OK);
        // Frame 3, in tick 2, turns half a turn from frame 2, a snap only the library's checks find; frame 5 moves
        // by SL_XFORM_SNAP. At 144 Hz they are presented three and two times.
        TickedGame game(4, [&](TickedGame& g, uint64_t tick) {
            g.submit(submit_strip(resources, tick, tick >= 2, tick == 4 ? SL_XFORM_SNAP : 0));
            g.frame();
        });
        CHECK_EQ(sl_measure_serve(), SL_OK);
        game.join();

        sl_measure_stats stats{};
        REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
        CHECK_EQ(stats.frames, uint64_t{5});
        CHECK_EQ(stats.presents, rate.num ? uint64_t{12} : uint64_t{5});
        CHECK_EQ(stats.pairs, uint64_t{4});
        CHECK_EQ(stats.snaps[SL_SNAP_ROTATION], uint64_t{1});
        CHECK_EQ(stats.snaps[SL_SNAP_EXPLICIT], uint64_t{1});
        CHECK_EQ(stats.snaps[SL_SNAP_NONE], uint64_t{2});
        CHECK_EQ(stats.unexplained, uint64_t{1});
        sl_measure_close();
    }
}

TEST_CASE("gpu measure: dynamic resolution holds a target the render scale misses, and raises back as it is loose") {
    // 320 x 240 at 8x: 2560 x 1920 at the ceiling of 128 sixteenths, 320 x 240 at the floor of 16.
    Library lib(SL_RENDER_SINK_GPU, 320, 240);
    REQUIRE_EQ(sl_render_set_scale(8), SL_OK);
    const Layers scene;
    constexpr uint64_t loose = 10'000'000'000; // 10 s: every report under L
    constexpr uint32_t ceiling = 128;

    // Layers doubled from 8 until the median report at the ceiling, past the first frames, is 2 ms or more and at
    // least 7/4 of the median at half the layers: the reports then follow the pixels drawn, a cost the draw scale
    // does not move, such as another program's work on the GPU, being at most a third of the layers'. A run under
    // ASan once took 13 ms at 8 layers, which drew in a fiftieth of that.
    uint32_t layers = 8;
    uint64_t median = 0, half = 0;
    for (;; layers *= 2) {
        REQUIRE(layers <= 512);
        const std::vector<Sample> at = run_layers(scene, layers, 24, loose);
        CHECK_EQ(at.back().draw_scale, ceiling);
        CHECK_EQ(at.back().changes, uint64_t{0});
        median = median_report(at, 8);
        REQUIRE(median > 0);
        if (median >= 2 * ms && half && median * 4 >= half * 7)
            break;
        half = median;
    }
    std::printf("gpu measure: %u layers, median report %llu ns at the ceiling\n", layers,
                static_cast<unsigned long long>(median));

    // Half that: the draw scale falls within 30 presents, and over the 240 after its first fall at most 1 in 8 is
    // over the target, with at most 8 changes. The controller run over reports recorded on NVIDIA, lavapipe and an
    // ASan build, 4221 times, never passed 6 changes or 1 in 14 over.
    const uint64_t tight = median / 2;
    const std::vector<Sample> held = run_layers(scene, layers, 30 + 240, tight);
    size_t fell = 0;
    while (fell < held.size() && held[fell].draw_scale >= ceiling)
        ++fell;
    REQUIRE(fell < 30);
    const Sample& from = held[fell];
    const Sample& to = held[fell + 240 - 1];
    const uint64_t timed = to.timed - from.timed, over = to.over - from.over;
    std::printf("gpu measure: fell at present %zu to %u; then %llu timed, %llu over, %llu changes, ending at %u\n",
                fell, from.draw_scale, static_cast<unsigned long long>(timed), static_cast<unsigned long long>(over),
                static_cast<unsigned long long>(to.changes - from.changes), to.draw_scale);
    CHECK(timed >= 200u);
    CHECK(over * 8 <= timed);
    CHECK(to.changes - from.changes <= 8u);
    CHECK(to.draw_scale < ceiling);
    CHECK(to.draw_scale >= 16u);

    // Loose again: back at the ceiling within 40 presents, 32 reports under L at the scale and the clock's lag.
    const std::vector<Sample> raised = run_layers(scene, layers, 40, loose);
    CHECK_EQ(raised.back().draw_scale, ceiling);
}
