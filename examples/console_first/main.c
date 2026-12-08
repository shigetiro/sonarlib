// SPDX-License-Identifier: GPL-3.0-or-later
// Console & Dreamcast first-run example: renders a 3D triangle-strip mesh + 16-bit texture through the shared
// fixed-function sink (SL_GPU_BACKEND_GL1, zero FBOs, zero shaders) with hardware antialiasing (2x FSAA/MSAA where
// supported) and the full RmlUi overlay (including a custom Online / Console page).
//
// Runs on Dreamcast (KallistiOS + GLdc) and on desktop Linux/Windows/macOS (with SL_GPU_BACKEND_GL1 over OpenGL 1.2).
// Pass --headless (or --frames N) to run N frames and exit cleanly for automated verification.
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/sonar.h>
#include <sonar/ui.h>
#include <sonar/window.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_arch_dreamcast) || defined(__DREAMCAST__)
#include <kos.h>
KOS_INIT_FLAGS(INIT_DEFAULT);
#endif

typedef struct strip_vertex {
    float x, y, z;
    float u, v;
    uint32_t color;
} strip_vertex;

static sl_mat44 make_perspective(float fov_y_rad, float aspect, float zn, float zf) {
    const float f = 1.0f / tanf(fov_y_rad * 0.5f);
    sl_mat44 m = {0};
    m.m[0][0] = f / aspect;
    m.m[1][1] = f;
    m.m[2][2] = -zf / (zf - zn);
    m.m[2][3] = -(zf * zn) / (zf - zn);
    m.m[3][2] = -1.0f;
    return m;
}

static sl_mat34 make_rot_y_translate(float angle, float tx, float ty, float tz) {
    const float c = cosf(angle);
    const float s = sinf(angle);
    sl_mat34 m = {0};
    m.m[0][0] = c;
    m.m[0][2] = s;
    m.m[0][3] = tx;
    m.m[1][1] = 1.0f;
    m.m[1][3] = ty;
    m.m[2][0] = -s;
    m.m[2][2] = c;
    m.m[2][3] = tz;
    return m;
}

int main(int argc, char** argv) {
    uint32_t max_frames = 0;
    int headless = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = 1;
            if (max_frames == 0)
                max_frames = 5;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            max_frames = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
    }

    sl_init_desc init = {SL_SIZE(sl_init_desc)};
    init.app_name = "console_first";
    if (sl_init(&init) != SL_OK) {
        fprintf(stderr, "console_first: sl_init failed\n");
        return 1;
    }

    sl_window win = {0};
    if (!headless) {
        sl_window_init_desc wi = {SL_SIZE(sl_window_init_desc)};
        if (sl_window_init(&wi) == SL_OK) {
            sl_window_desc wd = {SL_SIZE(sl_window_desc)};
            wd.title = "sonarlib Console / Dreamcast GL1 First Run";
            wd.width = 640;
            wd.height = 480;
            win = sl_window_create(&wd);
        }
    }

    sl_render_desc rd = {SL_SIZE(sl_render_desc)};
    rd.sink = headless ? SL_RENDER_SINK_NULL : SL_RENDER_SINK_GPU;
    rd.backend = SL_GPU_BACKEND_GL1;
    rd.width = 640;
    rd.height = 480;
    rd.samples = 2; // Requests 2x hardware FSAA on Dreamcast, 2x AA on GC/Vita/Desktop GL1
    if (sl_render_init(&rd) != SL_OK) {
        if (headless) {
            fprintf(stderr, "console_first: sl_render_init failed\n");
            sl_shutdown();
            return 1;
        }
        // Fallback to null sink when no display server is present.
        rd.sink = SL_RENDER_SINK_NULL;
        if (sl_render_init(&rd) != SL_OK) {
            sl_shutdown();
            return 1;
        }
    }

#if defined(SONAR_WITH_UI)
    sl_ui_desc uid = {SL_SIZE(sl_ui_desc)};
    if (sl_ui_init(&uid) == SL_OK) {
        const sl_ui_item online_items[] = {
            {SL_UI_ITEM_SECTION, "Online"},
            {SL_UI_ITEM_TEXT, "Dreamcast / Console RmlUi Menu Active (Zero FBOs)"},
        };
        sl_ui_page_desc page = {SL_SIZE(sl_ui_page_desc)};
        page.title = "Online";
        page.items = online_items;
        page.item_count = 2;
        sl_ui_page online_page = {0};
        (void)sl_ui_add_page(&page, &online_page);
        if (!headless)
            (void)sl_ui_show();
    }
#endif

    // Create a 16-bit RGB565 checkerboard texture (console-native, half the VRAM of RGBA8).
    uint16_t texels[64 * 64];
    for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
            const int check = ((x / 8) ^ (y / 8)) & 1;
            texels[y * 64 + x] = check ? 0xF81Fu : 0x07FFu; // magenta / cyan RGB565
        }
    }
    sl_texture_desc td = {SL_SIZE(sl_texture_desc)};
    td.width = 64;
    td.height = 64;
    td.format = SL_TEXTURE_RGB565;
    td.mip_count = 1;
    td.data = texels;
    td.debug_name = "checker_565";
    const sl_texture tex = sl_texture_create(&td);

    // Native triangle-strip quad (4 vertices instead of 6 — PowerVR2 TA / GC GX / PSP GU native primitive).
    const strip_vertex verts[4] = {
        {-1.0f, -1.0f, 0.0f, 0.0f, 1.0f, 0xFFFFFFFFu},
        {1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0xFF80FFFFu},
        {-1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0xFFFF80FFu},
        {1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0xFFFFFF80u},
    };
    const sl_vertex_attribute attrs[3] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(strip_vertex, x)},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(strip_vertex, u)},
        {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(strip_vertex, color)},
    };
    sl_mesh_desc md = {SL_SIZE(sl_mesh_desc)};
    md.vertex_count = 4;
    md.vertex_stride = sizeof(strip_vertex);
    md.attributes = attrs;
    md.attribute_count = 3;
    md.primitive = SL_PRIMITIVE_TRIANGLE_STRIP;
    md.vertices = verts;
    md.debug_name = "strip_quad";
    const sl_mesh mesh = sl_mesh_create(&md);

    sl_material_desc matd = {SL_SIZE(sl_material_desc)};
    matd.blend = SL_BLEND_OPAQUE;
    matd.cull = SL_CULL_NONE;
    matd.debug_name = "strip_mat";
    const sl_material mat = sl_material_create(&matd);

    uint32_t frame_num = 0;
    for (;;) {
        if (win.id) {
            (void)sl_window_pump();
            if (sl_window_quit_requested())
                break;
        }
        sl_frame* f = sl_frame_begin();
        if (f) {
            sl_view_desc vd = {SL_SIZE(sl_view_desc)};
            vd.target = SL_TARGET_MAIN;
            vd.camera.view = make_rot_y_translate(0.0f, 0.0f, 0.0f, 0.0f);
            vd.camera.projection = make_perspective(1.04719755f, 640.0f / 480.0f, 0.1f, 100.0f);
            vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
            vd.clear_color = (sl_vec4){0.08f, 0.12f, 0.22f, 1.0f};
            vd.clear_depth = 1.0f;
            const sl_view view = sl_frame_view(f, &vd);

            const sl_mat34 world = make_rot_y_translate((float)frame_num * 0.03f, 0.0f, 0.0f, -3.0f);
            const sl_xform xf = sl_xform_set(f, 1, &world, 0);

            sl_texture_binding tb = {0};
            tb.texture = tex;
            tb.sampler.wrap_u = SL_WRAP_REPEAT;
            tb.sampler.wrap_v = SL_WRAP_REPEAT;
            tb.sampler.min_filter = SL_FILTER_LINEAR;
            tb.sampler.mag_filter = SL_FILTER_LINEAR;

            sl_draw_desc dd = {SL_SIZE(sl_draw_desc)};
            dd.mesh = mesh;
            dd.range = (sl_range){0, 4};
            dd.material = mat;
            dd.xforms = &xf;
            dd.xform_count = 1;
            dd.color = (sl_vec4){1.0f, 1.0f, 1.0f, 1.0f};
            dd.textures = &tb;
            dd.texture_count = 1;
            (void)sl_frame_draw(f, view, &dd);
            (void)sl_frame_submit(f);
        }

        (void)sl_render_present(1.0f);

#if defined(SONAR_WITH_UI)
        if (sl_ui_is_initialized()) {
            sl_ui_frame_desc uf = {SL_SIZE(sl_ui_frame_desc)};
            uf.window = win;
            uf.width = 640;
            uf.height = 480;
            uf.framebuffer_scale = 1.0f;
            uf.delta_seconds = 1.0f / 60.0f;
            (void)sl_ui_frame(&uf);
        }
#endif
        if (win.id)
            (void)sl_window_present(win, 1.0f);

        ++frame_num;
        if (max_frames > 0 && frame_num >= max_frames)
            break;
    }

    sl_material_release(mat);
    sl_mesh_release(mesh);
    sl_texture_release(tex);
    sl_shutdown();
    return 0;
}
