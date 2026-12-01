// SPDX-License-Identifier: GPL-3.0-or-later
// gpu_rays: the compute shader's trace in a fragment shader, a pixel a ray, row by row from the top left, into two
// targets: what was hit, and where.
#version 460
#extension GL_EXT_ray_query : require
#extension GL_GOOGLE_include_directive : require

layout(set = 2, binding = 1) uniform accelerationStructureEXT scene;

#include "trace.glsl"

layout(set = 2, binding = 0, std430) readonly buffer Rays {
    Ray rays[];
};
layout(set = 3, binding = 0, std140) uniform Params {
    uint count;
    uint mask;
    uint width;
    uint unused;
};

layout(location = 0) out vec4 what;
layout(location = 1) out vec4 barycentrics;

void main() {
    const uint i = uint(gl_FragCoord.y) * width + uint(gl_FragCoord.x);
    const Hit hit = i < count ? trace(rays[i], mask) : Hit(vec4(-2.0), vec4(-2.0));
    what = hit.what;
    barycentrics = hit.barycentrics;
}
