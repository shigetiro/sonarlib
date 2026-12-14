// SPDX-License-Identifier: GPL-3.0-or-later
// Port goldens (goldens.h): the scenes file, frames.tsv on the game thread, and the hand-off of each capture to the
// main thread. One mutex guards the hand-off: the game thread posts a request and waits, the main thread takes it,
// presents, reads back and writes, then marks it done. A request taken is always finished, so the game thread never
// submits another frame before the one asked for is read back. A run's display is a virtual window bound to the
// video settings, whose frame each capture begins so the main target follows it, and which each capture presents
// for the scene's window picture.
#include "fs/host_io.hpp"
#include "render/render.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/dev/render.h>
#include <sonar/log.h>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/dev/goldens.h>
#include <sonar/render.h>
#include <sonar/settings.h>
#include <sonar/window.h>
#include <sonar/dev/window.h>

#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string_view>

namespace sonar {
namespace {

struct SceneKey {
    String name;
    uint32_t value;
};

struct Scene {
    String name;
    uint32_t first_key = 0, key_count = 0; // in Goldens::keys
    bool claimed = false;                  // a frame asked for it
    bool written = false;
};

struct Goldens {
    std::mutex mutex;
    std::condition_variable changed; // a request posted or finished, a stop, or a frame call returned

    // Under mutex.
    bool open = false;
    bool stopped = false;
    sl_result failure = SL_OK; // the first capture or frames.tsv write that failed
    uint32_t in_frame = 0;     // sl_goldens_frame calls running
    uint32_t left = 0;         // scenes not written
    bool pending = false, taken = false, done = false;
    uint64_t request_frame = 0;
    sl_goldens_rect request_shown{};
    Vector<uint32_t> request_scenes; // indices into scenes, reserved for every scene at open
    sl_result request_result = SL_OK;

    // Fixed while open.
    String out_dir;
    String scenes_path;
    Vector<Scene> scenes;
    Vector<SceneKey> keys;

    // The game thread's.
    uint64_t frame = 0;
    fs::HostFile frames_file;
    uint64_t frames_offset = 0;
    String line;

    // The main thread's.
    sl_window display{}; // sl_goldens_display's virtual window; the zero handle with none
    fs::HostFile scenes_file;
    uint64_t scenes_offset = 0;
    ByteBuffer pixels; // the main target's, then the display's window's
    ByteBuffer ppm;
};

Goldens& goldens() {
    static Goldens g;
    return g;
}

// Everything open set up, released. The display's window is the caller's to destroy.
void reset(Goldens& g) {
    g.display = {};
    g.open = g.stopped = g.pending = g.taken = g.done = false;
    g.failure = g.request_result = SL_OK;
    g.in_frame = g.left = 0;
    g.request_frame = 0;
    g.request_shown = {};
    g.request_scenes.reset();
    g.out_dir.reset();
    g.scenes_path.reset();
    g.scenes.reset();
    g.keys.reset();
    g.frame = g.frames_offset = g.scenes_offset = 0;
    g.frames_file.close();
    g.scenes_file.close();
    g.line.reset();
    g.pixels.reset();
    g.ppm.reset();
}

// ---- The scenes file --------------------------------------------------------------------------------------------

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

// The next whitespace-separated token of rest, consumed; empty at the end.
std::string_view next_token(std::string_view& rest) {
    size_t begin = 0;
    while (begin < rest.size() && is_space(rest[begin]))
        ++begin;
    size_t end = begin;
    while (end < rest.size() && !is_space(rest[end]))
        ++end;
    const std::string_view token = rest.substr(begin, end - begin);
    rest.remove_prefix(end);
    return token;
}

// A u32 in hex, with or without 0x.
bool parse_hex(std::string_view text, uint32_t& out) {
    if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        text.remove_prefix(2);
    if (text.empty())
        return false;
    uint64_t value = 0;
    for (const char c : text) {
        uint32_t digit;
        if (c >= '0' && c <= '9')
            digit = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            digit = static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            digit = static_cast<uint32_t>(c - 'A' + 10);
        else
            return false;
        value = value << 4 | digit;
        if (value > UINT32_MAX)
            return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

// <key>=<hex>.
bool parse_key(std::string_view token, std::string_view& name, uint32_t& value) {
    const size_t equals = token.find('=');
    if (equals == std::string_view::npos || equals == 0)
        return false;
    name = token.substr(0, equals);
    return parse_hex(token.substr(equals + 1), value);
}

// Reads every scene of text into g.scenes and g.keys. SL_ERROR_IO for a line it cannot parse, named in the log.
sl_result parse_scenes(Goldens& g, std::string_view text) {
    uint32_t number = 0;
    while (!text.empty()) {
        const size_t newline = text.find('\n');
        std::string_view line = text.substr(0, newline);
        text.remove_prefix(newline == std::string_view::npos ? text.size() : newline + 1);
        ++number;
        if (const size_t hash = line.find('#'); hash != std::string_view::npos)
            line = line.substr(0, hash);
        const std::string_view name = next_token(line);
        if (name.empty())
            continue;
        Scene scene;
        scene.first_key = static_cast<uint32_t>(g.keys.size());
        if (!scene.name.assign(name))
            return SL_ERROR_OUT_OF_MEMORY;
        for (std::string_view token = next_token(line); !token.empty(); token = next_token(line)) {
            // sl-capture compare's note that the scene's added columns are not checked, not a key.
            if (token == "sides=any")
                continue;
            constexpr std::string_view ref = "ref:", port = "port:";
            const bool reference = token.substr(0, ref.size()) == ref;
            if (reference)
                token.remove_prefix(ref.size());
            else if (token.substr(0, port.size()) == port)
                token.remove_prefix(port.size());
            std::string_view key;
            uint32_t value = 0;
            if (!parse_key(token, key, value)) {
                SL_ERROR("goldens", "%s:%u: cannot parse \"%.*s\": a key is <name>=<hex>", g.scenes_path.c_str(),
                         number, static_cast<int>(token.size()), token.data());
                return SL_ERROR_IO;
            }
            if (reference)
                continue;
            SceneKey* added = g.keys.emplace_back();
            if (!added || !added->name.assign(key))
                return SL_ERROR_OUT_OF_MEMORY;
            added->value = value;
            ++scene.key_count;
        }
        if (!g.scenes.push_back(std::move(scene)))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    return SL_OK;
}

// Whether the frame's keys hold every value the scene gives.
bool matches(const Goldens& g, const Scene& scene, const sl_goldens_key* keys, uint32_t count) {
    for (uint32_t k = 0; k < scene.key_count; ++k) {
        const SceneKey& want = g.keys[scene.first_key + k];
        bool found = false;
        for (uint32_t i = 0; i < count && !found; ++i)
            found = want.name == std::string_view(keys[i].name) && keys[i].value == want.value;
        if (!found)
            return false;
    }
    return true;
}

// ---- Files ------------------------------------------------------------------------------------------------------

template <class... Args>
bool append_format(String& out, const char* format, Args... args) {
    char buffer[64];
    const int n = std::snprintf(buffer, sizeof buffer, format, args...);
    return n >= 0 && static_cast<size_t>(n) < sizeof buffer && out.append(std::string_view(buffer, size_t(n)));
}

// out_dir/name followed by suffix.
bool path_in(String& out, const Goldens& g, std::string_view name, std::string_view suffix) {
    out.clear();
    return out.append(g.out_dir.view()) && out.push_back('/') && out.append(name) && out.append(suffix);
}

sl_result create_file(fs::HostFile& file, const Goldens& g, std::string_view name) {
    String path;
    if (!path_in(path, g, name, ""))
        return SL_ERROR_OUT_OF_MEMORY;
    if (file.open_write(path.c_str()) != SL_OK) {
        SL_ERROR("goldens", "cannot create %s", path.c_str());
        return SL_ERROR_IO;
    }
    return SL_OK;
}

// Appends frame's line to frames.tsv. The game thread.
sl_result write_frame_line(Goldens& g, uint64_t frame, const sl_goldens_key* keys, uint32_t count) {
    String& line = g.line;
    line.clear();
    bool ok = append_format(line, "%llu", static_cast<unsigned long long>(frame));
    for (uint32_t i = 0; ok && i < count; ++i)
        ok = line.push_back('\t') && line.append(keys[i].name) && append_format(line, "=%x", keys[i].value);
    if (!ok || !line.push_back('\n'))
        return SL_ERROR_OUT_OF_MEMORY;
    if (g.frames_file.write_at(g.frames_offset, line.c_str(), line.size()) != SL_OK) {
        SL_ERROR("goldens", "cannot write %s/frames.tsv", g.out_dir.c_str());
        return SL_ERROR_IO;
    }
    g.frames_offset += line.size();
    return SL_OK;
}

// Fills g.ppm with a binary PPM of width x height pixels: `rows` holds RGBA8 rows `stride` pixels apart, and each
// row is taken from its pixel x on.
sl_result make_ppm(Goldens& g, const uint8_t* rows, uint32_t stride, uint32_t x, uint32_t width, uint32_t height) {
    char header[48];
    const int header_size = std::snprintf(header, sizeof header, "P6\n%u %u\n255\n", width, height);
    if (!g.ppm.resize(size_t(header_size) + size_t{width} * height * 3))
        return SL_ERROR_OUT_OF_MEMORY;
    std::memcpy(g.ppm.data(), header, size_t(header_size));
    uint8_t* to = g.ppm.data() + header_size;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* from = rows + (size_t{y} * stride + x) * 4;
        for (uint32_t i = 0; i < width; ++i, from += 4, to += 3) {
            to[0] = from[0];
            to[1] = from[1];
            to[2] = from[2];
        }
    }
    return SL_OK;
}

// Writes size bytes as out_dir/<scene><suffix>.
sl_result write_scene_file(const Goldens& g, const Scene& scene, std::string_view suffix, const void* data,
                           size_t size) {
    String path;
    if (!path_in(path, g, scene.name.view(), suffix))
        return SL_ERROR_OUT_OF_MEMORY;
    fs::HostFile file;
    if (file.open_write(path.c_str()) != SL_OK || file.write_at(0, data, size) != SL_OK) {
        SL_ERROR("goldens", "cannot write %s", path.c_str());
        return SL_ERROR_IO;
    }
    return SL_OK;
}

// Writes g.ppm as out_dir/<scene><suffix>.
sl_result write_ppm(const Goldens& g, const Scene& scene, std::string_view suffix) {
    return write_scene_file(g, scene, suffix, g.ppm.data(), g.ppm.size());
}

// Presents the display's window at alpha 1 and writes what it showed, the whole of it, as each scene's window
// picture.
sl_result capture_window(Goldens& g, uint64_t frame, const uint32_t* scenes, size_t count) {
    sl_window_info info{};
    sl_result result = sl_window_present(g.display, 1.0f);
    if (result == SL_OK)
        result = sl_window_get_info(g.display, &info);
    if (result == SL_OK && !g.pixels.resize(size_t{info.pixel_width} * info.pixel_height * 4))
        return SL_ERROR_OUT_OF_MEMORY;
    if (result == SL_OK)
        result = sl_window_read_pixels(g.display, g.pixels.data(), g.pixels.size(), 0);
    if (result != SL_OK) {
        SL_ERROR("goldens", "frame %llu: the display's window picture failed: %s",
                 static_cast<unsigned long long>(frame), sl_result_string(result));
        return result;
    }
    if ((result = make_ppm(g, g.pixels.data(), info.pixel_width, 0, info.pixel_width, info.pixel_height)) != SL_OK)
        return result;
    for (size_t i = 0; i < count; ++i)
        if ((result = write_ppm(g, g.scenes[scenes[i]], ".window.ppm")) != SL_OK)
            return result;
    return SL_OK;
}

// Presents the frame submitted last at alpha 1, reads it back, and writes each scene of the request, then with a
// display each scene's window picture. The main thread, while the game thread waits.
sl_result capture(Goldens& g, uint64_t frame, const sl_goldens_rect& shown, const uint32_t* scenes, size_t count) {
    // The display's frame: the video settings apply, and the present makes the target the display asks for.
    if (g.display.id)
        (void)sl_window_frame_begin(g.display);
    sonar::render_settle_texture_packs(); // the replacements loaded so far, drawn in this frame too
    sl_result result = sl_render_present(1.0f);
    if (result != SL_OK) {
        SL_ERROR("goldens", "frame %llu: the present failed: %s", static_cast<unsigned long long>(frame),
                 sl_result_string(result));
        return result;
    }
    sl_target_layout layout{};
    if ((result = sl_render_get_target_layout(&layout)) != SL_OK)
        return result;
    // shown is in the logical frame, in logical pixels, which the added columns surround: half on each side.
    if (shown.x >= layout.width || shown.width > layout.width - shown.x || shown.y >= layout.height ||
        shown.height > layout.height - shown.y) {
        SL_ERROR("goldens", "frame %llu: the shown rectangle %u %u %u %u is not inside the %u x %u frame",
                 static_cast<unsigned long long>(frame), shown.x, shown.y, shown.width, shown.height, layout.width,
                 layout.height);
        return SL_ERROR_INVALID_ARGUMENT;
    }
    // In the target's pixels, the render scale's a side for each logical one.
    const uint32_t scale = layout.scale;
    const uint32_t width = (layout.width + layout.added_columns) * scale, height = layout.height * scale;
    // The target's columns from shown.x: shown in the middle and half the added columns on each side, so the margin
    // shown leaves of the logical frame is left at each edge of the display.
    const uint32_t out_width = (shown.width + layout.added_columns) * scale;
    if (!g.pixels.resize(size_t{width} * height * 4))
        return SL_ERROR_OUT_OF_MEMORY;
    if ((result = sl_render_read_pixels(g.pixels.data(), g.pixels.size(), 0)) != SL_OK) {
        SL_ERROR("goldens", "frame %llu: the read back failed: %s", static_cast<unsigned long long>(frame),
                 sl_result_string(result));
        return result;
    }
    if ((result = make_ppm(g, g.pixels.data() + size_t{shown.y} * scale * width * 4, width, shown.x * scale, out_width,
                           shown.height * scale)) != SL_OK)
        return result;

    // The frame's classes (classes.hpp), wanted through the run: classed at its submit, which the game thread made
    // before it asked for this capture.
    String classes;
    if ((result = render::classes_tsv(classes)) == SL_ERROR_OUT_OF_MEMORY)
        return result;
    const bool classed = result == SL_OK;

    String line;
    for (size_t i = 0; i < count; ++i) {
        const Scene& scene = g.scenes[scenes[i]];
        if ((result = write_ppm(g, scene, ".ppm")) != SL_OK)
            return result;
        if (classed && (result = write_scene_file(g, scene, ".classes.tsv", classes.c_str(), classes.size())) != SL_OK)
            return result;
        line.clear();
        if (!line.append(scene.name.view()) ||
            !append_format(line, "\t%llu\t%u\t%u\t%u\t%u\n", static_cast<unsigned long long>(frame), shown.x, shown.y,
                           shown.width, shown.height))
            return SL_ERROR_OUT_OF_MEMORY;
        if (g.scenes_file.write_at(g.scenes_offset, line.c_str(), line.size()) != SL_OK) {
            SL_ERROR("goldens", "cannot write %s/scenes.tsv", g.out_dir.c_str());
            return SL_ERROR_IO;
        }
        g.scenes_offset += line.size();
        SL_INFO("goldens", "scene %s: frame %llu", scene.name.c_str(), static_cast<unsigned long long>(frame));
    }
    return g.display.id ? capture_window(g, frame, scenes, count) : SL_OK;
}

sl_result open_files(Goldens& g, const char* scenes, const char* out_dir) {
    if (!g.scenes_path.assign(scenes) || !g.out_dir.assign(out_dir))
        return SL_ERROR_OUT_OF_MEMORY;
    ByteBuffer text;
    if (fs::host_read_file(scenes, text) != SL_OK) {
        SL_ERROR("goldens", "cannot read the scenes file %s", scenes);
        return SL_ERROR_IO;
    }
    sl_result result = parse_scenes(g, std::string_view(reinterpret_cast<const char*>(text.data()), text.size()));
    if (result != SL_OK)
        return result;
    if (!g.request_scenes.reserve(g.scenes.size()))
        return SL_ERROR_OUT_OF_MEMORY;
    if (fs::host_create_directories(out_dir) != SL_OK) {
        SL_ERROR("goldens", "cannot create %s", out_dir);
        return SL_ERROR_IO;
    }
    if ((result = create_file(g.frames_file, g, "frames.tsv")) != SL_OK ||
        (result = create_file(g.scenes_file, g, "scenes.tsv")) != SL_OK)
        return result;
    g.left = static_cast<uint32_t>(g.scenes.size());
    return SL_OK;
}

} // namespace
} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_goldens_open(const char* scenes, const char* out_dir) {
    if (!sl_render_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    Goldens& g = goldens();
    {
        std::lock_guard lock(g.mutex);
        if (g.open)
            return SL_ERROR_ALREADY_INITIALIZED;
    }
    uint32_t width = 0, height = 0;
    if (sl_render_get_target_size(&width, &height) == SL_ERROR_UNSUPPORTED)
        return SL_ERROR_UNSUPPORTED;
    if (!scenes || !out_dir)
        return SL_ERROR_INVALID_ARGUMENT;
    // Not open, so no frame call touches the state: it returns at once.
    const sl_result result = open_files(g, scenes, out_dir);
    std::lock_guard lock(g.mutex);
    if (result != SL_OK) {
        reset(g);
        return result;
    }
    SL_INFO("goldens", "%u scenes from %s into %s", g.left, scenes, out_dir);
    g.open = true;
    // A capture draws what a player's frame draws once its shaders are made, whatever the host's speed: specialized
    // shaders on, each frame waiting for its own. A run with a display takes the switch from its window's setting.
    // It is drawn at the whole render scale, whatever dynamic resolution or a followed window's box asks, so the
    // target is the layout's scale times its logical size, and in GX's exact steps, whatever
    // sonar.video.exact_materials asks: goldens are of the Exact tier. They draw the game's own textures, packs held
    // off, but a run with a display takes its window's sonar.video.texture_packs, off unless the run sets it; and
    // without generated mipmaps, anisotropy or a LOD bias, but for a display's sonar.video.mipmaps, anisotropy and
    // lod_bias, off unless the run sets them. Bloom and ambient occlusion are held off the same way, but for a
    // display's sonar.video.bloom and ambient_occlusion, and so are the lighting and shadows, but for a display's
    // sonar.video.pixel_lighting, made_normals, added_lights and shadows. The frames' classes are found through the
    // run, each scene's written beside its picture, its rules loaded at the first submit.
    (void)sl_render_set_shader_wait(1);
    (void)sl_render_set_specialized_shaders(1);
    sonar::render_hold_whole_scale(true);
    sonar::render_hold_exact_materials(true);
    sonar::render_hold_texture_packs_off(true);
    sonar::render_hold_texture_detail_off(true);
    sonar::render_hold_effects_off(true);
    sonar::render_hold_lighting_off(true);
    render::classes_want(render::classes_want_goldens, true);
    return SL_OK;
}

sl_result sl_goldens_display(uint32_t width, uint32_t height) {
    Goldens& g = goldens();
    {
        std::lock_guard lock(g.mutex);
        if (!g.open)
            return SL_ERROR_NOT_INITIALIZED;
    }
    if (!sl_window_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (g.display.id)
        return SL_ERROR_ALREADY_INITIALIZED;
    constexpr uint32_t max_side = 16384; // a virtual window's (window.h)
    if (width == 0 || height == 0 || width > max_side || height > max_side)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_window_desc desc{};
    desc.title = "goldens";
    desc.width = width;
    desc.height = height;
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.pacing =
        SL_WINDOW_PACING_IMMEDIATE; // sonar.video.pacing's default at the bind below: no capture waits for a refresh
    const sl_window window = sl_window_create(&desc);
    if (!window.id)
        return SL_ERROR_UNSUPPORTED; // the window system logged why
    const sl_result result = sl_window_settings_bind(window);
    if (result != SL_OK) {
        sl_window_destroy(window);
        return result;
    }
    SL_INFO("goldens", "a display of %u x %u", width, height);
    // The window's sonar.video.texture_packs decides (sl_goldens_open), from now, as a player's window has its packs
    // from its first frame: a present makes them follow the display, and none comes before the first capture's,
    // after the game made most of its textures.
    sonar::render_hold_texture_packs_off(false);
    const sl_setting packs = sl_settings_find("sonar.video.texture_packs");
    (void)sl_render_set_texture_packs(packs.id && sl_settings_get_bool(packs) != 0);
    // Its sonar.video.mipmaps, anisotropy and lod_bias the same way, applied now: a present applies them, and none
    // comes before the first capture's, so the game's textures would get no levels before it.
    sonar::render_hold_texture_detail_off(false);
    sonar::render_take_display_texture_detail();
    // And its sonar.video.bloom and ambient_occlusion, for a picture to look at.
    sonar::render_hold_effects_off(false);
    sonar::render_take_display_effects();
    // And its lighting, applied now, before the game makes its meshes, which would otherwise be given no normals.
    sonar::render_hold_lighting_off(false);
    const auto on = [](const char* key) {
        const sl_setting setting = sl_settings_find(key);
        return setting.id && sl_settings_get_bool(setting) != 0;
    };
    (void)sl_render_set_lighting((on("sonar.video.pixel_lighting") ? SL_LIGHTING_PER_PIXEL : 0u) |
                                 (on("sonar.video.made_normals") ? SL_LIGHTING_MADE_NORMALS : 0u) |
                                 (on("sonar.video.added_lights") ? SL_LIGHTING_ADDED : 0u) |
                                 (on("sonar.video.improved_effects") ? SL_LIGHTING_IMPROVED_EFFECTS : 0u));
    // And its shadows, read by their chosen name as the window reads them: off for a name that is none of them.
    const sl_setting shadows = sl_settings_find("sonar.video.shadows");
    const char* const shadows_name =
        shadows.id ? sl_settings_get_choice_name(shadows, sl_settings_get_choice(shadows)) : nullptr;
    constexpr const char* shadows_names[] = {"off", "low", "medium", "high", "rays"};
    for (uint32_t i = 0; shadows_name && i < std::size(shadows_names); ++i)
        if (!std::strcmp(shadows_name, shadows_names[i]))
            (void)sl_render_set_shadows(static_cast<sl_shadows>(i));
    // And its reflections, the same way.
    const sl_setting reflections = sl_settings_find("sonar.video.reflections");
    const char* const reflections_name =
        reflections.id ? sl_settings_get_choice_name(reflections, sl_settings_get_choice(reflections)) : nullptr;
    constexpr const char* reflections_names[] = {"off", "planar", "screen", "rays"};
    for (uint32_t i = 0; reflections_name && i < std::size(reflections_names); ++i)
        if (!std::strcmp(reflections_name, reflections_names[i]))
            (void)sl_render_set_reflections(static_cast<sl_reflections>(i));
    // The display's first frame begins now, and the main target follows it from here, at its size, samples and
    // settings, as it follows a player's window from its first frame: the game's frames are submitted, and their
    // draws' pipelines claimed, under them, so the first capture's frame takes those its settings choose, as a
    // multisampled cutout's smoothed edge. After the setters above, which a followed target refuses.
    (void)sl_window_frame_begin(window);
    sonar::render_follow_display();
    g.display = window;
    return SL_OK;
}

sl_result sl_goldens_frame(const sl_goldens_key* keys, uint32_t count, const sl_goldens_rect* shown) {
    Goldens& g = goldens();
    std::unique_lock lock(g.mutex);
    if (!g.open)
        return SL_ERROR_NOT_INITIALIZED;
    if (!shown || shown->width == 0 || shown->height == 0 || (count && !keys))
        return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i)
        if (!keys[i].name)
            return SL_ERROR_INVALID_ARGUMENT;
    ++g.in_frame;
    lock.unlock();

    const uint64_t frame = ++g.frame;
    sl_result result = write_frame_line(g, frame, keys, count);

    lock.lock();
    if (result != SL_OK) {
        if (g.failure == SL_OK)
            g.failure = result;
    } else if (!g.stopped && g.failure == SL_OK) {
        g.request_scenes.clear();
        for (uint32_t i = 0; i < g.scenes.size(); ++i)
            if (!g.scenes[i].claimed && matches(g, g.scenes[i], keys, count))
                (void)g.request_scenes.push_back(i); // reserved for every scene
        if (!g.request_scenes.empty()) {
            for (const uint32_t i : g.request_scenes)
                g.scenes[i].claimed = true;
            g.pending = true;
            g.taken = g.done = false;
            g.request_frame = frame;
            g.request_shown = *shown;
            g.changed.notify_all();
            g.changed.wait(lock, [&] { return g.done || (g.stopped && !g.taken); });
            if (g.done)
                result = g.request_result;
            g.pending = g.taken = g.done = false;
        }
    }
    if (--g.in_frame == 0)
        g.changed.notify_all();
    return result;
}

sl_result sl_goldens_serve(void) {
    Goldens& g = goldens();
    std::unique_lock lock(g.mutex);
    if (!g.open)
        return SL_ERROR_NOT_INITIALIZED;
    for (;;) {
        if (g.failure != SL_OK)
            return g.failure;
        if (g.left == 0)
            return SL_OK;
        if (g.stopped) {
            for (const Scene& scene : g.scenes)
                if (!scene.written)
                    SL_WARN("goldens", "scene %s was not captured", scene.name.c_str());
            return SL_ERROR_NOT_FOUND;
        }
        if (g.pending && !g.taken) {
            g.taken = true;
            const uint64_t frame = g.request_frame;
            const sl_goldens_rect shown = g.request_shown;
            // The game thread leaves the request alone until it is done.
            lock.unlock();
            const sl_result result = capture(g, frame, shown, g.request_scenes.data(), g.request_scenes.size());
            lock.lock();
            if (result == SL_OK) {
                for (const uint32_t i : g.request_scenes)
                    g.scenes[i].written = true;
                g.left -= static_cast<uint32_t>(g.request_scenes.size());
            } else if (g.failure == SL_OK) {
                g.failure = result;
            }
            g.request_result = result;
            g.done = true;
            g.changed.notify_all();
            continue;
        }
        g.changed.wait(lock);
    }
}

void sl_goldens_stop(void) {
    Goldens& g = goldens();
    std::lock_guard lock(g.mutex);
    if (!g.open)
        return;
    g.stopped = true;
    g.changed.notify_all();
}

void sl_goldens_close(void) {
    Goldens& g = goldens();
    std::unique_lock lock(g.mutex);
    if (!g.open)
        return;
    g.stopped = true;
    g.changed.notify_all();
    g.changed.wait(lock, [&] { return g.in_frame == 0; });
    const sl_window display = g.display;
    reset(g);
    lock.unlock();
    (void)sl_render_set_shader_wait(0);
    sonar::render_hold_whole_scale(false);
    sonar::render_hold_exact_materials(false);
    sonar::render_hold_texture_packs_off(false);
    sonar::render_hold_texture_detail_off(false);
    sonar::render_hold_effects_off(false);
    sonar::render_hold_lighting_off(false);
    render::classes_want(render::classes_want_goldens, false);
    if (display.id) {
        sl_window_destroy(display);
        (void)sl_render_set_texture_packs(0); // the display's settings end with it
        (void)sl_render_set_mipmaps(0);
        (void)sl_render_set_anisotropy(0);
        (void)sl_render_set_lod_bias(0.0f);
        (void)sl_render_set_bloom(SL_BLOOM_OFF);
        (void)sl_render_set_ambient_occlusion(0);
        (void)sl_render_set_lighting(0);
        (void)sl_render_set_shadows(SL_SHADOWS_OFF);
        (void)sl_render_set_reflections(SL_REFLECTIONS_OFF);
    }
}

} // extern "C"
