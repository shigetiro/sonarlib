// SPDX-License-Identifier: GPL-3.0-or-later
// gpu_rays: each ray of the buffer traced through the bound top level, its hit written at its index.
#version 460
#extension GL_EXT_ray_query : require
#extension GL_GOOGLE_include_directive : require

layout(local_size_x = 64) in;

layout(set = 0, binding = 1) uniform accelerationStructureEXT scene;

#include "trace.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Rays {
    Ray rays[];
};
layout(set = 1, binding = 0, std430) writeonly buffer Hits {
    Hit hits[];
};
layout(set = 2, binding = 0, std140) uniform Params {
    uint count;
    uint mask;
    uint width;
    uint unused;
};

void main() {
    const uint i = gl_GlobalInvocationID.x;
    if (i < count)
        hits[i] = trace(rays[i], mask);
}
