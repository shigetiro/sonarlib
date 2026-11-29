// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX's projection as the render module's: the matrix a game hands GXSetProjection, of its type, as a view's
   projection (sl_camera), for a kit or a port's seam that makes core views from the game's own projection.

   GX keeps six values of the matrix and its type, and reads nothing else of it: for a perspective one m[0][0],
   m[0][2], m[1][1], m[1][2], m[2][2] and m[2][3], its last row taken as 0 0 -1 0; for an orthographic one m[0][0],
   m[0][3], m[1][1], m[1][3], m[2][2] and m[2][3], its last row 0 0 0 1. GX's clip depth runs from -w near to 0 far,
   and the render module's from 0 near to w far, reached from GX's by adding the last row to the third (rendering.md,
   Views and targets). The function is pure and thread-safe, and never allocates. */
#ifndef SONAR_FMT_GX_PROJECTION_H
#define SONAR_FMT_GX_PROJECTION_H

#include <sonar/config.h>
#include <sonar/render.h>

SL_EXTERN_C_BEGIN

/** Writes to *out GX's projection `gx`, of the type `orthographic` (GXSetProjection's: 0 GX_PERSPECTIVE, nonzero
    GX_ORTHOGRAPHIC), as core's: the six values GX reads of its type in their places, the last row GX's for the type,
    and that row added to the third, every other element 0. Nothing is written for a NULL gx or out. */
SL_API void sl_gx_projection_to_core(const float gx[4][4], int orthographic, sl_mat44* out);

SL_EXTERN_C_END

#endif
