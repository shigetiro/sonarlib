// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/endian.h>
#include <sonar/kit.h>
#include <sonar/kit/j3d/j3d.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstring>
#include <vector>

extern "C" int sl_test_j3d_c(void);

TEST_CASE("j3d header compiles in C") { CHECK_EQ(sl_test_j3d_c(), 0); }

TEST_CASE("j3d compiles a GX display-list shape, lowers a TEV material, and records retained draws on NullSink") {
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    init.flags = SL_INIT_NO_LOG_FILE | SL_INIT_NO_CRASH_HANDLER;
    REQUIRE_EQ(sl_init(&init), SL_OK);

    sl_render_desc rdesc{};
    rdesc.sink = SL_RENDER_SINK_NULL;
    rdesc.width = 608;
    rdesc.height = 448;
    REQUIRE_EQ(sl_render_init(&rdesc), SL_OK);

    sl_j3d_desc jdesc{};
    jdesc.frame_width = 608;
    jdesc.frame_height = 448;
    jdesc.register_kit = 1;
    sl_j3d* j3d = sl_j3d_create(&jdesc);
    REQUIRE(j3d != nullptr);
    CHECK(sl_kit_is_registered("j3d") == 1);

    // 3 big-endian float3 positions forming a triangle.
    uint8_t pos_be[3 * 12]{};
    const float coords[9] = {0.0f, 1.0f, 0.0f, -1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f};
    for (int i = 0; i < 9; ++i) {
        uint32_t bits = 0;
        std::memcpy(&bits, &coords[i], 4);
        sl_store_be32(pos_be + i * 4, bits);
    }

    // GX display list: GX_TRIANGLES (0x90) | VTXFMT0 (0), count=3 (big-endian u16), 3x u8 pos indices 0,1,2.
    const uint8_t dl[] = {0x90, 0x00, 0x03, 0x00, 0x01, 0x02};

    sl_j3d_mtx_group grp{};
    grp.dl_bytes = dl;
    grp.dl_size = sizeof(dl);
    grp.use_mtx_indices[0] = 0;
    grp.use_mtx_count = 1;

    sl_j3d_shape_desc sdesc{};
    sdesc.shape_key = 0x1001;
    // VCD_LO: POS = GX_INDEX8 (2) at bits 9..10.
    sdesc.vtx_state.vcd_lo = (2u << 9);
    // VAT0 A: POS_CNT = XYZ (1, bit 0), POS_TYPE = F32 (4, bits 1..3), POS_SHFT = 0.
    sdesc.vtx_state.vat_a[0] = 1u | (4u << 1);
    sdesc.vtx_state.array_stride[0] = 12;
    sdesc.arrays[0] = pos_be;
    sdesc.array_sizes[0] = sizeof(pos_be);
    sdesc.groups = &grp;
    sdesc.group_count = 1;
    sdesc.debug_name = "test_tri";

    REQUIRE_EQ(sl_j3d_compile_shape(j3d, &sdesc), SL_OK);
    CHECK(sl_j3d_has_shape(j3d, 0x1001) == 1);

    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    sl_kit_notify_frame_begin(frame);

    sl_j3d_view_desc vdesc{};
    vdesc.view_mtx = sl_mat34_identity();
    vdesc.gx_projection[0][0] = 1.0f;
    vdesc.gx_projection[1][1] = 1.0f;
    vdesc.gx_projection[2][2] = -1.0f;
    vdesc.gx_projection[2][3] = -1.0f;
    vdesc.gx_projection[3][2] = -1.0f;
    vdesc.clear_depth = 1.0f;
    vdesc.view_flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    const sl_view v = sl_j3d_set_view(j3d, frame, &vdesc);
    CHECK(v.id != 0);

    sl_j3d_material_desc mat{};
    mat.stage_count = 1;
    mat.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_ONE, SL_TEV_ADD,
                           SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    mat.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                           SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    mat.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    mat.stages[0].channel = SL_COLOR_ZERO;
    mat.stages[0].konst_color = SL_KCSEL_1;
    mat.stages[0].konst_alpha = SL_KCSEL_1;
    for (int t = 0; t < 4; ++t)
        for (int c = 0; c < 4; ++c)
            mat.swap[t][c] = static_cast<uint8_t>(c);
    mat.alpha_comp[0] = SL_ALPHA_COMPARE_ALWAYS;
    mat.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    mat.cull = SL_GX_CULL_NONE;
    mat.z_enable = 1;
    mat.z_func = SL_GX_LEQUAL;
    mat.z_write = 1;
    mat.color_update = 1;
    mat.alpha_update = 1;
    mat.draw_class = SL_DRAW_CLASS_WORLD;

    const sl_mat34 pose = sl_mat34_identity();
    sl_j3d_draw_desc ddesc{};
    ddesc.shape_key = 0x1001;
    ddesc.owner_id = 42;
    ddesc.material = &mat;
    ddesc.draw_matrices = &pose;
    ddesc.draw_matrix_count = 1;
    ddesc.flags = SL_J3D_DRAW_EYE_SPACE_MTX;

    REQUIRE_EQ(sl_j3d_draw_shape(j3d, frame, &ddesc), SL_OK);

    sl_kit_notify_frame_end(frame);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);

    sl_j3d_stats st{};
    REQUIRE_EQ(sl_j3d_get_stats(j3d, &st), SL_OK);
    CHECK_EQ(st.shapes_compiled, 1u);
    CHECK_EQ(st.draws, 1u);
    CHECK_EQ(st.draws_refused, 0u);
    CHECK_EQ(st.views_opened, 1u);

    // Let sl_shutdown invoke j3d's on_shutdown automatically to verify kit registry teardown.
    sl_shutdown();
    CHECK(sl_kit_is_registered("j3d") == 0);
}
