// SPDX-License-Identifier: GPL-3.0-or-later
/* GX meshes: welding the vertices of decoded draws into indexed meshes.

   A builder takes the draws sl_gx_dl_decode() hands its draw callback and keeps one vertex array, shared by every
   draw added to it, and one index list for each kind of primitive: triangles, lines and points. Vertices that
   are identical in every field, bit for bit, become one vertex, so the separately indexed attributes of a GX
   model come out as a single indexed vertex array. Triangles keep GX's winding (sl_gx_triangulate()), and
   triangles that welding makes degenerate (two corners the same vertex, as strips stitched with repeated
   vertices give) are dropped.

   One thread at a time per builder; builders on different threads are independent. */
#ifndef SONAR_FMT_GX_MESH_H
#define SONAR_FMT_GX_MESH_H

#include <sonar/config.h>
#include <sonar/fmt/gx/display_list.h>

SL_EXTERN_C_BEGIN

/* A builder's index lists, numbered as core's sl_primitive numbers them. */
typedef enum sl_gx_mesh_primitive {
    SL_GX_MESH_TRIANGLES = 0,
    SL_GX_MESH_LINES = 1,
    SL_GX_MESH_POINTS = 2,
    SL_GX_MESH_PRIMITIVE_COUNT = 3
} sl_gx_mesh_primitive;

typedef struct sl_gx_mesh_builder sl_gx_mesh_builder;

/* An empty builder, or NULL when out of memory. */
SL_API sl_gx_mesh_builder* sl_gx_mesh_builder_create(void);
/* NULL is ignored. */
SL_API void sl_gx_mesh_builder_destroy(sl_gx_mesh_builder* builder);
/* Empties the builder, keeping its memory for the next mesh. */
SL_API void sl_gx_mesh_builder_clear(sl_gx_mesh_builder* builder);

/* Welds the draw's vertices in and appends its primitives' indices. Returns 1, or 0 when out of memory, when
   the mesh would pass 2^32 - 1 vertices or indices, or when the draw is invalid (vertices NULL with a count, or
   an unknown primitive); on 0 the builder is as it was before the call. */
SL_API int sl_gx_mesh_builder_add(sl_gx_mesh_builder* builder, const sl_gx_draw* draw);

/* The welded vertices, valid until the next add, clear or destroy. */
SL_API uint32_t sl_gx_mesh_builder_vertices(const sl_gx_mesh_builder* builder, const sl_gx_vertex** vertices);
/* One primitive's indices into the vertices, valid as the vertices are. */
SL_API uint32_t sl_gx_mesh_builder_indices(const sl_gx_mesh_builder* builder, sl_gx_mesh_primitive primitive,
                                           const uint32_t** indices);
/* The attributes of every draw added, ORed (sl_gx_draw.attributes), and the most normals one had. */
SL_API uint32_t sl_gx_mesh_builder_attributes(const sl_gx_mesh_builder* builder, uint32_t* normals);

SL_EXTERN_C_END

#endif
