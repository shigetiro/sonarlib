// GX textures made native on the GPU sink, headless: formats/gx's texture cache and the emu64 kit's tiles, drawn
// point sampled over a 64 x 64 main target and read back texel by texel. Each format's native texture samples as
// formats/gx's decoder decodes the texture to RGBA8 (its own tests check that against values worked out by hand),
// CMPR's endpoints included; each level of a mipmapped texture samples as that level decodes; and the kit's tiles
// read their palettes as GX does, loaded in the host's byte order (decisions.md D16); and a texture pack's BC1, BC7
// and PNG replacements, written by the test, sample in place of the textures they replace, an I8 texture's with the
// replacement's own channels, until packs go off. Needs a GPU.
#include <sonar/base/hash.h>
#include <sonar/base/math.hpp>
#include <sonar/emu64/texture.h>
#include <sonar/fs.h>
#include <sonar/gx/texture_cache.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "fs_test_util.hpp"
#include "sl_test.hpp"
#include "texture_pack_files.hpp"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr uint32_t size = 64;

// The GPU sink's render module, with a game's ID and the file system's user directory when given.
class Library {
  public:
    explicit Library(const char* game_id = nullptr, const char* user_root = nullptr) {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "gpu-gx-texture-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        init.game_id = game_id;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        if (user_root) {
            sl_fs_desc fs{};
            fs.user_root = user_root;
            fs.io_threads = 1;
            REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
        }
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = desc.height = size;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// Bytes from a fixed seed.
class Bytes {
  public:
    explicit Bytes(uint32_t seed) : state_(seed) {}
    uint8_t next() {
        state_ = state_ * 1664525u + 1013904223u;
        return static_cast<uint8_t>(state_ >> 24);
    }
    std::vector<uint8_t> take(size_t n) {
        std::vector<uint8_t> out(n);
        for (uint8_t& b : out)
            b = next();
        return out;
    }

  private:
    uint32_t state_;
};

// Draws a clip-space square, texture coordinates 0 to 1 from the top left, sampling binding, and reads it back.
class Target {
  public:
    Target() {
        const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                                  -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
        const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
        sl_mesh_desc m{};
        m.vertex_count = 6;
        m.vertex_stride = 20;
        m.attributes = attributes;
        m.attribute_count = 2;
        m.vertices = vertices;
        mesh_ = sl_mesh_create(&m);
        REQUIRE(mesh_.id != 0);
        const sl_material_desc material{};
        material_ = sl_material_create(&material);
        REQUIRE(material_.id != 0);
    }
    ~Target() {
        sl_mesh_release(mesh_);
        sl_material_release(material_);
    }
    Target(const Target&) = delete;
    Target& operator=(const Target&) = delete;

    const std::vector<uint8_t>& draw(const sl_texture_binding& binding) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc vd{};
        vd.camera.view = sonar::Mat34{};
        vd.camera.projection = sonar::Mat44{};
        vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        vd.clear_color = {0, 0, 0, 1};
        vd.clear_depth = 1;
        const sl_view view = sl_frame_view(frame, &vd);
        sl_draw_desc d{};
        d.mesh = mesh_;
        d.material = material_;
        d.color = {1, 1, 1, 1};
        d.textures = &binding;
        d.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
        pixels_.assign(size_t{size} * size * 4, 0);
        REQUIRE_EQ(sl_render_read_pixels(pixels_.data(), 0), SL_OK);
        return pixels_;
    }

  private:
    sl_mesh mesh_{};
    sl_material material_{};
    std::vector<uint8_t> pixels_;
};

// Texels of a width x height RGBA8 image that differ by more than 1 in a channel from the pixels at their centers,
// the first of them reported under what.
uint32_t mismatches(const char* what, const std::vector<uint8_t>& pixels, const std::vector<uint8_t>& expected,
                    uint32_t width, uint32_t height) {
    uint32_t wrong = 0;
    const uint32_t sx = size / width, sy = size / height;
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* want = &expected[(size_t{y} * width + x) * 4];
            const uint8_t* got = &pixels[(size_t{y * sy + sy / 2} * size + x * sx + sx / 2) * 4];
            bool same = true;
            for (int c = 0; c < 4; ++c)
                same = same && std::abs(want[c] - got[c]) <= 1;
            if (!same && wrong++ == 0)
                std::fprintf(stderr, "  %s: texel (%u, %u) is %d %d %d %d, decoded %d %d %d %d\n", what, x, y, got[0],
                             got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
        }
    return wrong;
}

std::vector<uint8_t> decoded(const sl_gx_texture& t) {
    std::vector<uint8_t> out(sl_gx_texture_decoded_size(&t, SL_GX_TARGET_RGBA8));
    REQUIRE(!out.empty());
    REQUIRE_EQ(sl_gx_texture_decode(&t, SL_GX_TARGET_RGBA8, out.data(), out.size()), out.size());
    return out;
}

sl_texture_binding point_sampled(sl_texture texture, float lod = 0) {
    sl_gx_texmap sampling{};
    sampling.min_filter = SL_GX_NEAR_MIP_NEAR;
    sampling.mag_filter = SL_GX_NEAR;
    sampling.min_lod = sampling.max_lod = lod;
    sl_texture_binding b{};
    b.texture = texture;
    sl_gx_sampler(&sampling, &b.sampler);
    return b;
}

// A size x size replacement: its file's bytes, and the RGBA8 texels it samples as, rows top to bottom. Each 4 x 4
// block is one color, so BC1 and BC7 hold it exactly.
struct Replacement {
    std::string file;
    std::vector<uint8_t> texels;
};

uint8_t channel(uint32_t block, uint32_t c) { return static_cast<uint8_t>(block * 53 + c * 97 + 17); }

// BC1: each block's two endpoints the same RGB565 color, every index 0.
Replacement bc1() {
    Replacement r;
    r.texels.resize(size_t{size} * size * 4);
    std::string blocks;
    for (uint32_t b = 0; b < (size / 4) * (size / 4); ++b) {
        const uint32_t r5 = channel(b, 0) >> 3, g6 = channel(b, 1) >> 2, b5 = channel(b, 2) >> 3;
        const auto color = static_cast<uint16_t>(r5 << 11 | g6 << 5 | b5);
        const uint8_t rgba[4] = {static_cast<uint8_t>(r5 << 3 | r5 >> 2), static_cast<uint8_t>(g6 << 2 | g6 >> 4),
                                 static_cast<uint8_t>(b5 << 3 | b5 >> 2), 0xff};
        const char block[8] = {static_cast<char>(color),
                               static_cast<char>(color >> 8),
                               static_cast<char>(color),
                               static_cast<char>(color >> 8),
                               0,
                               0,
                               0,
                               0};
        blocks.append(block, 8);
        const uint32_t bx = b % (size / 4) * 4, by = b / (size / 4) * 4;
        for (uint32_t y = by; y < by + 4; ++y)
            for (uint32_t x = bx; x < bx + 4; ++x)
                std::copy(rgba, rgba + 4, &r.texels[(size_t{y} * size + x) * 4]);
    }
    sonar::test::DdsFile f;
    f.width = f.height = size;
    f.fourcc = sonar::test::dds_fourcc("DXT1");
    f.texels = blocks;
    r.file = f.bytes();
    return r;
}

// BC7: each block mode 6, its two endpoints the same color of odd channels, both p-bits 1, every index 0.
Replacement bc7() {
    Replacement r;
    r.texels.resize(size_t{size} * size * 4);
    std::string blocks;
    for (uint32_t b = 0; b < (size / 4) * (size / 4); ++b) {
        const uint8_t rgba[4] = {static_cast<uint8_t>(channel(b, 0) | 1), static_cast<uint8_t>(channel(b, 1) | 1),
                                 static_cast<uint8_t>(channel(b, 2) | 1), 0xff};
        uint8_t block[16] = {};
        uint32_t at = 0;
        const auto put = [&](uint32_t value, uint32_t bits) {
            for (uint32_t i = 0; i < bits; ++i, ++at)
                block[at / 8] = static_cast<uint8_t>(block[at / 8] | ((value >> i) & 1u) << (at % 8));
        };
        put(1u << 6, 7); // mode 6
        for (const uint8_t c : rgba) {
            put(c >> 1, 7);
            put(c >> 1, 7);
        }
        put(1, 1);
        put(1, 1);
        blocks.append(reinterpret_cast<const char*>(block), 16);
        const uint32_t bx = b % (size / 4) * 4, by = b / (size / 4) * 4;
        for (uint32_t y = by; y < by + 4; ++y)
            for (uint32_t x = bx; x < bx + 4; ++x)
                std::copy(rgba, rgba + 4, &r.texels[(size_t{y} * size + x) * 4]);
    }
    sonar::test::DdsFile f;
    f.width = f.height = size;
    f.fourcc = sonar::test::dds_fourcc("DX10");
    f.dxgi = 98;
    f.texels = blocks;
    r.file = f.bytes();
    return r;
}

// PNG: texels of any value.
Replacement png(uint32_t seed) {
    Replacement r;
    Bytes bytes(seed);
    r.texels = bytes.take(size_t{size} * size * 4);
    r.file = sonar::test::rgba_png(size, size, std::string(r.texels.begin(), r.texels.end()));
    return r;
}

// The texture's name in a pack, as Dolphin names a 16 x 16 texture of one level and no palette.
std::string pack_name(const sl_gx_texture& t) {
    char name[64];
    std::snprintf(name, sizeof name, "tex1_16x16_%016" PRIx64 "_%u", sl_xxh64(t.data, t.size, 0),
                  static_cast<unsigned>(t.format));
    return name;
}

std::vector<uint8_t> big_endian(const std::vector<uint16_t>& entries) {
    std::vector<uint8_t> out;
    for (uint16_t e : entries) {
        out.push_back(static_cast<uint8_t>(e >> 8));
        out.push_back(static_cast<uint8_t>(e));
    }
    return out;
}

} // namespace

TEST_CASE("gpu gx textures: a cached texture samples as formats/gx decodes it, in each format's native target") {
    Library library;
    Target target;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    struct Case {
        const char* name;
        sl_gx_texture_format format;
        sl_gx_tlut_format tlut_format;
        uint32_t tlut_count;
    };
    const Case cases[] = {{"I4", SL_GX_TF_I4, SL_GX_TL_IA8, 0},
                          {"I8", SL_GX_TF_I8, SL_GX_TL_IA8, 0},
                          {"IA4", SL_GX_TF_IA4, SL_GX_TL_IA8, 0},
                          {"IA8", SL_GX_TF_IA8, SL_GX_TL_IA8, 0},
                          {"RGB565", SL_GX_TF_RGB565, SL_GX_TL_IA8, 0},
                          {"RGB5A3", SL_GX_TF_RGB5A3, SL_GX_TL_IA8, 0},
                          {"RGBA8", SL_GX_TF_RGBA8, SL_GX_TL_IA8, 0},
                          {"CMPR", SL_GX_TF_CMPR, SL_GX_TL_IA8, 0},
                          {"CI4 through RGB565", SL_GX_TF_CI4, SL_GX_TL_RGB565, 16},
                          {"CI8 through RGB5A3", SL_GX_TF_CI8, SL_GX_TL_RGB5A3, 256},
                          {"CI14X2 through IA8", SL_GX_TF_CI14X2, SL_GX_TL_IA8, 4096}};
    // Wider than tall, and over several tiles each way, so a swapped side or a tile out of place shows.
    const uint32_t width = 32, height = 16;
    Bytes bytes(0x5eed);
    for (const Case& c : cases) {
        std::vector<uint8_t> texels = bytes.take(sl_gx_texture_size(c.format, width, height));
        // CMPR's endpoints only: BC1 blends its other two colors otherwise than the GameCube (texture.h).
        if (c.format == SL_GX_TF_CMPR)
            for (size_t block = 0; block < texels.size(); block += 8)
                for (size_t i = 4; i < 8; ++i)
                    texels[block + i] &= 0x55;
        const std::vector<uint8_t> palette = bytes.take(size_t{c.tlut_count} * 2);
        sl_gx_texture t{};
        t.format = c.format;
        t.width = width;
        t.height = height;
        t.data = texels.data();
        t.size = texels.size();
        if (c.tlut_count) {
            t.tlut = palette.data();
            t.tlut_format = c.tlut_format;
            t.tlut_count = c.tlut_count;
        }
        const sl_texture texture = sl_gx_texture_cache_get(cache, &t, 1);
        REQUIRE(texture.id != 0);
        CHECK_EQ(mismatches(c.name, target.draw(point_sampled(texture)), decoded(t), width, height), 0u);
    }
    sl_gx_texture_cache_destroy(cache);
}

TEST_CASE("gpu gx textures: each level of a cached texture samples as that level decodes") {
    Library library;
    Target target;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    // 32 x 16 down to 1 x 1, the levels one after another as GX stores them.
    sl_gx_texture levels[6] = {};
    size_t total = 0;
    for (uint32_t i = 0; i < 6; ++i)
        total += sl_gx_texture_size(SL_GX_TF_RGB5A3, 32u >> i, 16u >> i ? 16u >> i : 1u);
    Bytes bytes(0x1e7e1);
    const std::vector<uint8_t> texels = bytes.take(total);
    size_t offset = 0;
    for (uint32_t i = 0; i < 6; ++i) {
        sl_gx_texture& l = levels[i];
        l.format = SL_GX_TF_RGB5A3;
        l.width = 32u >> i;
        l.height = 16u >> i ? 16u >> i : 1u;
        l.data = texels.data() + offset;
        l.size = sl_gx_texture_size(l.format, l.width, l.height);
        offset += l.size;
    }
    const sl_texture texture = sl_gx_texture_cache_get(cache, levels, 6);
    REQUIRE(texture.id != 0);
    for (uint32_t i = 0; i < 6; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "level %u", i);
        // The LOD range held at the level samples only that level.
        const std::vector<uint8_t>& pixels = target.draw(point_sampled(texture, static_cast<float>(i)));
        CHECK_EQ(mismatches(name, pixels, decoded(levels[i]), levels[i].width, levels[i].height), 0u);
    }
    sl_gx_texture_cache_destroy(cache);
}

TEST_CASE("gpu gx textures: a pack's BC1, BC7 and PNG replacements sample in place of the textures, an I8 one's "
          "with the replacement's channels; a copy target's texels stay") {
    const sonar::test::TempDir dir("gpu_gx_texture_pack");
    const std::string root = dir.str();
    Library library("GAFE01", root.c_str());
    Target target;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);

    // Four 16 x 16 textures, three RGB5A3 and one I8, each replaced 4 times its size, 64 x 64: one texel a pixel.
    constexpr int count = 4;
    const char* kinds[count] = {"BC1", "BC7", "PNG", "PNG over I8"};
    const Replacement replacements[count] = {bc1(), bc7(), png(0x9a9), png(0x18a)};
    Bytes bytes(0xbacc);
    std::vector<uint8_t> texels[count];
    sl_gx_texture t[count] = {};
    for (int i = 0; i < count; ++i) {
        t[i].format = i == 3 ? SL_GX_TF_I8 : SL_GX_TF_RGB5A3;
        texels[i] = bytes.take(sl_gx_texture_size(t[i].format, 16, 16));
        t[i].width = t[i].height = 16;
        t[i].data = texels[i].data();
        t[i].size = texels[i].size();
        const std::string file = "textures/GAFE01/" + pack_name(t[i]) + (i >= 2 ? ".png" : ".dds");
        sonar::test::write_host_file(dir / file.c_str(), replacements[i].file);
    }

    // Packs off: each samples as it decodes, as before the packs.
    sl_texture handles[count] = {};
    for (int i = 0; i < count; ++i) {
        handles[i] = sl_gx_texture_cache_get(cache, &t[i], 1);
        REQUIRE(handles[i].id != 0);
        CHECK_EQ(mismatches(kinds[i], target.draw(point_sampled(handles[i])), decoded(t[i]), 16, 16), 0u);
    }

    // Packs on, waiting for the index.
    const auto packs_on = [&] {
        REQUIRE_EQ(sl_render_set_texture_packs(1), SL_OK);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (sl_texture_pack_generation() == 0 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        REQUIRE(sl_texture_pack_generation() != 0);
    };
    // Draws each until `replaced` replacements are handed over, then checks each samples its replacement and kept
    // its handle.
    const auto replaced_by = [&](uint64_t replaced) {
        sl_gx_texture_cache_frame(cache);
        const auto loaded = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < loaded) {
            for (const sl_gx_texture& each : t)
                target.draw(point_sampled(sl_gx_texture_cache_get(cache, &each, 1)));
            if (sl_render_stats s{}; sl_render_get_stats(&s), s.pack_textures_replaced == replaced)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        sl_render_stats s{};
        sl_render_get_stats(&s);
        CHECK_EQ(s.pack_textures_made, replaced);
        CHECK_EQ(s.pack_textures_found, replaced);
        CHECK_EQ(s.pack_textures_replaced, replaced);
        CHECK_EQ(s.pack_loads_refused, 0u);
        for (int i = 0; i < count; ++i) {
            const sl_texture texture = sl_gx_texture_cache_get(cache, &t[i], 1);
            CHECK_EQ(texture.id, handles[i].id);
            CHECK_EQ(mismatches(kinds[i], target.draw(point_sampled(texture)), replacements[i].texels, size, size), 0u);
        }
    };
    // Packs off: each samples as it decodes from the first frame after, on its own handle.
    const auto decoded_again = [&] {
        REQUIRE_EQ(sl_render_set_texture_packs(0), SL_OK);
        sl_gx_texture_cache_frame(cache);
        for (int i = 0; i < count; ++i) {
            const sl_texture texture = sl_gx_texture_cache_get(cache, &t[i], 1);
            CHECK_EQ(texture.id, handles[i].id);
            CHECK_EQ(mismatches(kinds[i], target.draw(point_sampled(texture)), decoded(t[i]), 16, 16), 0u);
        }
    };

    // A copy target made with the first's entry: never replaced, it samples its own texels.
    packs_on();
    const std::vector<uint8_t> own = bytes.take(size_t{16} * 16 * 4);
    sl_texture_desc copy{};
    copy.width = copy.height = 16;
    copy.format = SL_TEXTURE_RGBA8;
    copy.flags = SL_TEXTURE_COPY_TARGET;
    copy.data = own.data();
    const std::string first = pack_name(t[0]);
    const char* names[1] = {first.c_str()};
    copy.pack = sl_texture_pack_find(names, 1);
    CHECK(copy.pack != 0);
    const sl_texture copy_target = sl_texture_create(&copy);
    REQUIRE(copy_target.id != 0);

    // Packs on: each, made before, is given its entry when the cache finds it again, keeping its handle, and once
    // its replacement is loaded samples it.
    replaced_by(count);
    CHECK_EQ(mismatches("copy target", target.draw(point_sampled(copy_target)), own, 16, 16), 0u);

    // Off, and on again: decoded, then replaced again.
    decoded_again();
    packs_on();
    replaced_by(2 * count);
    decoded_again();
    sl_texture_release(copy_target);
    sl_gx_texture_cache_destroy(cache);
}

TEST_CASE("gpu gx textures: emu64's tiles sample their texels, through palettes loaded in the host's byte order") {
    Library library;
    Target target;
    sl_emu64_textures* textures = sl_emu64_textures_create();
    REQUIRE(textures != nullptr);
    sl_texture_binding b;

    // emu64_init's black texture: I8 texels of 0x88, in every channel.
    REQUIRE_EQ(sl_emu64_bind_tile(textures, 4, &b), 1);
    const std::vector<uint8_t> gray(8 * 4 * 4, 0x88);
    CHECK_EQ(mismatches("black texture", target.draw(b), gray, 8, 4), 0u);

    Bytes bytes(0xe6464);
    std::vector<uint16_t> entries(256);
    for (uint16_t& e : entries)
        e = static_cast<uint16_t>(bytes.next() << 8 | bytes.next());
    REQUIRE_EQ(sl_emu64_load_palette(textures, 11, entries.data(), 256), 1);
    const std::vector<uint8_t> be = big_endian(entries);

    struct Case {
        const char* name;
        sl_gx_texture_format format;
        uint32_t palette_entries;
    };
    const Case cases[] = {
        {"CI4 tile", SL_GX_TF_CI4, 16}, {"CI8 tile", SL_GX_TF_CI8, 256}, {"RGB5A3 tile", SL_GX_TF_RGB5A3, 0}};
    for (const Case& c : cases) {
        const std::vector<uint8_t> texels = bytes.take(sl_gx_texture_size(c.format, 32, 16));
        const sl_emu64_tile tile{texels.data(), 32, 16, c.format, SL_GX_CLAMP, SL_GX_CLAMP, 11, 1};
        REQUIRE_EQ(sl_emu64_set_tile(textures, 2, &tile), 1);
        REQUIRE_EQ(sl_emu64_bind_tile(textures, 2, &b), 1);
        sl_gx_texture t{};
        t.format = c.format;
        t.width = 32;
        t.height = 16;
        t.data = texels.data();
        t.size = texels.size();
        if (c.palette_entries) {
            t.tlut = be.data();
            t.tlut_format = SL_GX_TL_RGB5A3;
            t.tlut_count = c.palette_entries;
        }
        CHECK_EQ(mismatches(c.name, target.draw(b), decoded(t), 32, 16), 0u);
    }
    sl_emu64_textures_destroy(textures);
}
