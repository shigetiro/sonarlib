// GX textures as native textures: the samplers GX's sampling maps to, one native texture per content of a texture's
// levels and palette, the levels a texture takes, the hashed call's texture the plain call's, and textures released
// after 30 frames unfound, found again by either call after others are released. Native textures are made through the
// null sink's render module.
#include <sonar/base/hash.h>
#include <sonar/gx/texture_cache.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int sl_test_gx_texture_cache_c(void);

namespace {

// An 8 x 4 I8 texture, every texel 0x88.
const uint8_t black[32] = {0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88,
                           0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88,
                           0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88};

// sl_init and the null sink's render module for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "fmt-gx-texture-cache-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

sl_render_stats stats() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s;
}

// Textures alive and not released.
uint32_t kept() {
    const sl_render_stats s = stats();
    return s.textures - s.pending_releases;
}

sl_gx_texture i8(const void* data, uint32_t width, uint32_t height) {
    sl_gx_texture t{};
    t.format = SL_GX_TF_I8;
    t.width = width;
    t.height = height;
    t.data = data;
    t.size = sl_gx_texture_size(SL_GX_TF_I8, width, height);
    return t;
}

} // namespace

TEST_CASE("gx texture cache: GX's sampling maps to a native sampler as the GX front end maps it") {
    sl_gx_texmap m{};
    m.min_lod = 0.5f;
    m.max_lod = 7.25f;
    m.lod_bias = -1.5f;
    const struct {
        uint8_t min;
        sl_filter min_filter, mip_filter;
    } filters[6] = {{SL_GX_NEAR, SL_FILTER_NEAREST, SL_FILTER_NEAREST},
                    {SL_GX_LINEAR, SL_FILTER_LINEAR, SL_FILTER_NEAREST},
                    {SL_GX_NEAR_MIP_NEAR, SL_FILTER_NEAREST, SL_FILTER_NEAREST},
                    {SL_GX_LIN_MIP_NEAR, SL_FILTER_LINEAR, SL_FILTER_NEAREST},
                    {SL_GX_NEAR_MIP_LIN, SL_FILTER_NEAREST, SL_FILTER_LINEAR},
                    {SL_GX_LIN_MIP_LIN, SL_FILTER_LINEAR, SL_FILTER_LINEAR}};
    sl_sampler_desc s;
    for (const auto& f : filters) {
        m.min_filter = f.min;
        sl_gx_sampler(&m, &s);
        CHECK_EQ(s.min_filter, f.min_filter);
        CHECK_EQ(s.mip_filter, f.mip_filter);
        CHECK_EQ(s.mag_filter, SL_FILTER_NEAREST);
        CHECK_EQ(s.min_lod, 0.5f);
        CHECK_EQ(s.max_lod, 7.25f);
        CHECK_EQ(s.lod_bias, -1.5f);
    }
    m.mag_filter = SL_GX_LINEAR;
    sl_gx_sampler(&m, &s);
    CHECK_EQ(s.mag_filter, SL_FILTER_LINEAR);
    const sl_wrap wraps[4] = {SL_WRAP_CLAMP, SL_WRAP_REPEAT, SL_WRAP_MIRROR, SL_WRAP_REPEAT};
    for (uint8_t w = 0; w < 4; ++w) {
        m.wrap_s = w;
        m.wrap_t = static_cast<uint8_t>(3 - w);
        sl_gx_sampler(&m, &s);
        CHECK_EQ(s.wrap_u, wraps[w]);
        CHECK_EQ(s.wrap_v, wraps[3 - w]);
    }
    s.wrap_u = SL_WRAP_MIRROR;
    s.min_filter = SL_FILTER_NEAREST;
    s.max_lod = 3.0f;
    sl_gx_sampler(nullptr, &s);
    CHECK_EQ(s.wrap_u, SL_WRAP_REPEAT);
    CHECK_EQ(s.min_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.max_lod, 0.0f);
    sl_gx_sampler(&m, nullptr);
}

TEST_CASE("gx texture cache: one native texture for each content of the levels and palette") {
    Library library;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    uint8_t a[32], b[32];
    std::memcpy(a, black, 32);
    std::memcpy(b, black, 32);
    sl_gx_texture t = i8(a, 8, 4);
    const sl_texture first = sl_gx_texture_cache_get(cache, &t, 1);
    CHECK(first.id != 0);
    t.data = b; // the same texels elsewhere
    CHECK_EQ(sl_gx_texture_cache_get(cache, &t, 1).id, first.id);
    CHECK_EQ(kept(), 1u);
    b[31] = 0;
    const sl_texture other = sl_gx_texture_cache_get(cache, &t, 1);
    CHECK(other.id != 0);
    CHECK(other.id != first.id);
    // The same texels as another format or size.
    t.data = a;
    t.format = SL_GX_TF_IA4;
    const sl_texture ia4 = sl_gx_texture_cache_get(cache, &t, 1);
    t = i8(a, 4, 4);
    const sl_texture small = sl_gx_texture_cache_get(cache, &t, 1);
    CHECK(ia4.id != 0);
    CHECK(small.id != 0);
    CHECK(ia4.id != first.id);
    CHECK(small.id != first.id);
    CHECK(small.id != ia4.id);
    CHECK_EQ(kept(), 4u);

    // A CI texture's palette is its content too: its entries and their format, wherever they are.
    const std::vector<uint8_t> indices(32, 1);
    std::vector<uint8_t> p(512), q(512);
    p[2] = 0x80;
    q[2] = 0x80;
    sl_gx_texture ci{};
    ci.format = SL_GX_TF_CI8;
    ci.width = 8;
    ci.height = 4;
    ci.data = indices.data();
    ci.size = 32;
    ci.tlut = p.data();
    ci.tlut_format = SL_GX_TL_RGB5A3;
    ci.tlut_count = 256;
    const sl_texture with_p = sl_gx_texture_cache_get(cache, &ci, 1);
    CHECK(with_p.id != 0);
    ci.tlut = q.data();
    CHECK_EQ(sl_gx_texture_cache_get(cache, &ci, 1).id, with_p.id);
    q[511] = 1; // an entry no index reads
    CHECK(sl_gx_texture_cache_get(cache, &ci, 1).id != with_p.id);
    ci.tlut = p.data();
    ci.tlut_format = SL_GX_TL_IA8;
    CHECK(sl_gx_texture_cache_get(cache, &ci, 1).id != with_p.id);
    // Without a palette, a CI texture does not decode.
    ci.tlut = nullptr;
    CHECK_EQ(sl_gx_texture_cache_get(cache, &ci, 1).id, 0u);
    CHECK_EQ(kept(), 7u);
    CHECK_EQ(stats().problems, 0u);
    sl_gx_texture_cache_destroy(cache);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("gx texture cache: a texture takes the levels that halve down to 1 x 1, of the first's format and palette") {
    Library library;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    std::vector<uint8_t> x(256, 0x10), y(256, 0x20);
    // Two levels: the second is part of the content.
    sl_gx_texture levels[2] = {i8(x.data(), 16, 8), i8(x.data() + 128, 8, 4)};
    const sl_texture one = sl_gx_texture_cache_get(cache, levels, 1);
    const sl_texture two = sl_gx_texture_cache_get(cache, levels, 2);
    levels[1].data = y.data();
    const sl_texture two_y = sl_gx_texture_cache_get(cache, levels, 2);
    CHECK(one.id != 0);
    CHECK(two.id != 0);
    CHECK(two.id != one.id);
    CHECK(two_y.id != two.id);
    CHECK(two_y.id != one.id);
    // A second level of another size, format or palette, or too short to decode, ends the texture at the first.
    levels[1] = i8(y.data(), 8, 8);
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, one.id);
    levels[1] = i8(y.data(), 4, 4);
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, one.id);
    levels[1] = i8(y.data(), 8, 4);
    levels[1].format = SL_GX_TF_I4;
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, one.id);
    levels[1] = i8(y.data(), 8, 4);
    levels[1].size = 31;
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, one.id);
    levels[1] = i8(y.data(), 8, 4);
    levels[1].tlut = y.data();
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, one.id);
    levels[1] = i8(nullptr, 8, 4);
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, one.id);
    CHECK_EQ(kept(), 3u);
    // The same palette is the same pointer, format and count: a second level that differs in one alone ends it.
    levels[0].tlut = y.data();
    levels[0].tlut_format = SL_GX_TL_IA8;
    levels[0].tlut_count = 16;
    const sl_texture paletted = sl_gx_texture_cache_get(cache, levels, 1);
    CHECK(paletted.id != 0);
    levels[1] = i8(x.data() + 128, 8, 4);
    levels[1].tlut = levels[0].tlut;
    levels[1].tlut_format = levels[0].tlut_format;
    levels[1].tlut_count = levels[0].tlut_count;
    CHECK(sl_gx_texture_cache_get(cache, levels, 2).id != paletted.id);
    levels[1].tlut_format = SL_GX_TL_RGB565;
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, paletted.id);
    levels[1].tlut_format = SL_GX_TL_IA8;
    levels[1].tlut_count = 256;
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, paletted.id);
    levels[0] = i8(x.data(), 16, 8);
    CHECK_EQ(kept(), 5u);

    // Levels go no further than 1 x 1, and no more than 11 are taken: a 1024 x 1 texture's 11 levels, given 12.
    std::vector<uint8_t> row(16384, 0x30);
    sl_gx_texture chain[12];
    size_t offset = 0;
    for (uint32_t n = 0; n < 12; ++n) {
        chain[n] = i8(row.data() + offset, n < 11 ? 1024u >> n : 1u, 1);
        offset += chain[n].size;
    }
    const sl_texture eleven = sl_gx_texture_cache_get(cache, chain, 11);
    CHECK(eleven.id != 0);
    CHECK_EQ(sl_gx_texture_cache_get(cache, chain, 12).id, eleven.id);
    CHECK(sl_gx_texture_cache_get(cache, chain, 10).id != eleven.id);
    // A tall texture's width reaches 1 first, and its levels go on until its height does too: 1 x 8 has 4.
    sl_gx_texture tall[5] = {i8(x.data(), 1, 8), i8(x.data(), 1, 4), i8(x.data(), 1, 2), i8(x.data(), 1, 1),
                             i8(x.data(), 1, 1)};
    const sl_texture four = sl_gx_texture_cache_get(cache, tall, 4);
    CHECK(four.id != 0);
    CHECK(sl_gx_texture_cache_get(cache, tall, 3).id != four.id);
    CHECK_EQ(sl_gx_texture_cache_get(cache, tall, 5).id, four.id);
    sl_gx_texture square[2] = {i8(x.data(), 1, 1), i8(y.data(), 1, 1)};
    const sl_texture texel = sl_gx_texture_cache_get(cache, square, 1);
    CHECK(texel.id != 0);
    CHECK_EQ(sl_gx_texture_cache_get(cache, square, 2).id, texel.id);
    CHECK_EQ(stats().problems, 0u);

    // A first level that does not decode, or nothing to take, is no texture.
    levels[0] = i8(x.data(), 16, 8);
    levels[0].format = static_cast<sl_gx_texture_format>(7);
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 2).id, 0u);
    levels[0] = i8(x.data(), 16, 8);
    CHECK_EQ(sl_gx_texture_cache_get(cache, levels, 0).id, 0u);
    CHECK_EQ(sl_gx_texture_cache_get(cache, nullptr, 1).id, 0u);
    CHECK_EQ(sl_gx_texture_cache_get(nullptr, levels, 1).id, 0u);
    sl_gx_texture_cache_destroy(cache);
    sl_gx_texture_cache_destroy(nullptr);
}

TEST_CASE("gx texture cache: a level asked for with its texels' hash is the texture asked for without it") {
    Library library;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    uint8_t a[32];
    std::memcpy(a, black, 32);
    const sl_gx_texture t = i8(a, 8, 4);
    const uint64_t hash = sl_hash64(a, 32, 0);
    // Plain first, then hashed; and hashed first, then plain, for other texels.
    const sl_texture plain = sl_gx_texture_cache_get(cache, &t, 1);
    REQUIRE(plain.id != 0);
    CHECK_EQ(sl_gx_texture_cache_get_hashed(cache, &t, hash).id, plain.id);
    a[0] = 0x11;
    const uint64_t changed = sl_hash64(a, 32, 0);
    const sl_texture hashed = sl_gx_texture_cache_get_hashed(cache, &t, changed);
    CHECK(hashed.id != 0);
    CHECK(hashed.id != plain.id);
    CHECK_EQ(sl_gx_texture_cache_get(cache, &t, 1).id, hashed.id);
    CHECK_EQ(kept(), 2u);
    // The hash is trusted: the old hash finds the old texture whatever the texels are now, and a hash no texels have
    // makes another texture.
    CHECK_EQ(sl_gx_texture_cache_get_hashed(cache, &t, hash).id, plain.id);
    const sl_texture other = sl_gx_texture_cache_get_hashed(cache, &t, hash + 1);
    CHECK(other.id != 0);
    CHECK(other.id != plain.id);
    CHECK(other.id != hashed.id);
    CHECK_EQ(kept(), 3u);
    // A CI level's palette is its content still: the same texels' hash with another palette is another texture.
    const std::vector<uint8_t> indices(32, 1);
    std::vector<uint8_t> p(512), q(512);
    q[2] = 0x80;
    sl_gx_texture ci{};
    ci.format = SL_GX_TF_CI8;
    ci.width = 8;
    ci.height = 4;
    ci.data = indices.data();
    ci.size = 32;
    ci.tlut = p.data();
    ci.tlut_format = SL_GX_TL_RGB5A3;
    ci.tlut_count = 256;
    const uint64_t index_hash = sl_hash64(indices.data(), 32, 0);
    const sl_texture with_p = sl_gx_texture_cache_get_hashed(cache, &ci, index_hash);
    CHECK(with_p.id != 0);
    CHECK_EQ(sl_gx_texture_cache_get(cache, &ci, 1).id, with_p.id);
    ci.tlut = q.data();
    const sl_texture with_q = sl_gx_texture_cache_get_hashed(cache, &ci, index_hash);
    CHECK(with_q.id != 0);
    CHECK(with_q.id != with_p.id);
    CHECK_EQ(sl_gx_texture_cache_get(cache, &ci, 1).id, with_q.id);
    // Nothing to take, or a CI level without a palette, is no texture.
    ci.tlut = nullptr;
    CHECK_EQ(sl_gx_texture_cache_get_hashed(cache, &ci, index_hash).id, 0u);
    CHECK_EQ(sl_gx_texture_cache_get_hashed(cache, nullptr, hash).id, 0u);
    CHECK_EQ(sl_gx_texture_cache_get_hashed(nullptr, &t, hash).id, 0u);
    CHECK_EQ(kept(), 5u);
    CHECK_EQ(stats().problems, 0u);
    sl_gx_texture_cache_destroy(cache);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("gx texture cache: a texture the render module refuses is not kept") {
    Library library;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    const sl_gx_texture t = i8(black, 8, 4);
    sl_render_shutdown();
    CHECK_EQ(sl_gx_texture_cache_get(cache, &t, 1).id, 0u);
    REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    const sl_texture made = sl_gx_texture_cache_get(cache, &t, 1); // made now, not found as refused
    CHECK(made.id != 0);
    CHECK_EQ(kept(), 1u);
    sl_gx_texture_cache_destroy(cache);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("gx texture cache: a texture nothing finds for 30 frames is released") {
    Library library;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    const sl_gx_texture t = i8(black, 8, 4);
    const sl_texture first = sl_gx_texture_cache_get(cache, &t, 1);
    REQUIRE(first.id != 0);
    for (int i = 0; i < 30; ++i)
        sl_gx_texture_cache_frame(cache);
    CHECK_EQ(kept(), 1u);
    CHECK_EQ(sl_gx_texture_cache_get(cache, &t, 1).id, first.id); // found again, at frame 30
    for (int i = 0; i < 30; ++i)
        sl_gx_texture_cache_frame(cache);
    CHECK_EQ(kept(), 1u);
    sl_gx_texture_cache_frame(cache);
    CHECK_EQ(kept(), 0u);
    const sl_texture again = sl_gx_texture_cache_get(cache, &t, 1);
    CHECK(again.id != 0);
    CHECK(again.id != first.id);
    // Found every frame, it is kept.
    for (int i = 0; i < 31; ++i) {
        sl_gx_texture_cache_frame(cache);
        CHECK_EQ(sl_gx_texture_cache_get(cache, &t, 1).id, again.id);
    }
    CHECK_EQ(kept(), 1u);
    sl_gx_texture_cache_frame(nullptr);
    sl_gx_texture_cache_destroy(cache);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("gx texture cache: textures kept while others are released are found by either call") {
    Library library;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    REQUIRE(cache != nullptr);
    // 12 textures, texel i in all 32 bytes of texture i; the odd ones are asked for every frame, the even ones once.
    constexpr uint32_t count = 12;
    std::vector<uint8_t> texels(32 * count);
    sl_gx_texture t[count];
    uint64_t hashes[count];
    sl_texture made[count];
    for (uint32_t i = 0; i < count; ++i) {
        std::memset(texels.data() + 32 * i, static_cast<int>(i), 32);
        t[i] = i8(texels.data() + 32 * i, 8, 4);
        hashes[i] = sl_hash64(t[i].data, 32, 0);
        made[i] = i % 3 == 0 ? sl_gx_texture_cache_get_hashed(cache, &t[i], hashes[i])
                             : sl_gx_texture_cache_get(cache, &t[i], 1);
        REQUIRE(made[i].id != 0);
    }
    CHECK_EQ(kept(), count);
    for (int frame = 0; frame < 31; ++frame) {
        sl_gx_texture_cache_frame(cache);
        for (uint32_t i = 1; i < count; i += 2) {
            CHECK_EQ(sl_gx_texture_cache_get(cache, &t[i], 1).id, made[i].id);
            CHECK_EQ(sl_gx_texture_cache_get_hashed(cache, &t[i], hashes[i]).id, made[i].id);
        }
    }
    // The even ones went at the 31st frame, from among the kept ones; the odd ones are still found by either call, and
    // an even one is made again under a new id.
    CHECK_EQ(kept(), count / 2);
    for (uint32_t i = 1; i < count; i += 2) {
        CHECK_EQ(sl_gx_texture_cache_get_hashed(cache, &t[i], hashes[i]).id, made[i].id);
        CHECK_EQ(sl_gx_texture_cache_get(cache, &t[i], 1).id, made[i].id);
    }
    for (uint32_t i = 0; i < count; i += 2) {
        const sl_texture again = i % 4 == 0 ? sl_gx_texture_cache_get_hashed(cache, &t[i], hashes[i])
                                            : sl_gx_texture_cache_get(cache, &t[i], 1);
        CHECK(again.id != 0);
        for (uint32_t j = 0; j < count; ++j)
            CHECK(again.id != made[j].id);
        CHECK_EQ(sl_gx_texture_cache_get(cache, &t[i], 1).id, again.id);
        CHECK_EQ(sl_gx_texture_cache_get_hashed(cache, &t[i], hashes[i]).id, again.id);
    }
    CHECK_EQ(kept(), count);
    CHECK_EQ(stats().problems, 0u);
    sl_gx_texture_cache_destroy(cache);
    CHECK_EQ(kept(), 0u);
}

TEST_CASE("gx texture cache: the header compiles as C") { CHECK_EQ(sl_test_gx_texture_cache_c(), 0); }
