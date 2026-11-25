// SPDX-License-Identifier: GPL-3.0-or-later
#include "scene.hpp"

#include "image.hpp"

#include <sonar/dev/render.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>
#include <sonar/window.h>
#include <sonar/dev/window.h>

#if SONAR_SCENES_NATIVE
#include "render/gpu_sink.hpp"
#include "render/material_lowering.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#ifndef SONAR_SCENES_GOLDEN_DIR
#error "SONAR_SCENES_GOLDEN_DIR must name tests/scenes/goldens"
#endif
#ifndef SONAR_SCENES_OUT_DIR
#error "SONAR_SCENES_OUT_DIR must name a directory below the build"
#endif

namespace sonar::scenes {
namespace {

struct Backend {
    const char* name;
    sl_gpu_backend backend;
    bool known;
};

Backend backend_from_environment() {
    const char* name = std::getenv("SONAR_SCENE_BACKEND");
    if (!name || !*name || std::strcmp(name, "sdlgpu") == 0)
        return {"sdlgpu", SL_GPU_BACKEND_SDLGPU, true};
    if (std::strcmp(name, "gl") == 0)
        return {"gl", SL_GPU_BACKEND_GL, true};
    return {name, SL_GPU_BACKEND_AUTO, false};
}

bool updating() {
    const char* update = std::getenv("SONAR_SCENES_UPDATE");
    return update && std::strcmp(update, "1") == 0;
}

// Starts sonarlib and the GPU sink for one scene; stops both on scope exit, also when the scene aborts. With
// `windows`, the window system starts before the sink, for a scene shown in a virtual window.
class Library {
  public:
    Library(sl_gpu_backend backend, uint32_t scale, bool windows = false) {
        sl_init_desc init{};
        init.app_name = "gpu-scenes";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        if (windows) {
            // SDL's GPU device needs a video driver with Vulkan: SONAR_GPU_TEST_VIDEO_DRIVER names one, such as
            // "offscreen" on lavapipe, else the platform's default runs.
            sl_window_init_desc window_system{};
            const char* driver = std::getenv("SONAR_GPU_TEST_VIDEO_DRIVER");
            window_system.video_driver = driver && *driver ? driver : nullptr;
            REQUIRE_EQ(sl_window_init(&window_system), SL_OK);
        }
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.backend = backend;
        desc.width = width;
        desc.height = height;
        desc.render_scale = scale;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

void fail(const char* format, const char* name, const std::string& detail) {
    char message[1024];
    std::snprintf(message, sizeof(message), format, name, detail.c_str());
    ::sonar::test::fail(__FILE__, __LINE__, message);
}

// Compares what a scene drew with its golden, or writes the golden when updating.
void check(const char* name, const Backend& backend, Tolerance tolerance, const Image& actual) {
    const std::string golden = std::string(SONAR_SCENES_GOLDEN_DIR) + "/" + name + ".png";
    if (updating()) {
        if (!save_png(golden.c_str(), actual))
            fail("scene %s: could not write %s", name, golden);
        std::printf("  scene %s: wrote %s; review it before committing\n", name, golden.c_str());
        return;
    }

    Image expected;
    if (!load_png(golden.c_str(), expected)) {
        fail("scene %s: no golden at %s; run with SONAR_SCENES_UPDATE=1 and review it", name, golden);
        return;
    }
    if (expected.width != actual.width || expected.height != actual.height) {
        fail("scene %s: %s is not the scene's size", name, golden);
        return;
    }
    const std::string out = std::string(SONAR_SCENES_OUT_DIR) + "/" + backend.name + "/" + name;
    const Diff diff = compare(actual, expected, tolerance.channel);
    if (diff.share <= tolerance.share) {
        // A previous failure's pictures would mislead.
        std::error_code ignored;
        std::filesystem::remove(out + ".png", ignored);
        std::filesystem::remove(out + ".diff.png", ignored);
        return;
    }

    save_png((out + ".png").c_str(), actual);
    save_png((out + ".diff.png").c_str(), diff_image(actual, expected, tolerance.channel));
    char detail[512];
    std::snprintf(detail, sizeof(detail),
                  "%u pixels (%.3f%%, allowed %.3f%%) differ by more than %d; the largest difference is %d. See "
                  "%s.png and %s.diff.png",
                  diff.differing, diff.share * 100.0, tolerance.share * 100.0, tolerance.channel, diff.largest,
                  out.c_str(), out.c_str());
    fail("scene %s: %s", name, std::string("on ") + backend.name + ", " + detail);
}

#if SONAR_SCENES_NATIVE
// What the sink's test hook (render/gpu_sink.hpp, NativeHook) saw of a scene: each record its materials made, in
// order, and each record and variant it lowered, as format_native()'s text. With `only`, the records that draw
// natively; the rest keep the general shader.
struct NativeRecords {
    std::mutex lock;
    std::vector<render::Specialization> seen;
    std::vector<std::string> lowered;
    const std::vector<render::Specialization>* only = nullptr;
};

bool native_record(void* user, const render::Specialization& record) {
    auto* records = static_cast<NativeRecords*>(user);
    const std::lock_guard<std::mutex> guard(records->lock);
    if (std::find(records->seen.begin(), records->seen.end(), record) == records->seen.end())
        records->seen.push_back(record);
    return !records->only || std::find(records->only->begin(), records->only->end(), record) != records->only->end();
}

void lowered_record(void* user, const render::Specialization& record, const render::ShaderVariant& variant) {
    auto* records = static_cast<NativeRecords*>(user);
    char text[render::native_text_size];
    render::format_native(record, variant, text);
    const std::lock_guard<std::mutex> guard(records->lock);
    if (std::find(records->lowered.begin(), records->lowered.end(), text) == records->lowered.end())
        records->lowered.emplace_back(text);
}

// The scene drawn with the native shaders of the records `records` lets draw natively, each made before the frame
// that needs it is drawn; in `native`, whether any draw took one.
Image draw_native(const Backend& backend, uint32_t scale, void (*draw)(), NativeRecords& records, bool* native) {
    const uint32_t w = width * scale, h = height * scale;
    Image actual{w, h, std::vector<uint8_t>(size_t{w} * h * 4)};
    const render::NativeHook hook{&records, &native_record, &lowered_record};
    render::set_native_hook(&hook);
    {
        Library lib(backend.backend, scale);
        uint32_t target_w = 0, target_h = 0;
        REQUIRE_EQ(sl_render_get_target_size(&target_w, &target_h), SL_OK);
        REQUIRE_EQ(target_w, w);
        REQUIRE_EQ(target_h, h);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        draw();
        REQUIRE_EQ(sl_render_read_pixels(actual.rgba.data(), actual.rgba.size(), 0), SL_OK);
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        if (native)
            *native = stats.pipelines_specialized != 0;
    }
    render::set_native_hook(nullptr);
    return actual;
}

// SONAR_NATIVE_CORPUS names a file to which each record and variant a scene lowers is appended, a line each: the
// scenes' part of material_lowering's corpus (tests/data/material_lowering/scenes.txt), sorted and made unique.
void dump_corpus(const NativeRecords& records) {
    const char* path = std::getenv("SONAR_NATIVE_CORPUS");
    if (!path || !*path)
        return;
    std::FILE* file = std::fopen(path, "a");
    REQUIRE(file != nullptr);
    for (const std::string& line : records.lowered)
        std::fprintf(file, "%s\n", line.c_str());
    std::fclose(file);
}

// Halves the records that draw natively until one alone still draws a picture other than the general shader's,
// and writes its text and its modules beside the pictures. The record's text, or why none was found.
std::string bisect(const Backend& backend, uint32_t scale, void (*draw)(), const Image& general,
                   const std::vector<render::Specialization>& seen, const std::string& out) {
    std::vector<render::Specialization> set = seen;
    while (set.size() > 1) {
        const auto middle = set.begin() + static_cast<std::ptrdiff_t>(set.size() / 2);
        std::vector<render::Specialization> first(set.begin(), middle), second(middle, set.end());
        NativeRecords records;
        records.only = &first;
        if (draw_native(backend, scale, draw, records, nullptr).rgba != general.rgba) {
            set = std::move(first);
            continue;
        }
        NativeRecords others;
        others.only = &second;
        if (draw_native(backend, scale, draw, others, nullptr).rgba == general.rgba)
            return "no half of " + std::to_string(set.size()) + " records differs alone";
        set = std::move(second);
    }
    if (set.empty())
        return "no record drew natively";
    // The record's variants as this scene lowers them, their modules written as the sink writes them.
    NativeRecords records;
    records.only = &set;
    (void)draw_native(backend, scale, draw, records, nullptr);
    std::FILE* text = std::fopen((out + ".native.txt").c_str(), "w");
    REQUIRE(text != nullptr);
    uint32_t written = 0;
    for (const std::string& line : records.lowered) {
        render::Specialization record;
        render::ShaderVariant variant{};
        REQUIRE(render::parse_native(line.c_str(), &record, &variant));
        if (!(record == set[0]))
            continue;
        std::fprintf(text, "%s\n", line.c_str());
        render::LoweredShaders lowered;
        REQUIRE_EQ(render::lower_material(record, variant, &lowered, nullptr), SL_OK);
        const auto write = [](const std::string& path, const material_ir::Spirv& module) {
            std::FILE* file = std::fopen(path.c_str(), "wb");
            REQUIRE(file != nullptr);
            REQUIRE_EQ(std::fwrite(module.words.data(), sizeof(uint32_t), module.words.size(), file),
                       module.words.size());
            std::fclose(file);
        };
        const std::string base = out + ".native." + std::to_string(written++);
        write(base + ".vert.spv", lowered.vertex);
        write(base + ".frag.spv", lowered.fragment);
    }
    std::fclose(text);
    return "record and variants in " + out + ".native.txt, " + std::to_string(written) +
           " pairs of modules in .native.N.vert.spv and .frag.spv";
}
#endif

} // namespace

void run(const char* name, Tolerance tolerance, void (*draw)(), uint32_t scale) {
    const Backend backend = backend_from_environment();
    REQUIRE(backend.known); // SONAR_SCENE_BACKEND is sdlgpu or gl

    const uint32_t w = width * scale, h = height * scale;
#if SONAR_SCENES_NATIVE
    // The golden is compared with what each material's native shaders draw, each made before the frame that needs it
    // is drawn.
    NativeRecords records;
    bool native = false;
    const Image actual = draw_native(backend, scale, draw, records, &native);
    dump_corpus(records);
    const std::string out = std::string(SONAR_SCENES_OUT_DIR) + "/" + backend.name + "/" + name;
    {
        // A previous mismatch's files would mislead.
        std::error_code ignored;
        const std::filesystem::path dir = std::filesystem::path(out).parent_path();
        const std::string prefix = std::string(name) + ".native";
        for (const auto& entry : std::filesystem::directory_iterator(dir, ignored)) {
            const std::string file = entry.path().filename().string();
            if (file.rfind(prefix, 0) == 0 || file == std::string(name) + ".general.png")
                std::filesystem::remove(entry.path(), ignored);
        }
    }
    if (native) {
        // And the general shader, which a sink draws with until asked, draws the same bytes.
        Image general{w, h, std::vector<uint8_t>(size_t{w} * h * 4)};
        {
            Library lib(backend.backend, scale);
            draw();
            REQUIRE_EQ(sl_render_read_pixels(general.rgba.data(), general.rgba.size(), 0), SL_OK);
        }
        if (general.rgba != actual.rgba) {
            save_png((out + ".native.png").c_str(), actual);
            save_png((out + ".general.png").c_str(), general);
            save_png((out + ".diff.png").c_str(), diff_image(actual, general, 0));
            size_t first = 0;
            while (std::memcmp(&actual.rgba[first * 4], &general.rgba[first * 4], 4) == 0)
                ++first;
            const Diff diff = compare(actual, general, 0);
            const uint8_t* a = &actual.rgba[first * 4];
            const uint8_t* g = &general.rgba[first * 4];
            char detail[512];
            std::snprintf(detail, sizeof detail,
                          "its last frame differs in %u pixels, the first at (%u, %u): native %u %u %u %u, general "
                          "%u %u %u %u",
                          diff.differing, static_cast<unsigned>(first % w), static_cast<unsigned>(first / w), a[0],
                          a[1], a[2], a[3], g[0], g[1], g[2], g[3]);
            const std::string found = bisect(backend, scale, draw, general, records.seen, out);
            fail("scene %s: the native shaders' picture is not the general shader's: %s", name,
                 std::string(detail) + ". See " + out + ".native.png, .general.png and .diff.png; " + found);
            return; // the golden's comparison would write over .diff.png
        }
    }
#else
    Image actual{w, h, std::vector<uint8_t>(size_t{w} * h * 4)};
    {
        Library lib(backend.backend, scale);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        draw();
        REQUIRE_EQ(sl_render_read_pixels(actual.rgba.data(), actual.rgba.size(), 0), SL_OK);
    }
#endif
    check(name, backend, tolerance, actual);
}

namespace {

// What a virtual window of the size given, bound to the video settings, shows of the scene under the overrides, and
// in `samples` the main target's count after the present.
Image show(const Backend& backend, void (*draw)(), uint32_t window_width, uint32_t window_height,
           std::initializer_list<const char*> settings, const char* another = nullptr, uint32_t* samples = nullptr) {
    Image actual{window_width, window_height, std::vector<uint8_t>(size_t{window_width} * window_height * 4)};
    Library lib(backend.backend, 1, true);
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    for (const char* assignment : settings)
        REQUIRE_EQ(sl_settings_override(assignment), SL_OK);
    if (another)
        REQUIRE_EQ(sl_settings_override(another), SL_OK);
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = window_width;
    desc.height = window_height;
    desc.pacing = SL_WINDOW_PACING_IMMEDIATE;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    // A port's main loop, once: the window's frame records its size and settings, the scene's present makes the
    // target they ask for and draws the frame into it, and the window's present shows it through the chain.
    REQUIRE(sl_window_frame_begin(window) != 0);
    draw();
    REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    REQUIRE_EQ(sl_window_read_pixels(window, actual.rgba.data(), actual.rgba.size(), 0), SL_OK);
    if (samples)
        REQUIRE_EQ(sl_render_get_samples(samples), SL_OK);
    return actual;
}

} // namespace

void run_shown(const char* name, Tolerance tolerance, void (*draw)(), uint32_t window_width, uint32_t window_height,
               std::initializer_list<const char*> settings) {
    const Backend backend = backend_from_environment();
    REQUIRE(backend.known);
    check(name, backend, tolerance, show(backend, draw, window_width, window_height, settings));
}

void run_sampled(const char* scene, const char* one, uint32_t count, Tolerance tolerance, void (*draw)(),
                 uint32_t window_width, uint32_t window_height, std::initializer_list<const char*> settings) {
    const Backend backend = backend_from_environment();
    REQUIRE(backend.known);
    REQUIRE((count == 2 || count == 4 || count == 8));
    const std::string asked = "sonar.video.msaa=" + std::to_string(count) + "x";
    uint32_t made = 0;
    const Image actual = show(backend, draw, window_width, window_height, settings, asked.c_str(), &made);
    REQUIRE((made >= 1 && made <= count));
    const std::string name =
        made == 1 ? std::string(scene) + "_" + one : std::string(scene) + "_msaa" + std::to_string(made);
    if (updating() && made != count) {
        std::printf("  scene %s msaa%u: this GPU draws %u samples a pixel; %s.png is not written\n", scene, count, made,
                    name.c_str());
        return;
    }
    check(name.c_str(), backend, tolerance, actual);
}

sl_mesh mesh(std::initializer_list<Vertex> vertices, sl_primitive primitive) { return mesh32(vertices, {}, primitive); }

namespace {

const sl_vertex_attribute vertex_attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
    {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12},
};

} // namespace

sl_mesh mesh(const Vertex* vertices, uint32_t vertex_count, const void* indices, uint32_t index_count,
             sl_index_format format, sl_primitive primitive) {
    sl_mesh_desc desc{};
    desc.vertex_count = vertex_count;
    desc.vertex_stride = sizeof(Vertex);
    desc.attributes = vertex_attributes;
    desc.attribute_count = 2;
    desc.index_count = index_count;
    desc.index_format = index_count ? format : SL_INDEX_NONE;
    desc.primitive = primitive;
    desc.vertices = vertices;
    desc.indices = index_count ? indices : nullptr;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_mesh mesh(std::initializer_list<Vertex> vertices, std::initializer_list<uint16_t> indices, sl_primitive primitive) {
    return mesh(vertices.begin(), static_cast<uint32_t>(vertices.size()), indices.begin(),
                static_cast<uint32_t>(indices.size()), SL_INDEX_U16, primitive);
}

sl_mesh mesh32(std::initializer_list<Vertex> vertices, std::initializer_list<uint32_t> indices,
               sl_primitive primitive) {
    return mesh(vertices.begin(), static_cast<uint32_t>(vertices.size()), indices.begin(),
                static_cast<uint32_t>(indices.size()), SL_INDEX_U32, primitive);
}

sl_mesh rect(float x0, float y0, float x1, float y1, float z, sl_vec4 c) {
    return mesh({{x0, y0, z, c.x, c.y, c.z, c.w},
                 {x1, y0, z, c.x, c.y, c.z, c.w},
                 {x1, y1, z, c.x, c.y, c.z, c.w},
                 {x0, y1, z, c.x, c.y, c.z, c.w}},
                {0, 1, 2, 0, 2, 3});
}

sl_material material(sl_blend blend, sl_cull cull, uint32_t flags, float alpha_cutoff) {
    sl_material_desc desc{};
    desc.blend = blend;
    desc.cull = cull;
    desc.flags = flags;
    desc.alpha_cutoff = alpha_cutoff;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_texture texture(uint32_t w, uint32_t h, sl_texture_format format, const void* data, uint32_t mips) {
    sl_texture_desc desc{};
    desc.width = w;
    desc.height = h;
    desc.format = format;
    desc.mip_count = mips;
    desc.data = data;
    const sl_texture t = sl_texture_create(&desc);
    REQUIRE(t.id != 0);
    return t;
}

sl_view_desc view(sl_vec4 clear) {
    sl_view_desc v{};
    v.camera.view = Mat34{};
    v.camera.projection = Mat44{};
    v.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    v.clear_color = clear;
    v.clear_depth = 1.0f;
    return v;
}

Mat44 perspective(float fov_y_radians, float aspect, float near_z, float far_z) {
    const float f = 1.0f / std::tan(fov_y_radians * 0.5f);
    const float depth = far_z / (near_z - far_z);
    return {f / aspect, 0.0f, 0.0f,  0.0f,           0.0f, f,    0.0f,  0.0f,
            0.0f,       0.0f, depth, depth * near_z, 0.0f, 0.0f, -1.0f, 0.0f};
}

void draw(sl_frame* frame, sl_view view, const Draw& d) {
    sl_draw_desc desc{};
    desc.mesh = d.mesh;
    desc.material = d.material;
    desc.color = d.color;
    desc.range = d.range;
    desc.xforms = d.xform.id ? &d.xform : nullptr;
    desc.xform_count = d.xform.id ? 1 : 0;
    desc.textures = d.texture.texture.id ? &d.texture : nullptr;
    desc.texture_count = d.texture.texture.id ? 1 : 0;
    REQUIRE_EQ(sl_frame_draw(frame, view, &desc), SL_OK);
}

} // namespace sonar::scenes
