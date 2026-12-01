// SPDX-License-Identifier: GPL-3.0-or-later
// One ray traced through `scene`, declared by the shader that includes this: its nearest hit, as gpu_rays' CPU
// tracer finds it. A candidate hit, a non-opaque triangle's, is taken only on an even primitive.
struct Ray {
    vec4 origin_tmin;    // xyz: where it starts; w: the least distance a hit is at
    vec4 direction_tmax; // xyz: its direction; w: the most distance a hit is at
};

// A hit: (distance, instance's custom index, primitive, geometry) and the barycentrics of the second and third
// corners, or all -1 for a miss.
struct Hit {
    vec4 what;
    vec4 barycentrics;
};

Hit trace(Ray ray, uint mask) {
    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, mask, ray.origin_tmin.xyz, ray.origin_tmin.w,
                          ray.direction_tmax.xyz, ray.direction_tmax.w);
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            (rayQueryGetIntersectionPrimitiveIndexEXT(q, false) & 1) == 0)
            rayQueryConfirmIntersectionEXT(q);
    }
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT)
        return Hit(vec4(-1.0), vec4(-1.0));
    return Hit(vec4(rayQueryGetIntersectionTEXT(q, true), float(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true)),
                    float(rayQueryGetIntersectionPrimitiveIndexEXT(q, true)),
                    float(rayQueryGetIntersectionGeometryIndexEXT(q, true))),
               vec4(rayQueryGetIntersectionBarycentricsEXT(q, true), 0.0, 0.0));
}
