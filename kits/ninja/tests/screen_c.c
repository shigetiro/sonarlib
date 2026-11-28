// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the screen draws' header must be valid C, and C can hand the kit a primitive it does not know. */
#include <sonar/kit/ninja/screen.h>

#include <stddef.h>

int sl_test_ninja_screen_c(void);
void sl_test_ninja_screen_unknown_primitive(sl_ninja_screen* screen, sl_frame* frame,
                                            const sl_ninja_screen_state* state,
                                            const sl_ninja_screen_vertex vertices[4], sl_result results[2]);

int sl_test_ninja_screen_c(void) {
    const sl_ninja_screen_desc desc = {SL_SIZE(sl_ninja_screen_desc), .frame_width = 640, .frame_height = 480};
    if (sl_ninja_screen_create(&desc) != NULL) /* the render module is not running */
        return 1;
    sl_ninja_screen_state state = {SL_SIZE(sl_ninja_screen_state), .depth_test = 1, .depth_compare = 3};
    sl_ninja_screen_vertex corners[4] = {{{0.0f, 0.0f, -1.0f}, {255, 255, 255, 255}, {0.0f, 0.0f}}};
    if (sl_ninja_screen_draw(NULL, NULL, &state, SL_NINJA_SCREEN_QUADS, corners, 4) != SL_ERROR_INVALID_ARGUMENT)
        return 2;
    if (sl_ninja_screen_flush(NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 3;
    sl_ninja_screen_end_frame(NULL);
    sl_ninja_screen_destroy(NULL);
    sl_ninja_screen_stats stats = {SL_SIZE(sl_ninja_screen_stats)};
    if (sl_ninja_screen_get_stats(NULL, &stats) != SL_ERROR_INVALID_ARGUMENT || stats.draws != 0)
        return 4;
    return 0;
}

void sl_test_ninja_screen_unknown_primitive(sl_ninja_screen* screen, sl_frame* frame,
                                            const sl_ninja_screen_state* state,
                                            const sl_ninja_screen_vertex vertices[4], sl_result results[2]) {
    results[0] = sl_ninja_screen_draw(screen, frame, state, (sl_ninja_screen_primitive)6, vertices, 4);
    results[1] = sl_ninja_screen_draw(screen, frame, state, (sl_ninja_screen_primitive)-1, vertices, 4);
}
