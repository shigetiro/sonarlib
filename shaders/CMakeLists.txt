# sonarlib's own shaders, written once in HLSL (rendering.md, Shaders), as the library sonar::builtin_shaders in
# <sonar/shaders/builtin_shaders.hpp>.
add_library(sonar_shaders STATIC)
add_library(sonar::shaders ALIAS sonar_shaders)
sonar_add_shaders(sonar_shaders LIBRARY builtin_shaders SOURCES
    clear.vert.hlsl
    copy.frag.hlsl
    fsr_easu.frag.hlsl
    fsr_rcas.frag.hlsl
    fullscreen.vert.hlsl
    mesh.frag.hlsl
    mesh.vert.hlsl
    mesh_color.vert.hlsl
    mesh_color_motion.vert.hlsl
    mesh_color_points.vert.hlsl
    mesh_color_points_motion.vert.hlsl
    mesh_color_uv.vert.hlsl
    mesh_color_uv_motion.vert.hlsl
    mesh_color_uv_points.vert.hlsl
    mesh_color_uv_points_motion.vert.hlsl
    mesh_combiner.frag.hlsl
    mesh_combiner.vert.hlsl
    mesh_combiner_depth.frag.hlsl
    mesh_combiner_depth_motion.frag.hlsl
    mesh_combiner_early.frag.hlsl
    mesh_combiner_early_motion.frag.hlsl
    mesh_combiner_motion.frag.hlsl
    mesh_combiner_motion.vert.hlsl
    mesh_combiner_points.vert.hlsl
    mesh_combiner_points_motion.vert.hlsl
    mesh_motion.frag.hlsl
    mesh_motion.vert.hlsl
    mesh_points.vert.hlsl
    mesh_points_motion.vert.hlsl
    mesh_textured.frag.hlsl
    mesh_textured_motion.frag.hlsl
    mesh_uv.vert.hlsl
    mesh_uv_motion.vert.hlsl
    mesh_uv_points.vert.hlsl
    mesh_uv_points_motion.vert.hlsl
    smaa_blend.frag.hlsl
    smaa_edges.frag.hlsl
    smaa_edges_ultra.frag.hlsl
    smaa_weights.frag.hlsl
    smaa_weights_ultra.frag.hlsl
    solid_color.frag.hlsl
    solid_color_motion.frag.hlsl
    textured.frag.hlsl
    transform.vert.hlsl
    ui.frag.hlsl
    ui.vert.hlsl
    upscale.frag.hlsl
    vertex_color.frag.hlsl
)
sl_target_defaults(sonar_shaders)
