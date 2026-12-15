// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX meshes: welding the vertices of decoded draws into indexed meshes.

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

/** A builder's index lists, numbered as core's sl_primitive numbers them. */
typedef enum sl_gx_mesh_primitive {
    SL_GX_MESH_TRIANGLES = 0,      /**< triangles, 3 indices each, from GX's quads, triangles, strips and fans */
    SL_GX_MESH_LINES = 1,          /**< lines, 2 indices each, from GX's lines and line strips */
    SL_GX_MESH_POINTS = 2,         /**< points, 1 index each */
    SL_GX_MESH_PRIMITIVE_COUNT = 3 /**< the number of index lists */
} sl_gx_mesh_primitive;

/** A mesh builder: sl_gx_mesh_builder_create makes one and sl_gx_mesh_builder_destroy frees it. */
typedef struct sl_gx_mesh_builder sl_gx_mesh_builder;

/** An empty builder, or NULL when out of memory. Any thread. */
SL_API sl_gx_mesh_builder* sl_gx_mesh_builder_create(void);
/** Frees the builder and its memory. NULL is ignored. Any thread, one call at a time per builder. */
SL_API void sl_gx_mesh_builder_destroy(sl_gx_mesh_builder* builder);
/** Empties the builder, keeping its memory for the next mesh. NULL is ignored. Any thread, one call at a time per
    builder. */
SL_API void sl_gx_mesh_builder_clear(sl_gx_mesh_builder* builder);

/** Welds the draw's vertices in and appends its primitives' indices. Returns 1, or 0 when builder or draw is NULL,
    when out of memory, when the mesh would pass 2^32 - 1 vertices or indices, or when the draw is invalid (vertices
    NULL with a count, or an unknown primitive); on 0 the builder is as it was before the call. Any thread, one call
    at a time per builder. */
SL_API int sl_gx_mesh_builder_add(sl_gx_mesh_builder* builder, const sl_gx_draw* draw);

/** The number of welded vertices, with the vertices themselves at *vertices when vertices is not NULL, valid until
    the next add, clear or destroy. A NULL builder gives 0 and NULL. Any thread, one call at a time per builder. */
SL_API uint32_t sl_gx_mesh_builder_vertices(const sl_gx_mesh_builder* builder, const sl_gx_vertex** vertices);
/** The number of one primitive's indices into the vertices, with the indices at *indices when indices is not NULL,
    valid as the vertices are. A NULL builder or an unknown primitive gives 0 and NULL. Any thread, one call at a time
    per builder. */
SL_API uint32_t sl_gx_mesh_builder_indices(const sl_gx_mesh_builder* builder, sl_gx_mesh_primitive primitive,
                                           const uint32_t** indices);
/** The attributes of every draw added, ORed (sl_gx_draw.attributes), and at *normals, when normals is not NULL,
    the most normals one had. A NULL builder gives 0 for both. Any thread, one call at a time per builder. */
SL_API uint32_t sl_gx_mesh_builder_attributes(const sl_gx_mesh_builder* builder, uint32_t* normals);

SL_EXTERN_C_END

#endif
