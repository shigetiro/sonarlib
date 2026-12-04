// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK's render modes (render_mode.h): the six modes field for field as the SDK's GXFrameBuf.c defines them, and
// GXAdjustForOverscan transcribed below from the same file as the oracle, statement for statement, over every mode,
// overscans to the u16's edges and a mode adjusted in place. A port with the SDK's own source compiles it as the
// oracle too (pre:burst's preburst_frame_sdk).
#include <sonar/kit/dolphin_sdk/render_mode.h>

#include "sl_test.hpp"

#include <cstdio>
#include <cstring>

namespace {

using Mode = sl_dolphin_sdk_gx_render_mode_obj;

// GXAdjustForOverscan, the SDK's, on the glue's layout, each narrowing the SDK's C makes written as a cast; the
// division by an xfbHeight of 0 left out.
void sdk_adjust(Mode* rmin, Mode* rmout, uint16_t hor, uint16_t ver) {
    unsigned short hor2 = static_cast<unsigned short>(hor * 2);
    unsigned short ver2 = static_cast<unsigned short>(ver * 2);
    unsigned long verf;

    if (rmin != rmout)
        *rmout = *rmin;

    rmout->fb_width = static_cast<uint16_t>(rmin->fb_width - hor2);
    verf = (static_cast<uint32_t>(ver2) * rmin->efb_height) / static_cast<uint32_t>(rmin->xfb_height);
    rmout->efb_height = static_cast<uint16_t>(rmin->efb_height - verf);
    if (rmin->xfb_mode == 0 && (rmin->vi_tv_mode & 2) != 2)
        rmout->xfb_height = static_cast<uint16_t>(rmin->xfb_height - ver);
    else
        rmout->xfb_height = static_cast<uint16_t>(rmin->xfb_height - ver2);
    rmout->vi_width = static_cast<uint16_t>(rmin->vi_width - hor2);
    rmout->vi_height = static_cast<uint16_t>(rmin->vi_height - ver2);
    rmout->vi_x_origin = static_cast<uint16_t>(rmin->vi_x_origin + hor);
    rmout->vi_y_origin = static_cast<uint16_t>(rmin->vi_y_origin + ver);
}

// Every field equal; the padding is not compared.
bool same(const Mode& a, const Mode& b) {
    return a.vi_tv_mode == b.vi_tv_mode && a.fb_width == b.fb_width && a.efb_height == b.efb_height &&
           a.xfb_height == b.xfb_height && a.vi_x_origin == b.vi_x_origin && a.vi_y_origin == b.vi_y_origin &&
           a.vi_width == b.vi_width && a.vi_height == b.vi_height && a.xfb_mode == b.xfb_mode &&
           a.field_rendering == b.field_rendering && a.aa == b.aa &&
           std::memcmp(a.sample_pattern, b.sample_pattern, sizeof a.sample_pattern) == 0 &&
           std::memcmp(a.vfilter, b.vfilter, sizeof a.vfilter) == 0;
}

Mode zeroed() {
    Mode m;
    std::memset(&m, 0, sizeof m);
    return m;
}

} // namespace

TEST_CASE("dolphin_sdk render modes: the SDK's six") {
    struct Want {
        uint32_t tv_mode;
        uint16_t efb, xfb, y_origin, height;
        uint32_t xfb_mode;
        bool deflicker;
    };
    const Want want[SL_DOLPHIN_SDK_RENDER_MODE_COUNT] = {
        {0, 480, 480, 0, 480, 1, true}, {0, 480, 480, 0, 480, 1, false}, {2, 480, 480, 0, 480, 0, false},
        {8, 480, 480, 0, 480, 1, true}, {4, 528, 528, 23, 528, 1, true}, {20, 480, 480, 0, 480, 1, true},
    };
    const uint8_t deflicker[7] = {8, 8, 10, 12, 10, 8, 8}, plain[7] = {0, 0, 21, 22, 21, 0, 0};
    for (uint32_t id = 0; id < SL_DOLPHIN_SDK_RENDER_MODE_COUNT; ++id) {
        const Mode* m = sl_dolphin_sdk_render_mode(id);
        REQUIRE(m != nullptr);
        CHECK_EQ(m->vi_tv_mode, want[id].tv_mode);
        CHECK_EQ(m->fb_width, 640);
        CHECK_EQ(m->efb_height, want[id].efb);
        CHECK_EQ(m->xfb_height, want[id].xfb);
        CHECK_EQ(m->vi_x_origin, 40);
        CHECK_EQ(m->vi_y_origin, want[id].y_origin);
        CHECK_EQ(m->vi_width, 640);
        CHECK_EQ(m->vi_height, want[id].height);
        CHECK_EQ(m->xfb_mode, want[id].xfb_mode);
        CHECK_EQ(m->field_rendering, 0);
        CHECK_EQ(m->aa, 0);
        for (const auto& sample : m->sample_pattern) {
            CHECK_EQ(sample[0], 6);
            CHECK_EQ(sample[1], 6);
        }
        CHECK(std::memcmp(m->vfilter, want[id].deflicker ? deflicker : plain, 7) == 0);
    }
    CHECK(sl_dolphin_sdk_render_mode(SL_DOLPHIN_SDK_RENDER_MODE_COUNT) == nullptr);
    CHECK(sl_dolphin_sdk_render_mode(0xFFFFFFFFu) == nullptr);
}

TEST_CASE("dolphin_sdk render modes: overscan is GXAdjustForOverscan's") {
    // By hand: NTSC's double strike with 16 pixels and 8 lines of overscan; PAL's proportion; a single-field mode
    // takes ver once.
    Mode out = zeroed();
    sl_dolphin_sdk_adjust_for_overscan(sl_dolphin_sdk_render_mode(0), &out, 16, 8);
    CHECK_EQ(out.fb_width, 608);
    CHECK_EQ(out.efb_height, 464);
    CHECK_EQ(out.xfb_height, 464);
    CHECK_EQ(out.vi_width, 608);
    CHECK_EQ(out.vi_height, 464);
    CHECK_EQ(out.vi_x_origin, 56);
    CHECK_EQ(out.vi_y_origin, 8);
    Mode single = *sl_dolphin_sdk_render_mode(1);
    single.xfb_mode = 0;
    sl_dolphin_sdk_adjust_for_overscan(&single, &out, 0, 8);
    CHECK_EQ(out.xfb_height, 472);
    CHECK_EQ(out.efb_height, 464);

    // Every mode, and each with the other frame buffer mode and the other TV modes, by overscans to the edges.
    const uint16_t edges[] = {0, 1, 2, 7, 16, 40, 320, 32767, 32768, 65535};
    uint32_t cases = 0, differ = 0;
    for (uint32_t id = 0; id < SL_DOLPHIN_SDK_RENDER_MODE_COUNT; ++id)
        for (uint32_t variant = 0; variant < 4; ++variant) {
            Mode in = *sl_dolphin_sdk_render_mode(id);
            if (variant & 1)
                in.xfb_mode ^= 1;
            if (variant & 2)
                in.vi_tv_mode ^= 3;
            for (uint16_t hor : edges)
                for (uint16_t ver : edges) {
                    Mode want = zeroed(), got = zeroed();
                    Mode sdk_in = in;
                    sdk_adjust(&sdk_in, &want, hor, ver);
                    sl_dolphin_sdk_adjust_for_overscan(&in, &got, hor, ver);
                    // In place: the SDK's with rmin == rmout.
                    Mode sdk_both = in, both = in;
                    sdk_adjust(&sdk_both, &sdk_both, hor, ver);
                    sl_dolphin_sdk_adjust_for_overscan(&both, &both, hor, ver);
                    ++cases;
                    if ((!same(want, got) || !same(sdk_both, both) || !same(want, both)) && ++differ <= 8)
                        std::printf("differs at mode %u variant %u hor %u ver %u\n", id, variant, unsigned{hor},
                                    unsigned{ver});
                }
        }
    CHECK_EQ(differ, 0u);
    CHECK_EQ(cases, 6u * 4u * 10u * 10u);

    // An xfbHeight of 0 keeps the embedded height; NULLs write nothing.
    Mode none = *sl_dolphin_sdk_render_mode(0);
    none.xfb_height = 0;
    sl_dolphin_sdk_adjust_for_overscan(&none, &out, 4, 4);
    CHECK_EQ(out.efb_height, 480);
    CHECK_EQ(out.xfb_height, 65528);
    const Mode before = out;
    sl_dolphin_sdk_adjust_for_overscan(nullptr, &out, 4, 4);
    sl_dolphin_sdk_adjust_for_overscan(&none, nullptr, 4, 4);
    CHECK(same(before, out));
}
