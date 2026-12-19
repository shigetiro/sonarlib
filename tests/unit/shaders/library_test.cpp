// SPDX-License-Identifier: GPL-3.0-or-later
// The built-in shader library that sonar_add_shaders generates: every shader in every format this build enables,
// valid headers for each format, and the resource counts SDL_GPU needs.
#include <sonar/shaders/builtin_shaders.hpp>

#include "sl_test.hpp"

#include <cstring>
#include <string_view>

namespace {

struct Expected {
    const char* name;
    sl_shader_blob_stage stage;
    sl_shader_blob_resources resources;
};

constexpr Expected expected_shaders[] = {
    {"blend.comp", SL_SHADER_BLOB_COMPUTE, {0, 0, 2, 4, 0, 2, {64, 1, 1}, 0}},
    {"blend_motion.comp", SL_SHADER_BLOB_COMPUTE, {0, 0, 3, 4, 0, 3, {64, 1, 1}, 0}},
    {"blend_motion_rows.comp", SL_SHADER_BLOB_COMPUTE, {0, 0, 4, 1, 0, 3, {64, 1, 1}, 0}},
    {"blend_rows.comp", SL_SHADER_BLOB_COMPUTE, {0, 0, 3, 1, 0, 2, {64, 1, 1}, 0}},
    {"clear.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"copy.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_blur_both.frag", SL_SHADER_BLOB_FRAGMENT, {3, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_bounce.frag", SL_SHADER_BLOB_FRAGMENT, {4, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_bounce_blur.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_bounce_composite.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
    {"effects_bounce_temporal.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_bounce_upsample.frag", SL_SHADER_BLOB_FRAGMENT, {4, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_bright.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_composite.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_hdr_bright.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_hdr_resolve.frag", SL_SHADER_BLOB_FRAGMENT, {6, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_kept_w.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_normal_half.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_occlusion.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_occlusion_blur.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_occlusion_composite.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
    {"effects_occlusion_depth.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_occlusion_temporal.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_probe_irradiance.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_probe_pack.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_reflect.frag", SL_SHADER_BLOB_FRAGMENT, {5, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_reflect_filter.frag", SL_SHADER_BLOB_FRAGMENT, {3, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_surround.frag", SL_SHADER_BLOB_FRAGMENT, {3, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_temporal_both.frag", SL_SHADER_BLOB_FRAGMENT, {4, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_tent.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_upsample.frag", SL_SHADER_BLOB_FRAGMENT, {4, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_upsample_both.frag", SL_SHADER_BLOB_FRAGMENT, {5, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_vibrancy.frag", SL_SHADER_BLOB_FRAGMENT, {6, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"effects_vibrancy_composite.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
    {"fsr_easu.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"fsr_rcas.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"fullscreen.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_points.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_points_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_points_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_points_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_skin.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 3, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_skin_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_skin_terms.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_skin_terms_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_skin_weights.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_skin_weights_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_points.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_points_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_points_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_points_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_skin.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 3, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_skin_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_skin_terms.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_skin_terms_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_skin_weights.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_color_uv_skin_weights_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_blend_color.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_blend_color_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_blend_uv.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_blend_uv_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_depth.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_depth_motion.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_depth_motion_ms.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_depth_ms.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_early.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_early_motion.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_early_motion_ms.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_early_ms.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_motion.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_motion_ms.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_ms.frag", SL_SHADER_BLOB_FRAGMENT, {8, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_points.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_points_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_points_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_points_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_skin.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 3, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_skin_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_skin_terms.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_skin_terms_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_skin_weights.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_combiner_skin_weights_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_motion.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_motion_ms.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_ms.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_points.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_points_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_points_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_points_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_skin.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 3, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_skin_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_skin_terms.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_skin_terms_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_skin_weights.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_skin_weights_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_textured.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_textured_motion.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_textured_motion_ms.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_textured_ms.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_points.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_points_blend.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_points_blend_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_points_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_skin.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 3, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_skin_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_skin_terms.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_skin_terms_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_skin_weights.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 4, 0, 0, 0, {0, 0, 0}, 0}},
    {"mesh_uv_skin_weights_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 5, 0, 0, 0, {0, 0, 0}, 0}},
    {"morph.comp", SL_SHADER_BLOB_COMPUTE, {0, 0, 1, 1, 0, 1, {64, 1, 1}, 0}},
    {"particles.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 1, 0, 0, {0, 0, 0}, 0}},
    {"particles_combiner.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 1, 0, 0, {0, 0, 0}, 0}},
    {"particles_combiner_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 1, 0, 0, {0, 0, 0}, 0}},
    {"particles_motion.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 1, 1, 0, 0, {0, 0, 0}, 0}},
    {"post_hdr.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"smaa_blend.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"smaa_edges.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"smaa_edges_ultra.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"smaa_weights.frag", SL_SHADER_BLOB_FRAGMENT, {3, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"smaa_weights_ultra.frag", SL_SHADER_BLOB_FRAGMENT, {3, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color_cover.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color_motion.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color_motion_cover.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color_motion_ms.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color_motion_ms_cover.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color_ms.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"solid_color_ms_cover.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"textured.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
    {"transform.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"ui.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
    {"ui.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"ui_blur.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"ui_color_matrix.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"ui_composite.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"ui_drop_shadow.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"ui_gradient.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"ui_mask.frag", SL_SHADER_BLOB_FRAGMENT, {2, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
    {"ui_transform.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"upscale.frag", SL_SHADER_BLOB_FRAGMENT, {1, 0, 0, 1, 0, 0, {0, 0, 0}, 0}},
    {"vertex_color.frag", SL_SHADER_BLOB_FRAGMENT, {0, 0, 0, 0, 0, 0, {0, 0, 0}, 0}},
};

constexpr bool format_enabled[SL_SHADER_BLOB_FORMAT_COUNT] = {
    true,
    SONAR_TEST_SHADERS_DXIL != 0,
    SONAR_TEST_SHADERS_MSL != 0,
    SONAR_TEST_SHADERS_GLSL != 0,
    SONAR_TEST_SHADERS_ESSL != 0,
};

// Whether a shader has a format: every enabled format.
bool has_format(const Expected&, sl_shader_blob_format format) { return format_enabled[format]; }

std::string_view text_of(const sl_shader_blob* blob) {
    return std::string_view(reinterpret_cast<const char*>(blob->data), blob->size);
}

const sl_shader_blob* blob_of(const char* shader, sl_shader_blob_format format) {
    return sl_shader_blob_set_find(sl_shader_blob_library_find(&sonar::builtin_shaders, shader), format);
}

bool contains(const sl_shader_blob* blob, std::string_view needle) {
    return blob != nullptr && text_of(blob).find(needle) != std::string_view::npos;
}

} // namespace

TEST_CASE("the library holds every built-in shader, sorted by name") {
    const sl_shader_blob_library& library = sonar::builtin_shaders;
    REQUIRE_EQ(library.count, static_cast<uint32_t>(std::size(expected_shaders)));
    for (uint32_t i = 0; i < library.count; ++i)
        CHECK_EQ(library.sets[i]->name, expected_shaders[i].name);
    for (const Expected& expected : expected_shaders)
        CHECK(sl_shader_blob_library_find(&library, expected.name) != nullptr);
    CHECK(sl_shader_blob_library_find(&library, "missing.frag") == nullptr);
    CHECK(sl_shader_blob_library_find(&library, "") == nullptr);
    CHECK(sl_shader_blob_library_find(nullptr, "textured.frag") == nullptr);
    CHECK(sl_shader_blob_library_find(&library, nullptr) == nullptr);
}

TEST_CASE("every shader has every enabled format, in format order, but GLSL and ESSL with storage buffers") {
    for (const Expected& expected : expected_shaders) {
        const sl_shader_blob_set* set = sl_shader_blob_library_find(&sonar::builtin_shaders, expected.name);
        REQUIRE(set != nullptr);
        CHECK_EQ(set->stage, expected.stage);
        uint32_t count = 0;
        for (int format = 0; format < SL_SHADER_BLOB_FORMAT_COUNT; ++format) {
            const sl_shader_blob* blob = sl_shader_blob_set_find(set, static_cast<sl_shader_blob_format>(format));
            CHECK_EQ(blob != nullptr, has_format(expected, static_cast<sl_shader_blob_format>(format)));
            if (blob == nullptr)
                continue;
            CHECK(blob == &set->blobs[count]);
            CHECK(blob->data != nullptr);
            CHECK(blob->size > 0);
            ++count;
        }
        CHECK_EQ(set->blob_count, count);
    }
}

TEST_CASE("SPIR-V blobs are aligned whole words that start with the magic number") {
    for (const Expected& expected : expected_shaders) {
        const sl_shader_blob* blob = blob_of(expected.name, SL_SHADER_BLOB_SPIRV);
        REQUIRE(blob != nullptr);
        CHECK_EQ(blob->size % 4, size_t{0});
        CHECK_EQ(reinterpret_cast<uintptr_t>(blob->data) % 4, uintptr_t{0});
        uint32_t magic = 0;
        std::memcpy(&magic, blob->data, sizeof magic);
        CHECK_EQ(magic, 0x07230203u);
        CHECK_EQ(blob->entry_point, "main");
    }
}

TEST_CASE("source formats are NUL-terminated text with the expected header") {
    // GLSL and ESSL must start with their #version line, ESSL 310 for the one shader that gathers. MSL may put pragmas
    // before its include.
    struct Source {
        sl_shader_blob_format format;
        std::string_view header;
        bool first_line;
        const char* entry_point;
    };
    constexpr Source sources[] = {
        {SL_SHADER_BLOB_MSL, "#include <metal_stdlib>\n", false, "main0"},
        {SL_SHADER_BLOB_GLSL, "#version 330\n", true, "main"},
        {SL_SHADER_BLOB_ESSL, "#version 300 es\n", true, "main"},
    };
    for (const Source& source : sources) {
        if (!format_enabled[source.format])
            continue;
        for (const Expected& expected : expected_shaders) {
            if (!has_format(expected, source.format))
                continue;
            const sl_shader_blob* blob = blob_of(expected.name, source.format);
            REQUIRE(blob != nullptr);
            CHECK_EQ(blob->data[blob->size], uint8_t{0});
            CHECK_EQ(std::strlen(reinterpret_cast<const char*>(blob->data)), blob->size);
            const std::string_view text = text_of(blob);
            const bool gathers = std::string_view(expected.name) == "effects_occlusion_depth.frag";
            const bool ssbo = expected.resources.storage_buffers != 0 || expected.resources.write_storage_buffers != 0;
            const bool compute = expected.stage == SL_SHADER_BLOB_COMPUTE;
            std::string_view header = source.header;
            if (source.format == SL_SHADER_BLOB_GLSL && (ssbo || compute))
                header = "#version 430\n";
            else if (source.format == SL_SHADER_BLOB_ESSL && (gathers || ssbo || compute))
                header = "#version 310 es\n";
            if (source.first_line)
                CHECK(text.substr(0, header.size()) == header);
            else
                CHECK(text.find(header) != std::string_view::npos);
            CHECK_EQ(blob->entry_point, source.entry_point);
        }
    }
}

TEST_CASE("resource counts match each shader's declarations") {
    for (const Expected& expected : expected_shaders) {
        const sl_shader_blob_set* set = sl_shader_blob_library_find(&sonar::builtin_shaders, expected.name);
        REQUIRE(set != nullptr);
        CHECK_EQ(set->resources.samplers, expected.resources.samplers);
        CHECK_EQ(set->resources.storage_textures, expected.resources.storage_textures);
        CHECK_EQ(set->resources.storage_buffers, expected.resources.storage_buffers);
        CHECK_EQ(set->resources.uniform_buffers, expected.resources.uniform_buffers);
        CHECK_EQ(set->resources.write_storage_textures, expected.resources.write_storage_textures);
        CHECK_EQ(set->resources.write_storage_buffers, expected.resources.write_storage_buffers);
        for (int i = 0; i < 3; ++i)
            CHECK_EQ(set->resources.threads[i], expected.resources.threads[i]);
        CHECK_EQ(set->resources.acceleration_structures, expected.resources.acceleration_structures);
    }
}

TEST_CASE("MSL uses SDL_GPU's Metal slots") {
    if constexpr (format_enabled[SL_SHADER_BLOB_MSL]) {
        const sl_shader_blob* textured = blob_of("textured.frag", SL_SHADER_BLOB_MSL);
        CHECK(contains(textured, "[[texture(0)]]"));
        CHECK(contains(textured, "[[sampler(0)]]"));
        CHECK(contains(blob_of("transform.vert", SL_SHADER_BLOB_MSL), "[[buffer(0)]]"));
        CHECK(contains(blob_of("transform.vert", SL_SHADER_BLOB_MSL), "[[attribute(1)]]"));
    }
}

TEST_CASE("GLSL and ESSL use the fixed names the gl backend binds by") {
    for (sl_shader_blob_format format : {SL_SHADER_BLOB_GLSL, SL_SHADER_BLOB_ESSL}) {
        if (!format_enabled[format])
            continue;
        CHECK(contains(blob_of("textured.frag", format), "uniform highp sampler2D sl_fs_tex0;") ||
              contains(blob_of("textured.frag", format), "uniform sampler2D sl_fs_tex0;"));
        CHECK(contains(blob_of("solid_color.frag", format), "uniform sl_fs_ubo0"));
        CHECK(contains(blob_of("transform.vert", format), "uniform sl_vs_ubo0"));
        // Vertex outputs meet fragment inputs by name.
        CHECK(contains(blob_of("fullscreen.vert", format), "out vec2 sl_varying0;"));
        CHECK(contains(blob_of("textured.frag", format), "in vec2 sl_varying0;"));
        CHECK(contains(blob_of("transform.vert", format), "out vec4 sl_varying0;"));
        CHECK(contains(blob_of("vertex_color.frag", format), "in vec4 sl_varying0;"));
        // Vertex attributes keep their locations.
        CHECK(contains(blob_of("transform.vert", format), "layout(location = 1) in vec4"));
        // Clip-space depth goes from [0, w] to GL's [-w, w].
        CHECK(contains(blob_of("transform.vert", format), "gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;"));
    }
}

TEST_CASE("a set without a format returns no blob") {
    const sl_shader_blob_set* set = sl_shader_blob_library_find(&sonar::builtin_shaders, "textured.frag");
    REQUIRE(set != nullptr);
    CHECK(sl_shader_blob_set_find(nullptr, SL_SHADER_BLOB_SPIRV) == nullptr);
    CHECK(sl_shader_blob_set_find(set, SL_SHADER_BLOB_FORMAT_COUNT) == nullptr);
    if constexpr (!format_enabled[SL_SHADER_BLOB_DXIL])
        CHECK(sl_shader_blob_set_find(set, SL_SHADER_BLOB_DXIL) == nullptr);
}
