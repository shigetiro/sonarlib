// SPDX-License-Identifier: GPL-3.0-or-later
// mesh_combiner.frag with GX's early depth (render.h, sl_combiner_desc's early_depth): the depth test and write
// come before the combiner, so that the fragments it discards keep the depth they wrote.
#define SL_COMBINER_EARLY_DEPTH 1
#include "mesh_combiner.frag.hlsl"
