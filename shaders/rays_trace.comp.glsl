// SPDX-License-Identifier: GPL-3.0-or-later
// sl_render_trace_rays (M6 step 17l.2): each ray of the buffer traced through the scene's top level, its nearest hit
// written at its index. Every instance is opaque until rays read the textures of cut-outs (17l.4).
#version 460
#extension GL_EXT_ray_query : require

layout(local_size_x = 64) in;

layout(set = 0, binding = 1) uniform accelerationStructureEXT scene;

// As sl_ray: where it starts and the least distance a hit is at; its direction and the most distance.
struct Ray {
    vec4 origin_tmin;
    vec4 direction_tmax;
};

// A hit: its distance, or -1 for none; the instance's custom index, the draw's place in the build; the triangle in the
// draw's range; and the barycentrics of its second and third corners.
struct Hit {
    float t;
    uint draw;
    uint primitive;
    uint unused;
    vec2 barycentrics;
    vec2 unused2;
};

layout(set = 0, binding = 0, std430) readonly buffer Rays { Ray rays[]; };
layout(set = 1, binding = 0, std430) writeonly buffer Hits { Hit hits[]; };
layout(set = 2, binding = 0, std140) uniform Params {
    uint count;
    uint mask;
    uint unused3;
    uint unused4;
};

void main() {
    const uint i = gl_GlobalInvocationID.x;
    if (i >= count)
        return;
    const Ray ray = rays[i];
    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsOpaqueEXT, mask, ray.origin_tmin.xyz, ray.origin_tmin.w,
                          ray.direction_tmax.xyz, ray.direction_tmax.w);
    while (rayQueryProceedEXT(q)) {}
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
        hits[i] = Hit(-1.0, 0u, 0u, 0u, vec2(0.0), vec2(0.0));
        return;
    }
    hits[i] = Hit(rayQueryGetIntersectionTEXT(q, true),
                  uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true)) & 0x3FFFFFu,
                  uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, true)), 0u,
                  rayQueryGetIntersectionBarycentricsEXT(q, true), vec2(0.0));
}
