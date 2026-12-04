// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the kit's header must be valid C. */
#include <sonar/kit/ninja/ninja.h>

int sl_test_ninja_c(void);

int sl_test_ninja_c(void) {
    static const unsigned char data[12] = {'N', 'J', 'C', 'M', 4, 0, 0, 0, 1, 2, 3, 4};
    sl_ninja_chunk chunk;
    sl_ninja_buffer buffer = {data, sizeof data, 0x100};
    sl_ninja_source source = {SL_SIZE(sl_ninja_source), .memory = sl_ninja_buffer_memory, .user = &buffer};
    sl_ninja_object object;
    sl_ninja_node node = {.flags = SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL};
    sl_mat34 m;
    float s = 0.0f, c = 0.0f;
    static const unsigned char empty_model[8] = {0}; /* no vertex list, no polygon list */
    sl_ninja_buffer model_buffer = {empty_model, sizeof empty_model, 0x200};
    sl_ninja_source model_source = {SL_SIZE(sl_ninja_source), .memory = sl_ninja_buffer_memory, .user = &model_buffer};
    sl_ninja_model* model = NULL;
    sl_ninja_model_counts counts = {SL_SIZE(sl_ninja_model_counts)};
    const sl_ninja_model_node* nodes = NULL;
    const uint32_t* textures = NULL;
    static const uint32_t drawn[1] = {1};
    static const sl_ninja_uv_offset uv_offsets[1] = {{0, 0, 64, -32, SL_NINJA_UV_UNCLAMP | SL_NINJA_UV_SNAP}};
    static const sl_ninja_list_write list_writes[1] = {{0, 4, {0x20, 0x30, 0x80, 0x10}, 0xF, {0, 0, 0}}};
    static const sl_ninja_texture_write texture_writes[1] = {
        {0, 1u << 16, SL_NINJA_TEXTURE_WRITE_INDEX | SL_NINJA_TEXTURE_WRITE_REPEAT, 1}};
    sl_ninja_chunk_desc desc = {SL_SIZE(sl_ninja_chunk_desc),
                                .matrices = &m,
                                .matrix_count = 1,
                                .drawn_nodes = drawn,
                                .cls = SL_DRAW_CLASS_CHARACTER,
                                .draw_flags = SL_DRAW_CASTS_SHADOWS,
                                .morph = NULL,
                                .morph_weights = NULL,
                                .morph_weight_count = 0,
                                .uv_offsets = uv_offsets,
                                .uv_offset_count = 1,
                                .list_writes = list_writes,
                                .list_write_count = 1};
    sl_ninja_chunk_result result = {SL_SIZE(sl_ninja_chunk_result)};
    sl_view view = {0};
    sl_ninja_ginja_desc ginja = {SL_SIZE(sl_ninja_ginja_desc),
                                 .matrices = &m,
                                 .matrix_count = 1,
                                 .drawn_nodes = drawn,
                                 .cls = SL_DRAW_CLASS_WORLD,
                                 .draw_flags = SL_DRAW_STATIC,
                                 .uv_offsets = uv_offsets,
                                 .uv_offset_count = 1,
                                 .texture_writes = texture_writes,
                                 .texture_write_count = 1};
    sl_ninja_ginja_result ginja_result = {SL_SIZE(sl_ninja_ginja_result)};
    unsigned char list[6] = {0x00, 0x08, 0x12, 0x34, 0x00, 0xFF}; /* a texture chunk, the end */
    size_t list_bytes = 0;
    uint32_t slots[1] = {8};
    unsigned char table[12];
    size_t table_size = 0;
    uint32_t slot_count = 0;
    unsigned char stored[1024];
    size_t stored_size = 0;
    sl_ninja_model* read = NULL;
    sl_ninja_bindings* bindings = NULL;
    sl_ninja_binding_node binding_node = {0x200, 0, 0};
    sl_ninja_binding_desc binding_desc = {SL_SIZE(sl_ninja_binding_desc), SL_NINJA_COMPILE_MODEL, 0x200};
    const sl_ninja_binding* binding = NULL;
    sl_ninja_bindings_counts binding_counts = {SL_SIZE(sl_ninja_bindings_counts)};
    uint32_t first = 99;
    const sl_ninja_model* keys[1] = {NULL};
    sl_ninja_morph* morph = NULL;
    sl_ninja_morph_desc morph_desc = {SL_SIZE(sl_ninja_morph_desc), .keys = keys, .key_count = 1,
                                      .flags = SL_NINJA_MORPH_NORMALIZE, .moved_nodes = NULL};
    sl_ninja_morph_counts morph_counts = {SL_SIZE(sl_ninja_morph_counts)};
    static const float shape_values[3] = {0.0f, 0.0f, 0.0f};
    const sl_ninja_shape_key shape_keys[1] = {{0, shape_values}};
    const sl_ninja_shape_row shape_row = {shape_keys, 1, NULL, 0};
    sl_ninja_shape* shape = NULL;
    sl_ninja_shape_desc shape_desc = {SL_SIZE(sl_ninja_shape_desc), .rows = &shape_row, .row_count = 1, .flags = 0};
    float shape_weights[1] = {0.0f};
    static const sl_ninja_host_chunk_model host_model = {NULL, NULL, {0.0f, 0.0f, 0.0f}, 0.0f};
    sl_ninja_host_node host_node = {NULL, NULL};
    if (!sl_ninja_find_chunk(data, sizeof data, "NJCM", &chunk) || chunk.size != 4 || chunk.next != 12)
        return 1;
    if (sl_ninja_read_object(&source, 0x100, &object) != SL_ERROR_NOT_FOUND)
        return 2;
    sl_ninja_node_transform(&node, NULL, NULL, &m);
    if (m.m[0][0] != 1.0f || m.m[1][1] != 1.0f || m.m[2][2] != 1.0f || m.m[0][3] != 0.0f)
        return 3;
    sl_ninja_sin_cos(0x4000, &s, &c);
    if (s != 1.0f)
        return 4;
    if (sl_ninja_compile_chunk(&model_source, 0x200, SL_NINJA_COMPILE_MODEL, &model) != SL_OK || !model)
        return 5;
    if (sl_ninja_model_get_counts(model, &counts) != SL_OK || counts.nodes != 1 || counts.sections != 0 ||
        sl_ninja_model_nodes(model, &nodes) != 1 || !nodes || nodes[0].model != 0x200 ||
        sl_ninja_model_textures(model, &textures) != 0 || textures != NULL ||
        sl_ninja_pose(model, NULL, NULL, &m, 1) != 1 || sl_ninja_model_key(model) == 0) {
        sl_ninja_model_release(model);
        return 6;
    }
    sl_ninja_draw_destroy(NULL);
    sl_ninja_draw_advance(NULL);
    if (sl_ninja_draw_chunk(NULL, NULL, view, model, &desc, &result) != SL_ERROR_INVALID_ARGUMENT ||
        result.hidden_sections != 0 || result.unfollowed_writes != 0) {
        sl_ninja_model_release(model);
        return 7;
    }
    /* A morph: none of a NULL base, and none with the render module stopped. */
    keys[0] = model;
    if (sl_ninja_morph_create(&morph_desc, &morph) != SL_ERROR_INVALID_ARGUMENT || morph ||
        sl_ninja_morph_get_counts(NULL, &morph_counts) != SL_ERROR_INVALID_ARGUMENT) {
        sl_ninja_model_release(model);
        return 14;
    }
    morph_desc.base = model;
    if (sl_ninja_morph_create(&morph_desc, &morph) != SL_ERROR_NOT_INITIALIZED || morph) {
        sl_ninja_model_release(model);
        return 15;
    }
    sl_ninja_morph_destroy(NULL);
    /* A shape: none of a NULL base, nor of a model compiled for one model's draw rather than the motion walks. */
    if (sl_ninja_shape_create(&shape_desc, &shape) != SL_ERROR_INVALID_ARGUMENT || shape ||
        sl_ninja_shape_morph(NULL) != NULL || sl_ninja_shape_weights(NULL, 1.0f, shape_weights, 1) != 0) {
        sl_ninja_model_release(model);
        return 18;
    }
    shape_desc.base = model;
    if (sl_ninja_shape_create(&shape_desc, &shape) != SL_ERROR_INVALID_ARGUMENT || shape) {
        sl_ninja_model_release(model);
        return 19;
    }
    sl_ninja_shape_destroy(NULL);
    sl_ninja_ginja_state_default(&ginja.start);
    if (ginja.start.texture != -1 || ginja.start.depth_compare != SL_GX_LEQUAL || ginja.start.material[0] != 255 ||
        sl_ninja_draw_ginja(NULL, NULL, view, model, &ginja, &ginja_result) != SL_ERROR_INVALID_ARGUMENT ||
        ginja_result.hidden_sections != 0) {
        sl_ninja_model_release(model);
        return 8;
    }
    sl_ninja_model_release(model);
    model = NULL;
    if (sl_ninja_compile_chunk(&model_source, 0x200, SL_NINJA_COMPILE_MODEL | SL_NINJA_COMPILE_ALL_NODES, &model) !=
            SL_OK ||
        sl_ninja_compile_version() == 0 || sl_ninja_model_write(model, NULL, 0) == 0 ||
        sl_ninja_model_write(model, stored, sizeof stored) > sizeof stored ||
        sl_ninja_model_get_counts(model, &counts) || counts.hidden_reads != 0) {
        sl_ninja_model_release(model);
        return 11;
    }
    stored_size = sl_ninja_model_write(model, stored, sizeof stored);
    sl_ninja_model_release(model);
    model = NULL;
    if (sl_ninja_model_read(stored, stored_size, &model) != SL_OK || !model ||
        sl_ninja_model_nodes(model, &nodes) != 1 || nodes[0].model != 0x200 ||
        sl_ninja_model_read(stored, stored_size - 1, &read) != SL_ERROR_IO || read) {
        sl_ninja_model_release(model);
        return 12;
    }
    bindings = sl_ninja_bindings_create();
    binding_desc.model = model;
    binding_desc.nodes = &binding_node;
    binding_desc.node_count = 1;
    if (!bindings || sl_ninja_bindings_bind(bindings, &binding_desc, &binding) != SL_OK || !binding ||
        sl_ninja_bindings_find(bindings, 0x200, SL_NINJA_COMPILE_MODEL) != binding ||
        sl_ninja_bindings_find_inner(bindings, 0x200, 0) != NULL ||
        sl_ninja_binding_find_node(binding, 0x200, &first) != 1 || first != 0 ||
        sl_ninja_bindings_model_count(bindings, 0x200) != 1 ||
        sl_ninja_bindings_get_counts(bindings, &binding_counts) || binding_counts.bindings != 1 ||
        sl_ninja_bindings_unbind(bindings, 0x200, 1, NULL, NULL) != 1) {
        sl_ninja_bindings_destroy(bindings);
        sl_ninja_model_release(model);
        return 13;
    }
    sl_ninja_bindings_destroy(bindings);
    sl_ninja_model_release(model);
    if (sl_ninja_chunk_list_size(list, sizeof list, SL_NINJA_LIST_POLYGON, &list_bytes) != SL_OK || list_bytes != 6 ||
        sl_ninja_chunk_list_to_host(list, sizeof list, SL_NINJA_LIST_POLYGON, NULL) != SL_OK ||
        sl_ninja_chunk_list_size(list, sizeof list, (sl_ninja_list)2, &list_bytes) != SL_ERROR_INVALID_ARGUMENT ||
        sl_ninja_chunk_list_to_host(list, sizeof list, (sl_ninja_list)2, NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 9;
    if (sl_ninja_pof0_write(slots, 1, table, sizeof table, &table_size) != SL_OK || table_size != 12 ||
        sl_ninja_pof0_read(table, table_size, slots, 1, &slot_count) != SL_OK || slot_count != 1 || slots[0] != 8)
        return 10;
    if (sl_ninja_compile_chunk_host(&host_model, SL_NINJA_COMPILE_MODEL, &model, &host_node, 1) != SL_OK || !model ||
        host_node.object != NULL || host_node.model != &host_model) {
        sl_ninja_model_release(model);
        return 16;
    }
    sl_ninja_model_release(model);
    return 0;
}
