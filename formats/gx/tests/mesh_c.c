// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: mesh.h must be valid C, because C kits build meshes from the display lists games build. Welds
   two triangles sharing an edge through the C API. */
#include <sonar/fmt/gx/mesh.h>

int sl_test_gx_mesh_c(void);

int sl_test_gx_mesh_c(void) {
    static sl_gx_vertex vertices[6];
    const float xs[6] = {0, 1, 2, 2, 1, 3};
    for (int i = 0; i < 6; ++i)
        vertices[i].position[0] = xs[i];
    sl_gx_draw draw = {0};
    draw.primitive = SL_GX_TRIANGLES;
    draw.vertex_count = 6;
    draw.vertices = vertices;
    sl_gx_mesh_builder* builder = sl_gx_mesh_builder_create();
    if (!builder)
        return 1;
    int result = 0;
    const sl_gx_vertex* welded = NULL;
    const uint32_t* indices = NULL;
    if (!sl_gx_mesh_builder_add(builder, &draw))
        result = 2;
    else if (sl_gx_mesh_builder_vertices(builder, &welded) != 4 || welded[3].position[0] != 3.0f)
        result = 3;
    else if (sl_gx_mesh_builder_indices(builder, SL_GX_MESH_TRIANGLES, &indices) != 6 || indices[3] != 2)
        result = 4;
    sl_gx_mesh_builder_destroy(builder);
    return result;
}
