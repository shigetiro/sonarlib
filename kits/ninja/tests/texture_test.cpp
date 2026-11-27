// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's textures: GVR, GVM and GVPL as Ninja's and Ginja's loaders read them, a GVR's levels for formats/gx's
// texture cache, and the sampler GXInitTexObj leaves.
#include <sonar/kit/ninja/ninja.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

void put_le32(Bytes& v, uint32_t x) {
    for (int i = 0; i < 4; ++i)
        v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}
void put_be32(Bytes& v, uint32_t x) {
    for (int i = 3; i >= 0; --i)
        v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}
void put_be16(Bytes& v, uint32_t x) {
    v.push_back(static_cast<uint8_t>(x >> 8));
    v.push_back(static_cast<uint8_t>(x));
}
void put_tag(Bytes& v, const char* tag) { v.insert(v.end(), tag, tag + 4); }
void put_fill(Bytes& v, size_t n, uint8_t b) { v.insert(v.end(), n, b); }

void put_gbix(Bytes& v, uint32_t index) {
    put_tag(v, "GBIX");
    put_le32(v, 8);
    put_be32(v, index);
    put_be32(v, 0);
}

// A GVRT chunk: its format word, size and texels_size bytes of texels.
void put_gvrt(Bytes& v, uint32_t word, uint32_t width, uint32_t height, size_t texels_size) {
    put_tag(v, "GVRT");
    put_le32(v, static_cast<uint32_t>(8 + texels_size));
    put_be32(v, word);
    put_be16(v, width);
    put_be16(v, height);
    for (size_t i = 0; i < texels_size; ++i)
        v.push_back(static_cast<uint8_t>(i));
}

// A GVM directory entry: its number, name and global index, as the flags hold them.
void put_entry(Bytes& v, uint32_t flags, uint32_t number, const char* name, uint32_t index) {
    put_be16(v, number);
    if (flags & SL_NINJA_GVM_NAMES) {
        char field[0x1C] = {};
        std::memcpy(field, name, std::strlen(name) < sizeof field ? std::strlen(name) : sizeof field);
        v.insert(v.end(), field, field + sizeof field);
    }
    if (flags & SL_NINJA_GVM_FORMATS)
        put_be16(v, 0xBEEF);
    if (flags & SL_NINJA_GVM_SIZES)
        put_be16(v, 0xCAFE);
    if (flags & SL_NINJA_GVM_GLOBAL_INDEX)
        put_be32(v, index);
}

// Two textures: an 8 x 4 I8 and an 8 x 8 CI4 with a palette, a 4-byte padding chunk before the first.
constexpr uint32_t gvm_flags = SL_NINJA_GVM_NAMES | SL_NINJA_GVM_SIZES | SL_NINJA_GVM_GLOBAL_INDEX;

Bytes gvm(uint32_t count, bool chunk_between) {
    Bytes v;
    put_tag(v, "GVMH");
    const size_t stride = 2 + 0x1C + 2 + 4;
    put_le32(v, static_cast<uint32_t>(4 + stride * 2 + 2)); // the header's 2 bytes of padding
    put_be16(v, gvm_flags);
    put_be16(v, count);
    put_entry(v, gvm_flags, 1, "second", 0x80000010u);
    put_entry(v, gvm_flags, 0, "ABCDEFGHIJKLMNOPQRSTUVWXYZ01", 7);
    put_fill(v, 2, 0);
    put_tag(v, "PAD ");
    put_le32(v, 4);
    put_fill(v, 4, 0xEE);
    put_gvrt(v, SL_GX_TF_I8, 8, 4, 32);
    if (chunk_between) {
        put_tag(v, "PAD ");
        put_le32(v, 0);
    }
    put_gvrt(v, 0x200u | SL_GX_TF_CI4, 8, 8, 32);
    return v;
}

} // namespace

TEST_CASE("kit ninja: a GVR is its GBIX's index and its GVRT's texture") {
    Bytes data;
    put_gbix(data, 0x11);
    put_gbix(data, 0x1234);
    // 8 x 8 I8 with mipmaps: 64 + 32 + 32 + 32 bytes of tiles.
    put_gvrt(data, 0x100u | SL_GX_TF_I8, 8, 8, 160);
    sl_ninja_gvr gvr{};
    REQUIRE_EQ(sl_ninja_gvr_parse(data.data(), data.size(), &gvr), SL_OK);
    CHECK_EQ(gvr.global_index, 0x1234u);
    CHECK_EQ(gvr.format_word, 0x101u);
    CHECK_EQ(gvr.info.format, uint32_t{SL_GX_TF_I8});
    CHECK_EQ(gvr.info.width, 8u);
    CHECK_EQ(gvr.info.height, 8u);
    CHECK_EQ(gvr.info.flags, SL_NINJA_TEXTURE_MIPMAPS);
    CHECK(gvr.texels == data.data() + 48);
    CHECK_EQ(gvr.texels_size, size_t{160});
    CHECK_EQ(sl_ninja_texture_levels(&gvr.info), 4u);

    sl_gx_texture levels[SL_GX_MAX_LEVELS] = {};
    REQUIRE_EQ(sl_ninja_gvr_levels(&gvr, nullptr, levels, SL_GX_MAX_LEVELS), 4u);
    const size_t offsets[4] = {0, 64, 96, 128};
    const uint32_t sides[4] = {8, 4, 2, 1};
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ(levels[i].format, SL_GX_TF_I8);
        CHECK_EQ(levels[i].width, sides[i]);
        CHECK_EQ(levels[i].height, sides[i]);
        CHECK(levels[i].data == data.data() + 48 + offsets[i]);
        CHECK_EQ(levels[i].size, size_t{i == 0 ? 64u : 32u});
        CHECK(levels[i].tlut == nullptr);
    }
    // Capacity limits the levels written; texels cut short end them at the last that fits.
    CHECK_EQ(sl_ninja_gvr_levels(&gvr, nullptr, levels, 2), 2u);
    sl_ninja_gvr short_gvr = gvr;
    short_gvr.texels_size = 159;
    CHECK_EQ(sl_ninja_gvr_levels(&short_gvr, nullptr, levels, SL_GX_MAX_LEVELS), 3u);
    short_gvr.texels_size = 63;
    CHECK_EQ(sl_ninja_gvr_levels(&short_gvr, nullptr, levels, SL_GX_MAX_LEVELS), 0u);
    CHECK_EQ(sl_ninja_gvr_levels(nullptr, nullptr, levels, SL_GX_MAX_LEVELS), 0u);
    CHECK_EQ(sl_ninja_gvr_levels(&gvr, nullptr, nullptr, SL_GX_MAX_LEVELS), 0u);
}

TEST_CASE("kit ninja: a GVR without a GBIX has no global index, and its flags come from the format word") {
    Bytes data;
    put_gvrt(data, 0x800u | 0x200u | SL_GX_TF_CI8, 16, 4, 64);
    sl_ninja_gvr gvr{};
    REQUIRE_EQ(sl_ninja_gvr_parse(data.data(), data.size(), &gvr), SL_OK);
    CHECK_EQ(gvr.global_index, 0xFFFFFFFFu);
    CHECK_EQ(gvr.info.format, uint32_t{SL_GX_TF_CI8});
    CHECK_EQ(gvr.info.flags, SL_NINJA_TEXTURE_PALETTE | SL_NINJA_TEXTURE_ALPHA);
    CHECK_EQ(sl_ninja_texture_levels(&gvr.info), 1u);
}

TEST_CASE("kit ninja: a GVR the loaders refuse parses as nothing") {
    sl_ninja_gvr gvr{};
    // A chunk of another tag before the GVRT.
    Bytes other;
    put_tag(other, "PVRT");
    put_le32(other, 8);
    put_fill(other, 8, 0);
    gvr.global_index = 1;
    CHECK_EQ(sl_ninja_gvr_parse(other.data(), other.size(), &gvr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(gvr.global_index, 0u);
    // A mipmapped texture that is not square.
    Bytes oblong;
    put_gvrt(oblong, 0x100u | SL_GX_TF_I8, 8, 4, 64);
    CHECK_EQ(sl_ninja_gvr_parse(oblong.data(), oblong.size(), &gvr), SL_ERROR_INVALID_ARGUMENT);
    CHECK(gvr.texels == nullptr);
    // A GVRT header cut short, a GBIX past the end, and no data.
    Bytes cut;
    put_gvrt(cut, SL_GX_TF_I8, 8, 4, 32);
    CHECK_EQ(sl_ninja_gvr_parse(cut.data(), 15, &gvr), SL_ERROR_INVALID_ARGUMENT);
    Bytes gbix;
    put_gbix(gbix, 3);
    CHECK_EQ(sl_ninja_gvr_parse(gbix.data(), 12, &gvr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_gvr_parse(gbix.data(), gbix.size(), &gvr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_gvr_parse(nullptr, 16, &gvr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_gvr_parse(cut.data(), cut.size(), nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("kit ninja: a GVM gives its directory and its textures in the archive's order") {
    const Bytes data = gvm(2, false);
    sl_ninja_gvm header{};
    sl_ninja_gvm_entry entries[2] = {};
    sl_ninja_gvr textures[2] = {};
    REQUIRE_EQ(sl_ninja_gvm_parse(data.data(), data.size(), &header, entries, textures, 2), SL_OK);
    CHECK_EQ(header.flags, gvm_flags);
    CHECK_EQ(header.count, 2u);
    CHECK_EQ(entries[0].number, 1u);
    CHECK_EQ(entries[0].global_index, 0x80000010u);
    CHECK_EQ(static_cast<const char*>(entries[0].name), "second");
    CHECK_EQ(entries[1].number, 0u);
    CHECK_EQ(entries[1].global_index, 7u);
    // A name of all 28 bytes, with no NUL of its own.
    CHECK_EQ(static_cast<const char*>(entries[1].name), "ABCDEFGHIJKLMNOPQRSTUVWXYZ01");

    CHECK_EQ(textures[0].info.format, uint32_t{SL_GX_TF_I8});
    CHECK_EQ(textures[0].info.width, 8u);
    CHECK_EQ(textures[0].info.height, 4u);
    CHECK_EQ(textures[0].texels_size, size_t{32});
    CHECK_EQ(textures[0].global_index, 0xFFFFFFFFu);
    CHECK_EQ(textures[1].info.format, uint32_t{SL_GX_TF_CI4});
    CHECK_EQ(textures[1].info.flags, SL_NINJA_TEXTURE_PALETTE);
    CHECK_EQ(textures[1].texels_size, size_t{32});
    CHECK(textures[1].texels == static_cast<const uint8_t*>(textures[0].texels) + 32 + 16);
}

TEST_CASE("kit ninja: a GVM fills no more than capacity, and either array may be NULL") {
    const Bytes data = gvm(2, false);
    sl_ninja_gvm header{};
    sl_ninja_gvm_entry entries[2] = {};
    entries[1].number = 99;
    sl_ninja_gvr textures[2] = {};
    textures[1].format_word = 99;
    REQUIRE_EQ(sl_ninja_gvm_parse(data.data(), data.size(), &header, entries, textures, 1), SL_OK);
    CHECK_EQ(header.count, 2u);
    CHECK_EQ(entries[0].number, 1u);
    CHECK_EQ(entries[1].number, 99u);
    CHECK_EQ(textures[0].info.width, 8u);
    CHECK_EQ(textures[1].format_word, 99u);
    CHECK_EQ(sl_ninja_gvm_parse(data.data(), data.size(), &header, nullptr, nullptr, 2), SL_OK);
    CHECK_EQ(header.count, 2u);
    CHECK_EQ(sl_ninja_gvm_parse(data.data(), data.size(), &header, nullptr, textures, 2), SL_OK);
    CHECK_EQ(textures[1].info.format, uint32_t{SL_GX_TF_CI4});
}

TEST_CASE("kit ninja: a GVM the loader refuses leaves the arrays untouched") {
    sl_ninja_gvm header{};
    sl_ninja_gvm_entry entries[3] = {};
    sl_ninja_gvr textures[3] = {};
    const auto untouched = [&] {
        bool same = true;
        for (int i = 0; i < 3; ++i)
            same = same && entries[i].number == 99u && textures[i].format_word == 99u;
        return same;
    };
    for (int i = 0; i < 3; ++i) {
        entries[i].number = 99;
        textures[i].format_word = 99;
    }
    // A chunk between the textures.
    const Bytes between = gvm(2, true);
    header.count = 5;
    CHECK_EQ(sl_ninja_gvm_parse(between.data(), between.size(), &header, entries, textures, 3),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(header.count, 0u);
    CHECK(untouched());
    // A count past the textures there are.
    const Bytes missing = gvm(3, false);
    CHECK_EQ(sl_ninja_gvm_parse(missing.data(), missing.size(), &header, entries, textures, 3),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK(untouched());
    // The last texture cut short, a header that is not GVMH, and no data.
    const Bytes data = gvm(2, false);
    CHECK_EQ(sl_ninja_gvm_parse(data.data(), data.size() - 1, &header, entries, textures, 3),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK(untouched());
    Bytes other = data;
    other[3] = 'X';
    CHECK_EQ(sl_ninja_gvm_parse(other.data(), other.size(), &header, entries, textures, 3), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_gvm_parse(nullptr, data.size(), &header, entries, textures, 3), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_gvm_parse(data.data(), data.size(), nullptr, entries, textures, 3), SL_ERROR_INVALID_ARGUMENT);
    CHECK(untouched());
}

TEST_CASE("kit ninja: a GVM entry's number is kept when no texture has it") {
    Bytes v;
    const uint32_t flags = SL_NINJA_GVM_FORMATS;
    put_tag(v, "GVMH");
    put_le32(v, 8);
    put_be16(v, flags);
    put_be16(v, 1);
    put_entry(v, flags, 5, "", 0);
    put_gvrt(v, SL_GX_TF_I8, 8, 4, 32);
    sl_ninja_gvm header{};
    sl_ninja_gvm_entry entry{};
    REQUIRE_EQ(sl_ninja_gvm_parse(v.data(), v.size(), &header, &entry, nullptr, 1), SL_OK);
    CHECK_EQ(entry.number, 5u);
    CHECK_EQ(entry.global_index, 0xFFFFFFFFu);
    CHECK_EQ(entry.name[0], '\0');
}

TEST_CASE("kit ninja: a GVPL's palette, and a CI texture's levels carry what its size holds") {
    Bytes palette;
    put_tag(palette, "GVPL");
    put_le32(palette, 16);
    put_be16(palette, SL_GX_TL_RGB5A3);
    put_fill(palette, 4, 0);
    put_be16(palette, 300); // more than the 4 entries the chunk holds
    for (uint32_t i = 0; i < 4; ++i)
        put_be16(palette, 0x8000u | i);
    sl_ninja_gvpl gvpl{};
    REQUIRE_EQ(sl_ninja_gvpl_parse(palette.data(), palette.size(), &gvpl), SL_OK);
    CHECK_EQ(gvpl.format, uint32_t{SL_GX_TL_RGB5A3});
    CHECK_EQ(gvpl.count, 300u);
    CHECK(gvpl.entries == palette.data() + 16);
    CHECK_EQ(gvpl.size, size_t{8});

    Bytes data;
    put_gvrt(data, 0x200u | SL_GX_TF_CI8, 8, 4, 32);
    sl_ninja_gvr gvr{};
    REQUIRE_EQ(sl_ninja_gvr_parse(data.data(), data.size(), &gvr), SL_OK);
    sl_gx_texture level{};
    REQUIRE_EQ(sl_ninja_gvr_levels(&gvr, &gvpl, &level, 1), 1u);
    CHECK(level.tlut == gvpl.entries);
    CHECK_EQ(level.tlut_format, SL_GX_TL_RGB5A3);
    CHECK_EQ(level.tlut_count, 4u);
    gvpl.count = 2;
    REQUIRE_EQ(sl_ninja_gvr_levels(&gvr, &gvpl, &level, 1), 1u);
    CHECK_EQ(level.tlut_count, 2u);
    // A format that indexes nothing takes no palette.
    Bytes direct;
    put_gvrt(direct, SL_GX_TF_I8, 8, 4, 32);
    REQUIRE_EQ(sl_ninja_gvr_parse(direct.data(), direct.size(), &gvr), SL_OK);
    REQUIRE_EQ(sl_ninja_gvr_levels(&gvr, &gvpl, &level, 1), 1u);
    CHECK(level.tlut == nullptr);
    CHECK_EQ(level.tlut_count, 0u);

    // Another tag, a chunk past the end, and no data.
    palette[0] = 'X';
    CHECK_EQ(sl_ninja_gvpl_parse(palette.data(), palette.size(), &gvpl), SL_ERROR_INVALID_ARGUMENT);
    CHECK(gvpl.entries == nullptr);
    palette[0] = 'G';
    CHECK_EQ(sl_ninja_gvpl_parse(palette.data(), palette.size() - 1, &gvpl), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_gvpl_parse(nullptr, 24, &gvpl), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_gvpl_parse(palette.data(), palette.size(), nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("kit ninja: a texture's levels follow its larger side, at most SL_GX_MAX_LEVELS") {
    sl_ninja_texture_info info{};
    CHECK_EQ(sl_ninja_texture_levels(&info), 0u);
    info.width = 1024;
    info.height = 1024;
    CHECK_EQ(sl_ninja_texture_levels(&info), 1u);
    info.flags = SL_NINJA_TEXTURE_MIPMAPS;
    CHECK_EQ(sl_ninja_texture_levels(&info), 11u);
    info.width = 2048;
    info.height = 4;
    CHECK_EQ(sl_ninja_texture_levels(&info), SL_GX_MAX_LEVELS);
    info.width = 1;
    info.height = 1;
    CHECK_EQ(sl_ninja_texture_levels(&info), 1u);
    CHECK_EQ(sl_ninja_texture_levels(nullptr), 0u);
}

TEST_CASE("kit ninja: the sampler is GXInitTexObj's for the texture and the draw's wraps") {
    sl_ninja_texture_info info{};
    info.format = SL_GX_TF_I8;
    info.width = 8;
    info.height = 8;
    sl_sampler_desc s{};
    sl_ninja_sampler(&info, SL_GX_REPEAT, SL_GX_CLAMP, &s);
    CHECK_EQ(s.wrap_u, SL_WRAP_REPEAT);
    CHECK_EQ(s.wrap_v, SL_WRAP_CLAMP);
    CHECK_EQ(s.min_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.mag_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.max_lod, 0.0f);

    // Mipmaps: trilinear over every level.
    info.flags = SL_NINJA_TEXTURE_MIPMAPS;
    sl_ninja_sampler(&info, SL_GX_MIRROR, SL_GX_REPEAT, &s);
    CHECK_EQ(s.wrap_u, SL_WRAP_MIRROR);
    CHECK_EQ(s.wrap_v, SL_WRAP_REPEAT);
    CHECK_EQ(s.min_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.mip_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.min_lod, 0.0f);
    CHECK_EQ(s.max_lod, 3.0f);
    CHECK_EQ(s.lod_bias, 0.0f);

    // A CI format's mipmaps take the nearest level.
    info.format = SL_GX_TF_CI4;
    info.width = 32;
    info.height = 16;
    sl_ninja_sampler(&info, SL_GX_CLAMP, SL_GX_CLAMP, &s);
    CHECK_EQ(s.min_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.mip_filter, SL_FILTER_NEAREST);
    CHECK_EQ(s.max_lod, 5.0f);

    // The same as formats/gx's for the texmap GXInitTexObj leaves.
    sl_gx_texmap map{};
    map.format = SL_GX_TF_CI4;
    map.width = 32;
    map.height = 16;
    map.min_filter = SL_GX_LIN_MIP_NEAR;
    map.mag_filter = SL_GX_LINEAR;
    map.max_lod = 5.0f;
    map.levels = 6;
    sl_sampler_desc expected{};
    sl_gx_sampler(&map, &expected);
    CHECK(std::memcmp(&s, &expected, sizeof s) == 0);

    sl_ninja_sampler(nullptr, SL_GX_MIRROR, SL_GX_MIRROR, &s);
    CHECK_EQ(s.wrap_u, SL_WRAP_CLAMP);
    CHECK_EQ(s.min_filter, SL_FILTER_LINEAR);
    CHECK_EQ(s.mag_filter, SL_FILTER_LINEAR);
    sl_ninja_sampler(&info, SL_GX_CLAMP, SL_GX_CLAMP, nullptr);
}
