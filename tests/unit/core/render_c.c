// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the render headers, render.h and render_capture.h, are valid C, and a C caller can record,
   submit and present a frame, cache materials and draw a mesh's morph targets by weights. */
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/dev/render_capture.h>
#include <sonar/sonar.h>

#include <math.h>
#include <string.h>

int sl_test_render_c(void);

int sl_test_render_c(void) {
    if (sl_render_init(NULL) != SL_ERROR_NOT_INITIALIZED || sl_render_is_initialized())
        return 4;
    sl_init_desc init = {SL_SIZE(sl_init_desc), .app_name = "render-c", .log_level = SL_LOG_WARN,
                         .flags = SL_INIT_NO_LOG_FILE};
    if (sl_init(&init) != SL_OK)
        return 1;
    /* A sink C can store in the enum, but C++ cannot. */
    sl_render_desc unknown = {SL_SIZE(sl_render_desc), .sink = (sl_render_sink)77};
    sl_render_desc desc = {SL_SIZE(sl_render_desc), .max_draws = 8, .flags = SL_RENDER_HASH_FRAMES};
    if (sl_render_init(&unknown) != SL_ERROR_INVALID_ARGUMENT || sl_render_init(&desc) != SL_OK) {
        sl_shutdown();
        return 3;
    }

    const sl_vertex_attribute position = {.semantic = SL_VERTEX_POSITION, .format = SL_VERTEX_FLOAT3, .offset = 0};
    sl_mesh_desc mesh_desc = {SL_SIZE(sl_mesh_desc),   .vertex_count = 3,    .vertex_stride = 12,
                              .attributes = &position, .attribute_count = 1, .debug_name = "tri"};
    /* One stage that passes the konst color through: d = KONST, with a, b and c zero. */
    sl_combiner_desc combiner = {
        .stage_count = 1,
        .stages = {{.color = {.a = SL_CC_ZERO, .b = SL_CC_ZERO, .c = SL_CC_ZERO, .d = SL_CC_KONST, .clamp = 1},
                    .alpha = {.a = SL_CA_ZERO, .b = SL_CA_ZERO, .c = SL_CA_ZERO, .d = SL_CA_KONST, .clamp = 1},
                    .texture = SL_COMBINER_NO_TEXTURE,
                    .channel = SL_COLOR_ZERO,
                    .konst_color = SL_KCSEL_K0,
                    .konst_alpha = SL_KCSEL_K0_A}},
        .swap = {{0, 1, 2, 3}, {0, 1, 2, 3}, {0, 1, 2, 3}, {0, 1, 2, 3}}};
    sl_combiner_params params = {.konst = {{300, -2, 0, 255}}};
    sl_material_desc material_desc = {SL_SIZE(sl_material_desc), .blend = SL_BLEND_OPAQUE, .debug_name = "flat",
                                      .combiner = &combiner};
    /* The resources made in a hold, nested, as outside one. */
    sl_render_hold_begin();
    sl_render_hold_begin();
    sl_mesh mesh = sl_mesh_create(&mesh_desc);
    sl_render_hold_end();
    sl_material material = sl_material_create(&material_desc);
    sl_render_hold_end();
    const unsigned char texels[4] = {255, 128, 0, 255};
    sl_texture_desc texture_desc = {SL_SIZE(sl_texture_desc), .width = 1, .height = 1, .format = SL_TEXTURE_RGBA8,
                                    .data = texels};
    sl_texture texture = sl_texture_create(&texture_desc);
    sl_texture_desc target_desc = {SL_SIZE(sl_texture_desc), .width = 32, .height = 32, .format = SL_TEXTURE_RGBA8,
                                   .flags = SL_TEXTURE_COPY_TARGET};
    sl_texture target = sl_texture_create(&target_desc);
    sl_texture_binding binding = {
        .texture = texture,
        .sampler = {
            .wrap_u = SL_WRAP_CLAMP, .wrap_v = SL_WRAP_MIRROR, .min_filter = SL_FILTER_NEAREST, .lod_bias = -0.5f}};

    int ok = mesh.id != 0 && material.id != 0 && texture.id != 0 && target.id != 0 && SL_ID(1, 0) != 0 &&
             SL_ID(1, 0) != SL_ID(1, 1) && SL_ID(1, 0) != SL_ID(2, 0);
    for (int n = 1; n <= 2; ++n) {
        sl_frame* frame = sl_frame_begin();
        sl_view_desc view_desc = {SL_SIZE(sl_view_desc),
                                  .camera = {.view = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}},
                                             .projection = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}}},
                                  .viewport = {0, 0, 320, 240, 0, 1}};
        sl_view view = sl_frame_view(frame, &view_desc);
        sl_mat34 world = {{{1, 0, 0, (float)n}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
        sl_owner_begin(frame, 42);
        sl_xform xform = sl_xform_set(frame, 0, &world, 0);
        sl_xform joint = sl_xform_set_joint(frame, 0, &world, xform, 0);
        sl_mat34 normal = {{{0, 1, 0, 0}, {-1, 0, 0, 0}, {0, 0, 1, 0}}};
        ok = ok && sl_xform_set_normal(frame, joint, &normal) == SL_OK;
        sl_owner_end(frame);
        sl_owner_begin_keyed(frame, 43);
        uint64_t keyed = sl_owner_id(frame, 5);
        sl_owner_end(frame);
        ok = ok && keyed != 0 && keyed != SL_ID(5, 0) && sl_owner_id(frame, 5) == SL_ID(5, 0);
        sl_draw_desc draw = {SL_SIZE(sl_draw_desc), .mesh = mesh,       .material = material,
                             .xforms = &xform,      .xform_count = 1,   .color = {1, 1, 1, 1},
                             .textures = &binding,  .texture_count = 1, .combiner_params = &params};
        sl_copy_desc copy = {
            SL_SIZE(sl_copy_desc),    .view = view,
            .source = {0, 0, 64, 64}, .texture = target,
            .format = SL_COPY_RA8,    .flags = SL_COPY_FLAG_HALF | SL_COPY_FLAG_INTENSITY | SL_COPY_FLAG_FILTER,
            .filter = {16, 32, 16}};
        sl_scene_light_desc lamp = {SL_SIZE(sl_scene_light_desc), .xform = xform,
                                    .position = {0, 1, 0},        .radius = 110,
                                    .color = {0.6f, 0.4f, 0.1f},  .flags = SL_SCENE_LIGHT_FIXED};
        ok = ok && frame && sl_frame_number(view.id) == 1 && sl_frame_number(xform.id) == 1 &&
             sl_frame_number(joint.id) == 2 && sl_frame_scene_light(frame, view, &lamp) == SL_OK &&
             sl_frame_draw(frame, view, &draw) == SL_OK && sl_frame_copy(frame, &copy) == SL_OK &&
             sl_frame_submit(frame) == SL_OK;
    }
    ok = ok && sl_owner_retire(43) == SL_OK;
    sl_resolved_frame resolved;
    memset(&resolved, 0, sizeof resolved);
    sl_render_stats stats = {SL_SIZE(sl_render_stats)};
    sl_render_stats unsized = {0};
    ok = ok && sl_render_get_stats(&unsized) == SL_ERROR_INVALID_ARGUMENT && sl_render_get_stats(&stats) == SL_OK;
    ok = ok && sl_render_present_resolved(0.5f, &resolved) == SL_OK && resolved.serial == 2 &&
         resolved.previous_serial == 1 && resolved.xform_count == 2 && resolved.xforms[0].m[0][3] == 1.5f &&
         fabsf(resolved.xforms[1].m[0][3] - 1.5f) < 1e-6f && resolved.snaps[0] == SL_SNAP_NONE &&
         resolved.normal_xforms && resolved.normal_xforms[0].m[0][3] == 1.5f &&
         resolved.normal_xforms[1].m[0][1] == 1.0f && resolved.normal_xforms[1].m[1][0] == -1.0f &&
         resolved.draw_count == 1 && resolved.draws[0].desc.texture_count == 1 &&
         resolved.draws[0].desc.textures[0].texture.id == texture.id &&
         resolved.draws[0].desc.textures[0].sampler.wrap_v == SL_WRAP_MIRROR &&
         resolved.draws[0].desc.combiner_params && resolved.draws[0].desc.combiner_params->konst[0][0] == 300 &&
         resolved.draws[0].desc.combiner_params->konst[0][1] == -2 && resolved.copy_count == 1 &&
         resolved.copies[0].format == SL_COPY_RA8 && resolved.copies[0].filter[1] == 32 &&
         sl_render_frame_hash() != 0 && stats.frames_submitted == 2 && stats.problems == 0 && stats.textures == 2;

    /* A wrap mode and anchors C can store in the enums, but C++ cannot: the sink reports them at submit. */
    sl_frame* frame = sl_frame_begin();
    sl_view_desc view_desc = {SL_SIZE(sl_view_desc), .viewport = {0, 0, 320, 240, 0, 1}};
    sl_view view = sl_frame_view(frame, &view_desc);
    view_desc.anchor = (sl_anchor)4;
    sl_frame_view(frame, &view_desc);
    binding.sampler.wrap_u = (sl_wrap)9;
    sl_draw_desc draw = {SL_SIZE(sl_draw_desc), .mesh = mesh,       .material = material,
                         .textures = &binding,  .texture_count = 1, .anchor = (sl_anchor)4};
    /* And a copy format no GX has, refused as it is recorded. */
    sl_copy_desc copy = {SL_SIZE(sl_copy_desc), .view = view, .texture = target, .format = (sl_copy_format)99};
    ok = ok && sl_frame_draw(frame, view, &draw) == SL_OK && sl_frame_copy(frame, &copy) == SL_ERROR_INVALID_ARGUMENT &&
         sl_frame_submit(frame) == SL_OK;
    sl_render_get_stats(&stats);
    ok = ok && stats.problems == 4 && stats.frames_invalid == 1;

    /* A cache finds the same description under another name. */
    sl_material_cache* cache = sl_material_cache_create();
    material_desc.debug_name = "cached";
    sl_material cached = sl_material_cache_get(cache, &material_desc);
    material_desc.debug_name = "again";
    ok = ok && cached.id != 0 && sl_material_cache_get(cache, &material_desc).id == cached.id;
    sl_material_cache_advance(cache);
    sl_material_cache_destroy(cache);

    /* A model of the triangle, and two instances of it by one joint: the second skips its only section. */
    sl_model_section section = {.mesh = 0, .material = material, .color = {1, 1, 1, 1}, .cls = SL_DRAW_CLASS_WORLD};
    sl_model_desc model_desc = {SL_SIZE(sl_model_desc), .meshes = &mesh,    .mesh_count = 1,
                                .sections = &section,   .section_count = 1, .joint_count = 1};
    sl_model model = sl_model_create(&model_desc);
    frame = sl_frame_begin();
    sl_view_desc model_view = {SL_SIZE(sl_view_desc), .viewport = {0, 0, 320, 240, 0, 1}};
    view = sl_frame_view(frame, &model_view);
    sl_mat34 world = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    sl_xform joint = sl_xform_set(frame, 7, &world, 0);
    sl_instance_section skip = {.flags = SL_INSTANCE_SECTION_SKIP};
    sl_instance_desc instance = {SL_SIZE(sl_instance_desc),
                                 .model = model,
                                 .joints = &joint,
                                 .joint_count = 1,
                                 .id = SL_ID(3, 0),
                                 .cls = SL_DRAW_CLASS_CHARACTER,
                                 .flags = SL_DRAW_CASTS_SHADOWS};
    sl_instance_desc skipped = {SL_SIZE(sl_instance_desc), .model = model, .joints = &joint, .joint_count = 1,
                                .sections = &skip};
    ok = ok && model.id != 0 && frame && sl_frame_instance(frame, view, &instance) == SL_OK &&
         sl_frame_instance(frame, view, &skipped) == SL_OK && sl_frame_submit(frame) == SL_OK;
    sl_render_get_stats(&stats);
    ok = ok && stats.models == 1 && stats.problems == 4 && sl_render_present_resolved(1.0f, &resolved) == SL_OK &&
         resolved.draw_count == 1 && resolved.draws[0].desc.xform_count == 1 &&
         resolved.draws[0].desc.xforms[0].id == sl_frame_number(joint.id) &&
         resolved.draws[0].desc.cls == SL_DRAW_CLASS_CHARACTER &&
         (resolved.draws[0].desc.flags & SL_DRAW_CASTS_SHADOWS) != 0;
    sl_model_release(model);
    /* The triangle with one morph target, lifting each vertex by 1 in y, drawn at a weight of a half: the null sink
       draws no morphs, and the weights are copied with the draw. */
    const float lift[9] = {0, 1, 0, 0, 1, 0, 0, 1, 0};
    sl_mesh_desc morph_desc = mesh_desc;
    morph_desc.morph_positions = lift;
    morph_desc.morph_target_count = 1;
    sl_mesh morph = sl_mesh_create(&morph_desc);
    float half = 0.5f;
    sl_draw_desc morphed = {SL_SIZE(sl_draw_desc), .mesh = morph,          .material = material,
                            .color = {1, 1, 1, 1}, .morph_weights = &half, .morph_weight_count = 1};
    frame = sl_frame_begin();
    view = sl_frame_view(frame, &model_view);
    ok = ok && morph.id != 0 && (sl_render_get_features() & SL_RENDER_FEATURE_MORPH) == 0 && frame &&
         sl_frame_draw(frame, view, &morphed) == SL_OK && sl_frame_submit(frame) == SL_OK;
    half = 2.0f;
    sl_render_get_stats(&stats);
    ok = ok && stats.problems == 4 && sl_render_present_resolved(1.0f, &resolved) == SL_OK &&
         resolved.draw_count == 1 && resolved.draws[0].desc.morph_weight_count == 1 &&
         resolved.draws[0].desc.morph_weights && resolved.draws[0].desc.morph_weights[0] == 0.5f;
    sl_mesh_release(morph);
    /* The effects: the null sink draws none, and a tuning is refused out of range first. */
    sl_effects_tuning tuning = {SL_SIZE(sl_effects_tuning), .bloom_threshold = 0.7f, .occlusion_radius = 0.5f};
    ok = ok && sl_render_set_bloom((sl_bloom)77) == SL_ERROR_INVALID_ARGUMENT &&
         sl_render_set_bloom(SL_BLOOM_SUBTLE) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_ambient_occlusion(1) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_effects_tuning(&tuning) == SL_ERROR_INVALID_ARGUMENT && stats.effects_unplaced == 0;
    ok = ok && sl_render_set_lighting(0x80000000u) == SL_ERROR_INVALID_ARGUMENT &&
         sl_render_set_lighting(SL_LIGHTING_PER_PIXEL) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_lighting(SL_LIGHTING_MADE_NORMALS) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_lighting(SL_LIGHTING_ADDED) == SL_ERROR_UNSUPPORTED && stats.normals_made == 0 &&
         stats.normals_missing == 0 && stats.lights_added == 0 && stats.lights_dropped == 0 &&
         stats.lights_unshaped == 0;
    /* Shadows: the null sink draws none, and an undefined level is refused first. */
    ok = ok && sl_render_set_shadows((sl_shadows)5) == SL_ERROR_INVALID_ARGUMENT &&
         sl_render_set_shadows(SL_SHADOWS_OFF) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_shadows(SL_SHADOWS_HIGH) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_shadows(SL_SHADOWS_RAYS) == SL_ERROR_UNSUPPORTED && stats.shadow_presents == 0 &&
         stats.shadow_keyless == 0 && stats.shadow_casters == 0 && stats.shadow_casters_unmade == 0 &&
         stats.blob_shadows_hidden == 0;
    /* Reflections: the null sink draws none, and an undefined mode is refused first. */
    ok = ok && sl_render_set_reflections((sl_reflections)4) == SL_ERROR_INVALID_ARGUMENT &&
         sl_render_set_reflections(SL_REFLECTIONS_OFF) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_reflections(SL_REFLECTIONS_PLANAR) == SL_ERROR_UNSUPPORTED &&
         sl_render_set_reflections(SL_REFLECTIONS_RAYS) == SL_ERROR_UNSUPPORTED && stats.reflect_presents == 0 &&
         stats.reflect_planeless == 0 && stats.reflect_batches == 0 && stats.reflect_unmade == 0 &&
         stats.reflect_ray_presents == 0 && stats.hit_texture_layers == 0 && stats.hit_textures_missed == 0;

    sl_mesh_release(mesh);
    sl_material_release(material);
    sl_texture_release(texture);
    sl_texture_release(target);
    sl_shutdown();
    sl_render_get_stats(&stats);
    ok = ok && !sl_render_is_initialized() && stats.frames_submitted == 0 && sl_frame_begin() == NULL &&
         sl_model_create(&model_desc).id == 0 && sl_frame_instance(NULL, view, &instance) == SL_ERROR_NOT_INITIALIZED &&
         sl_render_set_shadows(SL_SHADOWS_LOW) == SL_ERROR_NOT_INITIALIZED &&
         sl_render_set_reflections(SL_REFLECTIONS_PLANAR) == SL_ERROR_NOT_INITIALIZED;
    return ok ? 0 : 2;
}
