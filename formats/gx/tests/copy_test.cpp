// SPDX-License-Identifier: GPL-3.0-or-later
// GX copies of the EFB (copy.h): the copy Animal Crossing's copy_efb_to_texture builds into a display list, decoded
// from its bytes, and each register's part in a copy, against values worked out by hand from the SDK's register
// writes (GXFrameBuf.c's GXSetCopyFilter and GXCopyTex) and Dolphin's BPStructs.
#include <sonar/fmt/gx/copy.h>
#include <sonar/fmt/gx/display_list.h>
#include <sonar/fmt/gx/texture.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

extern "C" int sl_test_gx_copy_c(void);

namespace {

uint32_t bp(uint32_t reg, uint32_t value) { return reg << 24 | value; }

// GXSetCopyFilter(GX_FALSE, ..., GX_FALSE, ...): the sample pattern's four registers, and the vertical filter's
// default, 0, 0, 21, 22, 21, 0, 0; GXSetTexCopySrc(0, 0, 640, 480), GXSetTexCopyDst(640, 480, GX_TF_RGB565,
// GX_FALSE) and GXCopyTex(address, GX_FALSE) after GXInit's clamps, top and bottom: the source, its size, the stride
// of 160 tiles of 4 x 4, the address over 32 and the copy, with RGB565's bits 3 to 6 (8) and bits 15 and 16 (2).
const uint32_t efb_to_texture[] = {bp(0x01, 0x666666), bp(0x02, 0x666666), bp(0x03, 0x666666), bp(0x04, 0x666666),
                                   bp(0x53, 0x595000), bp(0x54, 0x000015), bp(0x49, 0x000000), bp(0x4A, 0x077E7F),
                                   bp(0x4D, 0x0000A0), bp(0x4B, 0x3B3529), bp(0x52, 0x010043)};

// The list's bytes as the SDK writes them, LOAD_BP_REG and the value big-endian, then GXFlush's 32 zero bytes,
// counted to the 32-byte burst the write pointer stops at: 64.
std::vector<uint8_t> list_bytes() {
    std::vector<uint8_t> bytes;
    for (uint32_t value : efb_to_texture) {
        bytes.push_back(0x61);
        for (int shift = 24; shift >= 0; shift -= 8)
            bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
    bytes.resize(64, 0);
    return bytes;
}

struct Decoded {
    sl_gx_register_state state;
    uint32_t copies = 0;
    sl_gx_copy_kind kind = SL_GX_COPY_NONE;
    sl_gx_copy copy{};
};

// The state each emu64 task starts with: RGBA6_Z24 (emu64_init's GXSetPixelFmt), every other register 0.
sl_gx_register_state starting_state(uint32_t pixel_format) {
    sl_gx_register_state s;
    sl_gx_register_state_init(&s);
    sl_gx_register_bp_write(&s, bp(0x43, pixel_format));
    return s;
}

// The registers efb_to_texture leaves, then each write in writes, decoded at the last.
sl_gx_copy_kind decode_after(sl_gx_register_state& s, std::initializer_list<uint32_t> writes, sl_gx_copy& out,
                             uint32_t efb_width = 640, uint32_t efb_height = 480) {
    for (uint32_t value : efb_to_texture)
        sl_gx_register_bp_write(&s, value);
    for (uint32_t value : writes)
        sl_gx_register_bp_write(&s, value);
    return sl_gx_copy_decode(&s, efb_width, efb_height, &out);
}

sl_gx_copy_kind decode_with(std::initializer_list<uint32_t> writes, sl_gx_copy& out, uint32_t pixel_format = 1) {
    sl_gx_register_state s = starting_state(pixel_format);
    return decode_after(s, writes, out);
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-6f; }

} // namespace

TEST_CASE("gx copy: copy_efb_to_texture's list decodes to its copy") {
    const std::vector<uint8_t> bytes = list_bytes();
    Decoded d;
    d.state = starting_state(SL_GX_PF_RGBA6_Z24);
    sl_gx_dl_callbacks c{};
    c.user = &d;
    c.bp = [](void* user, uint32_t value) {
        auto* self = static_cast<Decoded*>(user);
        sl_gx_register_bp_write(&self->state, value);
        if (value >> 24 == 0x52) {
            ++self->copies;
            self->kind = sl_gx_copy_decode(&self->state, 640, 480, &self->copy);
        }
        return 0;
    };
    sl_gx_vertex_state vertex{};
    sl_gx_vertex scratch[1];
    REQUIRE_EQ(sl_gx_dl_decode(bytes.data(), bytes.size(), &vertex, &c, scratch, 1, nullptr), SL_GX_DL_OK);
    CHECK_EQ(d.copies, 1u);
    REQUIRE_EQ(d.kind, SL_GX_COPY_TEXTURE);
    const sl_gx_copy& copy = d.copy;
    CHECK_EQ(copy.address, 0x0766A520u); // 0x3B3529 times 32
    CHECK_EQ(copy.width, 640u);
    CHECK_EQ(copy.height, 480u);
    CHECK_EQ(copy.read_format, static_cast<uint32_t>(SL_GX_TF_RGB565));
    CHECK_EQ(copy.bytes, 614400u); // 160 x 120 tiles of 32 bytes
    CHECK_EQ(copy.desc.view.id, 0u);
    CHECK_EQ(copy.desc.texture.id, 0u);
    CHECK_EQ(copy.desc.source.x, 0);
    CHECK_EQ(copy.desc.source.y, 0);
    CHECK_EQ(copy.desc.source.width, 640u);
    CHECK_EQ(copy.desc.source.height, 480u);
    CHECK_EQ(copy.desc.format, SL_COPY_RGB565);
    CHECK_EQ(copy.desc.flags, SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_TOP | SL_COPY_FLAG_CLAMP_BOTTOM);
    CHECK_EQ(copy.desc.filter[0], 0);
    CHECK_EQ(copy.desc.filter[1], 64);
    CHECK_EQ(copy.desc.filter[2], 0);
    CHECK_EQ(copy.desc.gamma, 1.0f);
    CHECK_EQ(copy.desc.clear_depth, 0.0f);

    // From an EFB without alpha, the copy reads alpha as 255.
    sl_gx_copy rgb8{};
    REQUIRE_EQ(decode_with({}, rgb8, SL_GX_PF_RGB8_Z24), SL_GX_COPY_TEXTURE);
    CHECK_EQ(rgb8.desc.flags,
             SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_TOP | SL_COPY_FLAG_CLAMP_BOTTOM | SL_COPY_FLAG_NO_ALPHA);
    sl_gx_copy rgb565{};
    REQUIRE_EQ(decode_with({}, rgb565, SL_GX_PF_RGB565_Z16), SL_GX_COPY_TEXTURE);
    CHECK_EQ(rgb565.desc.flags, rgb8.desc.flags);
}

TEST_CASE("gx copy: each flag of the copy register") {
    constexpr uint32_t base = 0x010043; // the list's copy: clamps, RGB565, bits 15 and 16 at 2
    sl_gx_copy c{};

    // Halved: each side of the texture is half the source's, rounding down, and the stride's tiles follow.
    REQUIRE_EQ(decode_with({bp(0x4A, 0x077E7E), bp(0x52, base | 1u << 9)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.width, 319u); // 639 / 2
    CHECK_EQ(c.height, 240u);
    CHECK_EQ(c.desc.source.width, 639u);
    CHECK_EQ(c.bytes, 80u * 60u * 32u);
    CHECK_EQ(c.desc.flags,
             SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_TOP | SL_COPY_FLAG_CLAMP_BOTTOM | SL_COPY_FLAG_HALF);

    // Depth: the Z24 pixel format, which has no alpha.
    REQUIRE_EQ(decode_with({}, c, SL_GX_PF_Z24), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags, SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_TOP | SL_COPY_FLAG_CLAMP_BOTTOM |
                               SL_COPY_FLAG_DEPTH | SL_COPY_FLAG_NO_ALPHA);

    // Intensity: bits 15 and 16 both set, as GXSetTexCopyDst sets them for I4, I8, IA4 and IA8.
    REQUIRE_EQ(decode_with({bp(0x52, base | 1u << 15)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags,
             SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_TOP | SL_COPY_FLAG_CLAMP_BOTTOM | SL_COPY_FLAG_INTENSITY);
    REQUIRE_EQ(decode_with({bp(0x52, (base & ~(1u << 16)) | 1u << 15)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags & SL_COPY_FLAG_INTENSITY, 0u);

    // Each clamp.
    REQUIRE_EQ(decode_with({bp(0x52, base & ~2u)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags, SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_TOP);
    REQUIRE_EQ(decode_with({bp(0x52, base & ~1u)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags, SL_COPY_FLAG_FILTER | SL_COPY_FLAG_CLAMP_BOTTOM);
    REQUIRE_EQ(decode_with({bp(0x52, base & ~3u)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags, SL_COPY_FLAG_FILTER);

    // Each gamma, bits 7 and 8.
    const float gammas[4] = {1.0f, 1.7f, 2.2f, 2.2f};
    for (uint32_t g = 0; g < 4; ++g) {
        REQUIRE_EQ(decode_with({bp(0x52, base | g << 7)}, c), SL_GX_COPY_TEXTURE);
        CHECK_EQ(c.desc.gamma, gammas[g]);
    }

    // The filter's seven coefficients summed by row: 1 and 2, 3 to 5, 6 and 7.
    REQUIRE_EQ(decode_with({bp(0x53, 1u | 2u << 6 | 3u << 12 | 4u << 18), bp(0x54, 5u | 6u << 6 | 7u << 12)}, c),
               SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.filter[0], 3);
    CHECK_EQ(c.desc.filter[1], 12);
    CHECK_EQ(c.desc.filter[2], 13);

    // A clear: the color and alpha's by BP 0x41's color update (bit 3) or alpha update (bit 4), and depth's by BP
    // 0x40's update (bit 4). The values, at RGBA6's precision: red 0x80 to 0x82, green 0x40 to 0x41, blue 0x20
    // stays, alpha 0xFF stays; depth 0x800000 of 0xFFFFFF.
    const uint32_t values[] = {bp(0x4F, 0xFF80), bp(0x50, 0x4020), bp(0x51, 0x800000)};
    const auto clear = [&](uint32_t blend, uint32_t zmode, uint32_t pixel_format) {
        sl_gx_register_state s = starting_state(pixel_format);
        for (uint32_t v : values)
            sl_gx_register_bp_write(&s, v);
        return decode_after(s, {bp(0x41, blend), bp(0x40, zmode), bp(0x52, base | 1u << 11)}, c);
    };
    REQUIRE_EQ(clear(1u << 3, 0, SL_GX_PF_RGBA6_Z24), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags & (SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH), SL_COPY_FLAG_CLEAR_COLOR);
    CHECK(near(c.desc.clear_color.x, 0x82 / 255.0f));
    CHECK(near(c.desc.clear_color.y, 0x41 / 255.0f));
    CHECK(near(c.desc.clear_color.z, 0x20 / 255.0f));
    CHECK(near(c.desc.clear_color.w, 1.0f));
    CHECK(near(c.desc.clear_depth, 8388608.0f / 16777215.0f));
    REQUIRE_EQ(clear(1u << 4, 0, SL_GX_PF_RGBA6_Z24), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags & (SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH), SL_COPY_FLAG_CLEAR_COLOR);
    REQUIRE_EQ(clear(0, 1u << 4, SL_GX_PF_RGBA6_Z24), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags & (SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH), SL_COPY_FLAG_CLEAR_DEPTH);
    REQUIRE_EQ(clear(3u << 3, 1u << 4, SL_GX_PF_RGBA6_Z24), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags & (SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH),
             SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH);
    // The bit without an update clears nothing; without the bit, the updates clear nothing.
    REQUIRE_EQ(clear(0, 0, SL_GX_PF_RGBA6_Z24), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags & (SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH), 0u);
    REQUIRE_EQ(decode_with({bp(0x41, 3u << 3), bp(0x40, 1u << 4)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.flags & (SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH), 0u);
    // RGB8_Z24 keeps 8 bits and an alpha of 255; RGB565_Z16 keeps 5, 6 and 5 bits and 16 bits of depth.
    REQUIRE_EQ(clear(1u << 3, 1u << 4, SL_GX_PF_RGB8_Z24), SL_GX_COPY_TEXTURE);
    CHECK(near(c.desc.clear_color.x, 0x80 / 255.0f));
    CHECK(near(c.desc.clear_color.y, 0x40 / 255.0f));
    CHECK(near(c.desc.clear_color.w, 1.0f));
    REQUIRE_EQ(clear(1u << 3, 1u << 4, SL_GX_PF_RGB565_Z16), SL_GX_COPY_TEXTURE);
    CHECK(near(c.desc.clear_color.x, 0x84 / 255.0f));        // 0x80 kept to 5 bits, its top bits repeated: 0x80 | 0x04
    CHECK(near(c.desc.clear_color.y, 0x41 / 255.0f));        // 0x40 | 0x01
    CHECK(near(c.desc.clear_color.z, 0x21 / 255.0f));        // 0x20 | 0x01
    CHECK(near(c.desc.clear_depth, 0x800080 / 16777215.0f)); // its top 8 bits repeated below its 16
}

TEST_CASE("gx copy: a clear's values are the EFB's at its pixel format") {
    // sl_gx_clear_values is sl_gx_efb_values for BP 0x4F to 0x51 and BP 0x43's format: red 0x47, green 0x93, blue
    // 0x2C, alpha 0x5E, z 0x123456.
    for (const sl_gx_pixel_format format : {SL_GX_PF_RGB8_Z24, SL_GX_PF_RGBA6_Z24, SL_GX_PF_RGB565_Z16}) {
        sl_gx_register_state s = starting_state(format);
        for (uint32_t v : {bp(0x4F, 0x5E47), bp(0x50, 0x932C), bp(0x51, 0x123456)})
            sl_gx_register_bp_write(&s, v);
        sl_vec4 from_registers{}, from_values{};
        float depth_from_registers = -1.0f, depth_from_values = -1.0f;
        sl_gx_clear_values(&s, &from_registers, &depth_from_registers);
        const uint8_t color[4] = {0x47, 0x93, 0x2C, 0x5E};
        sl_gx_efb_values(format, color, 0x123456, &from_values, &depth_from_values);
        CHECK_EQ(from_registers.x, from_values.x);
        CHECK_EQ(from_registers.y, from_values.y);
        CHECK_EQ(from_registers.z, from_values.z);
        CHECK_EQ(from_registers.w, from_values.w);
        CHECK_EQ(depth_from_registers, depth_from_values);
    }
    // Worked by hand: RGBA6 keeps 0x44 | 0x01 of 0x47 and 0x5C | 0x01 of 0x5E; RGB565 keeps 0x40 | 0x02 of 0x47
    // and 0x28 | 0x01 of 0x2C, and repeats z's top byte below its 16 bits.
    const uint8_t color[4] = {0x47, 0x93, 0x2C, 0x5E};
    sl_vec4 c{};
    float depth = -1.0f;
    sl_gx_efb_values(SL_GX_PF_RGBA6_Z24, color, 0x123456, &c, &depth);
    CHECK_EQ(c.x, 0x45 / 255.0f);
    CHECK_EQ(c.w, 0x5D / 255.0f);
    CHECK_EQ(depth, 0x123456 / 16777215.0f);
    sl_gx_efb_values(SL_GX_PF_RGB565_Z16, color, 0x123456, &c, &depth);
    CHECK_EQ(c.x, 0x42 / 255.0f);
    CHECK_EQ(c.z, 0x29 / 255.0f);
    CHECK_EQ(c.w, 1.0f);
    CHECK_EQ(depth, 0x123412 / 16777215.0f);
    // The bits above z's 24 are ignored, and either output may be NULL; a NULL color leaves the color as it is.
    sl_gx_efb_values(SL_GX_PF_RGB8_Z24, color, 0x89123456u, nullptr, &depth);
    CHECK_EQ(depth, 0x123456 / 16777215.0f);
    c = {0.5f, 0.5f, 0.5f, 0.5f};
    sl_gx_efb_values(SL_GX_PF_RGB8_Z24, nullptr, 0, &c, nullptr);
    CHECK_EQ(c.x, 0.5f);
    sl_gx_efb_values(SL_GX_PF_RGB8_Z24, color, 0, &c, nullptr);
    CHECK_EQ(c.y, 0x93 / 255.0f);
    CHECK_EQ(c.w, 1.0f);
}

TEST_CASE("gx copy: each format and the format it is read back as") {
    struct Case {
        uint32_t bits; // bits 3 to 6 of the copy register
        sl_copy_format format;
        sl_gx_texture_format read;
        uint32_t bytes; // of 640 x 480
    };
    const Case cases[] = {
        {0, SL_COPY_R4, SL_GX_TF_I4, 640 * 480 / 2},
        {2, SL_COPY_R8_1, SL_GX_TF_I8, 640 * 480},
        {4, SL_COPY_RA4, SL_GX_TF_IA4, 640 * 480},
        {6, SL_COPY_RA8, SL_GX_TF_IA8, 640 * 480 * 2},
        {8, SL_COPY_RGB565, SL_GX_TF_RGB565, 614400},
        {10, SL_COPY_RGB5A3, SL_GX_TF_RGB5A3, 614400},
        {12, SL_COPY_RGBA8, SL_GX_TF_RGBA8, 640 * 480 * 4},
        {14, SL_COPY_A8, SL_GX_TF_I8, 640 * 480},
        {1, SL_COPY_R8, SL_GX_TF_I8, 640 * 480},
        {3, SL_COPY_G8, SL_GX_TF_I8, 640 * 480},
        {5, SL_COPY_B8, SL_GX_TF_I8, 640 * 480},
        {7, SL_COPY_RG8, SL_GX_TF_IA8, 640 * 480 * 2},
        {9, SL_COPY_GB8, SL_GX_TF_IA8, 640 * 480 * 2},
    };
    for (const Case& k : cases) {
        sl_gx_copy c{};
        REQUIRE_EQ(decode_with({bp(0x52, 0x010003 | k.bits << 3)}, c), SL_GX_COPY_TEXTURE);
        CHECK_EQ(c.desc.format, k.format);
        CHECK_EQ(c.read_format, static_cast<uint32_t>(k.read));
        CHECK_EQ(c.bytes, k.bytes);
        CHECK_EQ(static_cast<size_t>(c.bytes), sl_gx_texture_size(k.read, 640, 480));
    }
    // 13 and 14 are not GX's formats, and the XFB's is no texture's.
    for (uint32_t bits : {11u, 13u, 15u}) {
        sl_gx_copy c{};
        CHECK_EQ(decode_with({bp(0x52, 0x010003 | bits << 3)}, c), SL_GX_COPY_NONE);
    }
}

TEST_CASE("gx copy: the source at the EFB's sides, and nothing to copy") {
    sl_gx_copy c{};
    // The far edges are clipped to the EFB: 600, 400 by 100 x 100 is 40 x 80.
    REQUIRE_EQ(decode_with({bp(0x49, 600u | 400u << 10), bp(0x4A, 99u | 99u << 10)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.desc.source.x, 600);
    CHECK_EQ(c.desc.source.y, 400);
    CHECK_EQ(c.desc.source.width, 40u);
    CHECK_EQ(c.desc.source.height, 80u);
    CHECK_EQ(c.width, 40u);
    CHECK_EQ(c.height, 80u);
    // A source past the EFB's sides; a stride of 0; a half copy one pixel wide or tall.
    CHECK_EQ(decode_with({bp(0x49, 640u)}, c), SL_GX_COPY_NONE);
    CHECK_EQ(decode_with({bp(0x49, 480u << 10)}, c), SL_GX_COPY_NONE);
    CHECK_EQ(decode_with({bp(0x4D, 0)}, c), SL_GX_COPY_NONE);
    CHECK_EQ(decode_with({bp(0x49, 639u), bp(0x52, 0x010043 | 1u << 9)}, c), SL_GX_COPY_NONE);
    CHECK_EQ(decode_with({bp(0x49, 479u << 10), bp(0x52, 0x010043 | 1u << 9)}, c), SL_GX_COPY_NONE);
    REQUIRE_EQ(decode_with({bp(0x49, 638u | 478u << 10), bp(0x52, 0x010043 | 1u << 9)}, c), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.width, 1u);
    CHECK_EQ(c.height, 1u);
    // The EFB's size is the caller's: Dolphin's 640 x 528 takes rows a 480-row EFB clips.
    sl_gx_register_state s = starting_state(SL_GX_PF_RGBA6_Z24);
    REQUIRE_EQ(decode_after(s, {bp(0x4A, 0x0FFE7F)}, c, 640, 528), SL_GX_COPY_TEXTURE);
    CHECK_EQ(c.height, 528u);

    // A copy to the XFB leaves out as it was.
    std::memset(static_cast<void*>(&c), 0xCD, sizeof c);
    c.struct_size = sizeof c;
    sl_gx_copy untouched;
    std::memset(static_cast<void*>(&untouched), 0xCD, sizeof untouched);
    untouched.struct_size = sizeof untouched;
    CHECK_EQ(decode_with({bp(0x52, 0x010043 | 1u << 14)}, c), SL_GX_COPY_DISPLAY);
    CHECK(std::memcmp(&c, &untouched, sizeof c) == 0);

    sl_gx_register_state any = starting_state(SL_GX_PF_RGBA6_Z24);
    CHECK_EQ(sl_gx_copy_decode(nullptr, 640, 480, &c), SL_GX_COPY_NONE);
    CHECK_EQ(sl_gx_copy_decode(&any, 640, 480, nullptr), SL_GX_COPY_NONE);
}

TEST_CASE("gx copy: the header is valid C") { CHECK_EQ(sl_test_gx_copy_c(), 0); }
