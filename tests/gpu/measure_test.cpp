// Measured runs (measure.h) on the GPU sink, headless: a game thread submits frames and hands each over while the main
// thread presents and times it, then waits for the GPU to finish it. Each frame is presented once and its GPU work
// timed, none waiting in the present, render counts every present's draws, and the medians cover the first max_frames
// frames while counts, totals and maxima cover all. A frame waiting at a stop returns untimed, and each error of open,
// frame, serve and stats. Needs a GPU.
#include <sonar/base/math.hpp>
#include <sonar/measure.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

namespace {

using sonar::Mat34;
using sonar::Mat44;

constexpr uint32_t size = 64;
constexpr uint64_t ms = 1000000;

class Library {
  public:
    explicit Library(sl_render_sink sink = SL_RENDER_SINK_GPU) {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "gpu-measure-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = sink;
        desc.width = desc.height = size;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

struct Resources {
    sl_mesh quad;
    sl_material opaque;
    Resources() {
        const float v[] = {-1, -1, 0.5f, 1, -1, 0.5f, 1, 1, 0.5f, -1, -1, 0.5f, 1, 1, 0.5f, -1, 1, 0.5f};
        sl_mesh_desc mesh{};
        mesh.vertex_count = 6;
        mesh.vertex_stride = 12;
        static const sl_vertex_attribute position[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
        mesh.attributes = position;
        mesh.attribute_count = 1;
        mesh.primitive = SL_PRIMITIVE_TRIANGLES;
        mesh.vertices = v;
        quad = sl_mesh_create(&mesh);
        REQUIRE(quad.id != 0);
        sl_material_desc material{};
        opaque = sl_material_create(&material);
        REQUIRE(opaque.id != 0);
    }
};

// A frame of three draws of the quad in one view. Game thread.
bool submit(const Resources& r) {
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
    for (int i = 0; i < 3; ++i) {
        sl_draw_desc draw{};
        draw.mesh = r.quad;
        draw.material = r.opaque;
        draw.color = {1.0f, 1.0f, 1.0f, 1.0f};
        ok = sl_frame_draw(frame, view, &draw) == SL_OK && ok;
    }
    return sl_frame_submit(frame) == SL_OK && ok;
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

void check_time(const sl_measure_time& time, uint64_t count) {
    CHECK_EQ(time.count, count);
    CHECK(time.median_ns <= time.max_ns);
    CHECK(time.max_ns <= time.total_ns);
}

} // namespace

TEST_CASE("gpu measure: each frame presented once, timed and counted") {
    Library lib;
    const Resources resources;
    REQUIRE_EQ(sl_measure_open(100), SL_OK);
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
    REQUIRE_EQ(sl_measure_open(4), SL_OK);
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
    // sl_shutdown closes it.
}

TEST_CASE("gpu measure: a frame waiting at the stop returns untimed, later ones at once, and close forgets") {
    Library lib;
    REQUIRE_EQ(sl_measure_open(8), SL_OK);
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

    sl_measure_close();
    CHECK_EQ(sl_measure_frame(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_get_stats(&stats), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_serve(), SL_ERROR_NOT_INITIALIZED);
    // Open again, from nothing.
    REQUIRE_EQ(sl_measure_open(8), SL_OK);
    REQUIRE_EQ(sl_measure_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.frames, uint64_t{0});
    sl_measure_close();
}

TEST_CASE("gpu measure: open, frame, serve and stats refuse what they cannot do") {
    sl_measure_stats stats{};
    // Render stopped, and not open.
    CHECK_EQ(sl_measure_open(8), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_frame(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_serve(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_measure_get_stats(&stats), SL_ERROR_NOT_INITIALIZED);
    sl_measure_stop();
    sl_measure_close();

    {
        Library null_sink(SL_RENDER_SINK_NULL);
        CHECK_EQ(sl_measure_open(8), SL_ERROR_UNSUPPORTED);
    }

    Library lib;
    CHECK_EQ(sl_measure_open(0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_measure_get_stats(&stats), SL_ERROR_NOT_INITIALIZED);
    REQUIRE_EQ(sl_measure_open(8), SL_OK);
    CHECK_EQ(sl_measure_open(8), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_measure_get_stats(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_measure_close();
}
