// Port goldens (goldens.h) on the GPU sink, headless: a game thread submits frames and hands their keys over while
// the main thread serves the captures. Each scene is its first matching frame, read back before any later frame,
// cropped to the shown rectangle and written as PPM; frames.tsv and scenes.tsv list the frames and the scenes. A
// scene never matched ends in SL_ERROR_NOT_FOUND after a stop, and each error of open, frame and serve. Needs a GPU.
#include <sonar/base/math.hpp>
#include <sonar/goldens.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using sonar::Mat34;
using sonar::Mat44;

constexpr uint32_t size = 64;

class Library {
  public:
    explicit Library(sl_render_sink sink = SL_RENDER_SINK_GPU) {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "gpu-goldens-test";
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

// Frame n: cleared to (0, clear_green(n), 128), with the left half (left_red(n), 0, 255). Game thread.
bool submit(uint32_t n, sl_mesh left, sl_material opaque) {
    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return false;
    sl_view_desc desc{};
    desc.camera.view = Mat34{};
    desc.camera.projection = Mat44{};
    desc.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    desc.clear_color = {0.0f, clear_green(n) / 255.0f, 128 / 255.0f, 1.0f};
    desc.clear_depth = 1.0f;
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

    Game(const Resources& r, uint32_t count, sl_golden_rect shown) {
        thread = std::thread([this, &r, count, shown] {
            for (uint32_t n = 1; n <= count; ++n) {
                submitted.push_back(submit(n, r.left, r.opaque));
                const sl_golden_key keys[] = {{"scene", n <= 4 ? 1u : 2u}, {"tick", n}};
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

// The scene's PPM is frame n cropped to shown: the left half's color left of x = 32, the clear's right of it.
void check_frame(const Ppm& ppm, uint32_t n, const sl_golden_rect& shown) {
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
                                                 "both scene=2\n");
    Library lib;
    const Resources resources;
    const std::string out = (dir / "out").string();
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);

    const sl_golden_rect shown = {8, 4, 48, 40};
    Game game(resources, 8, shown);
    CHECK_EQ(sl_goldens_serve(), SL_OK);
    game.join();
    // The scenes' last frame is still the main target: the PPM is its crop, byte for byte.
    std::vector<uint8_t> pixels(size_t{size} * size * 4);
    REQUIRE_EQ(sl_render_read_pixels(pixels.data(), 0), SL_OK);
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

TEST_CASE("gpu goldens: a scene never matched leaves serve at the stop with SL_ERROR_NOT_FOUND") {
    const std::filesystem::path dir = case_dir("unmatched");
    const std::string scenes = write_scenes(dir, "title scene=1 tick=2\nnever scene=7\n");
    Library lib;
    const Resources resources;
    const std::string out = (dir / "out").string();
    REQUIRE_EQ(sl_goldens_open(scenes.c_str(), out.c_str()), SL_OK);
    const sl_golden_rect shown = {0, 0, size, size};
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
        const sl_golden_key key = {"scene", 1};
        const sl_golden_rect shown = {0, 0, size, size};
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
    const sl_golden_key key = {"scene", 1};
    const sl_golden_rect shown = {0, 0, size, size};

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
                            "title =1\n", "ok scene=1\ntitle ref:scene\n"}) {
        const std::string path = write_scenes(dir, bad, "bad.txt");
        CHECK_EQ(sl_goldens_open(path.c_str(), out.c_str()), SL_ERROR_IO);
    }
    const std::string widest = write_scenes(dir, "title scene=0xFFFFFFFF\n", "widest.txt");
    CHECK_EQ(sl_goldens_open(widest.c_str(), out.c_str()), SL_OK);
    CHECK_EQ(sl_goldens_open(widest.c_str(), out.c_str()), SL_ERROR_ALREADY_INITIALIZED);
    sl_goldens_close();

    REQUIRE_EQ(sl_goldens_open(good.c_str(), out.c_str()), SL_OK);
    const sl_golden_rect empty = {0, 0, 0, size};
    const sl_golden_key unnamed = {nullptr, 1};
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
