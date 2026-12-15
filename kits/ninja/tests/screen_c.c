// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the screen draws' header must be valid C, and C can hand the kit a primitive it does not know. */
#include <sonar/kit/ninja/screen.h>

#include <stddef.h>

/* The marks took the three reserved bytes after alpha_op, at their offsets, so the struct's size and its other fields'
   offsets are as before them. */
_Static_assert(offsetof(sl_ninja_screen_state, anchor) == offsetof(sl_ninja_screen_state, alpha_op) + 1, "anchor");
_Static_assert(offsetof(sl_ninja_screen_state, kind) == offsetof(sl_ninja_screen_state, alpha_op) + 2, "kind");
_Static_assert(offsetof(sl_ninja_screen_state, text) == offsetof(sl_ninja_screen_state, alpha_op) + 3, "text");
/* The unordered mark is appended after tev_mode, the last field before it, so a caller that gives the shorter size
   reads it as 0. */
_Static_assert(offsetof(sl_ninja_screen_state, unordered) == offsetof(sl_ninja_screen_state, tev_mode) + 4,
               "unordered");
_Static_assert(SL_NINJA_SCREEN_AUTOMATIC == 0 && SL_NINJA_SCREEN_OVER_SCENE == 1 && SL_NINJA_SCREEN_EDGES == 2 &&
                   SL_NINJA_SCREEN_IN_SCENE == 3,
               "the kinds");
/* The point is appended after ui_offset_y, so a caller that gives the shorter size reads it as 0. */
_Static_assert(offsetof(sl_ninja_screen_state, point) == offsetof(sl_ninja_screen_state, ui_offset_y) + 4, "point");
/* The scene's view matrix is appended after point, and tile after it, so a caller that gives the shorter size reads
   them as NULL and 0. */
_Static_assert(offsetof(sl_ninja_screen_state, scene_view) >=
                   offsetof(sl_ninja_screen_state, point) + 2 * sizeof(float),
               "scene_view");
_Static_assert(offsetof(sl_ninja_screen_state, tile) ==
                       offsetof(sl_ninja_screen_state, scene_view) + sizeof(const sl_mat34*) &&
                   sizeof(sl_ninja_screen_state) == offsetof(sl_ninja_screen_state, tile) + sizeof(sl_rect),
               "tile");

int sl_test_ninja_screen_c(void);
void sl_test_ninja_screen_unknown_primitive(sl_ninja_screen* screen, sl_frame* frame,
                                            const sl_ninja_screen_state* state,
                                            const sl_ninja_screen_vertex vertices[4], sl_result results[2]);

int sl_test_ninja_screen_c(void) {
    const sl_ninja_screen_desc desc = {SL_SIZE(sl_ninja_screen_desc), .frame_width = 640, .frame_height = 480};
    if (sl_ninja_screen_create(&desc) != NULL) /* the render module is not running */
        return 1;
    sl_ninja_screen_state state = {SL_SIZE(sl_ninja_screen_state), .depth_test = 1, .depth_compare = 3,
                                   .tev_mode = SL_NINJA_TEV_DECAL};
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

/* The game's 3D's draw and its world, as C hands them: a NULL screen refused. */
int sl_test_ninja_screen_world_c(void);
int sl_test_ninja_screen_world_c(void) {
    const sl_ninja_screen_world world = {SL_SIZE(sl_ninja_screen_world), .id = 1, .line_width = 12,
                                         .cls = SL_DRAW_CLASS_EFFECT};
    const sl_ninja_screen_state state = {SL_SIZE(sl_ninja_screen_state), .depth_test = 1, .depth_compare = 3};
    const sl_ninja_screen_vertex ends[2] = {{{0.0f, 0.0f, -1.0f}, {255, 255, 255, 255}, {0.0f, 0.0f}}};
    const sl_view view = {1};
    if (sl_ninja_screen_draw_world(NULL, NULL, view, &world, &state, SL_NINJA_SCREEN_LINES, ends, 2) !=
        SL_ERROR_INVALID_ARGUMENT)
        return 1;
    /* And with a tev past the state's stage. */
    const sl_ninja_ginja_stage stage = {.stage = 1, .texcoord = 1, .texture_map = 1, .channel = 4};
    const sl_ninja_indirect_stage indirect = {.texcoord = 0, .texture_map = 5};
    const sl_ninja_tev_indirect use = {.stage = 1, .matrix = 1};
    const sl_ninja_screen_tev tev = {SL_SIZE(sl_ninja_screen_tev),
                                     .stage_count = 2,
                                     .indirect_count = 1,
                                     .stages = &stage,
                                     .stage_entries = 1,
                                     .indirects = &indirect,
                                     .stage_indirects = &use,
                                     .stage_indirect_count = 1,
                                     .indirect_matrices = {{{0.5f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.0f}}},
                                     .indirect_scale_exp = {-2, 0, 0},
                                     .map_sizes = {{32, 32}, {640, 480}}};
    const sl_ninja_screen_world with_tev = {SL_SIZE(sl_ninja_screen_world), .id = 1, .tev = &tev};
    if (sl_ninja_screen_draw_world(NULL, NULL, view, &with_tev, &state, SL_NINJA_SCREEN_LINES, ends, 2) !=
        SL_ERROR_INVALID_ARGUMENT)
        return 2;
    return 0;
}
