// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: jsys/j2d.h, jsys/font.h and jsys/display.h must be valid C. Runs with the render module stopped. */
#include <sonar/kit/jsys/display.h>
#include <sonar/kit/jsys/font.h>
#include <sonar/kit/jsys/j2d.h>

#include <stddef.h>

int sl_test_jsys_j2d_c(void);
void sl_test_jsys_j2d_unknown_blend(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                                    const sl_jsys_j2d_vertex corners[4], sl_result results[2]);
sl_result sl_test_jsys_display_clear_unknown_format(sl_frame* frame, const uint8_t color[4]);

int sl_test_jsys_j2d_c(void) {
    const sl_jsys_j2d_desc desc = {SL_SIZE(sl_jsys_j2d_desc), .frame_width = 640, .frame_height = 480,
                                   .output = SL_COMBINER_OUTPUT_RGBA6_DITHER};
    if (sl_jsys_j2d_create(&desc) != NULL)
        return 1;
    sl_jsys_j2d_vertex corners[4] = {{0.0f, 0.0f, 0.0f, {0, 0, 0, 255}}};
    sl_mat34 position = {{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}}};
    if (sl_jsys_j2d_quad(NULL, NULL, &position, corners, SL_JSYS_J2D_BLEND) != SL_ERROR_INVALID_ARGUMENT)
        return 2;
    if (sl_jsys_j2d_lines(NULL, NULL, &position, corners, 2, 0, SL_JSYS_J2D_OPAQUE) != SL_ERROR_INVALID_ARGUMENT)
        return 3;
    sl_jsys_j2d_set_bounds(NULL, 0.0f, 0.0f, 640.0f, 480.0f, 0, 0, 640, 479);
    sl_jsys_j2d_set_ortho(NULL, 0.0f, 0.0f, 640.0f, 480.5f, -1.0f, 1.0f);
    sl_jsys_glyph_vertex glyph[4] = {{0.0f, 0.0f, 0.0f, {255, 255, 255, 255}, 0.0f, 0.0f}};
    sl_gx_texture page = {SL_GX_TF_I4, 8, 8, NULL, 32, NULL, SL_GX_TL_IA8, 0};
    if (sl_jsys_font_glyph(NULL, NULL, &position, &page, glyph) != SL_ERROR_INVALID_ARGUMENT)
        return 4;
    if (sl_jsys_j2d_flush(NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 5;
    const uint8_t black[4] = {0, 0, 0, 0}, white[4] = {255, 255, 255, 255};
    sl_jsys_font_colors(NULL, black, white);
    sl_jsys_j2d_end_frame(NULL);
    sl_jsys_j2d_stats stats = {
        SL_SIZE(sl_jsys_j2d_stats), .draws = 1, .empty = 1, .refused = 1, .glyphs = 1, .runs = 1};
    sl_jsys_j2d_stats unsized = {0};
    if (sl_jsys_j2d_get_stats(NULL, &stats) != SL_ERROR_INVALID_ARGUMENT ||
        sl_jsys_j2d_get_stats(NULL, &unsized) != SL_ERROR_INVALID_ARGUMENT)
        return 6;
    sl_jsys_j2d_destroy(NULL);
    if (stats.draws != 0 || stats.empty != 0 || stats.refused != 0 || stats.glyphs != 0 || stats.runs != 0)
        return 6;
    return sl_jsys_display_clear(NULL, SL_GX_PF_RGBA6_Z24, black, 0xFFFFFFu) == SL_ERROR_INVALID_ARGUMENT ? 0 : 7;
}

/* JFWDisplay's clear in a pixel format past the enum's values, which C can pass and C++ cannot. */
sl_result sl_test_jsys_display_clear_unknown_format(sl_frame* frame, const uint8_t color[4]) {
    return sl_jsys_display_clear(frame, (sl_gx_pixel_format)8, color, 0xFFFFFFu);
}

/* A quad and two lines of the corners in a blend past the enum's two, which C can pass and C++ cannot: their results
   in results[0] and results[1]. */
void sl_test_jsys_j2d_unknown_blend(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                                    const sl_jsys_j2d_vertex corners[4], sl_result results[2]) {
    const sl_jsys_j2d_blend unknown = (sl_jsys_j2d_blend)2;
    results[0] = sl_jsys_j2d_quad(j2d, frame, position, corners, unknown);
    results[1] = sl_jsys_j2d_lines(j2d, frame, position, corners, 2, 0, unknown);
}
