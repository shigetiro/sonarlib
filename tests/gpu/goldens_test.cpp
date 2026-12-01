// SPDX-License-Identifier: GPL-3.0-or-later
// Port goldens (goldens.h) on the GPU sink, headless: a game thread submits frames and hands their keys over while
// the main thread serves the captures. Each scene is its first matching frame, read back before any later frame,
// cropped to the shown rectangle and written as PPM; frames.tsv and scenes.tsv list the frames and the scenes. A
// scene never matched ends in SL_ERROR_NOT_FOUND after a stop, and each error of open, frame and serve. A run's
// display (sl_goldens_display), a virtual window the main target follows: a capture widened by the columns it adds,
// kept with widescreen off, at a render scale, the window's own pictures, and where a display is refused. A run
// draws with specialized shaders, each waited for. Needs a GPU.
//
// The display's cases start the window system, whose GPU device needs a video driver with Vulkan:
// SONAR_GPU_TEST_VIDEO_DRIVER names one, else SDL's own choice runs (SDL_VIDEO_DRIVER). No window appears either
// way: the display is virtual.
#include <sonar/base/math.hpp>
#include <sonar/dev/goldens.h>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>
#include <sonar/window.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using sonar::Mat34;
using sonar::Mat44;

constexpr uint32_t size = 64;

// With `windows`, the window system starts before the render module, as a run with a display needs.
class Library {
  public:
    explicit Library(sl_render_sink sink = SL_RENDER_SINK_GPU, bool windows = false) {
        sl_init_desc init{};
        init.app_name = "gpu-goldens-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        if (windows) {
            sl_window_init_desc window_system{};
            const char* driver = std::getenv("SONAR_GPU_TEST_VIDEO_DRIVER");
            window_system.video_driver = driver && *driver ? driver : nullptr;
            REQUIRE_EQ(sl_window_init(&window_system), SL_OK);
        }
        sl_render_desc desc{};
        desc.sink = sink;
        desc.width = desc.height = size;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// A fresh directory for one case.
std::filesystem::path case_dir(const char* name) {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

std::string write_scenes(const std::filesystem::path& dir, const char* text, const char* name = "scenes.txt") {
    const std::filesystem::path path = dir / name;
    std::ofstream(path, std::ios::binary) << text;
    return path.string();
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Frame n's colors: the left half of the target, then the clear behind the right half.
uint8_t left_red(uint32_t n) { return static_cast<uint8_t>(20 * n); }
uint8_t clear_green(uint32_t n) { return static_cast<uint8_t>(255 - 20 * n); }

// How a game's frames are drawn for a display's cases.
struct Shape {
    uint32_t cleared = 0; // frames 1 to `cleared` begin with a clear view of the whole display, to display_clear
    sl_rect scissor{};    // each frame's own view is cut to it; no width: the whole frame
};
constexpr uint8_t display_clear[3] = {200, 100, 50};

// Frame n: cleared to (0, clear_green(n), 128), with the left half (left_red(n), 0, 255), in a centered view. Game
// thread.
bool submit(uint32_t n, sl_mesh left, sl_material opaque, const Shape& shape = {}) {
    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return false;
    sl_view_desc desc{};
    desc.camera.view = Mat34{};
    desc.camera.projection = Mat44{};
    desc.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    desc.clear_depth = 1.0f;
    if (n <= shape.cleared) {
        // The frame's clear as a recorder adds it: stretched, with no viewport, no scissor and no draws.
        sl_view_desc clear = desc;
        clear.anchor = SL_ANCHOR_STRETCH;
        clear.clear_color = {display_clear[0] / 255.0f, display_clear[1] / 255.0f, display_clear[2] / 255.0f, 1.0f};
        if (!sl_frame_view(frame, &clear).id)
            return false;
    }
    desc.clear_color = {0.0f, clear_green(n) / 255.0f, 128 / 255.0f, 1.0f};
    desc.scissor = shape.scissor;
    const sl_view view = sl_frame_view(frame, &desc);
    sl_draw_desc draw{};
    draw.mesh = left;
    draw.material = opaque;
    draw.color = {left_red(n) / 255.0f, 0.0f, 1.0f, 1.0f};
    return sl_frame_draw(frame, view, &draw) == SL_OK && sl_frame_submit(frame) == SL_OK;
}

struct Resources {
    sl_mesh left;
    sl_material opaque;
    Resources() {
        const float v[] = {-1, -1, 0.5f, 0, -1, 0.5f, 0, 1, 0.5f, -1, -1, 0.5f, 0, 1, 0.5f, -1, 1, 0.5f};
        sl_mesh_desc mesh{};
        mesh.vertex_count = 6;
        mesh.vertex_stride = 12;
        static const sl_vertex_attribute position[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
        mesh.attributes = position;
        mesh.attribute_count = 1;
        mesh.primitive = SL_PRIMITIVE_TRIANGLES;
        mesh.vertices = v;
        left = sl_mesh_create(&mesh);
        REQUIRE(left.id != 0);
        sl_material_desc material{};
        opaque = sl_material_create(&material);
        REQUIRE(opaque.id != 0);
    }
};

// Frames 1 to count on a game thread, each handed over with keys scene = (1 for frames 1 to 4, else 2) and tick = n,
// then a stop. The results of each step, checked on the main thread after the join.
struct Game {
    std::vector<int> submitted;
    std::vector<sl_result> results;
    std::thread thread;

    Game(const Resources& r, uint32_t count, sl_goldens_rect shown, Shape shape = {}) {
        thread = std::thread([this, &r, count, shown, shape] {
            for (uint32_t n = 1; n <= count; ++n) {
                submitted.push_back(submit(n, r.left, r.opaque, shape));
                const sl_goldens_key keys[] = {{"scene", n <= 4 ? 1u : 2u}, {"tick", n}};
                results.push_back(sl_goldens_frame(keys, 2, &shown));
            }
            sl_goldens_stop();
        });
    }
    void join() { thread.join(); }
};

struct Ppm {
    uint32_t width = 0, height = 0;
    std::string rgb;
};

Ppm read_ppm(const std::filesystem::path& path) {
    const std::string data = read_file(path);
    std::istringstream in(data);
    std::string magic;
    Ppm ppm;
    uint32_t max = 0;
    in >> magic >> ppm.width >> ppm.height >> max;
    in.get();
    CHECK_EQ(magic, std::string("P6"));
    CHECK_EQ(max, 255u);
    ppm.rgb = data.substr(static_cast<size_t>(in.tellg()));
    CHECK_EQ(ppm.rgb.size(), size_t{ppm.width} * ppm.height * 3);
    return ppm;
}

int channel(const Ppm& ppm, uint32_t x, uint32_t y, uint32_t c) {
    return static_cast<uint8_t>(ppm.rgb[(size_t{y} * ppm.width + x) * 3 + c]);
}

bool near(int a, int b) { return std::abs(a - b) <= 1; }

// The pixels of the PPM's columns [x0, x1), every row, that are not (r, g, b).
uint32_t others(const Ppm& ppm, uint32_t x0, uint32_t x1, int r, int g, int b) {
    uint32_t count = 0;
    for (uint32_t y = 0; y < ppm.height; ++y)
        for (uint32_t x = x0; x < x1; ++x)
            count += channel(ppm, x, y, 0) == r && channel(ppm, x, y, 1) == g && channel(ppm, x, y, 2) == b ? 0 : 1;
    return count;
}

// The PPM's columns [x0, x0 + width), every row.
std::string columns(const Ppm& ppm, uint32_t x0, uint32_t width) {
    std::string out;
    for (uint32_t y = 0; y < ppm.height; ++y)
        out.append(ppm.rgb, (size_t{y} * ppm.width + x0) * 3, size_t{width} * 3);
    return out;
}

// The display's cases: a logical 64 x 64 in a display of 96 x 64, which adds 32 columns, 16 on each side.
constexpr uint32_t display_width = 96;
const char* const display_scenes = "wide scene=1 tick=2\nmiddle scene=2\n";

// One run of eight frames, the first four with the display's clear and each one's own view cut to `cut`: scene
// "wide" is frame 2 and "middle" frame 5. With a display of width x height when width is not 0, after the overrides.
// The scenes' PPMs are left in dir/out.
void run(const std::filesystem::path& dir, uint32_t width, std::initializer_list<const char*> overrides,
         sl_goldens_rect shown, sl_rect cut, uint32_t height = size) {
    const std::string scenes = write_scenes(dir, display_scenes);
    Library lib(SL_RENDER_SINK_GPU, width != 0);
    const Resources resources;
    for (const char* assignment : overrides)
        REQUIRE_EQ(sl_settings_override(assignment), SL_OK);
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), (dir / "out").string().c_str()), SL_OK);
    if (width)
        REQUIRE_EQ(sl_goldens_display(width, height), SL_OK);
    Game game(resources, 8, shown, {4, cut});
    CHECK_EQ(sl_goldens_serve(), SL_OK);
    game.join();
    sl_goldens_close();
    REQUIRE_EQ(game.results.size(), size_t{8});
    for (size_t i = 0; i < game.results.size(); ++i) {
        CHECK(game.submitted[i]);
        CHECK_EQ(game.results[i], SL_OK);
    }
}

// The scene's PPM is frame n cropped to shown: the left half's color left of x = 32, the clear's right of it.
void check_frame(const Ppm& ppm, uint32_t n, const sl_goldens_rect& shown) {
    REQUIRE_EQ(ppm.width, shown.width);
    REQUIRE_EQ(ppm.height, shown.height);
    for (uint32_t y : {0u, shown.height - 1}) {
        const uint32_t inside = 31 - shown.x, outside = 32 - shown.x;
        CHECK(near(channel(ppm, inside, y, 0), left_red(n)));
        CHECK(near(channel(ppm, inside, y, 1), 0));
        CHECK(near(channel(ppm, inside, y, 2), 255));
        CHECK(near(channel(ppm, outside, y, 0), 0));
        CHECK(near(channel(ppm, outside, y, 1), clear_green(n)));
        CHECK(near(channel(ppm, outside, y, 2), 128));
    }
}

} // namespace

TEST_CASE("gpu goldens: each scene is its first matching frame, read back before the next, cropped, and listed") {
    const std::filesystem::path dir = case_dir("scenes");
    const std::string scenes = write_scenes(dir, "# The port's frames, by its keys.\n"
                                                 "title scene=1 port:tick=3 ref:tick=99  # the ref key is skipped\n"
                                                 "\n"
                                                 "menu\tscene=0x2\r\n"
                                                 "both scene=2 sides=any  # a compare's note, not a key\n");
    Library lib;
    const Resources resources;
    const std::string out = (dir / "out").string();
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);

    const sl_goldens_rect shown = {8, 4, 48, 40};
    Game game(resources, 8, shown);
    CHECK_EQ(sl_goldens_serve(), SL_OK);
    game.join();
    // The scenes' last frame is still the main target: the PPM is its crop, byte for byte.
    std::vector<uint8_t> pixels(size_t{size} * size * 4);
    REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
    sl_goldens_close();

    REQUIRE_EQ(game.submitted.size(), size_t{8});
    for (size_t i = 0; i < game.results.size(); ++i) {
        CHECK(game.submitted[i]);
        CHECK_EQ(game.results[i], SL_OK);
    }

    check_frame(read_ppm(dir / "out/title.ppm"), 3, shown);
    const Ppm menu = read_ppm(dir / "out/menu.ppm");
    check_frame(menu, 5, shown);
    CHECK(read_file(dir / "out/both.ppm") == read_file(dir / "out/menu.ppm"));
    std::string crop;
    for (uint32_t y = 0; y < shown.height; ++y)
        for (uint32_t x = 0; x < shown.width; ++x)
            for (uint32_t c = 0; c < 3; ++c)
                crop.push_back(static_cast<char>(pixels[(size_t{shown.y + y} * size + shown.x + x) * 4 + c]));
    CHECK(menu.rgb == crop);

    CHECK_EQ(read_file(dir / "out/scenes.tsv"),
             std::string("title\t3\t8\t4\t48\t40\nmenu\t5\t8\t4\t48\t40\nboth\t5\t8\t4\t48\t40\n"));
    std::string frames;
    for (uint32_t n = 1; n <= 8; ++n) {
        std::ostringstream line;
        line << n << "\tscene=" << (n <= 4 ? 1 : 2) << "\ttick=" << std::hex << n << "\n";
        frames += line.str();
    }
    CHECK_EQ(read_file(dir / "out/frames.tsv"), frames);
}

TEST_CASE("gpu goldens: a goldens run draws with specialized shaders") {
    const std::filesystem::path dir = case_dir("specialized");
    const std::string scenes = write_scenes(dir, "title scene=1 tick=3\n");
    Library lib;
    // The left half by a classic material of one stage, three quarters of white, whatever the draw's color.
    Resources resources;
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    combiner.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].konst_color = SL_KCSEL_3_4;
    combiner.stages[0].konst_alpha = SL_KCSEL_1;
    combiner.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    combiner.stages[0].channel = SL_COLOR0A0;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_material_desc material{};
    material.combiner = &combiner;
    resources.opaque = sl_material_create(&material);
    REQUIRE(resources.opaque.id != 0);
    const auto stats = [] {
        sl_render_stats s{};
        sl_render_get_stats(&s);
        return s;
    };

    // The run turns the specialized shaders on and waits for each: every frame's draw is a specialized pipeline's,
    // the first frame's too.
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), (dir / "out").string().c_str()), SL_OK);
    const sl_goldens_rect shown = {8, 4, 48, 40};
    Game game(resources, 4, shown);
    CHECK_EQ(sl_goldens_serve(), SL_OK);
    game.join();
    sl_goldens_close();
    for (size_t i = 0; i < game.results.size(); ++i) {
        CHECK(game.submitted[i]);
        CHECK_EQ(game.results[i], SL_OK);
    }
    const sl_render_stats run = stats();
    CHECK_EQ(run.pipelines_specialized, 1u);
    CHECK_EQ(run.pipelines_specializing, 0u);
    CHECK(run.draws_specialized >= 1);
    CHECK_EQ(run.draws_specialized, run.draws);
    const Ppm title = read_ppm(dir / "out/title.ppm");
    REQUIRE_EQ(title.width, shown.width);
    REQUIRE_EQ(title.height, shown.height);
    CHECK(near(channel(title, 23, 20, 0), 191));
    CHECK(near(channel(title, 23, 20, 1), 191));
    CHECK(near(channel(title, 23, 20, 2), 191));
    CHECK(near(channel(title, 24, 20, 1), clear_green(3)));

    // Close leaves the switch on. Off, the same frame is the general shader's, and the PPM is its crop byte for
    // byte.
    REQUIRE_EQ(sl_render_set_specialized_shaders(0), SL_OK);
    REQUIRE(submit(3, resources.left, resources.opaque));
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    CHECK_EQ(stats().draws_specialized, run.draws_specialized);
    CHECK_EQ(stats().draws, run.draws + 1);
    std::vector<uint8_t> pixels(size_t{size} * size * 4);
    REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
    std::string crop;
    for (uint32_t y = 0; y < shown.height; ++y)
        for (uint32_t x = 0; x < shown.width; ++x)
            for (uint32_t c = 0; c < 3; ++c)
                crop.push_back(static_cast<char>(pixels[(size_t{shown.y + y} * size + shown.x + x) * 4 + c]));
    CHECK(title.rgb == crop);
}

TEST_CASE("gpu goldens: a scene never matched leaves serve at the stop with SL_ERROR_NOT_FOUND") {
    const std::filesystem::path dir = case_dir("unmatched");
    const std::string scenes = write_scenes(dir, "title scene=1 tick=2\nnever scene=7\n");
    Library lib;
    const Resources resources;
    const std::string out = (dir / "out").string();
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);
    const sl_goldens_rect shown = {0, 0, size, size};
    Game game(resources, 4, shown);
    CHECK_EQ(sl_goldens_serve(), SL_ERROR_NOT_FOUND);
    game.join();
    sl_goldens_close();
    for (const sl_result result : game.results)
        CHECK_EQ(result, SL_OK);
    check_frame(read_ppm(dir / "out/title.ppm"), 2, shown);
    CHECK(!std::filesystem::exists(dir / "out/never.ppm"));
    CHECK_EQ(read_file(dir / "out/scenes.tsv"), std::string("title\t2\t0\t0\t64\t64\n"));
}

TEST_CASE("gpu goldens: a frame waiting for a capture not begun returns at the stop, and close forgets it all") {
    const std::filesystem::path dir = case_dir("stopped");
    const std::string scenes = write_scenes(dir, "title scene=1\n");
    Library lib;
    const Resources resources;
    const std::string out = (dir / "out").string();
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);
    // No serve: the frame waits for a capture that never begins until the stop, or comes after it and captures nothing.
    sl_result waited = SL_ERROR_BUSY;
    std::thread game([&] {
        const sl_goldens_key key = {"scene", 1};
        const sl_goldens_rect shown = {0, 0, size, size};
        waited = sl_goldens_frame(&key, 1, &shown);
    });
    sl_goldens_stop();
    game.join();
    CHECK_EQ(waited, SL_OK);
    CHECK_EQ(sl_goldens_serve(), SL_ERROR_NOT_FOUND);
    CHECK(!std::filesystem::exists(dir / "out/title.ppm"));
    sl_goldens_close();
    CHECK_EQ(sl_goldens_serve(), SL_ERROR_NOT_INITIALIZED);
    // Open again, with no scenes: serve is done at once.
    const std::string none = write_scenes(dir, "# nothing\n\n", "none.txt");
    REQUIRE_EQ(sl_goldens_open(none.c_str(), out.c_str()), SL_OK);
    CHECK_EQ(sl_goldens_serve(), SL_OK);
    CHECK_EQ(read_file(dir / "out/scenes.tsv"), std::string());
    // sl_shutdown closes it.
}

TEST_CASE("gpu goldens: open, frame and serve refuse what they cannot do") {
    const std::filesystem::path dir = case_dir("errors");
    const std::string good = write_scenes(dir, "title scene=1\n");
    const std::string out = (dir / "out").string();
    const sl_goldens_key key = {"scene", 1};
    const sl_goldens_rect shown = {0, 0, size, size};

    // Not open, and render stopped.
    CHECK_EQ(sl_goldens_open(good.c_str(), out.c_str()), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_goldens_frame(&key, 1, &shown), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_goldens_serve(), SL_ERROR_NOT_INITIALIZED);
    sl_goldens_stop();
    sl_goldens_close();

    {
        Library null_sink(SL_RENDER_SINK_NULL);
        CHECK_EQ(sl_goldens_open(good.c_str(), out.c_str()), SL_ERROR_UNSUPPORTED);
    }

    Library lib;
    CHECK_EQ(sl_goldens_open(nullptr, out.c_str()), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_open(good.c_str(), nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_open((dir / "missing.txt").string().c_str(), out.c_str()), SL_ERROR_IO);
    for (const char* bad : {"title scene\n", "title scene=\n", "title scene=zz\n", "title scene=100000000\n",
                            "title =1\n", "ok scene=1\ntitle ref:scene\n", "title scene=1 sides=all\n"}) {
        const std::string path = write_scenes(dir, bad, "bad.txt");
        CHECK_EQ(sl_goldens_open(path.c_str(), out.c_str()), SL_ERROR_IO);
    }
    const std::string widest = write_scenes(dir, "title scene=0xFFFFFFFF\n", "widest.txt");
    CHECK_EQ(sl_goldens_open(widest.c_str(), out.c_str()), SL_OK);
    CHECK_EQ(sl_goldens_open(widest.c_str(), out.c_str()), SL_ERROR_ALREADY_INITIALIZED);
    sl_goldens_close();

    REQUIRE_EQ(sl_goldens_open(good.c_str(), out.c_str()), SL_OK);
    const sl_goldens_rect empty = {0, 0, 0, size};
    const sl_goldens_key unnamed = {nullptr, 1};
    CHECK_EQ(sl_goldens_frame(&key, 1, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_frame(&key, 1, &empty), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_frame(nullptr, 1, &shown), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_frame(&unnamed, 1, &shown), SL_ERROR_INVALID_ARGUMENT);
    // A frame of no keys matches nothing here.
    CHECK_EQ(sl_goldens_frame(nullptr, 0, &shown), SL_OK);

    // A shown rectangle past the target fails the capture: the frame and serve return it, and nothing is captured
    // after.
    const Resources resources;
    Game game(resources, 3, {32, 0, 33, size});
    CHECK_EQ(sl_goldens_serve(), SL_ERROR_INVALID_ARGUMENT);
    game.join();
    REQUIRE_EQ(game.results.size(), size_t{3});
    CHECK_EQ(game.results[0], SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(game.results[1], SL_OK);
    CHECK_EQ(sl_goldens_serve(), SL_ERROR_INVALID_ARGUMENT);
    CHECK(!std::filesystem::exists(dir / "out/title.ppm"));
    sl_goldens_close();

    // An output directory that cannot be created: a file is in its way.
    std::ofstream(dir / "file") << "x";
    CHECK_EQ(sl_goldens_open(good.c_str(), (dir / "file/out").string().c_str()), SL_ERROR_IO);
}

TEST_CASE("gpu goldens: a display widens a capture by its added columns") {
    const std::filesystem::path plain = case_dir("display_none"), wide = case_dir("display_wide");
    // Each frame's own view is cut to the shown rectangle, so only a view of the display draws beside it.
    const sl_goldens_rect shown = {8, 4, 48, 56};
    const sl_rect cut = {8, 4, 48, 56};
    run(plain, 0, {}, shown, cut);
    run(wide, display_width, {}, shown, cut);

    for (const char* scene : {"wide", "middle"}) {
        const Ppm narrow = read_ppm(plain / "out" / (std::string(scene) + ".ppm"));
        REQUIRE_EQ(narrow.width, 48u);
        REQUIRE_EQ(narrow.height, 56u);
        check_frame(narrow, scene == std::string("wide") ? 2 : 5, shown);
        // The shown rectangle and 16 columns on each side: its columns 16 to 63 are the run's without a display.
        const Ppm widened = read_ppm(wide / "out" / (std::string(scene) + ".ppm"));
        REQUIRE_EQ(widened.width, 80u);
        REQUIRE_EQ(widened.height, 56u);
        CHECK(columns(widened, 16, 48) == narrow.rgb);
    }
    // Frame 2 begins with the display's clear, which colours the sides; frame 5's centered view leaves them black.
    const Ppm cleared = read_ppm(wide / "out/wide.ppm");
    CHECK_EQ(others(cleared, 0, 16, display_clear[0], display_clear[1], display_clear[2]), 0u);
    CHECK_EQ(others(cleared, 64, 80, display_clear[0], display_clear[1], display_clear[2]), 0u);
    const Ppm centered = read_ppm(wide / "out/middle.ppm");
    CHECK_EQ(others(centered, 0, 16, 0, 0, 0), 0u);
    CHECK_EQ(others(centered, 64, 80, 0, 0, 0), 0u);
    // The line keeps the shown rectangle's numbers.
    const std::string lines = "wide\t2\t8\t4\t48\t56\nmiddle\t5\t8\t4\t48\t56\n";
    CHECK_EQ(read_file(wide / "out/scenes.tsv"), lines);
    CHECK_EQ(read_file(plain / "out/scenes.tsv"), lines);
}

TEST_CASE("gpu goldens: widescreen off in a display keeps the capture") {
    const std::filesystem::path plain = case_dir("off_none"), off = case_dir("off_display");
    const sl_goldens_rect shown = {8, 4, 48, 56};
    run(plain, 0, {}, shown, {});
    run(off, display_width, {"sonar.video.widescreen=false"}, shown, {});
    for (const char* scene : {"wide.ppm", "middle.ppm"}) {
        const Ppm kept = read_ppm(off / "out" / scene);
        CHECK_EQ(kept.width, 48u);
        CHECK_EQ(kept.height, 56u);
        CHECK(read_file(off / "out" / scene) == read_file(plain / "out" / scene));
    }
    check_frame(read_ppm(off / "out/wide.ppm"), 2, shown);
}

TEST_CASE("gpu goldens: a display's render scale") {
    const std::filesystem::path dir = case_dir("display_scale");
    // At scale 2 the logical frame is 128 x 128 pixels and the display adds 64. The shown rectangle is of the logical
    // frame, as at any scale, and the capture writes twice its columns and rows.
    const sl_goldens_rect shown = {8, 4, 48, 56};
    run(dir, display_width, {"sonar.video.render_scale=2"}, shown, {8, 4, 48, 56});
    const Ppm cleared = read_ppm(dir / "out/wide.ppm");
    REQUIRE_EQ(cleared.width, 160u);
    REQUIRE_EQ(cleared.height, 112u);
    // 32 pixels of the display's clear on each side, and frame 2 between them: its left half ends at the frame's
    // column 64, the PPM's 32 + 64 - 16.
    CHECK_EQ(others(cleared, 0, 32, display_clear[0], display_clear[1], display_clear[2]), 0u);
    CHECK_EQ(others(cleared, 128, 160, display_clear[0], display_clear[1], display_clear[2]), 0u);
    CHECK_EQ(others(cleared, 32, 80, left_red(2), 0, 255), 0u);
    CHECK_EQ(others(cleared, 80, 128, 0, clear_green(2), 128), 0u);
    const Ppm centered = read_ppm(dir / "out/middle.ppm");
    REQUIRE_EQ(centered.width, 160u);
    CHECK_EQ(others(centered, 0, 32, 0, 0, 0), 0u);
    CHECK_EQ(others(centered, 128, 160, 0, 0, 0), 0u);
    // The line keeps the rectangle as it was given.
    CHECK_EQ(read_file(dir / "out/scenes.tsv"), std::string("wide\t2\t8\t4\t48\t56\nmiddle\t5\t8\t4\t48\t56\n"));
}

TEST_CASE("gpu goldens: a display's window pictures") {
    const sl_goldens_rect whole = {0, 0, size, size};
    struct Scene {
        const char* name;
        uint32_t frame;
    };
    const Scene scenes[] = {{"wide", 2}, {"middle", 5}};
    const auto frame_of = [](const std::filesystem::path& dir, const Scene& scene) {
        return dir / "out" / (std::string(scene.name) + ".ppm");
    };
    const auto window_of = [](const std::filesystem::path& dir, const Scene& scene) {
        return dir / "out" / (std::string(scene.name) + ".window.ppm");
    };

    // A display of the logical size, at the defaults: the window shows the target a pixel for a pixel, so with the
    // whole frame shown a scene's window picture is its image.
    const std::filesystem::path same = case_dir("window_same");
    run(same, size, {}, whole, {});
    for (const Scene& scene : scenes) {
        check_frame(read_ppm(window_of(same, scene)), scene.frame, whole);
        CHECK(read_file(window_of(same, scene)) == read_file(frame_of(same, scene)));
    }

    // A display of twice the size, the target kept at the logical size and scaled by the point filter: the window's
    // picture is the window's size, and each of the image's pixels is four of it.
    const std::filesystem::path doubled = case_dir("window_doubled");
    run(doubled, 2 * size, {"sonar.video.render_scale=1", "sonar.video.upscale=point"}, whole, {}, 2 * size);
    for (const Scene& scene : scenes) {
        const Ppm frame = read_ppm(frame_of(doubled, scene));
        check_frame(frame, scene.frame, whole);
        const Ppm window = read_ppm(window_of(doubled, scene));
        REQUIRE_EQ(window.width, 2 * size);
        REQUIRE_EQ(window.height, 2 * size);
        uint32_t apart = 0;
        for (uint32_t y = 0; y < window.height; ++y)
            for (uint32_t x = 0; x < window.width; ++x)
                for (uint32_t c = 0; c < 3; ++c)
                    apart += channel(window, x, y, c) != channel(frame, x / 2, y / 2, c);
        CHECK_EQ(apart, 0u);
    }

    // No display: nothing is presented, and no window picture is written.
    const std::filesystem::path none = case_dir("window_none");
    run(none, 0, {}, whole, {});
    for (const Scene& scene : scenes) {
        CHECK(std::filesystem::exists(frame_of(none, scene)));
        CHECK(!std::filesystem::exists(window_of(none, scene)));
    }
}

TEST_CASE("gpu goldens: a display's samples and smoothed cutouts are the first capture's too") {
    const std::filesystem::path dir = case_dir("display_cutouts");
    const std::string scenes = write_scenes(dir, "title scene=1 tick=2\n");
    Library lib(SL_RENDER_SINK_GPU, true);
    // The left half by an opaque cutout: one stage of konst white, kept where its alpha is over 127, an alpha the same
    // everywhere (gpu window: smoothed cutouts).
    Resources resources;
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    combiner.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].konst_color = SL_KCSEL_1;
    combiner.stages[0].konst_alpha = SL_KCSEL_1;
    combiner.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    combiner.stages[0].channel = SL_COLOR0A0;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    combiner.alpha_test = 1;
    combiner.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
    combiner.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    combiner.alpha_ref[0] = 127;
    combiner.alpha_op = SL_AOP_AND;
    sl_material_desc material{};
    material.combiner = &combiner;
    resources.opaque = sl_material_create(&material);
    REQUIRE(resources.opaque.id != 0);
    const auto samples = [] {
        uint32_t got = 0;
        REQUIRE_EQ(sl_render_get_samples(&got), SL_OK);
        return got;
    };

    // The main target follows the display from its bind, before any frame, as it follows a player's window from its
    // first: the game's frames are submitted at its samples, with smoothed cutouts on by default.
    REQUIRE_EQ(sl_settings_override("sonar.video.msaa=4x"), SL_OK);
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), (dir / "out").string().c_str()), SL_OK);
    REQUIRE_EQ(sl_goldens_display(display_width, size), SL_OK);
    const uint32_t bound = samples();
    const sl_goldens_rect shown = {0, 0, size, size};
    Game game(resources, 4, shown);
    CHECK_EQ(sl_goldens_serve(), SL_OK);
    game.join();
    sl_goldens_close();
    for (size_t i = 0; i < game.results.size(); ++i) {
        CHECK(game.submitted[i]);
        CHECK_EQ(game.results[i], SL_OK);
    }
    if (samples() == 1) {
        std::printf("  the device gives one sample a pixel: the multisampled case is skipped\n");
        return;
    }
    CHECK_EQ(bound, samples());
    // So each frame claimed the cutout's own pipeline, which covers the samples, and the capture's frame, the first
    // presented, drew with it: no other was made.
    sl_render_stats run{};
    sl_render_get_stats(&run);
    CHECK_EQ(run.pipelines_specialized, 1u);
    CHECK_EQ(run.pipelines_specializing, 0u);
    CHECK(run.draws_specialized >= 1);
    CHECK_EQ(run.draws_specialized, run.draws);
    const Ppm title = read_ppm(dir / "out/title.ppm");
    CHECK_EQ(others(title, 16, 48, 255, 255, 255), 0u);
}

TEST_CASE("gpu goldens: a display is refused where it cannot be made") {
    const std::filesystem::path dir = case_dir("display_errors");
    const std::string scenes = write_scenes(dir, "title scene=1\n");
    const std::string out = (dir / "out").string();

    // Nothing runs, then the goldens are open with no window system.
    CHECK_EQ(sl_goldens_display(display_width, size), SL_ERROR_NOT_INITIALIZED);
    {
        Library lib;
        CHECK_EQ(sl_goldens_display(display_width, size), SL_ERROR_NOT_INITIALIZED);
        REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);
        CHECK_EQ(sl_goldens_display(display_width, size), SL_ERROR_NOT_INITIALIZED);
    }

    Library lib(SL_RENDER_SINK_GPU, true);
    // The window system runs, and the goldens are closed.
    CHECK_EQ(sl_goldens_display(display_width, size), SL_ERROR_NOT_INITIALIZED);
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);
    CHECK_EQ(sl_goldens_display(0, size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_display(display_width, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_display(16385, size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_goldens_display(display_width, 16385), SL_ERROR_INVALID_ARGUMENT);
    // None of those made one: this is the first, and a second is refused.
    CHECK_EQ(sl_goldens_display(display_width, size), SL_OK);
    CHECK_EQ(sl_goldens_display(display_width, size), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_goldens_display(0, size), SL_ERROR_ALREADY_INITIALIZED);
    // Close destroys it, so the next open has none and takes one again.
    sl_goldens_close();
    CHECK_EQ(sl_goldens_display(display_width, size), SL_ERROR_NOT_INITIALIZED);
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);
    CHECK_EQ(sl_goldens_display(display_width, size), SL_OK);

    // A shown rectangle that reaches past the logical frame fails its capture, though the widened target, 96
    // columns, holds it.
    const Resources resources;
    Game game(resources, 3, {32, 0, 40, size});
    CHECK_EQ(sl_goldens_serve(), SL_ERROR_INVALID_ARGUMENT);
    game.join();
    REQUIRE_EQ(game.results.size(), size_t{3});
    CHECK_EQ(game.results[0], SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(game.results[1], SL_OK);
    CHECK(!std::filesystem::exists(dir / "out/title.ppm"));
    sl_target_layout layout{};
    REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
    CHECK_EQ(layout.added_columns, 32u); // the capture's present followed the display
    // sl_shutdown closes the goldens and destroys the display.
}
