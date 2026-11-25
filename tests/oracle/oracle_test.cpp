// SPDX-License-Identifier: GPL-3.0-or-later
// The FIFO-log oracle: each log of a corpus of FIFO logs plays through the GX front end into the
// GPU sink, and each frame Dolphin's software renderer has a reference for is compared with it. The corpus is never
// committed; SONAR_CORPUS_DIR names it. Its logs are <corpus>/fifo/<name>.dff, and a log's references are
// <corpus>/fifo/<name>/<frame>.png, each named by its frame's index from 0.
#include <sonar/gx/dff.h>
#include <sonar/gx_frontend.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "image.hpp"
#include "sl_test.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#ifndef SONAR_ORACLE_OUT_DIR
#error "SONAR_ORACLE_OUT_DIR must name a directory below the build"
#endif

namespace fs = std::filesystem;
using sonar::scenes::Image;

namespace {

// Rasterization edges differ slightly between Dolphin's software renderer and a GPU.
constexpr int channel_tolerance = 8;
constexpr double share_tolerance = 0.01;

// Generous per-frame capacities: the front end starts a view at each change of projection, viewport or scissor.
constexpr uint32_t max_views = 1024, max_draws = 65536;

struct Reference {
    uint32_t frame;
    fs::path path;
};

void fail(const std::string& message) { ::sonar::test::fail(__FILE__, __LINE__, message.c_str()); }

std::string format(const char* format, auto... args) {
    char text[1024];
    std::snprintf(text, sizeof(text), format, args...);
    return text;
}

// The PNGs in dir whose names are frame indices, in frame order.
std::vector<Reference> references(const fs::path& dir) {
    std::vector<Reference> out;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir, error)) {
        const std::string stem = entry.path().stem().string();
        if (entry.path().extension() != ".png" || stem.empty() || stem.size() > 9 ||
            !std::all_of(stem.begin(), stem.end(), [](char c) { return c >= '0' && c <= '9'; }))
            continue;
        out.push_back({static_cast<uint32_t>(std::stoul(stem)), entry.path()});
    }
    std::sort(out.begin(), out.end(), [](const Reference& a, const Reference& b) { return a.frame < b.frame; });
    // 7.png and 007.png name one frame: the first stands.
    out.erase(
        std::unique(out.begin(), out.end(), [](const Reference& a, const Reference& b) { return a.frame == b.frame; }),
        out.end());
    return out;
}

// Starts sonarlib and the GPU sink with a main target of one log's frames; stops both on scope exit.
class Library {
  public:
    Library(uint32_t width, uint32_t height) {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "oracle";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        started = sl_init(&init) == SL_OK;
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.backend = SL_GPU_BACKEND_SDLGPU;
        desc.width = width;
        desc.height = height;
        desc.max_views = max_views;
        desc.max_draws = max_draws;
        desc.max_xforms = max_draws;
        started = started && sl_render_init(&desc) == SL_OK;
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    bool started = false;
};

// Compares a rendered frame with its reference, leaving pictures of a failure in out (without its extension).
void compare(const std::string& label, const Image& actual, const Image& expected, const std::string& out) {
    const sonar::scenes::Diff diff = sonar::scenes::compare(actual, expected, channel_tolerance);
    std::printf("  %s: %.3f%% of pixels differ by more than %d; the largest difference is %d\n", label.c_str(),
                diff.share * 100.0, channel_tolerance, diff.largest);
    std::error_code ignored;
    if (diff.share <= share_tolerance) {
        fs::remove(out + ".png", ignored);
        fs::remove(out + ".diff.png", ignored);
        return;
    }
    sonar::scenes::save_png((out + ".png").c_str(), actual);
    sonar::scenes::save_png((out + ".diff.png").c_str(),
                            sonar::scenes::diff_image(actual, expected, channel_tolerance));
    fail(format("%s: %.3f%% of pixels differ, %.3f%% allowed. See %s.png and %s.diff.png", label.c_str(),
                diff.share * 100.0, share_tolerance * 100.0, out.c_str(), out.c_str()));
}

// Plays one log up to its last reference, comparing each frame that has one.
void check_log(const fs::path& path) {
    const std::string name = path.stem().string();
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    sl_gx_dff dff;
    const sl_gx_dff_result opened = sl_gx_dff_open(bytes.data(), bytes.size(), &dff);
    if (opened != SL_GX_DFF_OK)
        return fail(format("%s: not a FIFO log the reader takes (%d)", name.c_str(), opened));

    const std::vector<Reference> refs = references(path.parent_path() / name);
    if (refs.empty())
        return fail(format("%s: no references in %s", name.c_str(), (path.parent_path() / name).string().c_str()));
    if (refs.back().frame >= dff.frame_count)
        return fail(format("%s: a reference for frame %u of %u", name.c_str(), refs.back().frame, dff.frame_count));
    Image expected;
    if (!sonar::scenes::load_png(refs.front().path.string().c_str(), expected))
        return fail(format("%s: cannot read %s", name.c_str(), refs.front().path.string().c_str()));
    const uint32_t width = expected.width, height = expected.height;

    std::vector<unsigned char> mem1(sl_gx_dff_memory_size(dff.mem1_size));
    std::vector<unsigned char> mem2((dff.flags & SL_GX_DFF_WII) ? sl_gx_dff_memory_size(dff.mem2_size) : 0);
    sl_gx_dff_memory memory{mem1.data(), mem1.size(), mem2.empty() ? nullptr : mem2.data(), mem2.size()};

    Library lib(width, height);
    if (!lib.started)
        return fail(format("%s: the GPU sink did not start at %u x %u", name.c_str(), width, height));
    sl_gxf* gxf = sl_gxf_create(nullptr);
    if (!gxf)
        return fail(format("%s: out of memory", name.c_str()));
    sl_gxf_load_dff_state(gxf, &dff);

    size_t next = 0;
    for (uint32_t index = 0; index <= refs.back().frame; ++index) {
        const std::string label = format("%s frame %u", name.c_str(), index);
        sl_gx_dff_frame frame;
        size_t offset = 0;
        const sl_gx_dl_result played = sl_gx_dff_frame_get(&dff, index, &frame) == SL_GX_DFF_OK
                                           ? sl_gxf_dff_frame(gxf, &dff, &frame, &memory, &offset)
                                           : SL_GX_DL_INVALID_ARGUMENT;
        if (played != SL_GX_DL_OK) {
            fail(format("%s: playback stopped at byte %zu (%d)", label.c_str(), offset, played));
            break;
        }
        sl_frame* f = sl_frame_begin();
        if (!f) {
            fail(format("%s: no frame to record into", label.c_str()));
            break;
        }
        if (sl_gxf_record(gxf, f) != SL_OK)
            std::printf("  %s: the render module refused some of the frame\n", label.c_str());
        if (sl_frame_submit(f) != SL_OK || sl_render_present(1.0f, nullptr) != SL_OK) {
            fail(format("%s: the frame did not present", label.c_str()));
            break;
        }
        if (refs[next].frame != index)
            continue;
        if (index != refs.front().frame && !sonar::scenes::load_png(refs[next].path.string().c_str(), expected)) {
            fail(format("%s: cannot read %s", label.c_str(), refs[next].path.string().c_str()));
            break;
        }
        ++next;
        if (expected.width != width || expected.height != height) {
            fail(format("%s: its reference is not the size of the log's first", label.c_str()));
            continue;
        }
        Image actual{width, height, std::vector<uint8_t>(size_t{width} * height * 4)};
        if (sl_render_read_pixels(actual.rgba.data(), 0) != SL_OK) {
            fail(format("%s: the main target could not be read", label.c_str()));
            break;
        }
        compare(label, actual, expected, format("%s/%s/%u", SONAR_ORACLE_OUT_DIR, name.c_str(), index));
    }
    sl_gxf_destroy(gxf);
}

} // namespace

TEST_CASE("oracle: FIFO logs render as Dolphin's software renderer renders them") {
    const char* corpus = std::getenv("SONAR_CORPUS_DIR");
    REQUIRE(corpus && *corpus); // the corpus tier needs a corpus
    std::vector<fs::path> logs;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(fs::path(corpus) / "fifo", error))
        if (entry.path().extension() == ".dff")
            logs.push_back(entry.path());
    std::sort(logs.begin(), logs.end());
    REQUIRE(!logs.empty()); // <corpus>/fifo holds at least one log
    for (const fs::path& log : logs)
        check_log(log);
}
