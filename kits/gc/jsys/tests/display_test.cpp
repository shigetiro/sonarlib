// SPDX-License-Identifier: GPL-3.0-or-later
// JFWDisplay's clear on the kit on the null sink: the view, the values at each pixel format's precision, core's refusal
// and the arguments. Each expected value is worked by hand from JFWDisplay.cpp in the Animal Crossing decompilation,
// GX's pixel formats and the precision rule of sl_gx_efb_values.
#include <sonar/dev/render.h>
#include <sonar/kit/jsys/display.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <initializer_list>

extern "C" sl_result sl_test_jsys_display_clear_unknown_format(sl_frame* frame, const uint8_t color[4]);

namespace {

// The library with the render module on the null sink, a frame being recorded, and core's view limit max_views.
class Fixture {
  public:
    explicit Fixture(uint32_t max_views = 0) {
        sl_init_desc init{};
        init.app_name = "kit-jsys-display-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_HASH_FRAMES | SL_RENDER_CAPTURE_FRAMES;
        desc.max_views = max_views;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
    }
    ~Fixture() { sl_shutdown(); }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    // The frame submitted and presented into r at alpha 1, the frame as recorded.
    void present(sl_resolved_frame& r) {
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        frame = nullptr;
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
    }

    sl_frame* frame = nullptr;
};

uint64_t problems() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.problems + s.frames_invalid;
}

uint64_t overflows() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.overflows;
}

void check_color(const sl_vec4& c, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    CHECK_EQ(c.x, static_cast<float>(r) / 255.0f);
    CHECK_EQ(c.y, static_cast<float>(g) / 255.0f);
    CHECK_EQ(c.z, static_cast<float>(b) / 255.0f);
    CHECK_EQ(c.w, static_cast<float>(a) / 255.0f);
}

} // namespace

TEST_CASE("kit jsys display: a clear is a view of its own over the whole main target") {
    Fixture f;
    const uint8_t black[4] = {0, 0, 0, 0};
    // JFWDisplay's construction: the clear color 0, 0, 0, 0 and z 0xFFFFFF, at RGBA6_Z24, the EFB's format with
    // alpha enabled.
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGBA6_Z24, black, 0xFFFFFFu), SL_OK);
    sl_resolved_frame r;
    f.present(r);

    REQUIRE_EQ(r.view_count, 1u);
    CHECK_EQ(r.draw_count, 0u);
    CHECK_EQ(r.frame_mesh_count, 0u);
    const sl_view_desc& v = r.views[0];
    CHECK_EQ(v.target, SL_TARGET_MAIN);
    CHECK_EQ(v.flags, SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH);
    CHECK_EQ(static_cast<int>(v.anchor), SL_ANCHOR_STRETCH);
    CHECK_EQ(v.id, 0u);
    const sl_mat34 eye = sl_mat34_identity();
    const sl_mat44 identity = sl_mat44_identity();
    CHECK(std::memcmp(&v.camera.view, &eye, sizeof(sl_mat34)) == 0);
    CHECK(std::memcmp(&v.camera.projection, &identity, sizeof(sl_mat44)) == 0);
    // No viewport and no scissor: the whole target.
    const sl_viewport no_viewport{};
    const sl_rect no_scissor{};
    CHECK(std::memcmp(&v.viewport, &no_viewport, sizeof(sl_viewport)) == 0);
    CHECK(std::memcmp(&v.scissor, &no_scissor, sizeof(sl_rect)) == 0);
    // RGBA6 keeps 0 and its alpha 0; z 0xFFFFFF is the far plane.
    check_color(v.clear_color, 0, 0, 0, 0);
    CHECK_EQ(v.clear_depth, 1.0f);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys display: the clear's values at each pixel format's precision") {
    Fixture f;
    const uint8_t grey[4] = {64, 64, 64, 255};         // GXInit's copy clear
    const uint8_t low_bits[4] = {0x47, 0x47, 0x47, 0}; // 0x47: low bits each precision drops
    const uint8_t opaque_grey[4] = {64, 64, 64, 0};
    // RGBA6_Z24 keeps 6 bits a channel, its top bits repeated below: 64 (0x40) to 0x41, 255 stays, 0x47 to 0x45.
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGBA6_Z24, grey, 0xFFFFFFu), SL_OK);
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGBA6_Z24, low_bits, 0xFFFFFFu), SL_OK);
    // RGB8_Z24 keeps 8 bits and has no alpha: the EFB holds 255.
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGB8_Z24, opaque_grey, 0x800000u), SL_OK);
    // RGB565_Z16 keeps 5, 6 and 5 bits, 0x47 to 0x42, 0x45 and 0x42, alpha 255, and 16 bits of depth, its top byte
    // repeated below: 0x123456 to 0x123412.
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGB565_Z16, low_bits, 0x123456u), SL_OK);
    // The bits above z's 24 are ignored.
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGB8_Z24, opaque_grey, 0x89123456u), SL_OK);
    sl_resolved_frame r;
    f.present(r);

    REQUIRE_EQ(r.view_count, 5u);
    check_color(r.views[0].clear_color, 0x41, 0x41, 0x41, 0xFF);
    CHECK_EQ(r.views[0].clear_depth, 1.0f);
    check_color(r.views[1].clear_color, 0x45, 0x45, 0x45, 0);
    check_color(r.views[2].clear_color, 64, 64, 64, 255);
    CHECK_EQ(r.views[2].clear_depth, static_cast<float>(0x800000) / 16777215.0f);
    check_color(r.views[3].clear_color, 0x42, 0x45, 0x42, 255);
    CHECK_EQ(r.views[3].clear_depth, static_cast<float>(0x123412) / 16777215.0f);
    CHECK_EQ(r.views[4].clear_depth, static_cast<float>(0x123456) / 16777215.0f);
    for (uint32_t i = 0; i < r.view_count; ++i)
        CHECK_EQ(r.views[i].flags, SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit jsys display: a frame whose views are full refuses the clear") {
    Fixture f(1);
    const uint8_t black[4] = {0, 0, 0, 0};
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGBA6_Z24, black, 0xFFFFFFu), SL_OK);
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGBA6_Z24, black, 0xFFFFFFu), SL_ERROR_BUSY);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 1u);
    CHECK_EQ(overflows(), 1u);
}

TEST_CASE("kit jsys display: NULLs and formats no frame draws into are invalid arguments") {
    Fixture f;
    const uint8_t black[4] = {0, 0, 0, 0};
    CHECK_EQ(sl_jsys_display_clear(nullptr, SL_GX_PF_RGBA6_Z24, black, 0xFFFFFFu), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jsys_display_clear(f.frame, SL_GX_PF_RGBA6_Z24, nullptr, 0xFFFFFFu), SL_ERROR_INVALID_ARGUMENT);
    for (const sl_gx_pixel_format format : {SL_GX_PF_Z24, SL_GX_PF_Y8, SL_GX_PF_U8, SL_GX_PF_V8, SL_GX_PF_YUV420})
        CHECK_EQ(sl_jsys_display_clear(f.frame, format, black, 0xFFFFFFu), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_test_jsys_display_clear_unknown_format(f.frame, black), SL_ERROR_INVALID_ARGUMENT);
    sl_resolved_frame r;
    f.present(r);
    CHECK_EQ(r.view_count, 0u);
    CHECK_EQ(problems(), 0u);
}
