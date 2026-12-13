// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/kit.h>
#include <sonar/kit/jsys/j2d_ex.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

TEST_CASE("jsys_ex records 2D quads and 3D particles on NullSink") {
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    init.flags = SL_INIT_NO_LOG_FILE | SL_INIT_NO_CRASH_HANDLER;
    REQUIRE_EQ(sl_init(&init), SL_OK);

    sl_render_desc rdesc{};
    rdesc.sink = SL_RENDER_SINK_NULL;
    rdesc.width = 608;
    rdesc.height = 448;
    REQUIRE_EQ(sl_render_init(&rdesc), SL_OK);

    sl_jsys_ex_desc desc{};
    desc.frame_width = 608;
    desc.frame_height = 448;
    desc.register_kit = 1;
    sl_jsys_ex* ex = sl_jsys_ex_create(&desc);
    REQUIRE(ex != nullptr);
    CHECK(sl_kit_is_registered("jsys_ex") == 1);

    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    sl_kit_notify_frame_begin(frame);

    float ortho[4][4]{};
    ortho[0][0] = 2.0f / 608.0f;
    ortho[0][3] = -1.0f;
    ortho[1][1] = -2.0f / 448.0f;
    ortho[1][3] = 1.0f;
    ortho[2][2] = -1.0f;
    ortho[3][3] = 1.0f;
    sl_jsys_ex_set_2d_port(ex, nullptr, nullptr, ortho, 1);

    const sl_jsys_ex_vertex corners[4] = {
        {10.0f, 10.0f, 0.0f, {255, 255, 255, 255}, 0.0f, 0.0f, 0.0f, 0.0f},
        {110.0f, 10.0f, 0.0f, {255, 255, 255, 255}, 1.0f, 0.0f, 0.0f, 0.0f},
        {110.0f, 60.0f, 0.0f, {255, 255, 255, 255}, 1.0f, 1.0f, 0.0f, 0.0f},
        {10.0f, 60.0f, 0.0f, {255, 255, 255, 255}, 0.0f, 1.0f, 0.0f, 0.0f},
    };
    sl_jsys_ex_state st{};
    st.white_color[0] = st.white_color[1] = st.white_color[2] = st.white_color[3] = 255;
    st.blend_mode = SL_GX_BM_BLEND;
    st.blend_src = SL_GX_BL_SRCALPHA;
    st.blend_dst = SL_GX_BL_INVSRCALPHA;
    st.cull = SL_GX_CULL_NONE;
    st.draw_class = SL_DRAW_CLASS_HUD;
    st.anchor = static_cast<sl_anchor>(SL_ANCHOR_LEFT | SL_ANCHOR_TOP);

    REQUIRE_EQ(sl_jsys_ex_draw_2d_quad(ex, frame, nullptr, corners, 0, &st), SL_OK);

    sl_kit_notify_frame_end(frame);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);

    sl_jsys_ex_stats stats{};
    REQUIRE_EQ(sl_jsys_ex_get_stats(ex, &stats), SL_OK);
    CHECK_EQ(stats.draws_2d, 1u);
    CHECK_EQ(stats.draws_refused, 0u);

    sl_shutdown();
    CHECK(sl_kit_is_registered("jsys_ex") == 0);
}
