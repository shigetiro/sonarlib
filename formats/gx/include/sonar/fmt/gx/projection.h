// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX's projection as the render module's: the matrix a game hands GXSetProjection, of its type, as a view's
   projection (sl_camera), for a kit or a port's seam that makes core views from the game's own projection; and a
   point projected to the frame by that projection and a viewport as GXProject does, for a seam that places the
   game's 2D at a point of its scene from the view it keeps, with no GX state.

   GX keeps six values of the matrix and its type, and reads nothing else of it: for a perspective one m[0][0],
   m[0][2], m[1][1], m[1][2], m[2][2] and m[2][3], its last row taken as 0 0 -1 0; for an orthographic one m[0][0],
   m[0][3], m[1][1], m[1][3], m[2][2] and m[2][3], its last row 0 0 0 1. GX's clip depth runs from -w near to 0 far,
   and the render module's from 0 near to w far, reached from GX's by adding the last row to the third (rendering.md,
   Views and targets). The functions are pure and thread-safe, and never allocate. */
#ifndef SONAR_FMT_GX_PROJECTION_H
#define SONAR_FMT_GX_PROJECTION_H

#include <sonar/config.h>
#include <sonar/render.h>

SL_EXTERN_C_BEGIN

/** Writes to *out GX's projection `gx`, of the type `orthographic` (GXSetProjection's: 0 GX_PERSPECTIVE, nonzero
    GX_ORTHOGRAPHIC), as core's: the six values GX reads of its type in their places, the last row GX's for the type,
    and that row added to the third, every other element 0. Nothing is written for a NULL gx or out. */
SL_API void sl_gx_projection_to_core(const float gx[4][4], int orthographic, sl_mat44* out);

/** Projects the model-space point `position` to the frame as GXProject does: through the model-view `matrix` (GX's
    3x4 position matrix), GX's projection `gx` of the type `orthographic` (read as GXSetProjection keeps it, the six
    values above) and the viewport `viewport` (GXSetViewport's left, top, width, height, near and far, in its order),
    in GXProject's order of operations. out[0] and out[1] are the point's column and row on the frame, out[2] its
    depth from the viewport's near to its far. Returns 1 when the point lies before the eye (any orthographic
    projection, or a perspective one with the point's view depth below 0), else 0; a point behind the eye still gets
    GXProject's values, which are meaningless. Returns 0 and writes nothing when an argument is NULL. */
SL_API int sl_gx_project(const float position[3], const float matrix[3][4], const float gx[4][4], int orthographic,
                         const float viewport[6], float out[3]);

SL_EXTERN_C_END

#endif
